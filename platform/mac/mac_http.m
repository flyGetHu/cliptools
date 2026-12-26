// HTTP and gRPC share the polling and result ABI used by http/client.blood.
#import "mac_transport.h"
#include <curl/curl.h>

@implementation CTRequest
- (void)fail:(int32_t)code message:(NSString *)message {
    self.code = code;
    self.error = [message dataUsingEncoding:NSUTF8StringEncoding];
    self.result = nil;
}
@end

enum { HTTP_IDLE, HTTP_RUNNING, HTTP_DONE, HTTP_FAILED };
static CTRequest *current;
static atomic_int state = HTTP_IDLE;

typedef struct {
    NSMutableData *headers;
    NSMutableData *body;
    uint32_t count;
    BOOL truncated;
} Response;

static void append_field(NSMutableData *out, const void *bytes, uint32_t length) {
    [out appendBytes:&length length:sizeof(length)];
    [out appendBytes:bytes length:length];
}

static size_t read_header(char *bytes, size_t size, size_t count, void *context) {
    Response *response = context;
    size_t len = size * count;
    if (len >= 5 && !memcmp(bytes, "HTTP/", 5)) {
        // Drop interim and redirected responses, including any previous headers.
        response->headers.length = 0;
        response->body.length = 0;
        response->count = 0;
        return len;
    }
    const char *colon = memchr(bytes, ':', len);
    if (!colon || colon == bytes) return len;
    const char *value = colon + 1, *end = bytes + len;
    while (value < end && (*value == ' ' || *value == '\t')) ++value;
    while (end > value && (end[-1] == '\r' || end[-1] == '\n')) --end;
    append_field(response->headers, bytes, (uint32_t)(colon - bytes));
    append_field(response->headers, value, (uint32_t)(end - value));
    response->count++;
    return len;
}

static size_t read_body(char *bytes, size_t size, size_t count, void *context) {
    Response *response = context;
    size_t len = size * count;
    size_t room = CT_BODY_LIMIT - response->body.length;
    [response->body appendBytes:bytes length:MIN(room, len)];
    if (len > room) {
        response->truncated = YES;
        return 0;
    }
    return len;
}

static BOOL binary_content(NSString *type, NSData *data) {
    if (data.length && memchr(data.bytes, 0, data.length)) return YES;
    for (NSString *prefix in @[@"application/octet-stream", @"application/pdf", @"application/zip",
                                @"image/", @"audio/", @"video/"]) {
        if ([type hasPrefix:prefix]) return YES;
    }
    return NO;
}

static NSData *display_text(NSString *type, NSData *data) {
    NSStringEncoding encoding = NSUTF8StringEncoding;
    for (NSString *field in [type componentsSeparatedByString:@";"]) {
        NSString *param = [field stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if (![param hasPrefix:@"charset="]) continue;
        NSString *charset = [[param substringFromIndex:8]
            stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@" \t\"'"]];
        CFStringEncoding cf = CFStringConvertIANACharSetNameToEncoding((__bridge CFStringRef)charset);
        if (cf != kCFStringEncodingInvalidId) encoding = CFStringConvertEncodingToNSStringEncoding(cf);
        break;
    }
    NSString *text = [[NSString alloc] initWithData:data encoding:encoding];
    if (!text) {
        // Blood will replace invalid UTF-8 in the preview. Preserve the original
        // bytes separately even when the declared character set was incorrect.
        return nil;
    }
    return [text dataUsingEncoding:NSUTF8StringEncoding];
}

static NSData *encode_response(CURL *curl, Response *response) {
    long status = 0;
    curl_off_t micros = 0;
    char *effective = NULL, *contentType = NULL;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME_T, &micros);
    curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective);
    curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &contentType);
    NSString *type = contentType ? [NSString stringWithUTF8String:contentType].lowercaseString : @"";
    NSData *raw = response->body;
    BOOL binary = binary_content(type, raw);
    NSData *decoded = binary ? nil : display_text(type, raw);
    NSData *preview = binary ? nil : (decoded ?: raw);
    NSData *original = [decoded isEqualToData:raw] ? nil : raw;
    uint32_t urlLen = effective ? (uint32_t)strlen(effective) : 0;
    // All supported Mac targets use little-endian integers. Keep the 48-byte
    // header in sync with decode_response and the Go client's response.encode.
    uint32_t flags[] = {(uint32_t)status, binary, response->truncated, response->count};
    uint64_t metrics[] = {(uint64_t)micros / 1000, raw.length};
    uint32_t lengths[] = {urlLen, (uint32_t)response->headers.length, (uint32_t)preview.length,
                          (uint32_t)original.length};
    NSMutableData *out = [NSMutableData dataWithBytes:flags length:sizeof(flags)];
    [out appendBytes:metrics length:sizeof(metrics)];
    [out appendBytes:lengths length:sizeof(lengths)];
    if (urlLen) [out appendBytes:effective length:urlLen];
    [out appendData:response->headers];
    if (preview) [out appendData:preview];
    if (original) [out appendData:original];
    return out;
}

static int32_t classify_error(CURLcode error) {
    switch (error) {
        case CURLE_OPERATION_TIMEDOUT: return CT_REQUEST_TIMEOUT;
        case CURLE_COULDNT_RESOLVE_HOST:
        case CURLE_COULDNT_CONNECT:
        case CURLE_RECV_ERROR: return CT_CONNECT_FAILED;
        case CURLE_PEER_FAILED_VERIFICATION:
        case CURLE_SSL_CONNECT_ERROR:
        case CURLE_SSL_CACERT_BADFILE: return CT_CERTIFICATE_FAILED;
        case CURLE_TOO_MANY_REDIRECTS: return CT_REDIRECT_LIMIT;
        default: return CT_REQUEST_FAILED;
    }
}

// The multi interface lets cancellation interrupt stalled transfers without
// ever freeing a libcurl handle from the UI thread.
static CURLcode perform(CTRequest *request, CURL *curl) {
    CURLM *multi = curl_multi_init();
    if (!multi) return CURLE_OUT_OF_MEMORY;
    CURLMcode rc = curl_multi_add_handle(multi, curl);
    CURLcode result = CURLE_FAILED_INIT;
    while (rc == CURLM_OK && !atomic_load(&request->cancelled)) {
        int running = 0;
        rc = curl_multi_perform(multi, &running);
        if (rc != CURLM_OK) break;
        if (!running) {
            int pending = 0;
            CURLMsg *message = curl_multi_info_read(multi, &pending);
            if (message && message->msg == CURLMSG_DONE) result = message->data.result;
            break;
        }
        rc = curl_multi_poll(multi, NULL, 0, 40, NULL);
    }
    curl_multi_remove_handle(multi, curl);
    curl_multi_cleanup(multi);
    return result;
}

static CURLcode configure(CTRequest *request, CURL *curl, struct curl_slist *headers, Response *response) {
#define SET(key, value) do { CURLcode rc = curl_easy_setopt(curl, key, value); if (rc) return rc; } while (0)
    SET(CURLOPT_URL, request.url.UTF8String);
    SET(CURLOPT_PROTOCOLS_STR, "http,https");
    SET(CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    SET(CURLOPT_NOSIGNAL, 1L);
    SET(CURLOPT_PROXY, "");
    SET(CURLOPT_USERAGENT, "cliptools/0.1");
    SET(CURLOPT_ACCEPT_ENCODING, "gzip, deflate");
    SET(CURLOPT_HTTPHEADER, headers);
    SET(CURLOPT_TIMEOUT_MS, (long)request.timeoutMS);
    SET(CURLOPT_CONNECTTIMEOUT_MS, MIN(15000L, (long)request.timeoutMS));
    SET(CURLOPT_FOLLOWLOCATION, (long)request.follow);
    SET(CURLOPT_MAXREDIRS, 10L);
    if (request.insecure) {
        SET(CURLOPT_SSL_VERIFYPEER, 0L);
        SET(CURLOPT_SSL_VERIFYHOST, 0L);
    }
    if (request.body) {
        SET(CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)request.body.length);
        SET(CURLOPT_POSTFIELDS, request.body.length ? request.body.bytes : "");
    }
    if ([request.method isEqualToString:@"HEAD"]) {
        SET(CURLOPT_NOBODY, 1L);
    } else if (![request.method isEqualToString:@"POST"] || !request.body) {
        SET(CURLOPT_CUSTOMREQUEST, request.method.UTF8String);
    }
    SET(CURLOPT_WRITEFUNCTION, read_body);
    SET(CURLOPT_WRITEDATA, response);
    SET(CURLOPT_HEADERFUNCTION, read_header);
    SET(CURLOPT_HEADERDATA, response);
#undef SET
    return CURLE_OK;
}

static void send_http(CTRequest *request) {
    static dispatch_once_t once;
    static CURLcode global;
    dispatch_once(&once, ^{ global = curl_global_init(CURL_GLOBAL_DEFAULT); });
    CURL *curl = global == CURLE_OK ? curl_easy_init() : NULL;
    if (!curl) {
        [request fail:CT_REQUEST_FAILED message:@"无法初始化 HTTP 客户端"];
        return;
    }
    struct curl_slist *headers = NULL;
    BOOL contentType = NO;
    for (NSString *line in [request.headers componentsSeparatedByString:@"\r\n"]) {
        if (!line.length) continue;
        if ([line.lowercaseString hasPrefix:@"content-type:"]) contentType = YES;
        NSString *field = line;
        NSRange separator = [line rangeOfString:@":"];
        if (separator.location != NSNotFound && NSMaxRange(separator) + 1 == line.length && [line hasSuffix:@" "]) {
            // libcurl uses a trailing semicolon to send an explicitly empty header.
            field = [[line substringToIndex:separator.location] stringByAppendingString:@";"];
        }
        struct curl_slist *next = curl_slist_append(headers, field.UTF8String);
        if (!next) {
            [request fail:CT_REQUEST_FAILED message:@"无法准备请求头"];
            break;
        }
        headers = next;
    }
    if (request.body && !contentType) {
        // A raw payload does not imply form encoding.
        struct curl_slist *next = curl_slist_append(headers, "Content-Type:");
        if (next) headers = next;
        else [request fail:CT_REQUEST_FAILED message:@"无法准备请求头"];
    }
    if (!request.error) {
        Response response = {.headers = [NSMutableData data], .body = [NSMutableData data]};
        CURLcode rc = configure(request, curl, headers, &response);
        if (rc == CURLE_OK) rc = perform(request, curl);
        if (rc == CURLE_OK || (rc == CURLE_WRITE_ERROR && response.truncated)) {
            request.result = encode_response(curl, &response);
        } else {
            [request fail:classify_error(rc) message:[NSString stringWithUTF8String:curl_easy_strerror(rc)]];
        }
    }
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
}

int32_t ct_http_poll(void) { return atomic_load(&state); }
uint32_t ct_http_busy(void) { return ct_http_poll() == HTTP_RUNNING; }
int32_t ct_http_code(void) { return current.code; }

int32_t ct_http_start(const uint8_t *method, uint64_t methodLen, const uint8_t *url, uint64_t urlLen,
                      const uint8_t *headers, uint64_t headersLen, const uint8_t *body, uint64_t bodyLen,
                      uint32_t hasBody, uint32_t timeoutMS, uint32_t follow, uint32_t insecure) {
    if (ct_http_busy()) return -1;
    @autoreleasepool {
        CTRequest *request = [CTRequest new];
        current = request;
        atomic_init(&request->cancelled, false);
        request.method = transport_string(method, methodLen);
        request.url = transport_string(url, urlLen);
        request.headers = transport_string(headers, headersLen);
        request.timeoutMS = timeoutMS;
        request.follow = follow != 0;
        request.insecure = insecure != 0;
        BOOL grpc = [request.method isEqualToString:@"GRPC"];
        if (!request.method.length || !request.url.length || !request.headers || (bodyLen && !body) ||
            timeoutMS < 100 || timeoutMS > 300000 ||
            [request.method rangeOfCharacterFromSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].length) {
            [request fail:CT_REQUEST_FAILED message:@"请求参数无效"];
            atomic_store(&state, HTTP_FAILED);
            return 0;
        }
        if (hasBody || grpc) request.body = [NSData dataWithBytes:body length:bodyLen];
        atomic_store(&state, HTTP_RUNNING);
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            @autoreleasepool {
                if (grpc) ct_mac_grpc(request);
                else send_http(request);
                if (atomic_load(&request->cancelled)) [request fail:CT_REQUEST_CANCELLED message:@"请求已取消"];
                atomic_store(&state, request.code ? HTTP_FAILED : HTTP_DONE);
            }
        });
        return 0;
    }
}

void ct_http_cancel(void) {
    if (ct_http_busy()) atomic_store(&current->cancelled, true);
}

void ct_http_shutdown(void) {
    ct_http_cancel();
    for (int i = 0; ct_http_busy() && i < 100; ++i) usleep(10000);
}

uint64_t ct_http_result_len(void) { return current.result.length; }
uint64_t ct_http_result_read(uint8_t *out, uint64_t cap) { return ct_copy(current.result, out, cap); }
uint64_t ct_http_error_len(void) { return current.error.length; }
uint64_t ct_http_error_read(uint8_t *out, uint64_t cap) { return ct_copy(current.error, out, cap); }

void ct_http_result_free(void) {
    if (ct_http_busy()) return;
    // Log on the UI thread only. Neither URLs nor transport errors are safe
    // log fields, even when the caller labels a request as a test.
    switch (current.code) {
        case CT_REQUEST_OK: break;
        case CT_REQUEST_CANCELLED: ct_mac_event("request_cancelled"); break;
        case CT_REQUEST_TIMEOUT: ct_mac_event("request_timed_out"); break;
        case CT_CONNECT_FAILED: ct_mac_event("request_connect_failed"); break;
        case CT_CERTIFICATE_FAILED: ct_mac_event("request_tls_failed"); break;
        case CT_REDIRECT_LIMIT: ct_mac_event("request_redirect_limit"); break;
        default: ct_mac_event([current.method isEqualToString:@"GRPC"] ? "grpc_client_failed" : "request_failed");
    }
    current = nil;
}

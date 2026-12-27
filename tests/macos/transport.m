// Run with python3 tests/macos/transport.py. No real clipboard, settings or server needed.
#import "../../platform/mac/mac_http.m"
#import "../../platform/mac/mac_grpc.m"
#import "../../platform/mac/mac_transfer.m"
#import "../../platform/mac/mac_ws.m"
#include <assert.h>

#define SLICE(text) (const uint8_t *)[(text) UTF8String], [(text) lengthOfBytesUsingEncoding:NSUTF8StringEncoding]

static unsigned long logCount;

void ct_mac_event(const char *name) {
    assert(strspn(name, "abcdefghijklmnopqrstuvwxyz_") == strlen(name));
    logCount++;
}

static NSString *server;
static NSString *grpc;
static NSString *proto;
static NSData *payload;
static NSData *original;
static NSString *finalURL;
static uint32_t flags[4];
static uint32_t timeoutMS = 3000;

static void start(NSString *method, NSString *endpoint, NSString *fields, NSData *body, BOOL follow) {
    assert(!ct_http_start(SLICE(method), SLICE(endpoint), SLICE(fields), body.bytes, body.length,
                          body != nil, timeoutMS, follow, 0));
}

static void await_response(int expectedCode) {
    for (int i = 0; i < 1000 && ct_http_busy(); ++i) usleep(10000);
    assert(!ct_http_busy());
    assert(ct_http_code() == expectedCode);
    if (expectedCode) {
        assert(ct_http_poll() == HTTP_FAILED && ct_http_error_len());
        ct_http_result_free();
        return;
    }
    assert(ct_http_poll() == HTTP_DONE);
    NSMutableData *data = [NSMutableData dataWithLength:ct_http_result_len()];
    assert(ct_http_result_read(data.mutableBytes, data.length) == data.length && data.length >= 48);
    ct_http_result_free();
    assert(!ct_http_result_len());
    uint32_t fields[4];
    const uint8_t *bytes = data.bytes;
    memcpy(flags, bytes, sizeof(flags));
    memcpy(fields, bytes + 32, sizeof(fields));
    assert(48ull + fields[0] + fields[1] + fields[2] + fields[3] == data.length);
    finalURL = transport_string(bytes + 48, fields[0]);
    NSUInteger cursor = 48 + fields[0] + fields[1];
    payload = [data subdataWithRange:NSMakeRange(cursor, fields[2])];
    original = [data subdataWithRange:NSMakeRange(cursor + fields[2], fields[3])];
}

static NSString *body_text(void) {
    return [[NSString alloc] initWithData:payload encoding:NSUTF8StringEncoding];
}

static void test_http(void) {
    NSString *redirect = [server stringByAppendingString:@"/redirect"];
    start(@"GET", redirect, @"", nil, NO);
    await_response(0);
    assert(flags[0] == 302);
    start(@"GET", redirect, @"Accept-Encoding: gzip, deflate\r\n", nil, YES);
    await_response(0);
    assert(flags[0] == 200 && flags[3] == 5 && [finalURL hasSuffix:@"/gzip"]);
    assert([body_text() isEqualToString:@"中文响应"] && !original.length);
    start(@"GET", [server stringByAppendingString:@"/charset"], @"", nil, YES);
    await_response(0);
    assert([body_text() isEqualToString:@"中文响应"] && original.length == 8);
    start(@"GET", [server stringByAppendingString:@"/huge"], @"", nil, YES);
    await_response(0);
    assert(flags[2] && payload.length == CT_BODY_LIMIT);
    start(@"GET", [server stringByAppendingString:@"/loop"], @"", nil, YES);
    await_response(CT_REDIRECT_LIMIT);
    timeoutMS = 150;
    start(@"GET", [server stringByAppendingString:@"/slow"], @"", nil, YES);
    await_response(CT_REQUEST_TIMEOUT);
    timeoutMS = 3000;
    start(@"GET", [server stringByAppendingString:@"/slow"], @"", nil, YES);
    assert(ct_http_start(SLICE(@"GET"), SLICE(server), NULL, 0, NULL, 0, 0, 3000, 1, 0) == -1);
    usleep(50000);
    ct_http_cancel();
    await_response(CT_REQUEST_CANCELLED);
    puts("HTTP redirect, final headers, gzip, charset, truncation, timeout and cancellation passed");
}

static void test_files(NSString *tmp) {
    uint8_t name[256], bytes[256], boundary[32];
    NSURL *file = [NSURL fileURLWithPath:[tmp stringByAppendingPathComponent:@"文件 snapshot.bin"]];
    NSData *data = [NSData dataWithBytes:"a\0b\xff" length:4];
    assert(save_response(file, data));
    assert(snapshot(file, name, sizeof(name), bytes, 3) == PICK_TOO_LARGE);
    int64_t packed = snapshot(file, name, sizeof(name), bytes, sizeof(bytes));
    assert(packed > 0 && (uint32_t)packed == 4 && !memcmp(bytes, data.bytes, 4));
    assert([transport_string(name, packed >> 32) isEqualToString:file.lastPathComponent]);
    assert(ct_upload_boundary(boundary, sizeof(boundary)) == sizeof(boundary));
    assert([response_name(data) isEqualToString:@"response.bin"]);
    start(@"POST", [server stringByAppendingString:@"/upload"], @"Content-Type: application/octet-stream\r\n",
          [NSData dataWithBytes:bytes length:(uint32_t)packed], YES);
    await_response(0);
    assert(flags[0] == 201 && flags[1] && !payload.length && [original isEqualToData:data]);
    assert(save_response(file, original) && [[NSData dataWithContentsOfURL:file] isEqualToData:data]);
    puts("Upload snapshot, binary POST, original bytes and atomic export passed");
}

static void test_grpc(void) {
    start(@"GRPC", grpc, @"", nil, NO);
    await_response(0);
    assert(!flags[0] && [body_text() containsString:@"SERVING"]);
    NSString *header = [NSString stringWithFormat:@"X-Cliptools-Proto: %@\r\n", proto];
    start(@"GRPC", grpc, header, nil, NO);
    await_response(0);
    assert(!flags[0] && [body_text() containsString:@"SERVING"]);
    NSData *slow = [@"{\"service\":\"slow\"}" dataUsingEncoding:NSUTF8StringEncoding];
    start(@"GRPC", grpc, @"", slow, NO);
    usleep(200000);
    ct_http_cancel();
    await_response(CT_REQUEST_CANCELLED);
    timeoutMS = 300;
    start(@"GRPC", grpc, @"", slow, NO);
    await_response(0);
    assert(flags[0] == 4 && [body_text() containsString:@"DeadlineExceeded"]);
    timeoutMS = 3000;
    start(@"GRPC", grpc, @"", nil, NO);
    await_response(0);
    assert(flags[0] == 0 && [body_text() containsString:@"SERVING"]);
    int status = 0;
    assert(waitpid(-1, &status, WNOHANG) == -1 && errno == ECHILD);
    puts("gRPC reflection, local schema, cancellation, deadline and child cleanup passed");
}

static NSString *event(void) {
    for (int i = 0; i < 500 && !ct_ws_event_len(); ++i) usleep(10000);
    uint64_t len = ct_ws_event_len();
    assert(len);
    NSMutableData *raw = [NSMutableData dataWithLength:len];
    assert(ct_ws_event_read(raw.mutableBytes, len - 1) == 0);
    assert(ct_ws_event_read(raw.mutableBytes, len) == len);
    return transport_string(raw.bytes, len);
}

static void test_ws(void) {
    NSString *endpoint = [server stringByReplacingOccurrencesOfString:@"http:" withString:@"ws:"];
    assert(ct_ws_connect(SLICE([endpoint stringByAppendingString:@"/slow"]), NULL, 0, 2000, 0));
    ct_ws_close();
    assert([event() hasPrefix:@"C"] && ct_ws_status() == WS_IDLE);
    for (int i = 0; i < 2; ++i) {
        assert(ct_ws_connect(SLICE(endpoint), SLICE(@"X-Test: loopback\r\n"), 3000, 0));
        assert([event() hasPrefix:@"O"] && ct_ws_status() == WS_OPEN);
        assert(!ct_ws_send(NULL, CT_BODY_LIMIT + 1));
        assert(ct_ws_send(SLICE(@"多行\n消息")));
        NSMutableSet *messages = [NSMutableSet set];
        for (int n = 0; n < 3; ++n) [messages addObject:event()];
        assert([messages containsObject:@"S多行\n消息"]);
        assert([messages containsObject:@"R多行\n消息"]);
        assert([messages containsObject:@"R[二进制消息 · 3 字节]"]);
        ct_ws_close();
        assert([event() hasPrefix:@"C"] && ct_ws_status() == WS_IDLE);
    }
    assert(ct_ws_connect(SLICE([endpoint stringByAppendingString:@"/ws-redirect"]), NULL, 0, 3000, 0));
    assert([event() hasPrefix:@"E"] && ct_ws_status() == WS_IDLE);
    assert(ct_ws_connect(SLICE([endpoint stringByAppendingString:@"/ws-huge"]), NULL, 0, 3000, 0));
    assert([event() hasPrefix:@"O"]);
    assert([event() hasPrefix:@"E"] && ct_ws_status() == WS_IDLE);
    puts("WebSocket cancel, reconnect, UTF-8 echo, binary size, close, redirect and receive limit passed");
}

static void test_tls(NSString *secure) {
    NSString *endpoint = [secure stringByAppendingString:@"/gzip"];
    NSString *ws = [secure stringByReplacingOccurrencesOfString:@"https:" withString:@"wss:"];
    // Opting out for a single connection must never affect the next request.
    for (int i = 0; i < 2; ++i) {
        BOOL skip = i == 0;
        assert(!ct_http_start(SLICE(@"GET"), SLICE(endpoint), NULL, 0, NULL, 0, 0, 3000, 0, skip));
        await_response(skip ? 0 : CT_CERTIFICATE_FAILED);
        assert(ct_ws_connect(SLICE(ws), SLICE(@"X-Test: loopback\r\n"), 3000, skip));
        NSString *opened = event();
        if (skip) {
            assert([opened hasPrefix:@"O"]);
            ct_ws_close();
            assert([event() hasPrefix:@"C"]);
        } else assert([opened hasPrefix:@"E"]);
        assert(ct_ws_status() == WS_IDLE);
    }
    puts("HTTPS and WSS trust settings isolated across requests");
}

int main(int argc, const char **argv) {
    @autoreleasepool {
        assert(argc == 6);
        server = @(argv[1]);
        grpc = @(argv[2]);
        proto = @(argv[3]);
        test_http();
        test_files(@(argv[4]));
        test_grpc();
        test_ws();
        test_tls(@(argv[5]));
        ct_http_shutdown();
        ct_ws_shutdown();
        assert(logCount >= 6);
    }
    return 0;
}

// Drive one transfer from the workspace's existing non-blocking poll loop.
// No worker may keep a pointer into a Blood slice after ct_http_start.
#define _GNU_SOURCE
#include <curl/curl.h>
#include "linux_grpc.h"
#include <iconv.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { IDLE, RUNNING, DONE, FAILED };
enum { LIMIT = 4 * 1024 * 1024, HEADER_LIMIT = 256 * 1024 };
typedef struct { uint8_t *data; size_t n, cap; } Buffer;
static struct {
    int state, error;
    CURLM *multi;
    CURL *curl;
    struct curl_slist *fields;
    Buffer headers, body, result;
    uint32_t count;
    bool truncated, grpc;
    const char *message;
} job;

static bool append(Buffer *b, const void *data, size_t len) {
    if (!len) return true;
    if (!data || len > SIZE_MAX - b->n) return false;
    if (b->n + len > b->cap) {
        size_t cap = (b->n + len) * 2;
        uint8_t *p = realloc(b->data, cap);
        if (!p) return false;
        b->data = p;
        b->cap = cap;
    }
    memcpy(b->data + b->n, data, len);
    b->n += len;
    return true;
}

static size_t header(char *data, size_t size, size_t n, void *) {
    size_t len = size * n;
    if (len >= 5 && !memcmp(data, "HTTP/", 5)) {
        job.count = job.headers.n = job.body.n = 0;
        return len;
    }
    char *colon = memchr(data, ':', len);
    if (!colon || colon == data) return len;
    if (job.headers.n + len + 8 > HEADER_LIMIT) return 0;
    char *p = colon + 1, *end = data + len;
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    while (end > p && (end[-1] == '\r' || end[-1] == '\n')) --end;
    uint32_t key = (uint32_t)(colon - data), value = (uint32_t)(end - p);
    if (!append(&job.headers, &key, 4) || !append(&job.headers, data, key) ||
        !append(&job.headers, &value, 4) || !append(&job.headers, p, value)) return 0;
    job.count++;
    return len;
}

static size_t receive(char *data, size_t size, size_t n, void *) {
    size_t len = size * n, room = LIMIT - job.body.n;
    if (!append(&job.body, data, len > room ? room : len)) return 0;
    if (len > room) { job.truncated = true; return 0; }
    return len;
}

// Convert only for display. Retain the original bytes on conversion or
// malformed input so saving a response is lossless even with a bad charset.
static bool display_text(const char *type, Buffer *preview) {
    if (!job.body.n) return true;
    char charset[64] = "UTF-8";
    for (const char *p = type; p && (p = strchr(p, ';'));) {
        ++p;
        p += strspn(p, " \t");
        if (strncasecmp(p, "charset=", 8)) continue;
        p += 8;
        p += strspn(p, " \t\"'");
        size_t n = strspn(p, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ._-");
        if (n && n < sizeof charset) { memcpy(charset, p, n); charset[n] = 0; }
        break;
    }
    iconv_t conv = iconv_open("UTF-8", charset);
    if (conv == (iconv_t)-1) return false;
    char *in = (char *)job.body.data;
    size_t left = job.body.n, cap = 4 * left + 4;
    preview->data = malloc(cap);
    char *out = (char *)preview->data;
    size_t room = cap;
    bool valid = out && iconv(conv, &in, &left, &out, &room) != (size_t)-1 && !left;
    iconv_close(conv);
    if (valid) preview->n = cap - room;
    return valid;
}

// Same little-endian response record as http/client.blood.
static bool encode(void) {
    char *url = NULL, *type = NULL;
    long status = 0;
    curl_off_t micros = 0;
    curl_easy_getinfo(job.curl, CURLINFO_EFFECTIVE_URL, &url);
    curl_easy_getinfo(job.curl, CURLINFO_CONTENT_TYPE, &type);
    curl_easy_getinfo(job.curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_getinfo(job.curl, CURLINFO_TOTAL_TIME_T, &micros);
    bool binary = job.body.n && memchr(job.body.data, 0, job.body.n);
    const char *types[] = {"image/", "audio/", "video/", "application/octet-stream", "application/pdf", "application/zip"};
    for (size_t i = 0; type && i < sizeof types / sizeof *types; i++)
        if (!strncasecmp(type, types[i], strlen(types[i]))) binary = true;
    uint32_t flags[] = {(uint32_t)status, binary, job.truncated, job.count};
    uint64_t stats[] = {(uint64_t)micros / 1000, job.body.n};
    Buffer decoded = {0};
    bool valid = !binary && display_text(type, &decoded);
    bool original = !valid || decoded.n != job.body.n || (decoded.n && memcmp(decoded.data, job.body.data, decoded.n));
    Buffer preview = valid ? decoded : job.body;
    uint32_t lengths[] = {url ? strlen(url) : 0, job.headers.n, binary ? 0 : preview.n, original ? job.body.n : 0};
    Buffer *out = &job.result;
    bool ok = append(out, flags, sizeof flags) && append(out, stats, sizeof stats) &&
        append(out, lengths, sizeof lengths) && append(out, url, lengths[0]) &&
        append(out, job.headers.data, job.headers.n) && append(out, preview.data, lengths[2]) &&
        append(out, job.body.data, lengths[3]);
    free(decoded.data);
    return ok;
}

static void finish(int code, const char *message) {
    if (job.grpc) linux_grpc_cancel();
    if (job.multi && job.curl) curl_multi_remove_handle(job.multi, job.curl);
    if (job.curl) curl_easy_cleanup(job.curl);
    if (job.multi) curl_multi_cleanup(job.multi);
    curl_slist_free_all(job.fields);
    free(job.body.data);
    free(job.headers.data);
    job.curl = NULL;
    job.multi = NULL;
    job.fields = NULL;
    job.body = job.headers = (Buffer){0};
    job.error = code;
    job.message = message;
    job.state = code ? FAILED : DONE;
}

void ct_http_cancel(void) {
    if (job.state == RUNNING) finish(-7, "请求已取消");
}
void ct_http_result_free(void) {
    if (job.state == RUNNING) return;
    free(job.result.data);
    memset(&job, 0, sizeof job);
}
void ct_http_shutdown(void) { ct_http_cancel(); ct_http_result_free(); }

static bool add_header(const char *line) {
    struct curl_slist *p = curl_slist_append(job.fields, line);
    if (!p) return false;
    job.fields = p;
    return true;
}

static bool configure(const char *method, const char *url, char *headers, const uint8_t *body,
                      size_t bytes, bool has_body, uint32_t timeout, bool follow, bool insecure) {
    bool content_type = false;
    char *line;
    while ((line = strsep(&headers, "\r\n"))) {
        if (!*line) continue;
        if (!strncasecmp(line, "Content-Type:", 13)) content_type = true;
        size_t n = strlen(line);
        while (n && (line[n-1] == ' ' || line[n-1] == '\t')) --n;
        if (n && line[n-1] == ':') { line[n-1] = ';'; line[n] = 0; }
        if (!add_header(line)) return false;
    }
    if (has_body && !content_type && !add_header("Content-Type:")) return false;
#define SET(k, v) do { if (curl_easy_setopt(job.curl, k, v) != CURLE_OK) return false; } while (0)
    SET(CURLOPT_URL, url);
    SET(CURLOPT_PROTOCOLS_STR, "http,https");
    SET(CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    SET(CURLOPT_NOSIGNAL, 1L);
    SET(CURLOPT_PROXY, "");
    SET(CURLOPT_CONNECTTIMEOUT_MS, timeout < 15000 ? (long)timeout : 15000L);
    SET(CURLOPT_HTTPHEADER, job.fields);
    SET(CURLOPT_USERAGENT, "cliptools/0.1");
    SET(CURLOPT_ACCEPT_ENCODING, "gzip, deflate");
    SET(CURLOPT_TIMEOUT_MS, (long)timeout);
    SET(CURLOPT_FOLLOWLOCATION, (long)follow);
    SET(CURLOPT_MAXREDIRS, 10L);
    if (insecure) {
        SET(CURLOPT_SSL_VERIFYPEER, 0L);
        SET(CURLOPT_SSL_VERIFYHOST, 0L);
    }
    if (has_body) {
        SET(CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)bytes);
        SET(CURLOPT_COPYPOSTFIELDS, bytes ? (const char *)body : "");
    }
    if (!strcmp(method, "HEAD")) SET(CURLOPT_NOBODY, 1L);
    SET(CURLOPT_CUSTOMREQUEST, method);
    SET(CURLOPT_HEADERFUNCTION, header);
    SET(CURLOPT_WRITEFUNCTION, receive);
#undef SET
    return curl_multi_add_handle(job.multi, job.curl) == CURLM_OK;
}

int32_t ct_http_start(const uint8_t *method, uint64_t ml, const uint8_t *url, uint64_t ul,
                      const uint8_t *headers, uint64_t hl, const uint8_t *body, uint64_t bl,
                      uint32_t has_body, uint32_t timeout, uint32_t follow, uint32_t insecure) {
    if (job.state == RUNNING) return -1;
    ct_http_result_free();
    if (!ml || !method || !ul || !url || (hl && !headers) || (bl && !body) || timeout < 100 || timeout > 300000 ||
        memchr(method, 0, ml) || memchr(url, 0, ul) || (hl && memchr(headers, 0, hl))) return -1;
    if (ml == 4 && !memcmp(method, "GRPC", 4)) {
        job.grpc = true;
        if (linux_grpc_start(url, ul, headers, hl, body, bl, timeout, insecure)) job.state = RUNNING;
        else finish(-1, "无法启动 gRPC，请检查同目录的 cliptools-grpc 及其权限");
        return 0;
    }
    char *m = strndup((const char *)method, ml), *u = strndup((const char *)url, ul);
    char *h = strndup(hl ? (const char *)headers : "", hl);
    job.curl = curl_easy_init();
    job.multi = curl_multi_init();
    if (m && u && h && job.curl && job.multi && !strpbrk(m, " \t\r\n") &&
        configure(m, u, h, body, bl, has_body, timeout, follow, insecure)) job.state = RUNNING;
    else finish(-1, "无法准备 HTTP 请求");
    free(m);
    free(u);
    free(h);
    return 0;
}

int32_t ct_http_poll(void) {
    if (job.state != RUNNING) return job.state;
    if (job.grpc) {
        int rc = linux_grpc_poll(&job.result.data, &job.result.n);
        if (rc == 2) finish(0, "");
        if (rc < 0) finish(rc, rc == -2 ? "gRPC 请求超时" : "gRPC 助手异常退出或响应过大");
        return job.state;
    }
    int running = 0, pending = 0;
    if (curl_multi_perform(job.multi, &running) != CURLM_OK) finish(-1, "HTTP 请求失败");
    else if (!running) {
        CURLMsg *msg = curl_multi_info_read(job.multi, &pending);
        CURLcode rc = msg && msg->msg == CURLMSG_DONE ? msg->data.result : CURLE_FAILED_INIT;
        if (rc == CURLE_OK || (rc == CURLE_WRITE_ERROR && job.truncated)) {
            if (encode()) finish(0, "");
            else finish(-1, "无法读取响应");
        } else {
            int code = -1;
            if (rc == CURLE_OPERATION_TIMEDOUT) code = -2;
            if (rc == CURLE_COULDNT_CONNECT || rc == CURLE_COULDNT_RESOLVE_HOST || rc == CURLE_RECV_ERROR) code = -3;
            if (rc == CURLE_PEER_FAILED_VERIFICATION || rc == CURLE_SSL_CONNECT_ERROR) code = -4;
            if (rc == CURLE_TOO_MANY_REDIRECTS) code = -5;
            finish(code, curl_easy_strerror(rc));
        }
    }
    return job.state;
}
int32_t ct_http_code(void) { return job.error; }
uint64_t ct_http_result_len(void) { return job.result.n; }
uint64_t ct_http_error_len(void) { return job.message ? strlen(job.message) : 0; }
uint64_t ct_http_result_read(uint8_t *out, uint64_t cap) {
    if (job.result.n && cap >= job.result.n) memcpy(out, job.result.data, job.result.n);
    return job.result.n;
}
uint64_t ct_http_error_read(uint8_t *out, uint64_t cap) {
    uint64_t n = ct_http_error_len();
    if (n && cap >= n) memcpy(out, job.message, n);
    return n;
}

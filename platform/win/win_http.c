// Asynchronous WinHTTP transport for the HTTP tool. One request at a time; result is a binary blob
// parsed by Blood, so no JSON or UTF-16 crosses the FFI boundary except as encoded buffers.
#include <windows.h>
#include <winhttp.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "win_grpc.h"

#define CT_HTTP_MAX_BODY (4u * 1024u * 1024u)

typedef struct { uint8_t *data; size_t len; size_t cap; } Buf;
static int buf_reserve(Buf *b, size_t extra) {
    if (b->len + extra <= b->cap) return 1;
    size_t next = b->cap ? b->cap * 2 : 512;
    while (next < b->len + extra) next *= 2;
    uint8_t *p = (uint8_t *)realloc(b->data, next);
    if (!p) return 0;
    b->data = p; b->cap = next; return 1;
}
static int buf_append(Buf *b, const void *src, size_t n) {
    if (!buf_reserve(b, n)) return 0;
    if (n) memcpy(b->data + b->len, src, n);
    b->len += n; return 1;
}
static void buf_u32(Buf *b, uint32_t v) { uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; (void)buf_append(b, x, 4); }
static void buf_u64(Buf *b, uint64_t v) { uint8_t x[8]; for (int i = 0; i < 8; i++) x[i] = (uint8_t)(v >> (i * 8)); (void)buf_append(b, x, 8); }
static void buf_free(Buf *b) { free(b->data); b->data = NULL; b->len = b->cap = 0; }

static Buf g_result = {0};
static Buf g_error = {0};
static CRITICAL_SECTION g_lock;
static int g_lock_ready = 0;
enum { HTTP_IDLE, HTTP_RUNNING, HTTP_DONE, HTTP_FAILED };
static volatile LONG g_state = HTTP_IDLE;
static volatile LONG g_cancelled = 0;
static volatile LONG g_timed_out = 0;
static int32_t g_code = 0;
static HINTERNET g_session = NULL;
static HINTERNET g_request = NULL;
static volatile LONG g_req_closed = 0;

static void lock(void) { if (g_lock_ready) EnterCriticalSection(&g_lock); }
static void unlock(void) { if (g_lock_ready) LeaveCriticalSection(&g_lock); }

static void set_error(int32_t code, const char *fmt, ...) {
    lock();
    buf_free(&g_error);
    char temp[1024];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(temp, sizeof(temp), fmt, ap);
    va_end(ap);
    if (n > 0) (void)buf_append(&g_error, temp, (size_t)n < sizeof(temp) ? (size_t)n : sizeof(temp) - 1);
    g_code = code;
    unlock();
}

// The next send reuses all globals. Never publish an error until the old
// worker and its watchdog have stopped touching them.
static void finish_job(HttpJob *job) {
    if (job) {
        free(job->method); free(job->url); free(job->headers); free(job->body);
        free(job);
    }
    InterlockedExchange(&g_state, g_code ? HTTP_FAILED : HTTP_DONE);
}

int32_t ct_http_poll(void) { return (int32_t)InterlockedCompareExchange(&g_state, HTTP_IDLE, HTTP_IDLE); }
uint32_t ct_http_busy(void) { return ct_http_poll() == HTTP_RUNNING; }

static wchar_t *widen(const uint8_t *s, size_t len) {
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)(s ? s : (const uint8_t *)""), (int)len, NULL, 0);
    if (n < 0) n = 0;
    wchar_t *out = (wchar_t *)malloc((size_t)(n + 1) * sizeof(wchar_t));
    if (!out) return NULL;
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)len, out, n);
    out[n] = 0;
    return out;
}
static int append_utf8_wide(Buf *out, const wchar_t *w, int wlen) {
    if (wlen < 0) wlen = (int)wcslen(w);
    if (wlen <= 0) return 1;
    int n = WideCharToMultiByte(CP_UTF8, 0, w, wlen, NULL, 0, NULL, NULL);
    if (n <= 0) return 1;
    if (!buf_reserve(out, (size_t)n)) return 0;
    WideCharToMultiByte(CP_UTF8, 0, w, wlen, (char *)(out->data + out->len), n, NULL, NULL);
    out->len += (size_t)n;
    return 1;
}

static int ascii_contains_ci(const uint8_t *hay, size_t hlen, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0 || hlen < nlen) return 0;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        size_t j = 0;
        for (; j < nlen; j++) {
            unsigned char a = hay[i + j]; unsigned char b = (unsigned char)needle[j];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
            if (a != b) break;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

static uint32_t charset_codepage(const uint8_t *ct, size_t len) {
    // Find charset= token; labels follow the WHATWG common subset.
    for (size_t i = 0; i + 8 <= len; i++) {
        if (ascii_contains_ci(ct + i, 8, "charset=")) {
            size_t j = i + 8;
            while (j < len && (ct[j] == ' ' || ct[j] == '\t')) j++;
            size_t start = j;
            while (j < len && ct[j] != ';' && ct[j] != ' ' && ct[j] != '\t' && ct[j] != '"' && ct[j] != '\r' && ct[j] != '\n') j++;
            size_t n = j - start;
            const char *s = (const char *)(ct + start);
            if (ascii_contains_ci((const uint8_t *)s, n, "utf") || ascii_contains_ci((const uint8_t *)s, n, "ascii")) return 65001u;
            if (ascii_contains_ci((const uint8_t *)s, n, "1252") || ascii_contains_ci((const uint8_t *)s, n, "8859")) return 1252u;
            if (ascii_contains_ci((const uint8_t *)s, n, "gb")) return 936u;
            if (ascii_contains_ci((const uint8_t *)s, n, "big5")) return 950u;
            if (ascii_contains_ci((const uint8_t *)s, n, "sjis") || ascii_contains_ci((const uint8_t *)s, n, "shift")) return 932u;
            if (ascii_contains_ci((const uint8_t *)s, n, "euc-kr") || ascii_contains_ci((const uint8_t *)s, n, "949")) return 949u;
            return 65001u;
        }
    }
    return 65001u;
}

static int decode_body(const uint8_t *raw, size_t len, uint32_t cp, Buf *out) {
    if (len == 0) return 1;
    if (cp == 65001u) {
        UINT used_flags = MB_ERR_INVALID_CHARS;
        int n = MultiByteToWideChar(CP_UTF8, used_flags, (const char *)raw, (int)len, NULL, 0);
        if (n <= 0) {
            used_flags = 0;
            n = MultiByteToWideChar(CP_UTF8, used_flags, (const char *)raw, (int)len, NULL, 0);
        }
        if (n <= 0) return buf_append(out, raw, len);
        wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
        if (!w) return 0;
        MultiByteToWideChar(CP_UTF8, used_flags, (const char *)raw, (int)len, w, n);
        int r = append_utf8_wide(out, w, n);
        free(w);
        return r;
    }
    int n = MultiByteToWideChar(cp, 0, (const char *)raw, (int)len, NULL, 0);
    if (n <= 0) return buf_append(out, raw, len);
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return 0;
    MultiByteToWideChar(cp, 0, (const char *)raw, (int)len, w, n);
    int r = append_utf8_wide(out, w, n);
    free(w);
    return r;
}

static int32_t classify_error(DWORD err) {
    if (err == ERROR_WINHTTP_TIMEOUT) return -2;
    if (err == ERROR_WINHTTP_NAME_NOT_RESOLVED || err == ERROR_WINHTTP_CANNOT_CONNECT || err == ERROR_WINHTTP_CONNECTION_ERROR) return -3;
    if (err == ERROR_WINHTTP_SECURE_FAILURE || err == ERROR_WINHTTP_SECURE_CERT_CN_INVALID || err == ERROR_WINHTTP_SECURE_CERT_DATE_INVALID || err == ERROR_WINHTTP_SECURE_INVALID_CA) return -4;
    if (err == ERROR_WINHTTP_REDIRECT_FAILED) return -5;
    return -1;
}

static void winhttp_fail(HttpJob *job, const char *step) {
    DWORD err = GetLastError();
    if (InterlockedCompareExchange(&g_cancelled, 0, 0) != 0) {
        set_error(-7, "request cancelled");
    } else if (InterlockedCompareExchange(&g_timed_out, 0, 0) != 0) {
        set_error(-2, "request timed out");
    } else {
        wchar_t *msg = NULL;
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
            NULL, err, 0, (LPWSTR)&msg, 0, NULL);
        char utf8[512] = "";
        if (msg) {
            WideCharToMultiByte(CP_UTF8, 0, msg, -1, utf8, sizeof(utf8), NULL, NULL);
            LocalFree(msg);
        }
        size_t l = strlen(utf8);
        while (l > 0 && (utf8[l - 1] == '\r' || utf8[l - 1] == '\n')) utf8[--l] = 0;
        set_error(classify_error(err), "%s failed (%lu): %s", step, (unsigned long)err, utf8);
    }
    (void)job;
}

static int header_value(const uint8_t *headers_blob, size_t blob_len, const char *name, Buf *out) {
    uint8_t *p = (uint8_t *)headers_blob;
    uint8_t *end = p + blob_len;
    while (p + 4 <= end) {
        uint32_t nl = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        p += 4;
        if (p + nl > end) break;
        const uint8_t *hname = p; size_t hn = nl; p += nl;
        if (p + 4 > end) break;
        uint32_t vl = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        p += 4;
        if (p + vl > end) break;
        const uint8_t *hval = p; size_t hv = vl; p += vl;
        int match = hn == strlen(name);
        if (match) for (size_t i = 0; i < hn; i++) {
            unsigned char a = hname[i], b = (unsigned char)name[i];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
            if (a != b) { match = 0; break; }
        }
        if (match) { buf_free(out); return buf_append(out, hval, hv); }
    }
    return 0;
}

typedef struct {
    HANDLE done_event;
    uint32_t timeout_ms;
} WatchdogCtx;

static DWORD WINAPI timeout_watchdog(LPVOID param) {
    WatchdogCtx *ctx = (WatchdogCtx *)param;
    DWORD wait = WaitForSingleObject(ctx->done_event, ctx->timeout_ms);
    if (wait == WAIT_TIMEOUT && ct_http_busy()) {
        InterlockedExchange(&g_timed_out, 1);
        lock();
        if (g_request && InterlockedCompareExchange(&g_req_closed, 1, 0) == 0) {
            (void)WinHttpCloseHandle(g_request);
            g_request = NULL;
        }
        unlock();
    }
    return 0;
}

static DWORD WINAPI http_worker(LPVOID param) {
    HttpJob *job = (HttpJob *)param;
    if (job->method_len == 4 && memcmp(job->method, "GRPC", 4) == 0) {
        Buf reply = {0};
        const char *error = ct_grpc_run(job, &g_cancelled, &reply.data, &reply.len);
        if (InterlockedCompareExchange(&g_cancelled, 0, 0)) {
            buf_free(&reply);
            set_error(-7, "request cancelled");
        } else if (error) {
            set_error(-1, "%s", error);
        } else {
            reply.cap = reply.len;
            lock();
            g_result = reply;
            unlock();
        }
        finish_job(job);
        return 0;
    }
    wchar_t *methodw = NULL, *urlw = NULL, *headersw = NULL;
    wchar_t *hostw = NULL, *pathw = NULL;
    Buf raw = {0}, body_decoded = {0};
    Buf header_blob = {0};
    Buf final_url = {0};
    HINTERNET session = NULL, connect = NULL, request = NULL;
    int32_t status = 0;
    uint64_t duration_ms = 0;
    uint64_t size_bytes = 0;
    int truncated = 0, is_binary = 0;
    HANDLE done_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE watchdog_thread = NULL;
    WatchdogCtx watchdog_ctx;
    watchdog_ctx.done_event = done_event;
    watchdog_ctx.timeout_ms = job->timeout_ms;
    if (done_event) {
        watchdog_thread = CreateThread(NULL, 0, timeout_watchdog, &watchdog_ctx, 0, NULL);
    }

    methodw = widen(job->method, job->method_len);
    urlw = widen(job->url, job->url_len);
    headersw = widen(job->headers, job->headers_len);
    if (!methodw || !urlw || !headersw) { winhttp_fail(job, "allocate"); goto done; }
    if (InterlockedCompareExchange(&g_cancelled, 0, 0) != 0) { set_error(-7, "request cancelled"); goto done; }

    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = (DWORD)-1;
    uc.dwHostNameLength = (DWORD)-1;
    uc.dwUrlPathLength = (DWORD)-1;
    uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(urlw, 0, 0, &uc) ||
        (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS) ||
        uc.dwHostNameLength == 0) {
        set_error(-1, "invalid HTTP URL");
        goto done;
    }
    hostw = (wchar_t *)malloc(((size_t)uc.dwHostNameLength + 1) * sizeof(wchar_t));
    if (!hostw) { winhttp_fail(job, "allocate"); goto done; }
    memcpy(hostw, uc.lpszHostName, (size_t)uc.dwHostNameLength * sizeof(wchar_t));
    hostw[uc.dwHostNameLength] = 0;
    size_t plen = (size_t)uc.dwUrlPathLength + (size_t)uc.dwExtraInfoLength;
    pathw = (wchar_t *)malloc((plen + 2) * sizeof(wchar_t));
    if (!pathw) { winhttp_fail(job, "allocate"); goto done; }
    if (plen == 0) { pathw[0] = L'/'; pathw[1] = 0; }
    else {
        size_t at = 0;
        if (uc.dwUrlPathLength > 0) { memcpy(pathw, uc.lpszUrlPath, (size_t)uc.dwUrlPathLength * sizeof(wchar_t)); at = uc.dwUrlPathLength; }
        if (uc.dwExtraInfoLength > 0) { memcpy(pathw + at, uc.lpszExtraInfo, (size_t)uc.dwExtraInfoLength * sizeof(wchar_t)); at += uc.dwExtraInfoLength; }
        pathw[at] = 0;
    }
    if (job->method_len == 0) { set_error(-1, "empty method"); goto done; }

    session = WinHttpOpen(L"cliptools/0.1", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { winhttp_fail(job, "open"); goto done; }
    lock(); g_session = session; unlock();

    int connect_timeout = (int)(job->timeout_ms < 15000u ? job->timeout_ms : 15000u);
    WinHttpSetTimeouts(session, connect_timeout, connect_timeout, (int)job->timeout_ms, (int)job->timeout_ms);
    connect = WinHttpConnect(session, hostw, uc.nPort, 0);
    if (!connect) { winhttp_fail(job, "connect"); goto done; }
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0u;
    request = WinHttpOpenRequest(connect, methodw, pathw, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!request) { winhttp_fail(job, "open request"); goto done; }
    lock(); g_request = request; unlock();

    DWORD policy = job->follow_redirects ? WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS : WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(request, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp));
    if (job->insecure) {
        DWORD sec = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
            SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(request, WINHTTP_OPTION_SECURITY_FLAGS, &sec, sizeof(sec));
    }
    if (InterlockedCompareExchange(&g_cancelled, 0, 0) != 0) { set_error(-7, "request cancelled"); goto done; }

    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);

    BOOL sent = job->headers_len > 0
        ? WinHttpSendRequest(request, headersw, (DWORD)-1L,
            job->has_body ? (LPVOID)job->body : WINHTTP_NO_REQUEST_DATA,
            job->has_body ? (DWORD)job->body_len : 0,
            job->has_body ? (DWORD)job->body_len : 0, 0)
        : WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            job->has_body ? (LPVOID)job->body : WINHTTP_NO_REQUEST_DATA,
            job->has_body ? (DWORD)job->body_len : 0,
            job->has_body ? (DWORD)job->body_len : 0, 0);
    if (!sent) { winhttp_fail(job, "send"); goto done; }
    if (!WinHttpReceiveResponse(request, NULL)) { winhttp_fail(job, "receive"); goto done; }
    DWORD status_code = 0; DWORD status_len = sizeof(status_code);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
        &status_code, &status_len, WINHTTP_NO_HEADER_INDEX);
    status = (int32_t)status_code;

    // Raw response headers.
    DWORD raw_len = 0;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, NULL, &raw_len, WINHTTP_NO_HEADER_INDEX);
    if (raw_len == 0) raw_len = sizeof(wchar_t);
    wchar_t *raww = (wchar_t *)malloc((size_t)raw_len + sizeof(wchar_t) * 4);
    uint32_t header_count = 0;
    if (raww) {
        DWORD cap = raw_len + (DWORD)(sizeof(wchar_t) * 2);
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raww, &cap, WINHTTP_NO_HEADER_INDEX)) {
            raww[cap / sizeof(wchar_t) >= 1 ? (cap / sizeof(wchar_t)) - 1 : 0] = 0;
            // Split lines on CRLF; skip the status line.
            wchar_t *line = raww;
            int first = 1;
            while (line && *line) {
                wchar_t *nl = wcsstr(line, L"\r\n");
                size_t llen;
                if (nl) { llen = (size_t)(nl - line); *nl = 0; }
                else { llen = wcslen(line); }
                if (!first && llen > 0) {
                    wchar_t *colon = wcschr(line, L':');
                    if (colon) {
                        size_t nlen = (size_t)(colon - line);
                        while (nlen > 0 && (line[nlen - 1] == L' ' || line[nlen - 1] == L'\t')) nlen--;
                        const wchar_t *v = colon + 1;
                        while (*v == L' ' || *v == L'\t') v++;
                        size_t vlen = llen - (size_t)(v - line);
                        Buf name = {0}, val = {0};
                        if (append_utf8_wide(&name, line, (int)nlen) && append_utf8_wide(&val, v, (int)vlen)) {
                            buf_u32(&header_blob, (uint32_t)name.len);
                            buf_append(&header_blob, name.data, name.len);
                            buf_u32(&header_blob, (uint32_t)val.len);
                            buf_append(&header_blob, val.data, val.len);
                            header_count++;
                        }
                        buf_free(&name); buf_free(&val);
                    }
                }
                first = 0;
                if (!nl) break;
                line = nl + 2;
            }
        }
        free(raww);
    }

    // Body up to the 4 MiB cap.
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request, &avail)) { winhttp_fail(job, "read"); goto done; }
        if (avail == 0) break;
        if (raw.len >= CT_HTTP_MAX_BODY) { truncated = 1; break; }
        size_t remain = CT_HTTP_MAX_BODY - raw.len;
        DWORD want = avail < remain ? avail : (DWORD)remain;
        if (want == 0) { truncated = 1; break; }
        if (!buf_reserve(&raw, want)) { winhttp_fail(job, "allocate"); goto done; }
        DWORD got = 0;
        if (!WinHttpReadData(request, raw.data + raw.len, want, &got)) { winhttp_fail(job, "read"); goto done; }
        if (got == 0) break;
        raw.len += got;
    }
    QueryPerformanceCounter(&t1);
    duration_ms = (uint64_t)(((double)(t1.QuadPart - t0.QuadPart) * 1000.0) / (double)freq.QuadPart);
    size_bytes = raw.len;
    for (size_t i = 0; i < raw.len; i++) { if (raw.data[i] == 0) { is_binary = 1; break; } }
    Buf content_type = {0};
    if (header_value(header_blob.data, header_blob.len, "content-type", &content_type)) {
        if (ascii_contains_ci(content_type.data, content_type.len, "application/octet-stream") ||
            ascii_contains_ci(content_type.data, content_type.len, "application/pdf") ||
            ascii_contains_ci(content_type.data, content_type.len, "application/zip") ||
            ascii_contains_ci(content_type.data, content_type.len, "image/") ||
            ascii_contains_ci(content_type.data, content_type.len, "audio/") ||
            ascii_contains_ci(content_type.data, content_type.len, "video/")) is_binary = 1;
    }
    if (!is_binary) {
        uint32_t cp = charset_codepage(content_type.data, content_type.len);
        if (!decode_body(raw.data, raw.len, cp, &body_decoded)) { buf_free(&content_type); winhttp_fail(job, "decode"); goto done; }
    }
    buf_free(&content_type);
    // WinHTTP already removed transfer/content encoding. Preserve the entity
    // before character conversion only when the displayed UTF-8 would differ.
    size_t saved_len = raw.len;
    if (!is_binary && raw.len == body_decoded.len &&
        (!raw.len || !memcmp(raw.data, body_decoded.data, raw.len))) saved_len = 0;

    // Final URL after redirects.
    DWORD url_bytes = 0;
    WinHttpQueryOption(request, WINHTTP_OPTION_URL, NULL, &url_bytes);
    if (url_bytes == 0) url_bytes = (DWORD)((job->url_len + 1) * 2);
    wchar_t *finalw = (wchar_t *)malloc((size_t)url_bytes + 4 * sizeof(wchar_t));
    if (finalw) {
        DWORD cap = url_bytes + (DWORD)(sizeof(wchar_t) * 2);
        if (WinHttpQueryOption(request, WINHTTP_OPTION_URL, finalw, &cap)) {
            append_utf8_wide(&final_url, finalw, -1);
        }
        free(finalw);
    }
    if (final_url.len == 0) (void)buf_append(&final_url, job->url, job->url_len);

    // Encode the result blob.
    Buf out = {0};
    if (!buf_reserve(&out, 48 + final_url.len + header_blob.len + body_decoded.len + saved_len)) {
        winhttp_fail(job, "allocate");
        goto done;
    }
    buf_u32(&out, (uint32_t)status);
    buf_u32(&out, (uint32_t)is_binary);
    buf_u32(&out, (uint32_t)truncated);
    buf_u32(&out, header_count);
    buf_u64(&out, duration_ms);
    buf_u64(&out, size_bytes);
    buf_u32(&out, (uint32_t)final_url.len);
    buf_u32(&out, (uint32_t)header_blob.len);
    buf_u32(&out, (uint32_t)(is_binary ? 0 : body_decoded.len));
    buf_u32(&out, (uint32_t)saved_len);
    buf_append(&out, final_url.data, final_url.len);
    buf_append(&out, header_blob.data, header_blob.len);
    if (!is_binary) buf_append(&out, body_decoded.data, body_decoded.len);
    buf_append(&out, raw.data, saved_len);

    lock();
    buf_free(&g_result);
    g_result = out;
    g_code = 0;
    unlock();

done:
    if (done_event) {
        SetEvent(done_event);
        if (watchdog_thread) {
            (void)WaitForSingleObject(watchdog_thread, INFINITE);
            CloseHandle(watchdog_thread);
            watchdog_thread = NULL;
        }
        CloseHandle(done_event);
        done_event = NULL;
    }
    lock();
    if (g_request == request) g_request = NULL;
    if (g_session == session) g_session = NULL;
    unlock();
    if (request && InterlockedCompareExchange(&g_req_closed, 1, 0) == 0) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    free(methodw); free(urlw); free(headersw); free(hostw); free(pathw);
    buf_free(&raw); buf_free(&body_decoded); buf_free(&header_blob); buf_free(&final_url);
    finish_job(job);
    return 0;
}

int32_t ct_http_code(void) { return g_code; }

int32_t ct_http_start(const uint8_t *method, uint64_t method_len, const uint8_t *url, uint64_t url_len,
    const uint8_t *headers, uint64_t headers_len, const uint8_t *body, uint64_t body_len, uint32_t has_body,
    uint32_t timeout_ms, uint32_t follow_redirects, uint32_t insecure) {
    if (!g_lock_ready) { InitializeCriticalSection(&g_lock); g_lock_ready = 1; }
    lock();
    if (ct_http_busy()) { unlock(); return -1; }
    buf_free(&g_result); buf_free(&g_error);
    g_code = 0;
    InterlockedExchange(&g_cancelled, 0);
    InterlockedExchange(&g_timed_out, 0);
    InterlockedExchange(&g_req_closed, 0);
    InterlockedExchange(&g_state, HTTP_RUNNING);
    unlock();
    HttpJob *job = (HttpJob *)calloc(1, sizeof(HttpJob));
    if (!job) { set_error(-1, "allocation failed"); finish_job(NULL); return 0; }
    job->method_len = (size_t)method_len; job->url_len = (size_t)url_len; job->headers_len = (size_t)headers_len; job->body_len = (size_t)body_len;
    job->method = (uint8_t *)malloc((size_t)method_len ? (size_t)method_len : 1);
    job->url = (uint8_t *)malloc((size_t)url_len ? (size_t)url_len : 1);
    job->headers = (uint8_t *)malloc((size_t)headers_len ? (size_t)headers_len : 1);
    job->body = (uint8_t *)malloc((size_t)body_len ? (size_t)body_len : 1);
    if (!job->method || !job->url || !job->headers || !job->body) {
        set_error(-1, "allocation failed");
        finish_job(job);
        return 0;
    }
    memcpy(job->method, method, (size_t)method_len);
    memcpy(job->url, url, (size_t)url_len);
    memcpy(job->headers, headers, (size_t)headers_len);
    memcpy(job->body, body, (size_t)body_len);
    job->has_body = has_body; job->timeout_ms = timeout_ms; job->follow_redirects = follow_redirects; job->insecure = insecure;
    HANDLE th = CreateThread(NULL, 0, http_worker, job, 0, NULL);
    if (!th) {
        set_error(-1, "thread failed");
        finish_job(job);
        return 0;
    }
    CloseHandle(th);
    return 0;
}

void ct_http_cancel(void) {
    if (!ct_http_busy()) return;
    InterlockedExchange(&g_cancelled, 1);
    lock();
    if (g_request && InterlockedCompareExchange(&g_req_closed, 1, 0) == 0) {
        (void)WinHttpCloseHandle(g_request);
        g_request = NULL;
    }
    unlock();
}

void ct_http_shutdown(void) {
    ct_http_cancel();
    ULONGLONG start = GetTickCount64();
    while (ct_http_busy() && GetTickCount64() - start < 1000) Sleep(10);
}

uint64_t ct_http_result_len(void) { return (uint64_t)g_result.len; }
uint64_t ct_http_result_read(uint8_t *out, uint64_t cap) {
    uint64_t need = (uint64_t)g_result.len;
    if (out && cap > 0 && need > 0) {
        size_t n = need <= cap ? (size_t)need : (size_t)cap;
        memcpy(out, g_result.data, n);
    }
    return need;
}
uint64_t ct_http_error_len(void) { return (uint64_t)g_error.len; }
uint64_t ct_http_error_read(uint8_t *out, uint64_t cap) {
    uint64_t need = (uint64_t)g_error.len;
    if (out && cap > 0 && need > 0) {
        size_t n = need <= cap ? (size_t)need : (size_t)cap;
        memcpy(out, g_error.data, n);
    }
    return need;
}
void ct_http_result_free(void) {
    lock();
    buf_free(&g_result);
    buf_free(&g_error);
    unlock();
}

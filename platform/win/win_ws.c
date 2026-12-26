// One WebSocket per panel. Only the worker calls WinHTTP. Callbacks signal
// completions; the UI posts commands and drains UTF-8 events without waiting.
#include <windows.h>
#include <winhttp.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

enum { WS_IDLE, WS_CONNECTING, WS_OPEN, WS_CLOSING };
enum { MESSAGE_LIMIT = 4 * 1024 * 1024, QUEUE_COUNT = 128, QUEUE_BYTES = 2 * MESSAGE_LIMIT + QUEUE_COUNT };

typedef struct Frame {
    struct Frame *next;
    size_t len;
    uint8_t bytes[];
} Frame;

typedef struct {
    Frame *first, *last;
    size_t bytes, count;
} Queue;

typedef struct {
    wchar_t *url, *headers;
    DWORD timeout;
    BOOL insecure;
    DWORD completed, error;
    WINHTTP_WEB_SOCKET_STATUS received;
    uint8_t buffer[16384];
    Frame *sending;
    uint8_t *payload;
    size_t length, capacity;
    char message[256];
} SocketJob;

static SRWLOCK lock = SRWLOCK_INIT;
static CONDITION_VARIABLE changed = CONDITION_VARIABLE_INIT;
static int32_t state;
static Queue events, outgoing;
static BOOL stopped;
// WinHTTP may reuse an accepted TLS connection. A request that skips
// verification must never share a pool with a verified request.
static HINTERNET verified_session, unverified_session;

// The caller holds lock. A frame carries its event code in the first byte.
static BOOL enqueue(Queue *q, char code, const void *data, size_t len) {
    Frame *f = malloc(sizeof(*f) + 1 + len);
    if (!f) return FALSE;
    f->next = NULL;
    f->len = len + 1;
    f->bytes[0] = (uint8_t)code;
    if (len) memcpy(f->bytes + 1, data, len);
    if (q->last) q->last->next = f;
    else q->first = f;
    q->last = f;
    q->bytes += f->len;
    q->count++;
    return TRUE;
}

static Frame *dequeue(Queue *q) {
    Frame *f = q->first;
    if (f) {
        q->first = f->next;
        if (!q->first) q->last = NULL;
        q->count--;
        q->bytes -= f->len;
    }
    return f;
}

// Preserve the front between the length and read calls, even under load.
static BOOL emit(char code, const void *data, size_t len) {
    AcquireSRWLockExclusive(&lock);
    BOOL ok = !stopped && events.count < QUEUE_COUNT && events.bytes + len + 1 <= QUEUE_BYTES &&
        enqueue(&events, code, data, len);
    ReleaseSRWLockExclusive(&lock);
    return ok;
}

uint64_t ct_ws_event_len(void) {
    AcquireSRWLockShared(&lock);
    size_t len = events.first ? events.first->len : 0;
    ReleaseSRWLockShared(&lock);
    return len;
}

uint64_t ct_ws_event_read(uint8_t *out, uint64_t cap) {
    AcquireSRWLockExclusive(&lock);
    Frame *f = out && events.first && cap >= events.first->len ? dequeue(&events) : NULL;
    ReleaseSRWLockExclusive(&lock);
    if (!f) return 0;
    size_t len = f->len;
    memcpy(out, f->bytes, len);
    free(f);
    return len;
}

int32_t ct_ws_status(void) {
    AcquireSRWLockShared(&lock);
    int32_t value = state;
    ReleaseSRWLockShared(&lock);
    return value;
}

int32_t ct_ws_send(const uint8_t *text, uint64_t len) {
    if (len > MESSAGE_LIMIT || (len && (!text ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, NULL, 0)))) return 0;
    AcquireSRWLockExclusive(&lock);
    BOOL ok = state == WS_OPEN && outgoing.count < QUEUE_COUNT &&
        outgoing.bytes + len + 1 <= QUEUE_BYTES && enqueue(&outgoing, 'S', text, len);
    if (ok) WakeConditionVariable(&changed);
    ReleaseSRWLockExclusive(&lock);
    return ok;
}

void ct_ws_close(void) {
    AcquireSRWLockExclusive(&lock);
    if (state != WS_IDLE) {
        state = WS_CLOSING;
        WakeConditionVariable(&changed);
    }
    ReleaseSRWLockExclusive(&lock);
}

void ct_ws_shutdown(void) {
    AcquireSRWLockExclusive(&lock);
    stopped = TRUE;
    HINTERNET verified = verified_session, unverified = unverified_session;
    verified_session = unverified_session = NULL;
    while (events.first) free(dequeue(&events));
    if (state != WS_IDLE) {
        state = WS_CLOSING;
        WakeConditionVariable(&changed);
    }
    ReleaseSRWLockExclusive(&lock);
    if (verified) WinHttpCloseHandle(verified);
    if (unverified) WinHttpCloseHandle(unverified);
}

static void CALLBACK completed(HINTERNET handle, DWORD_PTR context, DWORD status,
                               void *info, DWORD size) {
    (void)handle;
    (void)size;
    SocketJob *job = (SocketJob *)context;
    if (!job || status == WINHTTP_CALLBACK_STATUS_HANDLE_CREATED) return;
    AcquireSRWLockExclusive(&lock);
    if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
        job->error = ((WINHTTP_ASYNC_RESULT *)info)->dwError;
    if (status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE)
        job->received = *(WINHTTP_WEB_SOCKET_STATUS *)info;
    job->completed |= status;
    WakeConditionVariable(&changed);
    ReleaseSRWLockExclusive(&lock);
}

static DWORD await_operation(SocketJob *job, DWORD mask, ULONGLONG deadline) {
    AcquireSRWLockExclusive(&lock);
    DWORD result = NO_ERROR;
    BOOL closing = mask == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING;
    BOOL can_send = (mask & WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE) && !job->sending;
    while (!(job->completed & mask)) {
        if (!closing) {
            if (job->error) { result = job->error; break; }
            if (state == WS_CLOSING && mask != WINHTTP_CALLBACK_STATUS_CLOSE_COMPLETE) {
                result = ERROR_CANCELLED;
                break;
            }
            if (can_send && outgoing.first) break;
        }
        ULONGLONG now = GetTickCount64();
        if (deadline && now >= deadline) { result = ERROR_WINHTTP_TIMEOUT; break; }
        SleepConditionVariableSRW(&changed, &lock, deadline ? (DWORD)(deadline - now) : INFINITE, 0);
    }
    if (!(mask & WINHTTP_CALLBACK_STATUS_READ_COMPLETE)) job->completed &= ~mask;
    ReleaseSRWLockExclusive(&lock);
    return result;
}

// Request and upgraded socket are closed sequentially. Buffers remain alive
// until the last callback, including after cancelling a stalled handshake.
static void close_async(SocketJob *job, HINTERNET handle) {
    if (WinHttpCloseHandle(handle))
        await_operation(job, WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING, 0);
}

static DWORD handshake(SocketJob *job, HINTERNET request, HINTERNET *socket) {
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    DWORD disabled = WINHTTP_DISABLE_COOKIES;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)) ||
        !WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSetOption(request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0)) return GetLastError();
    if (job->insecure) {
        DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                      SECURITY_FLAG_IGNORE_CERT_DATE_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        if (!WinHttpSetOption(request, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags))) return GetLastError();
    }
    if (ct_ws_status() == WS_CLOSING) return ERROR_CANCELLED;
    ULONGLONG deadline = GetTickCount64() + job->timeout;
    if (!WinHttpSendRequest(request, job->headers, job->headers ? (DWORD)-1 : 0,
                            NULL, 0, 0, (DWORD_PTR)job)) return GetLastError();
    DWORD err = await_operation(job, WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, deadline);
    if (err) return err;
    if (!WinHttpReceiveResponse(request, NULL)) return GetLastError();
    err = await_operation(job, WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, deadline);
    if (err) return err;
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             NULL, &status, &size, NULL)) return GetLastError();
    if (status != HTTP_STATUS_SWITCH_PROTOCOLS) {
        snprintf(job->message, sizeof(job->message), "WebSocket 握手失败，服务器返回 HTTP %lu", status);
        return ERROR_WINHTTP_INVALID_SERVER_RESPONSE;
    }
    *socket = WinHttpWebSocketCompleteUpgrade(request, (DWORD_PTR)job);
    return *socket ? NO_ERROR : GetLastError();
}

static DWORD receive_chunk(SocketJob *job, HINTERNET socket, WINHTTP_WEB_SOCKET_STATUS chunk) {
    if (chunk.eBufferType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
        USHORT status;
        char reason[WINHTTP_WEB_SOCKET_MAX_CLOSE_REASON_LENGTH + 1] = {0};
        DWORD count = 0;
        if (WinHttpWebSocketQueryCloseStatus(socket, &status, reason, sizeof(reason)-1, &count) == NO_ERROR)
            snprintf(job->message, sizeof(job->message), "服务器关闭了连接 (%u) %s", status, reason);
        else snprintf(job->message, sizeof(job->message), "服务器关闭了连接");
        return ERROR_GRACEFUL_DISCONNECT;
    }
    size_t total = job->length + chunk.dwBytesTransferred;
    if (total > MESSAGE_LIMIT) {
        snprintf(job->message, sizeof(job->message), "单条消息超过 4 MiB，已断开连接");
        return ERROR_BUFFER_OVERFLOW;
    }
    if (total > job->capacity) {
        size_t capacity = total > job->capacity * 2 ? total : job->capacity * 2;
        if (capacity > MESSAGE_LIMIT) capacity = MESSAGE_LIMIT;
        uint8_t *payload = realloc(job->payload, capacity);
        if (!payload) return ERROR_OUTOFMEMORY;
        job->capacity = capacity;
        job->payload = payload;
    }
    if (chunk.dwBytesTransferred)
        memcpy(job->payload + job->length, job->buffer, chunk.dwBytesTransferred);
    job->length = total;
    if (chunk.eBufferType == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
        if (total && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)job->payload,
                                          (int)total, NULL, 0)) return ERROR_NO_UNICODE_TRANSLATION;
        if (!emit('R', job->payload, total)) return ERROR_NOT_ENOUGH_QUOTA;
        job->length = 0;
    } else if (chunk.eBufferType == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
        char summary[80];
        snprintf(summary, sizeof(summary), "[二进制消息 · %zu 字节]", total);
        if (!emit('R', summary, strlen(summary))) return ERROR_NOT_ENOUGH_QUOTA;
        job->length = 0;
    }
    return NO_ERROR;
}

static DWORD exchange_messages(SocketJob *job, HINTERNET socket) {
    AcquireSRWLockExclusive(&lock);
    if (state == WS_CLOSING) { ReleaseSRWLockExclusive(&lock); return ERROR_CANCELLED; }
    state = WS_OPEN;
    ReleaseSRWLockExclusive(&lock);
    if (!emit('O', "已连接", strlen("已连接"))) return ERROR_NOT_ENOUGH_QUOTA;
    BOOL reading = FALSE;
    ULONGLONG send_deadline = 0;
    DWORD mask = WINHTTP_CALLBACK_STATUS_READ_COMPLETE | WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE;
    for (;;) {
        if (!reading) {
            DWORD err = WinHttpWebSocketReceive(socket, job->buffer, sizeof(job->buffer), NULL, NULL);
            if (err && err != ERROR_IO_PENDING) return err;
            reading = TRUE;
        }
        DWORD err = await_operation(job, mask, send_deadline);
        if (err) return err;
        AcquireSRWLockExclusive(&lock);
        DWORD ready = job->completed & mask;
        job->completed &= ~mask;
        WINHTTP_WEB_SOCKET_STATUS chunk = job->received;
        BOOL stopping = state == WS_CLOSING;
        Frame *next = !stopping && !job->sending ? dequeue(&outgoing) : NULL;
        ReleaseSRWLockExclusive(&lock);
        if (ready & WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE) {
            Frame *sent = job->sending;
            if (!emit('S', sent->bytes + 1, sent->len - 1)) return ERROR_NOT_ENOUGH_QUOTA;
            free(sent);
            job->sending = NULL;
            send_deadline = 0;
        }
        if (stopping) return ERROR_CANCELLED;
        if (next) {
            job->sending = next;
            send_deadline = GetTickCount64() + job->timeout;
            err = WinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                       next->len > 1 ? next->bytes + 1 : NULL, (DWORD)(next->len - 1));
            if (err && err != ERROR_IO_PENDING) return err;
        }
        if (ready & WINHTTP_CALLBACK_STATUS_READ_COMPLETE) {
            err = receive_chunk(job, socket, chunk);
            if (err) return err;
            reading = FALSE;
        }
    }
}

static DWORD run_socket(SocketJob *job, HINTERNET session) {
    URL_COMPONENTS parts = { .dwStructSize = sizeof(parts), .dwHostNameLength = (DWORD)-1,
                             .dwUrlPathLength = (DWORD)-1, .dwExtraInfoLength = (DWORD)-1,
                             .dwUserNameLength = (DWORD)-1, .dwPasswordLength = (DWORD)-1 };
    if (!WinHttpCrackUrl(job->url, 0, 0, &parts) || !parts.dwHostNameLength ||
        parts.dwUserNameLength || parts.dwPasswordLength || wcschr(job->url, '#'))
        return ERROR_WINHTTP_INVALID_URL;
    wchar_t host[256];
    if (parts.dwHostNameLength >= ARRAYSIZE(host)) return ERROR_WINHTTP_INVALID_URL;
    wmemcpy(host, parts.lpszHostName, parts.dwHostNameLength);
    host[parts.dwHostNameLength] = 0;
    HINTERNET server = WinHttpConnect(session, host, parts.nPort, 0);
    if (!server) return GetLastError();
    DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    const wchar_t *path = parts.dwUrlPathLength ? parts.lpszUrlPath :
                          parts.dwExtraInfoLength ? parts.lpszExtraInfo : L"/";
    HINTERNET request = WinHttpOpenRequest(server, L"GET", path, NULL, NULL, NULL, flags);
    DWORD err = NO_ERROR;
    if (request) {
        HINTERNET socket = NULL;
        DWORD_PTR context = (DWORD_PTR)job;
        if (WinHttpSetOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context))) {
            err = handshake(job, request, &socket);
            close_async(job, request);
        } else {
            err = GetLastError();
            WinHttpCloseHandle(request);
        }
        if (socket) {
            err = exchange_messages(job, socket);
            ct_ws_close();
            if (!job->sending && (err == ERROR_CANCELLED || err == ERROR_GRACEFUL_DISCONNECT)) {
                DWORD result = WinHttpWebSocketClose(socket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 0);
                if (result == NO_ERROR || result == ERROR_IO_PENDING)
                    await_operation(job, WINHTTP_CALLBACK_STATUS_CLOSE_COMPLETE, GetTickCount64() + 1000);
            }
            close_async(job, socket);
        }
    } else err = GetLastError();
    WinHttpCloseHandle(server);
    return err;
}

static const char *describe(DWORD error) {
    switch (error) {
    case ERROR_CANCELLED: return "已断开连接";
    case ERROR_WINHTTP_TIMEOUT: return "请求超时，请检查服务状态或增加超时时间";
    case ERROR_WINHTTP_INVALID_URL: return "地址无效，请使用 ws:// 或 wss:// 地址";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "无法解析服务器名称";
    case ERROR_WINHTTP_CANNOT_CONNECT: return "无法连接，请检查服务地址和端口";
    case ERROR_WINHTTP_SECURE_FAILURE: return "TLS 握手失败，请检查服务器证书";
    case ERROR_NO_UNICODE_TRANSLATION: return "收到无效的 UTF-8 文本";
    case ERROR_NOT_ENOUGH_QUOTA: return "消息积压过多，已断开连接";
    default: return "WebSocket 连接失败或意外中断";
    }
}

static DWORD WINAPI worker(void *arg) {
    SocketJob *job = arg;
    // Repeated WinHttpOpen/Close cycles can retain an event per connection.
    // Reuse only the session, never cookies or a previous upgrade request.
    AcquireSRWLockExclusive(&lock);
    HINTERNET *pool = job->insecure ? &unverified_session : &verified_session;
    HINTERNET session = *pool;
    *pool = NULL;
    ReleaseSRWLockExclusive(&lock);
    DWORD err = NO_ERROR;
    if (!session) {
        session = WinHttpOpen(L"cliptools", WINHTTP_ACCESS_TYPE_NO_PROXY, NULL, NULL, WINHTTP_FLAG_ASYNC);
        DWORD flags = WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES |
                      WINHTTP_CALLBACK_STATUS_CLOSE_COMPLETE;
        if (!session || WinHttpSetStatusCallback(session, completed, flags, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
            err = GetLastError();
            if (session) WinHttpCloseHandle(session);
            session = NULL;
        }
    }
    if (session) err = run_socket(job, session);

    BOOL normal = err == ERROR_CANCELLED || err == ERROR_GRACEFUL_DISCONNECT;
    if (!job->message[0]) {
        if (normal) snprintf(job->message, sizeof(job->message), "%s", describe(err));
        else snprintf(job->message, sizeof(job->message), "%s (%lu)", describe(err), err);
    }
    AcquireSRWLockExclusive(&lock);
    if (!stopped) {
        *pool = session;
        session = NULL;
        if (job->sending || outgoing.count)
            enqueue(&events, 'E', "存在未确认发送的消息", strlen("存在未确认发送的消息"));
        enqueue(&events, normal ? 'C' : 'E', job->message, strlen(job->message));
    }
    while (outgoing.first) free(dequeue(&outgoing));
    state = WS_IDLE;
    ReleaseSRWLockExclusive(&lock);
    if (session) WinHttpCloseHandle(session);
    free(job->url);
    free(job->headers);
    free(job->payload);
    free(job->sending);
    free(job);
    return 0;
}

static wchar_t *widen(const uint8_t *src, size_t len, const wchar_t *prefix) {
    if (!src || !len || memchr(src, 0, len)) return NULL;
    size_t n = wcslen(prefix);
    wchar_t *out = calloc(n + len + 1, sizeof(wchar_t));
    if (!out) return NULL;
    wmemcpy(out, prefix, n);
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)src, (int)len, out + n, (int)len)) {
        free(out);
        return NULL;
    }
    return out;
}

int32_t ct_ws_connect(const uint8_t *url, uint64_t url_len, const uint8_t *headers,
                      uint64_t headers_len, uint32_t timeout_ms, uint32_t insecure) {
    if (!url || url_len < 6 || url_len > 32768 || headers_len > 65536 ||
        timeout_ms < 100 || timeout_ms > 300000) return 0;
    BOOL secure = _strnicmp((const char *)url, "wss://", 6) == 0;
    if (!secure && _strnicmp((const char *)url, "ws://", 5)) return 0;
    SocketJob *job = calloc(1, sizeof(*job));
    if (!job) return 0;
    job->url = widen(url + 2, url_len - 2, L"http");
    if (headers_len) job->headers = widen(headers, headers_len, L"");
    job->timeout = timeout_ms;
    job->insecure = insecure != 0;
    HANDLE thread = NULL;
    AcquireSRWLockExclusive(&lock);
    if (!stopped && state == WS_IDLE && events.count < QUEUE_COUNT && job->url && (!headers_len || job->headers)) {
        state = WS_CONNECTING;
        thread = CreateThread(NULL, 0, worker, job, 0, NULL);
        if (!thread) state = WS_IDLE;
    }
    ReleaseSRWLockExclusive(&lock);
    if (thread) {
        CloseHandle(thread);
        return 1;
    }
    free(job->url);
    free(job->headers);
    free(job);
    return 0;
}

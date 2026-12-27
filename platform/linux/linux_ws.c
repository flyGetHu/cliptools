// The workspace loop owns the connection and both FIFOs. The curl multi
// handle stays alive after the handshake for CONNECT_ONLY WebSocket I/O.
#define _GNU_SOURCE
#include <curl/curl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { IDLE, CONNECTING, OPEN, CLOSING };
enum { LIMIT = 4 << 20, COUNT = 128, QUEUE_BYTES = 2 * LIMIT + COUNT };
typedef struct Message {
    struct Message *next;
    size_t len;
    uint8_t data[];
} Message;
typedef struct { Message *first, *last; size_t bytes, count; } Queue;
static Queue events;
static struct {
    int state;
    CURL *curl;
    CURLM *multi;
    struct curl_slist *headers;
    Queue outgoing;
    size_t sent, len, capacity;
    uint8_t *incoming;
    bool binary;
    uint32_t timeout;
    uint64_t deadline;
} ws;

static uint64_t millis(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool push(Queue *q, char kind, const void *data, size_t len) {
    Message *m = malloc(sizeof *m + len + 1);
    if (!m) return false;
    m->next = NULL;
    m->len = len + 1;
    m->data[0] = kind;
    if (len) memcpy(m->data + 1, data, len);
    if (q->last) q->last->next = m;
    else q->first = m;
    q->last = m;
    q->count++;
    q->bytes += m->len;
    return true;
}

static void pop(Queue *q) {
    Message *m = q->first;
    q->first = m->next;
    if (!q->first) q->last = NULL;
    q->count--;
    q->bytes -= m->len;
    free(m);
}

static void reset(void) {
    if (ws.curl && ws.multi) curl_multi_remove_handle(ws.multi, ws.curl);
    if (ws.curl) curl_easy_cleanup(ws.curl);
    if (ws.multi) curl_multi_cleanup(ws.multi);
    curl_slist_free_all(ws.headers);
    while (ws.outgoing.first) pop(&ws.outgoing);
    free(ws.incoming);
    memset(&ws, 0, sizeof ws);
}

static void finish(char kind, const char *message) {
    if (ws.outgoing.first) {
        const char *pending = "存在未确认发送的消息";
        push(&events, 'E', pending, strlen(pending));
    }
    push(&events, kind, message, strlen(message));
    reset();
}

static bool emit(char kind, const void *data, size_t len) {
    if (events.count < COUNT && events.bytes + len + 1 <= QUEUE_BYTES &&
        push(&events, kind, data, len)) return true;
    finish('E', "消息过多，已断开连接");
    return false;
}

// A rejected upgrade can carry an HTTP body. Never print it to stdout.
static size_t discard(char *, size_t size, size_t count, void *) { return size * count; }

static bool configure(const char *url, char *headers, uint32_t timeout, bool insecure) {
    while (*headers) {
        char *end = strstr(headers, "\r\n");
        if (end) *end = 0;
        if (*headers) {
            char *sep = strchr(headers, ':');
            if (!sep || sep == headers || strpbrk(headers, "\r\n")) return false;
            struct curl_slist *list = curl_slist_append(ws.headers, headers);
            if (!list) return false;
            ws.headers = list;
        }
        if (!end) break;
        headers = end + 2;
    }
#define SET(k, v) do { if (curl_easy_setopt(ws.curl, k, v) != CURLE_OK) return false; } while (0)
    SET(CURLOPT_URL, url);
    SET(CURLOPT_PROTOCOLS_STR, "ws,wss");
    SET(CURLOPT_DISALLOW_USERNAME_IN_URL, 1L);
    SET(CURLOPT_PROXY, "");
    SET(CURLOPT_NOSIGNAL, 1L);
    SET(CURLOPT_CONNECT_ONLY, 2L);
    SET(CURLOPT_HTTPHEADER, ws.headers);
    SET(CURLOPT_WRITEFUNCTION, discard);
    SET(CURLOPT_FOLLOWLOCATION, 0L);
    SET(CURLOPT_TIMEOUT_MS, (long)timeout);
    if (insecure) {
        SET(CURLOPT_SSL_VERIFYPEER, 0L);
        SET(CURLOPT_SSL_VERIFYHOST, 0L);
    }
#undef SET
    return curl_multi_add_handle(ws.multi, ws.curl) == CURLM_OK;
}

int32_t ct_ws_connect(const uint8_t *url, uint64_t ul, const uint8_t *headers, uint64_t hl,
                      uint32_t timeout, uint32_t insecure) {
    if (ws.state || events.count >= COUNT || !url || ul < 6 || ul > 32768 || hl > 65536 ||
        timeout < 100 || timeout > 300000 || (hl && (!headers || memchr(headers, 0, hl))) ||
        memchr(url, 0, ul) || memchr(url, '#', ul)) return 0;
    char *u = strndup((const char *)url, ul);
    char *h = strndup(hl ? (const char *)headers : "", hl);
    CURLU *parsed = curl_url();
    ws.multi = curl_multi_init();
    ws.curl = curl_easy_init();
    bool ok = u && h && parsed && ws.multi && ws.curl &&
              (!strncasecmp(u, "ws://", 5) || !strncasecmp(u, "wss://", 6)) &&
              curl_url_set(parsed, CURLUPART_URL, u, CURLU_DISALLOW_USER) == CURLUE_OK &&
              configure(u, h, timeout, insecure);
    curl_url_cleanup(parsed);
    free(h);
    free(u);
    if (!ok) { reset(); return 0; }
    ws.state = CONNECTING;
    ws.timeout = timeout;
    return 1;
}

int32_t ct_ws_send(const uint8_t *data, uint64_t len) {
    if (ws.state != OPEN || len > LIMIT || (len && !data) || ws.outgoing.count >= COUNT ||
        ws.outgoing.bytes + len + 1 > QUEUE_BYTES || !push(&ws.outgoing, 'S', data, len)) return 0;
    if (ws.outgoing.count == 1) ws.deadline = millis() + ws.timeout;
    return 1;
}

static void handshake(void) {
    int running, pending;
    if (curl_multi_perform(ws.multi, &running) != CURLM_OK) {
        finish('E', "WebSocket 连接失败");
        return;
    }
    if (running) return;
    CURLMsg *msg = curl_multi_info_read(ws.multi, &pending);
    CURLcode rc = msg && msg->msg == CURLMSG_DONE ? msg->data.result : CURLE_FAILED_INIT;
    long status = 0;
    curl_easy_getinfo(ws.curl, CURLINFO_RESPONSE_CODE, &status);
    if (rc == CURLE_OK && status == 101) {
        ws.state = OPEN;
        emit('O', "已连接", strlen("已连接"));
    } else if (rc == CURLE_OPERATION_TIMEDOUT) finish('E', "WebSocket 连接超时");
    else if (rc == CURLE_PEER_FAILED_VERIFICATION || rc == CURLE_SSL_CONNECT_ERROR)
        finish('E', "TLS 握手失败，请检查服务器证书");
    else finish('E', "WebSocket 握手失败，请检查地址、端口和请求头");
}

static void send_next(void) {
    Message *m = ws.outgoing.first;
    if (millis() >= ws.deadline) { finish('E', "WebSocket 发送超时"); return; }
    size_t n = 0, len = m->len - 1;
    CURLcode rc = curl_ws_send(ws.curl, m->data + 1 + ws.sent, len - ws.sent, &n,
                               ws.sent ? 0 : (curl_off_t)len, CURLWS_TEXT | CURLWS_OFFSET);
    if (rc == CURLE_AGAIN) return;
    if (rc != CURLE_OK) { finish('E', "WebSocket 发送失败"); return; }
    ws.sent += n;
    if (ws.sent < len) return;
    if (!emit('S', m->data + 1, len)) return;
    pop(&ws.outgoing);
    ws.sent = 0;
    ws.deadline = millis() + ws.timeout;
}

static bool receive(void) {
    uint8_t buf[32768];
    size_t n = 0;
    const struct curl_ws_frame *f = NULL;
    CURLcode rc = curl_ws_recv(ws.curl, buf, sizeof buf, &n, &f);
    if (rc == CURLE_AGAIN) return false;
    if (rc != CURLE_OK || !f) { finish('E', "WebSocket 连接意外中断"); return false; }
    if (f->flags & CURLWS_CLOSE) {
        size_t sent;
        curl_ws_send(ws.curl, buf, n, &sent, 0, CURLWS_CLOSE);
        if (n >= 2 && (buf[0] != 3 || buf[1] != 232)) finish('E', "服务器异常关闭了连接");
        else finish('C', "服务器关闭了连接");
        return false;
    }
    if (f->flags & (CURLWS_PING | CURLWS_PONG)) return true; // libcurl answers pings
    if (n > LIMIT - ws.len || f->bytesleft > (curl_off_t)(LIMIT - ws.len - n)) {
        finish('E', "单条消息超过 4 MiB，已断开连接");
        return false;
    }
    if (f->flags & CURLWS_BINARY) ws.binary = true;
    if (!ws.binary && n) {
        if (ws.len + n > ws.capacity) {
            size_t cap = 2 * (ws.len + n);
            if (cap > LIMIT) cap = LIMIT;
            uint8_t *p = realloc(ws.incoming, cap);
            if (!p) { finish('E', "无法接收消息"); return false; }
            ws.incoming = p;
            ws.capacity = cap;
        }
        memcpy(ws.incoming + ws.len, buf, n);
    }
    ws.len += n;
    if (f->bytesleft || (f->flags & CURLWS_CONT)) return true;
    if (ws.binary) {
        char label[96];
        int size = snprintf(label, sizeof label, "[二进制消息 · %zu 字节]", ws.len);
        if (!emit('R', label, size)) return false;
    } else if (!emit('R', ws.incoming, ws.len)) return false;
    ws.len = 0;
    ws.binary = false;
    return true;
}

int32_t ct_ws_status(void) {
    if (ws.state == CONNECTING) handshake();
    if (ws.state == OPEN && ws.outgoing.first) send_next();
    if (ws.state == OPEN) {
        for (int i = 0; i < 16 && receive(); ++i) {}
    } else if (ws.state == CLOSING) {
        uint8_t normal[] = {3, 232};
        size_t sent;
        CURLcode rc = curl_ws_send(ws.curl, normal, sizeof normal, &sent, 0, CURLWS_CLOSE);
        if (rc != CURLE_AGAIN || millis() >= ws.deadline) finish('C', "已断开连接");
    }
    return ws.state;
}

uint64_t ct_ws_event_len(void) { return events.first ? events.first->len : 0; }
uint64_t ct_ws_event_read(uint8_t *out, uint64_t cap) {
    size_t n = ct_ws_event_len();
    if (!out || !n || cap < n) return 0;
    memcpy(out, events.first->data, n);
    pop(&events);
    return n;
}

void ct_ws_close(void) {
    if (ws.state == CONNECTING) finish('C', "已取消连接");
    else if (ws.state == OPEN) {
        ws.state = CLOSING;
        ws.deadline = millis() + 1000;
    }
}

void ct_ws_shutdown(void) {
    reset();
    while (events.first) pop(&events);
}

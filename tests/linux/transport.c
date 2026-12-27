#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../transport.h"

static void start(const char *method, const char *url, const char *headers, const char *body, int timeout) {
    assert(ct_http_start(STR(method), STR(url), STR(headers), STR(body), *body != 0, timeout, 1, 0) == 0);
}

static void reply(int code, const char *text) {
    for (int i = 0; i < 1000 && ct_http_poll() == 1; ++i) usleep(5000);
    assert(ct_http_poll() == 2);
    uint8_t raw[65536];
    size_t n = ct_http_result_read(raw, sizeof raw);
    assert(n >= 48 && n <= sizeof raw && memcmp(raw, &code, sizeof code) == 0 && memmem(raw, n, text, strlen(text)));
    if (!code && !strcmp(text, "SERVING")) {
        assert(memmem(raw, n, "x-test-service", 14));
        assert(memmem(raw, n, "trailer.x-test-complete", 23));
    }
}

static void event(char kind, const char *text) {
    for (int i = 0; i < 1000 && !ct_ws_event_len(); ++i) {
        ct_ws_status();
        usleep(5000);
    }
    size_t len = ct_ws_event_len();
    assert(len && len <= (4 << 20) + 1);
    uint8_t *raw = malloc(len + 1);
    assert(raw);
    assert(ct_ws_event_read(raw, len - 1) == 0 && ct_ws_event_read(raw, len) == len);
    raw[len] = 0;
    if (raw[0] != kind || (text && strcmp((char *)raw + 1, text))) {
        fprintf(stderr, "unexpected event %.160s, wanted %c\n", raw, kind);
        abort();
    }
    free(raw);
}

static void connect_ws(const char *host, const char *path, int skip) {
    char url[512];
    snprintf(url, sizeof url, "ws%s%s", host + 4, path);
    assert(ct_ws_connect(STR(url), STR("X-Test: loopback\r\n"), 3000, skip));
    assert(!ct_ws_connect(STR(url), NULL, 0, 3000, 0));
}

int main(int argc, char **argv) {
    assert(argc == 6);
    const char *http = argv[1], *grpc = argv[2], *https = argv[5];
    char path[512], headers[4096];
    snprintf(path, sizeof path, "%s/slow", http);
    start("GET", path, "", "", 3000);
    assert(ct_http_poll() == 1);
    ct_http_cancel();
    assert(ct_http_code() == -7 && ct_http_poll() == 3);
    snprintf(path, sizeof path, "%s/redirect", http);
    assert(ct_http_start(STR("GET"), STR(path), STR(""), STR(""), 0, 2000, 0, 0) == 0);
    reply(302, "/gzip");
    start("GET", path, "", "", 2000);
    reply(200, "中文响应");
    snprintf(path, sizeof path, "%s/charset", http);
    start("GET", path, "", "", 2000);
    reply(200, "中文响应");
    uint8_t raw[4096];
    size_t n = ct_http_result_read(raw, sizeof raw);
    assert(n <= sizeof raw && raw[44] == 8 && !memcmp(raw + n - 8, "\xd6\xd0\xce\xc4\xcf\xec\xd3\xa6", 8));
    start("GRPC", grpc, "", "{}", 3000);
    reply(0, "SERVING");
    snprintf(headers, sizeof headers, "X-Cliptools-Proto: %s\r\n", argv[3]);
    start("GRPC", grpc, headers, "{}", 3000);
    reply(0, "SERVING");
    snprintf(path, sizeof path, "%s", grpc);
    *strchr(path + 7, '/') = 0;
    start("GRPC", path, "", "", 3000);
    reply(0, "grpc.health.v1.Health");
    start("GRPC", grpc, "", "{\"service\":\"slow\"}", 150);
    reply(4, "DeadlineExceeded");
    start("GRPC", grpc, "", "{\"service\":\"slow\"}", 3000);
    assert(ct_http_poll() == 1);
    usleep(50000);
    ct_http_cancel();
    assert(ct_http_code() == -7 && ct_http_poll() == 3);
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    start("GRPC", grpc, "", "{}", 3000);
    reply(0, "SERVING");
    // Cancel while the nonblocking pipe still has a multi-megabyte request to write.
    char *pending = malloc(4 << 20);
    assert(pending);
    memset(pending, ' ', 4 << 20);
    memcpy(pending, "{}", 2);
    assert(!ct_http_start(STR("GRPC"), STR(grpc), STR(""), (uint8_t *)pending, 4 << 20, 1, 3000, 0, 0));
    free(pending);
    ct_http_cancel();
    assert(ct_http_poll() == 3 && ct_http_code() == -7 && !ct_http_result_read(raw, sizeof raw));
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    start("GRPC", grpc, "", "{}", 3000);
    reply(0, "SERVING");
    ct_http_shutdown();
    puts("OK: HTTP redirects and gzip, gRPC reflection, proto, metadata, deadline, cancel and retry");
    assert(!ct_ws_connect(STR("ws://user@localhost/"), NULL, 0, 1000, 0));
    assert(!ct_ws_connect(STR("ws://localhost/"), STR("X: ok\nbad"), 1000, 0));
    assert(!ct_ws_send(NULL, 0));
    connect_ws(http, "/slow", 0);
    ct_ws_close();
    event('C', NULL);
    for (int i = 0; i < 2; i++) {
        connect_ws(http, "/", 0);
        event('O', NULL);
        assert(ct_ws_status() == 2 && !ct_ws_send(NULL, (4 << 20) + 1));
        assert(ct_ws_send(STR("多行\n消息")));
        event('S', "多行\n消息");
        event('R', "多行\n消息");
        event('R', "[二进制消息 · 3 字节]");
        ct_ws_close();
        event('C', NULL);
        assert(ct_ws_status() == 0);
    }
    connect_ws(http, "/fragment", 0);
    event('O', NULL);
    event('R', "分片");
    event('C', NULL);
    connect_ws(http, "/large", 0);
    event('O', NULL);
    char *large = malloc((4 << 20) + 1);
    assert(large);
    memset(large, 'x', 4 << 20);
    large[4 << 20] = 0;
    assert(ct_ws_send(STR(large)));
    event('S', large);
    free(large);
    event('R', "ok");
    event('C', NULL);
    connect_ws(http, "/ws-redirect", 0);
    event('E', NULL);
    connect_ws(http, "/ws-huge", 0);
    event('O', NULL);
    event('E', "单条消息超过 4 MiB，已断开连接");
    for (int i = 0; i < 3; i++) {
        connect_ws(https, "/", i == 1);
        event(i == 1 ? 'O' : 'E', NULL);
        if (i == 1) { ct_ws_close(); event('C', NULL); }
        assert(ct_ws_status() == 0);
    }
    ct_ws_shutdown();
    puts("OK: WS and WSS, text, binary, fragmentation, redirects, limits, reconnect, TLS isolation");
}

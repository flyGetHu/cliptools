// Test the actual WinHTTP workers and the helper from the freshly packaged PE.
#include <assert.h>
#include <stdio.h>
#include <windows.h>
#include "../transport.h"

static void prepare_fixture(void) {
    HMODULE app = LoadLibraryExW(L".\\cliptools.exe", NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    assert(app);
    HRSRC info = FindResourceW(app, MAKEINTRESOURCEW(104), RT_RCDATA);
    assert(info);
    void *bytes = LockResource(LoadResource(app, info));
    DWORD size = SizeofResource(app, info);
    assert(bytes && size);
    // Only the temporary harness receives a resource. Leave the packaged app unchanged.
    assert(CopyFileW(L"fixture.exe", L"transport.exe", TRUE));
    HANDLE update = BeginUpdateResourceW(L"transport.exe", FALSE);
    assert(update && UpdateResourceW(update, RT_RCDATA, MAKEINTRESOURCEW(104), 0, bytes, size));
    assert(EndUpdateResourceW(update, FALSE));
    FILE *helper = NULL;
    assert(!fopen_s(&helper, "helper.exe", "wb"));
    assert(fwrite(bytes, 1, size, helper) == size && !fclose(helper));
    assert(FreeLibrary(app));
}

static void start(const char *method, const char *url, const char *body, uint32_t ms, int follow) {
    assert(!ct_http_start(STR(method), STR(url), STR(""), STR(body), *body != 0, ms, follow, 0));
}

static void reply(int code, const char *text) {
    for (int i = 0; i < 1000 && ct_http_poll() == 1; ++i) Sleep(10);
    uint8_t data[65536];
    size_t n = ct_http_result_read(data, sizeof data);
    if (code == -7) {
        assert(ct_http_poll() == 3 && ct_http_code() == -7 && n == 0);
        return;
    }
    assert(ct_http_poll() == 2 && n >= 48 && n <= sizeof data && !memcmp(data, &code, sizeof code));
    for (size_t i = 48; i + strlen(text) <= n; ++i)
        if (!memcmp(data + i, text, strlen(text))) return;
    assert(0 && "missing response content");
}

static void event(char kind) {
    for (int i = 0; i < 500 && !ct_ws_event_len(); ++i) Sleep(10);
    uint8_t data[1024];
    size_t n = ct_ws_event_read(data, sizeof data);
    assert(n && n <= sizeof data && data[0] == kind);
}

int main(int argc, char **argv) {
    if (argc == 1) { prepare_fixture(); return 0; }
    assert(argc == 3);
    const char *api = argv[1], *grpc = argv[2], *slow = "{\"service\":\"slow\"}";
    char url[256];
    snprintf(url, sizeof url, "%s/slow", api);
    start("GET", url, "", 3000, 0);
    Sleep(50);
    ct_http_cancel();
    reply(-7, NULL);
    snprintf(url, sizeof url, "%s/redirect", api);
    start("GET", url, "", 3000, 0);
    reply(302, "/gzip");
    start("GET", url, "", 3000, 1);
    reply(200, "中文响应");
    start("GRPC", grpc, "{}", 5000, 0);
    reply(0, "SERVING");
    start("GRPC", grpc, slow, 300, 0);
    reply(4, "DeadlineExceeded");
    start("GRPC", grpc, slow, 8000, 0);
    Sleep(250);
    assert(ct_http_poll() == 1);
    ct_http_cancel();
    reply(-7, NULL);
    start("GRPC", grpc, "{}", 5000, 0);
    reply(0, "SERVING");
    ct_http_shutdown();

    snprintf(url, sizeof url, "ws%s/slow", api + 4);
    assert(ct_ws_connect(STR(url), STR(""), 3000, 0));
    ct_ws_close();
    event('C');
    snprintf(url, sizeof url, "ws%s/", api + 4);
    assert(ct_ws_connect(STR(url), STR("X-Test: loopback\r\n"), 3000, 0));
    event('O');
    ct_ws_close();
    event('C');
    ct_ws_shutdown();
    puts("OK: WinHTTP redirect, WebSocket reconnect, packaged gRPC helper, deadline, cancel and retry");
}

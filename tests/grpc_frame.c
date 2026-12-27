// Compile the actual encoder used by all native hosts, independent of an OS SDK.
#include "../platform/grpc_frame.h"
#include <assert.h>
#include <stdio.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static void reject(CTGrpcRequest req) {
    size_t size = 1;
    assert(!ct_grpc_encode(req, &size) && size == 0);
}

static void limits(void) {
    uint8_t *data = malloc(4u << 20);
    assert(data);
    memset(data, 'v', 4u << 20);
    CTGrpcRequest req = {.timeout_ms = 100, .insecure = 1,
        .url = {data, 65536}, .headers = {data, 1u << 20}, .body = {data, 4u << 20}};
    size_t length;
    uint8_t *out = ct_grpc_encode(req, &length);
    static const uint8_t expected[] = {100,0,0,0, 1,0,0,0, 0,0,1,0, 0,0,16,0, 0,0,64,0};
    assert(out && length == 20 + 65536 + (5u << 20) && out[length - 1] == 'v');
    assert(!memcmp(out, expected, sizeof expected));
    free(out);
    req.timeout_ms = 99; reject(req);
    req.timeout_ms = 300001; reject(req);
    req.timeout_ms = 100;
    req.insecure = 2; reject(req);
    req.insecure = 0;
    CTGrpcSlice *parts[] = {&req.url, &req.headers, &req.body};
    for (size_t i = 0; i < 3; ++i) {
        CTGrpcSlice old = *parts[i];
        parts[i]->len++; reject(req);
        parts[i]->len = SIZE_MAX; reject(req);
        *parts[i] = old;
        parts[i]->data = NULL; reject(req);
        *parts[i] = old;
    }
    free(data);
}

int main(int argc, char **argv) {
    if (argc == 1) { limits(); return 0; }
    assert(argc == 6);
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    uint8_t data[4096];
    size_t ul = strtoul(argv[3], NULL, 10), hl = strtoul(argv[4], NULL, 10), bl = strtoul(argv[5], NULL, 10);
    assert(ul + hl + bl <= sizeof data);
    assert(fread(data, 1, sizeof data, stdin) == ul + hl + bl);
    CTGrpcRequest req = {.timeout_ms = (uint32_t)strtoul(argv[1], NULL, 10),
        .insecure = (uint32_t)strtoul(argv[2], NULL, 10),
        .url = {data, ul}, .headers = {data + ul, hl}, .body = {data + ul + hl, bl}};
    size_t length;
    uint8_t *out = ct_grpc_encode(req, &length);
    assert(out && fwrite(out, 1, length, stdout) == length);
    free(out);
    return 0;
}

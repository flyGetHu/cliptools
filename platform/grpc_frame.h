// One helper request: five little-endian uint32 fields, then the unmodified byte slices.
// Keep in sync with platform/grpc/main.go and testdata/request_frames.txt.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const void *data;
    size_t len;
} CTGrpcSlice;

typedef struct {
    uint32_t timeout_ms, insecure;
    CTGrpcSlice url, headers, body;
} CTGrpcRequest;

static inline bool ct_grpc_valid(CTGrpcRequest req) {
    return req.timeout_ms >= 100 && req.timeout_ms <= 300000 && req.insecure <= 1 &&
        req.url.len <= 65536 && req.headers.len <= (1u << 20) && req.body.len <= (4u << 20) &&
        (!req.url.len || req.url.data) && (!req.headers.len || req.headers.data) && (!req.body.len || req.body.data);
}

// Ownership transfers to the caller. Validate size_t values before narrowing or allocating.
static inline uint8_t *ct_grpc_encode(CTGrpcRequest req, size_t *size) {
    *size = 0;
    if (!ct_grpc_valid(req)) return NULL;
    const uint32_t fields[] = {req.timeout_ms, req.insecure, (uint32_t)req.url.len,
                               (uint32_t)req.headers.len, (uint32_t)req.body.len};
    const CTGrpcSlice parts[] = {req.url, req.headers, req.body};
    const size_t total = sizeof fields + req.url.len + req.headers.len + req.body.len;
    uint8_t *frame = malloc(total);
    if (!frame) return NULL;
    uint8_t *pos = frame;
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i) {
        for (unsigned shift = 0; shift < 32; shift += 8) *pos++ = (uint8_t)(fields[i] >> shift);
    }
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; ++i) {
        if (parts[i].len) memcpy(pos, parts[i].data, parts[i].len);
        pos += parts[i].len;
    }
    *size = total;
    return frame;
}

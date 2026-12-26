#pragma once

#include <windows.h>
#include <stdint.h>

typedef struct {
    uint8_t *method; size_t method_len;
    uint8_t *url; size_t url_len;
    uint8_t *headers; size_t headers_len;
    uint8_t *body; size_t body_len;
    uint32_t has_body;
    uint32_t timeout_ms;
    uint32_t follow_redirects;
    uint32_t insecure;
} HttpJob;

// Returns a static diagnostic on failure, otherwise transfers the response to the caller.
const char *ct_grpc_run(const HttpJob *request, volatile LONG *cancelled, uint8_t **output, size_t *length);

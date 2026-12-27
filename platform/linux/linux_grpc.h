#pragma once
#include <stdint.h>
#include <stddef.h>

bool linux_grpc_start(const uint8_t *url, size_t ul, const uint8_t *headers, size_t hl,
                      const uint8_t *body, size_t bl, uint32_t timeout, uint32_t insecure);
int linux_grpc_poll(uint8_t **result, size_t *len);
void linux_grpc_cancel(void);

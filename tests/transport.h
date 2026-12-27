#pragma once
#include <stdint.h>
#include <string.h>

int32_t ct_http_start(const uint8_t *, uint64_t, const uint8_t *, uint64_t, const uint8_t *, uint64_t,
                      const uint8_t *, uint64_t, uint32_t, uint32_t, uint32_t, uint32_t);
int32_t ct_http_poll(void);
int32_t ct_http_code(void);
void ct_http_cancel(void);
void ct_http_shutdown(void);
uint64_t ct_http_result_read(uint8_t *, uint64_t);
int32_t ct_ws_connect(const uint8_t *, uint64_t, const uint8_t *, uint64_t, uint32_t, uint32_t);
int32_t ct_ws_send(const uint8_t *, uint64_t);
int32_t ct_ws_status(void);
uint64_t ct_ws_event_len(void);
uint64_t ct_ws_event_read(uint8_t *, uint64_t);
void ct_ws_close(void);
void ct_ws_shutdown(void);

#define STR(s) (const uint8_t *)(s), strlen(s)

#pragma once
#include <windows.h>
#include <stdint.h>

uint32_t win_publish_image(const uint8_t *png, uint64_t len, const uint8_t *bgra, UINT w, UINT h);

// Tightly packed, top-down, straight-alpha BGRA. Caller frees successful results.
uint8_t *win_shot_decode(const uint8_t *data, uint64_t length, int *w, int *h);
uint8_t *win_shot_encode(const uint8_t *pixels, int w, int h, size_t *length);
uint8_t *win_shot_window(HWND target, DWORD pid, int *w, int *h);

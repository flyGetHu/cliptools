// Map macOS Control-click to the same Button.Right events as a physical secondary click.
#pragma once
#include <stdint.h>

extern uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b);
static inline void ct_right_button(uint64_t host, int pressed, double x, double y) {
    if (host) blood_ui_post_event(host, pressed ? 4u : 5u, 1u << 16, (int64_t)(x * 16), (int64_t)(y * 16));
}

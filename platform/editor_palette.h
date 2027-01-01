// Opaque sRGB, 0xRRGGBB. Keep the document surface and semantic ink in
// step with ui/widgets.blood, independent of each native text system.
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t surface, text, gutter, divider, muted, accent;
    uint32_t key, string, number, literal, error;
} CTEditorPalette;

static const CTEditorPalette editor_light = {
    .surface = 0xFFFFFF, .text = 0x192338, .gutter = 0xF4F6FA,
    .divider = 0xD9E0EB, .muted = 0x52617A, .accent = 0x1D4DB8,
    .key = 0x1D4DB8, .string = 0x096650, .number = 0x914800,
    .literal = 0x7235A5, .error = 0xBA283A,
};

static const CTEditorPalette editor_dark = {
    .surface = 0x1E2430, .text = 0xEDF2FA, .gutter = 0x151922,
    .divider = 0x363F50, .muted = 0xB4C0D3, .accent = 0x9ABEFF,
    .key = 0x9ABEFF, .string = 0x77DDB8, .number = 0xFFCA79,
    .literal = 0xD3B2FF, .error = 0xFF9B9F,
};

#pragma once
#import <AppKit/AppKit.h>
#include <stdint.h>

static inline NSString *ct_string(const uint8_t *bytes, uint64_t length) {
    if (!length) return @"";
    if (!bytes) return nil;
    return [[NSString alloc] initWithBytes:bytes length:length encoding:NSUTF8StringEncoding];
}

// The Blood caller probes with an empty slice, then asks for an exact copy.
static inline uint64_t ct_copy(NSData *data, uint8_t *out, uint64_t capacity) {
    if (!out || !capacity) return data.length;
    if (capacity < data.length || !data.length) return 0;
    memcpy(out, data.bytes, data.length);
    return data.length;
}

enum { CTPermissionPaste = 1, CTPermissionScreen = 2, CTPermissionRevealApp = 3 };
uint32_t ct_permission_granted(uint32_t permission);

NSWindow *ct_mac_window(void);
void ct_mac_focus_ui(void);
void ct_mac_notice(NSString *text);
CGImageRef ct_mac_create_image(NSData *data) CF_RETURNS_RETAINED;
NSData *ct_mac_png(NSData *data);
NSInteger ct_mac_written_sequence(void);
void ct_mac_event(const char *name);

#import <AppKit/AppKit.h>
#include "../update.h"

uint64_t ct_update_version(uint8_t *out, uint64_t cap) {
    NSString *version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    return copy_app_version(out, cap, version.UTF8String);
}

uint32_t ct_update_open(void) {
    return [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:@CT_RELEASE_URL]] ? 1 : 0;
}

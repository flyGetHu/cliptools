#import <AppKit/AppKit.h>
#include "../update_posix.h"

uint64_t ct_update_version(uint8_t *out, uint64_t cap) {
    NSString *version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    return copy_app_version(out, cap, version.UTF8String);
}

int32_t ct_update_start(void) { return launch_update_check(); }
int32_t ct_update_poll(uint8_t *out, uint64_t cap) { return poll_update_check(out, cap); }
void ct_update_stop(void) { stop_update_check(); }

uint32_t ct_update_open(void) {
    return [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:@CT_RELEASE_URL]] ? 1 : 0;
}

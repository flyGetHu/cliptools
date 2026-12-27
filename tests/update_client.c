// Intercept only the OS handoff. Never open a browser or use an account.
#include <assert.h>
#include "../platform/update.h"

#define EXPECTED_URL "https://github.com/flyGetHu/cliptools/releases/latest"

#if defined(_WIN32) || defined(__APPLE__)
static int calls;
static int accepted;
#endif

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <wchar.h>

static HINSTANCE mock_open(HWND hwnd, LPCWSTR verb, LPCWSTR url, LPCWSTR args, LPCWSTR dir, int show) {
    assert(!hwnd && !args && !dir && show == SW_SHOWNORMAL);
    assert(!wcscmp(verb, L"open") && !wcscmp(url, L"https://github.com/flyGetHu/cliptools/releases/latest"));
    ++calls;
    return (HINSTANCE)(INT_PTR)(accepted ? 33 : 32);
}
#define ShellExecuteW mock_open
#include "../platform/win/win_update.c"

#elif defined(__APPLE__)
#import <AppKit/AppKit.h>

@interface TestWorkspace : NSObject
+ (instancetype)sharedWorkspace;
- (BOOL)openURL:(NSURL *)url;
@end

@implementation TestWorkspace
+ (instancetype)sharedWorkspace { return [[self alloc] init]; }
- (BOOL)openURL:(NSURL *)url {
    assert([url.absoluteString isEqualToString:@EXPECTED_URL]);
    ++calls;
    return accepted ? YES : NO;
}
@end

#define NSWorkspace TestWorkspace
#include "../platform/mac/mac_update.m"

#else
// The real GTK handoff runs on private displays in tests/linux/window.py.
#include "../platform/linux/linux_update.c"
#endif

int main(void) {
    uint8_t buf[16] = {0};
    assert(!strcmp(CT_RELEASE_URL, EXPECTED_URL));
    assert(!copy_app_version(NULL, sizeof(buf), "1.2.3"));
    assert(!copy_app_version(buf, 4, "1.2.3") && !buf[0]);
    assert(copy_app_version(buf, 5, "1.2.3") == 5 && !memcmp(buf, "1.2.3", 5));
#if defined(_WIN32) || defined(__APPLE__)
    assert(!calls);
    assert(!ct_update_open() && calls == 1);
    accepted = 1;
    assert(ct_update_open() == 1 && calls == 2);
#else
    assert(!ct_update_open());  // No GTK in a headless build.
#endif
    return 0;
}

#import "mac_common.h"
#import <ApplicationServices/ApplicationServices.h>

// Preflight only. Screen capture consent stays on the explicit capture path.
uint32_t ct_permission_granted(uint32_t permission) {
    switch (permission) {
        case CTPermissionPaste: return AXIsProcessTrusted() && CGPreflightPostEventAccess();
        case CTPermissionScreen: return CGPreflightScreenCaptureAccess();
        default: return 0;
    }
}

static BOOL revealCurrentApp(NSURL *app) {
    if (!app.isFileURL || ![app.pathExtension.lowercaseString isEqualToString:@"app"]) return NO;
    [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[app]];
    return YES;
}

uint32_t ct_permission_open(uint32_t permission) {
    @autoreleasepool {
        NSString *page;
        switch (permission) {
            case CTPermissionRevealApp: return revealCurrentApp(NSBundle.mainBundle.bundleURL);
            case CTPermissionPaste:
                page = @"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility";
                break;
            case CTPermissionScreen:
                page = @"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture";
                break;
            default: return 0;
        }
        return [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:page]];
    }
}

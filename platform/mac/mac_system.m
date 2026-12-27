#import "mac_common.h"
#import <ServiceManagement/ServiceManagement.h>
#import <CoreText/CoreText.h>
#import "../win/cliptools_icon.h"
#include <time.h>

uint32_t ct_is_linux(void) { return 0; }
uint32_t ct_is_macos(void) { return 1; }

uint32_t ct_tick_ms(void) {
    return (uint32_t)(clock_gettime_nsec_np(CLOCK_MONOTONIC) / NSEC_PER_MSEC);
}

uint64_t ct_epoch_ms(void) {
    return clock_gettime_nsec_np(CLOCK_REALTIME) / NSEC_PER_MSEC;
}

uint64_t ct_format_local_time(uint64_t ms, uint8_t *out, uint64_t cap) {
    time_t t = (time_t)(ms / 1000);
    struct tm local;
    char buf[32];
    if (!localtime_r(&t, &local)) return 0;
    size_t n = strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &local);
    if (out && cap >= n) memcpy(out, buf, n);
    return n;
}

static FILE *logFile;

void ct_mac_event(const char *name) {
    if (!logFile) return;
    fprintf(logFile, "%llu pid=%d %s\n", (unsigned long long)ct_epoch_ms(), getpid(), name);
    fflush(logFile);
}

void ct_log_start(const uint8_t *path, uint64_t length) {
    @autoreleasepool {
        NSString *folder = [ct_string(path, length) stringByAppendingPathComponent:@"logs"];
        NSFileManager *fm = NSFileManager.defaultManager;
        if (![fm createDirectoryAtPath:folder withIntermediateDirectories:YES
                            attributes:@{NSFilePosixPermissions:@0700} error:nil]) return;
        NSString *file = [folder stringByAppendingPathComponent:@"activity.log"];
        if ([fm attributesOfItemAtPath:file error:nil].fileSize > 1024 * 1024) {
            NSString *old = [file stringByAppendingString:@".1"];
            if ([fm fileExistsAtPath:old]) [fm removeItemAtPath:old error:nil];
            [fm moveItemAtPath:file toPath:old error:nil];
        }
        logFile = fopen(file.fileSystemRepresentation, "ae");
    }
}

void ct_log_event(const uint8_t *bytes, uint64_t len) {
    char tag[64];
    if (!bytes || !len || len >= sizeof tag) return;
    for (size_t i = 0; i < len; i++)
        if (bytes[i] != '_' && (bytes[i] < 'a' || bytes[i] > 'z')) return;
    memcpy(tag, bytes, len);
    tag[len] = 0;
    ct_mac_event(tag);
}

void ct_log_stop(void) {
    ct_mac_event("exit");
    if (logFile) fclose(logFile);
    logFile = NULL;
}

uint32_t ct_fonts_prepare(const uint8_t *path, uint64_t len) {
    @autoreleasepool {
        NSFileManager *fm = NSFileManager.defaultManager;
        NSString *dir = [ct_string(path, len) stringByAppendingPathComponent:@"fonts"];
        if (![fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil]) return 0;
        for (NSString *name in @[@"JetBrainsMono-Regular", @"JetBrainsMono-Bold"]) {
            NSURL *font = [NSBundle.mainBundle URLForResource:name withExtension:@"ttf" subdirectory:@"fonts"];
            if (!font) return 0;
            CTFontManagerRegisterFontsForURL((__bridge CFURLRef)font, kCTFontManagerScopeProcess, NULL);
            NSString *file = [dir stringByAppendingPathComponent:font.lastPathComponent];
            if (![fm fileExistsAtPath:file] && ![fm copyItemAtPath:font.path toPath:file error:nil]) return 0;
        }
        return 1;
    }
}

uint32_t ct_system_dark(void) {
    @autoreleasepool {
        NSAppearanceName name = [NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:
            @[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]];
        return [name isEqual:NSAppearanceNameDarkAqua];
    }
}

static SMAppService *loginService(void) {
    return [SMAppService agentServiceWithPlistName:@"com.flygethu.cliptools.login.plist"];
}

uint32_t ct_autostart_enabled(void) {
    @autoreleasepool { return loginService().status == SMAppServiceStatusEnabled; }
}

uint32_t ct_autostart_set(uint32_t enabled) {
    @autoreleasepool {
        SMAppService *service = loginService();
        if (enabled && service.status == SMAppServiceStatusEnabled) return 1;
        if (enabled && service.status == SMAppServiceStatusRequiresApproval) {
            [SMAppService openSystemSettingsLoginItems];
            return 0;
        }
        NSError *error = nil;
        BOOL ok = enabled ? [service registerAndReturnError:&error] : [service unregisterAndReturnError:&error];
        if (!ok || (enabled && service.status != SMAppServiceStatusEnabled)) {
            if (service.status == SMAppServiceStatusRequiresApproval) [SMAppService openSystemSettingsLoginItems];
            ct_mac_event("login_change_failed");
            return 0;
        }
        return 1;
    }
}

static NSStatusItem *statusItem;
static int32_t pendingCommand;
enum { ShowClipboard = 1, ShowJSON, ShowAPI, QuitApp, ShowVault, TakeScreenshot };

@interface CTMenu : NSObject
@end
@implementation CTMenu
// Launch Services sends a reopen event instead of creating a second process.
- (void)reopen:(NSAppleEventDescriptor *)event reply:(NSAppleEventDescriptor *)reply {
    (void)event;
    (void)reply;
    pendingCommand = ShowClipboard;
}
- (void)pick:(NSMenuItem *)item { pendingCommand = (int32_t)item.tag; }
- (void)click:(id)sender {
    (void)sender;
    if (NSApp.currentEvent.type != NSEventTypeRightMouseUp &&
        !(NSApp.currentEvent.modifierFlags & NSEventModifierFlagControl)) {
        pendingCommand = ShowClipboard;
        return;
    }
    NSMenu *menu = [NSMenu new];
    const int commands[] = {ShowClipboard, ShowJSON, ShowAPI, ShowVault, TakeScreenshot, QuitApp};
    NSUInteger index = 0;
    for (NSString *title in @[@"剪贴板", @"JSON", @"API 调试", @"密钥", @"截图", @"退出 cliptools"]) {
        int tag = commands[index++];
        if (tag == QuitApp) [menu addItem:NSMenuItem.separatorItem];
        NSMenuItem *item = [menu addItemWithTitle:title action:@selector(pick:) keyEquivalent:@""];
        item.target = self;
        item.tag = tag;
    }
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, NSHeight(statusItem.button.bounds)) inView:statusItem.button];
}
@end

static CTMenu *menuHandler;

uint32_t ct_tray_start(void) {
    @autoreleasepool {
        statusItem = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
        menuHandler = [CTMenu new];
        [NSAppleEventManager.sharedAppleEventManager setEventHandler:menuHandler
            andSelector:@selector(reopen:reply:) forEventClass:kCoreEventClass andEventID:kAEReopenApplication];
        NSImage *icon = [[NSImage alloc] initWithData:[NSData dataWithBytes:ct_icon_png_32 length:sizeof(ct_icon_png_32)]];
        icon.size = NSMakeSize(18, 18);
        statusItem.button.image = icon;
        statusItem.button.toolTip = @"cliptools · 点按打开剪贴板，右键打开工具菜单";
        statusItem.button.target = menuHandler;
        statusItem.button.action = @selector(click:);
        [statusItem.button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
        return statusItem.button != nil;
    }
}

int32_t ct_tray_poll(void) {
    int32_t command = pendingCommand;
    pendingCommand = 0;
    return command;
}

void ct_tray_stop(void) {
    @autoreleasepool {
        if (menuHandler) [NSAppleEventManager.sharedAppleEventManager
            removeEventHandlerForEventClass:kCoreEventClass andEventID:kAEReopenApplication];
        if (statusItem) [NSStatusBar.systemStatusBar removeStatusItem:statusItem];
        statusItem = nil;
        menuHandler = nil;
    }
}

// Non-activating feedback must not redirect the next keystroke.
void ct_mac_notice(NSString *text) {
    @autoreleasepool {
        NSRect screen = (ct_mac_window().screen ?: NSScreen.mainScreen).visibleFrame;
        NSTextField *label = [NSTextField labelWithString:text];
        label.font = [NSFont systemFontOfSize:14];
        [label sizeToFit];
        NSRect rect = NSInsetRect(label.frame, -18, -12);
        rect.origin = NSMakePoint(NSMidX(screen) - rect.size.width / 2, NSMaxY(screen) - 90);
        NSPanel *notice = [[NSPanel alloc] initWithContentRect:rect
            styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
            backing:NSBackingStoreBuffered defer:NO];
        notice.releasedWhenClosed = NO;
        notice.hidesOnDeactivate = NO;
        notice.ignoresMouseEvents = YES;
        notice.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
        notice.level = NSStatusWindowLevel;
        notice.backgroundColor = NSColor.windowBackgroundColor;
        [label setFrameOrigin:NSMakePoint(18, 12)];
        [notice.contentView addSubview:label];
        [notice orderFrontRegardless];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ [notice close]; });
    }
}

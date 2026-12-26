#import "mac_common.h"
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

static NSRunningApplication *previousApp;
static id previousWindow;
static NSUInteger generation;

static id focusedWindow(pid_t pid) {
    if (pid <= 0 || !AXIsProcessTrusted()) return nil;
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app) return nil;
    AXUIElementSetMessagingTimeout(app, 0.12);
    CFTypeRef window = NULL;
    AXError result = AXUIElementCopyAttributeValue(app, kAXFocusedWindowAttribute, &window);
    CFRelease(app);
    return result == kAXErrorSuccess ? CFBridgingRelease(window) : nil;
}

uint32_t ct_remember_foreground(void) {
    @autoreleasepool {
        ++generation;
        NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
        if (front.processIdentifier == getpid()) return previousApp != nil;
        previousApp = front;
        previousWindow = focusedWindow(front.processIdentifier);
        return previousApp != nil;
    }
}

void ct_clear_foreground(void) {
    previousApp = nil;
    previousWindow = nil;
}

uint32_t ct_restore_foreground(void) {
    @autoreleasepool {
        NSRunningApplication *app = previousApp;
        ct_clear_foreground();
        if (!app || app.terminated) return 0;
        if (app.active) return 1;
        // A click into another app wins over returning to the recorded target.
        if (!NSApp.isActive) return 0;
        [NSApp yieldActivationToApplication:app];
        return [app activateWithOptions:0];
    }
}

static BOOL postPaste(pid_t target) {
    CGEventRef down = CGEventCreateKeyboardEvent(NULL, kVK_ANSI_V, true);
    CGEventRef up = CGEventCreateKeyboardEvent(NULL, kVK_ANSI_V, false);
    BOOL ok = down && up && CGPreflightPostEventAccess();
    if (ok) {
        CGEventSetFlags(down, kCGEventFlagMaskCommand);
        CGEventSetFlags(up, kCGEventFlagMaskCommand);
        // A focus change between the two events must never send keys to a third app.
        CGEventPostToPid(target, down);
        CGEventPostToPid(target, up);
    }
    if (down) CFRelease(down);
    if (up) CFRelease(up);
    return ok;
}

static void pasteWhenReady(NSRunningApplication *app, id window, NSInteger revision, NSUInteger token, int remaining) {
    if (token != generation) return;
    if (app.terminated || !app.active || ![window isEqual:focusedWindow(app.processIdentifier)] || !app.active) {
        ct_mac_notice(@"目标窗口已改变，已停止粘贴");
        return;
    }
    if (NSPasteboard.generalPasteboard.changeCount != revision) {
        ct_mac_notice(@"剪贴板已改变，已停止粘贴");
        return;
    }
    NSEventModifierFlags held = NSEvent.modifierFlags & (NSEventModifierFlagShift |
        NSEventModifierFlagOption | NSEventModifierFlagControl | NSEventModifierFlagCommand);
    if (!held) {
        if (!postPaste(app.processIdentifier)) ct_mac_notice(@"已复制，请按 ⌘V 手动粘贴");
    } else if (remaining > 0) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            pasteWhenReady(app, window, revision, token, remaining - 1);
        });
    } else {
        ct_mac_notice(@"修饰键仍按下，已停止粘贴");
    }
}

uint32_t ct_schedule_paste(void) {
    @autoreleasepool {
        NSUInteger token = ++generation;
        if (!AXIsProcessTrusted() || !CGPreflightPostEventAccess()) {
            ct_mac_notice(@"已复制，请按 ⌘V。自动粘贴需在系统设置中允许“辅助功能”");
            return 0;
        }
        NSRunningApplication *app = previousApp;
        id window = previousWindow;
        if (!app || !window) {
            ct_mac_notice(@"无法确认目标窗口，已复制，请按 ⌘V");
            return 0;
        }
        NSInteger revision = ct_mac_written_sequence();
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 180 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            pasteWhenReady(app, window, revision, token, 40);
        });
        return 1;
    }
}

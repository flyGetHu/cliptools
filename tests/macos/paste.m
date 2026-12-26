// Link only Foundation. The production paste path runs against in-memory
// stand-ins for every workspace, pasteboard, permission, event and timer API.
#import "../../platform/mac/mac_common.h"
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#include <assert.h>

@interface TestApp : NSObject
@property pid_t processIdentifier;
@property BOOL terminated;
@property BOOL active;
@property BOOL isActive;
@property unsigned activations;
@property unsigned yields;
- (BOOL)activateWithOptions:(NSUInteger)options;
- (void)yieldActivationToApplication:(TestApp *)app;
@end

static TestApp *panelApp, *target;
static id focused;
static BOOL trusted, canPost, switchDuringLookup, failKeyUp;
static NSInteger written, current;
static NSEventModifierFlags modifiers;
static unsigned posts, notices;
static NSString *notice;
static NSMutableArray<dispatch_block_t> *pending;

@implementation TestApp
- (BOOL)activateWithOptions:(NSUInteger)options {
    assert(!options && self == target);
    self.activations++;
    self.active = YES;
    return YES;
}
- (void)yieldActivationToApplication:(TestApp *)app {
    assert(self == panelApp && app == target);
    self.yields++;
}
@end

@interface TestDesktop : NSObject
@end
@implementation TestDesktop
+ (instancetype)sharedWorkspace { return [self new]; }
+ (instancetype)generalPasteboard { return [self new]; }
+ (NSEventModifierFlags)modifierFlags { return modifiers; }
- (TestApp *)frontmostApplication { return target; }
- (NSInteger)changeCount { return current; }
@end

NSInteger ct_mac_written_sequence(void) { return written; }
void ct_mac_notice(NSString *text) { notice = [text copy]; notices++; }

static AXError copyWindow(AXUIElementRef app, CFStringRef attribute, CFTypeRef *out) {
    assert(app == (__bridge AXUIElementRef)target && CFEqual(attribute, kAXFocusedWindowAttribute));
    if (switchDuringLookup) target.active = NO;
    if (!focused) return kAXErrorNoValue;
    *out = CFBridgingRetain(focused);
    return kAXErrorSuccess;
}

static CGEventRef keyEvent(CGEventSourceRef source, CGKeyCode key, bool down) {
    assert(!source && key == kVK_ANSI_V);
    if (failKeyUp && !down) return NULL;
    return (CGEventRef)CFBridgingRetain(@(down));
}

static void postEvent(pid_t pid, CGEventRef event) {
    assert(pid == target.processIdentifier && posts < 2);
    assert([(__bridge NSNumber *)event boolValue] == (posts == 0));
    posts++;
}

#define NSRunningApplication TestApp
#define NSWorkspace TestDesktop
#define NSPasteboard TestDesktop
#define NSEvent TestDesktop
#undef NSApp
#define NSApp panelApp
#define AXIsProcessTrusted() trusted
#define AXUIElementCreateApplication(pid) ((pid) == target.processIdentifier ? (AXUIElementRef)CFBridgingRetain(target) : NULL)
#define AXUIElementSetMessagingTimeout(app, timeout) assert((app) && (timeout) > 0)
#define AXUIElementCopyAttributeValue copyWindow
#define CGPreflightPostEventAccess() canPost
#define CGEventCreateKeyboardEvent keyEvent
#define CGEventSetFlags(event, flags) assert((event) && (flags) == kCGEventFlagMaskCommand)
#define CGEventPostToPid postEvent
#define dispatch_after(when, queue, block) [pending addObject:[(block) copy]]
#import "../../platform/mac/mac_paste.m"

static void reset(void) {
    assert(!pending.count);
    ct_clear_foreground();
    pending = [NSMutableArray new];
    trusted = canPost = YES;
    switchDuringLookup = failKeyUp = NO;
    panelApp = [TestApp new];
    panelApp.isActive = YES;
    target = [TestApp new];
    target.processIdentifier = getpid() + 1;
    focused = [NSObject new];
    written = current = 100;
    modifiers = posts = notices = 0;
    notice = nil;
}

static void tick(void) {
    assert(pending.count == 1);
    dispatch_block_t block = pending.firstObject;
    [pending removeObjectAtIndex:0];
    block();
}

static void schedule(void) {
    reset();
    assert(ct_remember_foreground() && ct_schedule_paste());
    assert(!posts && !notices && pending.count == 1);
    assert(ct_restore_foreground() && target.activations == 1 && panelApp.yields == 1);
    assert(!ct_restore_foreground());
}

static void stopped(NSString *reason) {
    assert(!pending.count && !posts && notices == 1 && [notice containsString:reason]);
}

static void checkPermissions(void) {
    reset();
    trusted = NO;
    assert(ct_remember_foreground() && !ct_schedule_paste());
    stopped(@"辅助功能");
    reset();
    canPost = NO;
    assert(ct_remember_foreground() && !ct_schedule_paste());
    stopped(@"辅助功能");
    reset();
    focused = nil;
    assert(ct_remember_foreground() && !ct_schedule_paste());
    stopped(@"无法确认目标窗口");

    schedule();
    canPost = NO;
    tick();
    stopped(@"手动粘贴");
    schedule();
    trusted = NO;
    tick();
    stopped(@"停止粘贴");
    schedule();
    failKeyUp = YES;
    tick();
    stopped(@"手动粘贴");
}

static void checkTarget(void) {
    reset();
    assert(ct_remember_foreground() && ct_schedule_paste());
    panelApp.isActive = NO;
    assert(!ct_restore_foreground() && !target.activations && !panelApp.yields);
    tick();
    stopped(@"目标窗口");

    schedule();
    focused = [NSObject new]; // Same process, different window.
    tick();
    stopped(@"目标窗口");
    schedule();
    switchDuringLookup = YES;
    tick();
    stopped(@"目标窗口");
    schedule();
    target.terminated = YES;
    tick();
    stopped(@"目标窗口");
    schedule();
    current++;
    tick();
    stopped(@"剪贴板");
    schedule();
    assert(ct_remember_foreground()); // A new invocation cancels the old delayed paste.
    tick();
    assert(!posts && !notices && !pending.count);
}

static void checkModifiers(void) {
    schedule();
    NSEventModifierFlags keys[] = {NSEventModifierFlagShift, NSEventModifierFlagOption,
                                   NSEventModifierFlagControl, NSEventModifierFlagCommand};
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i) {
        modifiers = keys[i];
        tick();
        assert(!posts && !notices && pending.count == 1);
    }
    modifiers = 0;
    tick();
    assert(posts == 2 && !pending.count && !notices);

    schedule();
    modifiers = NSEventModifierFlagShift;
    tick();
    modifiers = 0;
    current++;
    tick();
    stopped(@"剪贴板");
    schedule();
    modifiers = NSEventModifierFlagCommand;
    for (int i = 0; i <= 40; ++i) tick();
    stopped(@"修饰键");
}

int main(void) {
    @autoreleasepool {
        checkPermissions();
        checkTarget();
        checkModifiers();
        schedule();
        tick();
        assert(posts == 2 && !pending.count && !notices);
        puts("paste: permissions, target/window, revision, cancellation, modifier retry and simulated Cmd-V passed");
    }
    return 0;
}

#import "mac_common.h"
#import "../context_button.h"
#import <Carbon/Carbon.h>
#import <QuartzCore/CAMetalLayer.h>
#import "../win/cliptools_icon.h"

extern void *blood_mac_nswindow(uint64_t host);

static __weak NSWindow *panel;
static __weak NSView *canvas;
static NSURL *sizeURL;
static NSSize dimensions;
static NSRect savedFrame;
static BOOL workspace, resized, recording, zoomed, shown;
static NSRect listRect;
static double wheel;
static NSString *recorded;
static uint32_t quickSlot;
static uint64_t workspaceHost;
static NSEventType secondaryUp;

NSWindow *ct_mac_window(void) { return panel; }
void ct_mac_focus_ui(void) {
    if (canvas && panel.firstResponder != canvas) [panel makeFirstResponder:canvas];
}

static NSScreen *pointerScreen(void) {
    for (NSScreen *screen in NSScreen.screens)
        if (NSMouseInRect(NSEvent.mouseLocation, screen.frame, NO)) return screen;
    return NSScreen.mainScreen;
}

static NSSize defaultSize(void) {
    return workspace ? NSMakeSize(1220, 820) : NSMakeSize(840, 680);
}

// The names round-trip through the same parser used when typing a shortcut.
static NSDictionary<NSString *, NSNumber *> *keyCodes(void) {
    static NSDictionary *keys;
    if (!keys) {
        keys = @{
            @"a":@(kVK_ANSI_A), @"b":@(kVK_ANSI_B), @"c":@(kVK_ANSI_C), @"d":@(kVK_ANSI_D),
            @"e":@(kVK_ANSI_E), @"f":@(kVK_ANSI_F), @"g":@(kVK_ANSI_G), @"h":@(kVK_ANSI_H),
            @"i":@(kVK_ANSI_I), @"j":@(kVK_ANSI_J), @"k":@(kVK_ANSI_K), @"l":@(kVK_ANSI_L),
            @"m":@(kVK_ANSI_M), @"n":@(kVK_ANSI_N), @"o":@(kVK_ANSI_O), @"p":@(kVK_ANSI_P),
            @"q":@(kVK_ANSI_Q), @"r":@(kVK_ANSI_R), @"s":@(kVK_ANSI_S), @"t":@(kVK_ANSI_T),
            @"u":@(kVK_ANSI_U), @"v":@(kVK_ANSI_V), @"w":@(kVK_ANSI_W), @"x":@(kVK_ANSI_X),
            @"y":@(kVK_ANSI_Y), @"z":@(kVK_ANSI_Z), @",":@(kVK_ANSI_Comma), @"+":@(kVK_ANSI_Equal),
            @"0":@(kVK_ANSI_0), @"1":@(kVK_ANSI_1), @"2":@(kVK_ANSI_2), @"3":@(kVK_ANSI_3),
            @"4":@(kVK_ANSI_4), @"5":@(kVK_ANSI_5), @"6":@(kVK_ANSI_6), @"7":@(kVK_ANSI_7),
            @"8":@(kVK_ANSI_8), @"9":@(kVK_ANSI_9),
            @"space":@(kVK_Space), @"tab":@(kVK_Tab), @"enter":@(kVK_Return), @"escape":@(kVK_Escape),
            @"backspace":@(kVK_Delete), @"delete":@(kVK_ForwardDelete), @"up":@(kVK_UpArrow),
            @"down":@(kVK_DownArrow), @"left":@(kVK_LeftArrow), @"right":@(kVK_RightArrow),
            @"home":@(kVK_Home), @"end":@(kVK_End), @"pageup":@(kVK_PageUp), @"pagedown":@(kVK_PageDown),
            @"f1":@(kVK_F1), @"f2":@(kVK_F2), @"f3":@(kVK_F3), @"f4":@(kVK_F4),
            @"f5":@(kVK_F5), @"f6":@(kVK_F6), @"f7":@(kVK_F7), @"f8":@(kVK_F8),
            @"f9":@(kVK_F9), @"f10":@(kVK_F10), @"f11":@(kVK_F11), @"f12":@(kVK_F12)
        };
    }
    return keys;
}

uint32_t ct_hotkey_code(const uint8_t *name, uint64_t len, uint32_t fallback) {
    @autoreleasepool {
        (void)fallback;
        NSNumber *code = keyCodes()[ct_string(name, len)];
        return code ? code.unsignedIntValue : UINT32_MAX;
    }
}

static void record(NSEvent *event, NSEventModifierFlags flags) {
    if (event.keyCode == kVK_Escape) { recorded = @"cancel"; return; }
    NSString *name = [keyCodes() allKeysForObject:@(event.keyCode)].firstObject;
    if (!name) return;
    NSMutableArray *parts = [NSMutableArray array];
    if (flags & NSEventModifierFlagControl) [parts addObject:@"Ctrl"];
    if (flags & NSEventModifierFlagOption) [parts addObject:@"Option"];
    if (flags & NSEventModifierFlagCommand) [parts addObject:@"Cmd"];
    if (!parts.count) return;
    if (flags & NSEventModifierFlagShift) [parts addObject:@"Shift"];
    [parts addObject:[name isEqual:@"+"] ? @"Plus" : name.capitalizedString];
    recorded = [parts componentsJoinedByString:@"+"];
}

// Blood dequeues key and wheel events itself. Intercept only the panel's own
// special cases before the active IME could turn Option+digit into text.
@interface CTApplication : NSApplication
@end
@implementation CTApplication
- (NSEvent *)nextEventMatchingMask:(NSEventMask)mask untilDate:(NSDate *)date
                            inMode:(NSRunLoopMode)mode dequeue:(BOOL)dequeue {
    NSEvent *event = [super nextEventMatchingMask:mask untilDate:date inMode:mode dequeue:dequeue];
    if (!dequeue || !panel || !event || event.window != panel) return event;
    if (event.type == NSEventTypeKeyDown) {
        NSEventModifierFlags flags = event.modifierFlags & (NSEventModifierFlagControl |
            NSEventModifierFlagCommand | NSEventModifierFlagOption | NSEventModifierFlagShift);
        if (recording) {
            if (!event.isARepeat) record(event, flags);
            return nil;
        }
        if (!NSIsEmptyRect(listRect) && flags == NSEventModifierFlagOption) {
            NSString *name = [keyCodes() allKeysForObject:@(event.keyCode)].firstObject;
            if (name.integerValue >= 1 && name.integerValue <= 9) {
                if (!event.isARepeat) quickSlot = name.intValue;
                return nil;
            }
        }
    } else if (event.type == NSEventTypeScrollWheel && !NSIsEmptyRect(listRect)) {
        NSPoint p = [canvas convertPoint:event.locationInWindow fromView:nil];
        if (!canvas.isFlipped) p.y = NSHeight(canvas.bounds) - p.y;
        if (NSPointInRect(p, listRect)) {
            wheel -= event.scrollingDeltaY / (event.hasPreciseScrollingDeltas ? 40.0 : 1.0);
            return nil;
        }
    } else if (workspaceHost && secondaryUp && event.type == secondaryUp) {
        NSPoint p = [canvas convertPoint:event.locationInWindow fromView:nil];
        if (!canvas.isFlipped) p.y = NSHeight(canvas.bounds) - p.y;
        secondaryUp = 0;
        ct_right_button(workspaceHost, 0, p.x, p.y);
        return nil;
    } else if (event.type == NSEventTypeLeftMouseDown || (workspaceHost && event.type == NSEventTypeRightMouseDown)) {
        NSView *hit = [panel.contentView hitTest:[panel.contentView.superview convertPoint:event.locationInWindow fromView:nil]];
        if (hit == canvas) {
            ct_mac_focus_ui();
            if (workspaceHost && (event.type == NSEventTypeRightMouseDown ||
                                  (event.modifierFlags & NSEventModifierFlagControl))) {
                NSPoint p = [canvas convertPoint:event.locationInWindow fromView:nil];
                if (!canvas.isFlipped) p.y = NSHeight(canvas.bounds) - p.y;
                secondaryUp = event.type == NSEventTypeRightMouseDown ? NSEventTypeRightMouseUp : NSEventTypeLeftMouseUp;
                ct_right_button(workspaceHost, 1, p.x, p.y);
                return nil;
            }
        }
    }
    return event;
}
@end

uint64_t ct_record_key(uint32_t enabled, uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        if (!enabled) recorded = nil;
        recording = enabled && !recorded;
        if (!recorded) return 0;
        uint64_t n = ct_copy([recorded dataUsingEncoding:NSUTF8StringEncoding], out, cap);
        recorded = nil;
        return n;
    }
}

int32_t ct_panel_wheel(float x, float y, float w, float h) {
    listRect = NSMakeRect(x, y, w, h);
    if (NSIsEmptyRect(listRect)) wheel = 0;
    int32_t lines = (int32_t)trunc(wheel);
    wheel -= lines;
    return lines;
}

uint32_t ct_quick_slot(void) {
    uint32_t slot = quickSlot;
    quickSlot = 0;
    return slot;
}

void ct_panel_size_init(const uint8_t *dir, uint64_t len) {
    @autoreleasepool {
        [CTApplication sharedApplication];
        workspace = [NSProcessInfo.processInfo.arguments containsObject:@"--http-window"];
        NSString *file = workspace ? @"http-window.json" : @"window.json";
        sizeURL = [[NSURL fileURLWithPath:ct_string(dir, len) isDirectory:YES] URLByAppendingPathComponent:file];
        dimensions = defaultSize();
        NSData *data = [NSData dataWithContentsOfURL:sizeURL];
        NSDictionary *saved = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
        if (![saved isKindOfClass:NSDictionary.class]) return;
        for (NSString *field in @[@"w", @"h", @"x", @"y", @"max"]) {
            if (![saved[field] isKindOfClass:NSNumber.class]) return;
        }
        CGFloat w = [saved[@"w"] doubleValue], h = [saved[@"h"] doubleValue];
        if (w < (workspace ? 740 : 560) || h < (workspace ? 500 : 480) || w > 16384 || h > 16384) return;
        dimensions = NSMakeSize(w, h);
        if (workspace) {
            savedFrame = NSMakeRect([saved[@"x"] doubleValue], [saved[@"y"] doubleValue], w, h);
            zoomed = [saved[@"max"] boolValue];
        }
    }
}

uint64_t ct_panel_size(void) {
    return ((uint64_t)dimensions.width << 32) | (uint32_t)dimensions.height;
}

static void saveSize(void) {
    NSRect frame = panel.frame;
    if (NSIsEmptyRect(frame) || panel.miniaturized || !shown) return;
    zoomed = workspace && panel.isZoomed;
    if (!zoomed) {
        dimensions = panel.contentView.bounds.size;
        savedFrame = frame;
    }
    NSDictionary *saved = @{@"w":@(round(dimensions.width)), @"h":@(round(dimensions.height)),
                            @"x":@(round(savedFrame.origin.x)), @"y":@(round(savedFrame.origin.y)), @"max":@(zoomed)};
    NSData *data = [NSJSONSerialization dataWithJSONObject:saved options:0 error:nil];
    if (![data writeToURL:sizeURL options:NSDataWritingAtomic error:nil]) ct_mac_event("save_window_failed");
}

static void place(void) {
    NSScreen *screen = pointerScreen();
    if (workspace && shown) return;
    BOOL restore = NO;
    if (workspace && !NSIsEmptyRect(savedFrame)) {
        for (NSScreen *candidate in NSScreen.screens) {
            if (NSPointInRect(NSMakePoint(NSMidX(savedFrame), NSMidY(savedFrame)), candidate.visibleFrame)) {
                screen = candidate;
                restore = YES;
                break;
            }
        }
    }
    NSRect visible = screen.visibleFrame;
    CGFloat factor = workspace ? 1 : 0.9;
    panel.maxSize = NSMakeSize(floor(visible.size.width * factor), floor(visible.size.height * factor));
    NSRect frame = [panel frameRectForContentRect:(NSRect){NSZeroPoint, dimensions}];
    frame.size.width = MIN(frame.size.width, panel.maxSize.width);
    frame.size.height = MIN(frame.size.height, panel.maxSize.height);
    frame.origin.x = restore ? savedFrame.origin.x : round(NSMidX(visible) - frame.size.width / 2);
    frame.origin.y = restore ? savedFrame.origin.y : round(NSMidY(visible) - frame.size.height / 2);
    frame.origin.x = MAX(NSMinX(visible), MIN(frame.origin.x, NSMaxX(visible) - frame.size.width));
    frame.origin.y = MAX(NSMinY(visible), MIN(frame.origin.y, NSMaxY(visible) - frame.size.height));
    [panel setFrame:frame display:NO];
}

void ct_panel_reset_size(void) {
    @autoreleasepool {
        dimensions = defaultSize();
        place();
        saveSize();
        resized = YES;
    }
}

void ct_panel_attach(uint64_t host) {
    @autoreleasepool {
        panel = (__bridge NSWindow *)blood_mac_nswindow(host);
        if (!panel) { ct_mac_event("window_missing"); return; }
        for (NSView *view in panel.contentView.subviews) {
            if ([view.layer isKindOfClass:CAMetalLayer.class]) { canvas = view; break; }
        }
        if (!workspace) {
            [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
            panel.styleMask |= NSWindowStyleMaskResizable;
            panel.movableByWindowBackground = YES;
            panel.minSize = NSMakeSize(560, 480);
            // Clip the opaque backing and native editors along with the Metal canvas.
            CALayer *root = panel.contentView.layer;
            root.cornerCurve = kCACornerCurveContinuous;
            root.cornerRadius = 18;
            root.masksToBounds = YES;
            panel.hasShadow = YES;
            [panel invalidateShadow];
        } else {
            workspaceHost = host;
            // The API toolbar owns the entire content area, below native title buttons.
            panel.styleMask &= ~NSWindowStyleMaskFullSizeContentView;
            panel.titleVisibility = NSWindowTitleVisible;
            panel.titlebarAppearsTransparent = NO;
        }
        NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
        [center addObserverForName:NSWindowDidResizeNotification object:panel queue:nil usingBlock:^(NSNotification *__unused note) {
            resized = YES;
            if (!panel.inLiveResize && workspace) saveSize();
        }];
        [center addObserverForName:NSWindowDidEndLiveResizeNotification object:panel queue:nil usingBlock:^(NSNotification *__unused note) {
            saveSize();
        }];
        if (workspace) [center addObserverForName:NSWindowDidMoveNotification object:panel queue:nil usingBlock:^(NSNotification *__unused note) {
            saveSize();
        }];
    }
}

void ct_set_window_icon(uint64_t host) {
    (void)host;
    @autoreleasepool {
        if (!NSBundle.mainBundle.bundleIdentifier) {
            NSData *png = [NSData dataWithBytes:ct_icon_png_64 length:sizeof(ct_icon_png_64)];
            NSApp.applicationIconImage = [[NSImage alloc] initWithData:png];
        }
    }
}

uint32_t ct_panel_take_resized(void) {
    BOOL value = resized;
    resized = NO;
    return value;
}

float ct_panel_scale(void) { return panel.backingScaleFactor ?: 1; }

uint32_t ct_foreground_is_ours(void) {
    return panel.isVisible && panel.isKeyWindow && NSApp.isActive;
}

uint32_t ct_focus_own_window(uint32_t w, uint32_t h) {
    (void)w; (void)h;
    @autoreleasepool {
        if (!panel) return 0;
        place();
        if (panel.miniaturized) [panel deminiaturize:nil];
        [NSApp activate];
        [panel makeKeyAndOrderFront:nil];
        if (!shown && zoomed && !panel.isZoomed) [panel zoom:nil];
        shown = YES;
        return ct_foreground_is_ours();
    }
}

// Exercise the real CoreGraphics exporter and the public PNG write path against
// a synthetic bitmap and anonymous pasteboard, without requesting screen access.
#define CT_TESTING 1
#import "../../platform/mac/mac_clipboard.m"
#import "../../platform/mac/mac_image.m"
#import "../../platform/mac/mac_shot.m"
#include <assert.h>

NSWindow *ct_mac_window(void) { return nil; }
void ct_mac_notice(NSString *text) { (void)text; assert(0); }

static CGImageRef sample(int w, int h) {
    CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx=CGBitmapContextCreate(NULL,w,h,8,0,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    assert(ctx);
    CGContextSetRGBFillColor(ctx,0,0,1,1);
    CGContextFillRect(ctx,CGRectMake(0,0,w,h));
    CGContextSetRGBFillColor(ctx,0,1,0,1);
    CGContextFillRect(ctx,CGRectMake(0,h-90,w,90));
    CGImageRef image=CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return image;
}
static void testShotTextInput(CTShotView *view) {
    Shot *s=view->state;
    [view act:shot_key(s,'T',0)];
    [view act:shot_down(s,(ShotPoint){130,60},0)];
    assert(view->editor && s->editing && shotPanel.firstResponder==view->editor);
    assert(!view->editor.drawsBackground && !view->editBox.drawsBackground &&
           !view->editBox.contentView.drawsBackground);
    [view->editor setMarkedText:@"zhong" selectedRange:NSMakeRange(5,0) replacementRange:NSMakeRange(NSNotFound,0)];
    assert(view->editor.hasMarkedText);
    [view act:SH_CONFIRM];
    assert(s->count==1 && s->editing && s->notice);
    [view->editor unmarkText];
    [view act:shot_key(s,27,0)];
    assert(!view->editor && !s->editing && s->count==1 && shotPanel.firstResponder==view);
    [view act:shot_down(s,(ShotPoint){130,60},0)];
    [view->editor insertText:@"Test\n文字 A" replacementRange:NSMakeRange(0,0)];
    assert([view textView:view->editor doCommandBySelector:@selector(insertNewline:)]);
    assert(!view->editor && !s->editing && s->count==2 && s->marks[1].tool==SH_TEXT);
    assert(shotPanel.firstResponder==view);
}
static void rightClick(CTShotView *view) {
    NSEvent *event=[NSEvent mouseEventWithType:NSEventTypeRightMouseDown location:NSZeroPoint
                                 modifierFlags:0 timestamp:0 windowNumber:shotPanel.windowNumber
                                       context:nil eventNumber:1 clickCount:1 pressure:1];
    [view rightMouseDown:event];
}
static CTShotView *openPendingOverlay(void) {
    NSScreen *screen=NSScreen.mainScreen;
    CTShotView *view=[[CTShotView alloc] initWithFrame:NSMakeRect(0,0,800,600)];
    view->state=calloc(1,sizeof(Shot));
    shot_init(view->state,800,600,1);
    view->monitor=screen;
    activeShot=view;
    [view awaitDesktop];
    assert(shotPanel.isVisible && shotPanel.isKeyWindow && shotPanel.firstResponder==view);
    assert(view->waiting && !view->desktop);
    return view;
}
static void escapeWithoutClick(NSEventModifierFlags flags) {
    NSEvent *event=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
                               modifierFlags:flags timestamp:0 windowNumber:shotPanel.windowNumber
                                     context:nil characters:@"\033" charactersIgnoringModifiers:flags ? @"" : @"\033"
                                   isARepeat:NO keyCode:kVK_Escape];
    [shotPanel sendEvent:event];
    assert(!ct_shot_active() && !shotPanel);
}
static void testEarlyEscape(void) {
    uint32_t before=ct_clip_sequence();
    CTShotView *old=openPendingOverlay();
    escapeWithoutClick(NSEventModifierFlagControl|NSEventModifierFlagShift);
    CTShotView *current=openPendingOverlay();
    CGImageRef frame=sample(800,600);
    [old showDesktop:frame];
    assert(!old->desktop && current->waiting && activeShot==current);
    [current showDesktop:frame];
    CGImageRelease(frame);
    assert(!current->waiting && shotPanel.firstResponder==current && !current->state->selected);
    escapeWithoutClick(0);
    assert(ct_clip_sequence()==before);
    puts("OK: macOS Escape before and after the first frame, stale frame ignored");
}
static void checkMosaic(NSData *png) {
    uint8_t data[120*200*4];
    assert(ct_decode_image_rgba(png.bytes,png.length,200,120,data,sizeof data)==sizeof data);
    const uint8_t *p=data+4*(10*200+25);
    assert(p[0]>5 && p[0]<200 && p[3]==255);
    assert(!memcmp(p,data+4*(5*200+25),4));
    assert(data[4*(10*200+150)]>220);
}
// This executable has no AppKit event loop. Render the view into a bitmap
// synchronously instead of waiting for a deferred window display transaction.
static void checkMosaicPreview(CTShotView *view) {
    Shot *s=view->state;
    assert(s->count==1 && s->marks[0].tool==SH_MOSAIC && s->marks[0].brush);
    [view act:shot_key(s,'M',0)];
    [view act:shot_key(s,9,0)];
    ShotRect r=sh_display(s);
    uint8_t data[120*200*4];
    CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx=CGBitmapContextCreate(data,200,120,8,200*4,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    assert(ctx);
    CGContextTranslateCTM(ctx,-r.x,120+r.y);
    CGContextScaleCTM(ctx,s->dpi,-s->dpi);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext=[NSGraphicsContext graphicsContextWithCGContext:ctx flipped:YES];
    [view drawRect:view.bounds];
    [NSGraphicsContext restoreGraphicsState];
    CGContextRelease(ctx);
    assert(view->mosaic);
    const uint8_t *p=data+4*(10*200+25);
    assert(p[0]>5 && p[0]<200 && !memcmp(p,data+4*(5*200+25),4));
}
// Show real windows only on hosted desktops. All images are synthetic.
static void repeatOverlay(NSData *input) {
    const char *runner=getenv("RUNNER_ENVIRONMENT");
    if (!runner || strcmp(runner,"github-hosted")!=0) return;
    testEarlyEscape();
    uint32_t initial=ct_clip_sequence();
    for (int i=0;i<12;i++) {
        assert(ct_shot_begin(input.bytes,input.length));
        if (!i) {
            Shot *s=activeShot->state;
            ShotRect box=sh_display(s);
            [activeShot act:shot_key(s,'M',0)];
            [activeShot act:sh_action(s,SH_COLOR)];
            ShotPoint pt={box.x+25,box.y+10};
            [activeShot act:shot_down(s,pt,0)];
            [activeShot act:shot_up(s,pt)];
            checkMosaicPreview(activeShot);
        }
        [activeShot act:shot_key(activeShot->state,'B',0)];
        if (!i) {
            checkMosaic(((CTPinView *)pins.anyObject.contentView).png);
            puts("OK: macOS mosaic preview and pin");
        }
        assert(!ct_shot_active() && pins.count==(NSUInteger)i+1);
    }
    NSPanel *panel=pins.anyObject;
    assert(panel.visible && panel.level==NSFloatingWindowLevel && !panel.hidesOnDeactivate);
    CTPinView *pin=(CTPinView *)panel.contentView;
    NSRect frame=panel.frame;
    [pin zoomTo:1.2 at:frame.origin];
    assert(NSWidth(panel.frame)>NSWidth(frame));
    [pin resetSize:nil];
    assert(fabs(NSWidth(panel.frame)-NSWidth(frame))<=1);
    [pin closePin:nil];
    assert(pins.count==11 && !panel.visible && pins.anyObject.visible);
    [(CTPinView *)pins.anyObject.contentView closeAll:nil];
    assert(!pins.count && initial==ct_clip_sequence());
    puts("OK: 12 macOS pins, floating, zoom, independent close and close all");
    for (int i=0;i<20;i++) {
        @autoreleasepool {
            uint32_t before=ct_clip_sequence();
            assert(ct_shot_begin(input.bytes,input.length) && ct_shot_active());
            CTShotView *view=activeShot;
            Shot *s=view->state;
            assert(s->source==SH_HISTORY && shotPanel.isVisible);
            [view act:shot_key(s,'R',0)];
            ShotRect r=sh_display(s);
            [view act:shot_down(s,(ShotPoint){r.x+15,r.y+15},0)];
            [view act:shot_up(s,(ShotPoint){r.x+80,r.y+50})];
            rightClick(view);
            assert(ct_shot_active() && s->count==1 && !s->tool && s->notice);
            [view act:shot_key(s,i%2 ? 13:27,0)];
            assert(!ct_shot_active() && !shotPanel);
            assert((ct_clip_sequence()!=before)==(i%2));
        }
    }
    puts("OK: 20 macOS overlay sessions with a private pasteboard");
}
int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        CTShotView *view=[[CTShotView alloc] initWithFrame:NSMakeRect(0,0,800,600)];
        Shot *s=view->state=calloc(1,sizeof(*s));
        shot_init(s,800,600,1);
        view->desktop=sample(800,600);
        activeShot=view;
        shotPanel=[[CTShotWindow alloc] initWithContentRect:view.bounds styleMask:NSWindowStyleMaskBorderless
                                                    backing:NSBackingStoreBuffered defer:NO];
        shotPanel.releasedWhenClosed=NO;
        shotPanel.contentView=view;
        assert([shotPanel makeFirstResponder:view]);
        uint32_t before=ct_clip_sequence();
        [view act:shot_down(s,(ShotPoint){100,30},0)];
        [view act:shot_up(s,(ShotPoint){300,150})];
        assert(s->tool==SH_RECT);
        for (int down=1;down>=0;--down) {
            NSEvent *space=[NSEvent keyEventWithType:down?NSEventTypeKeyDown:NSEventTypeKeyUp
                location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:shotPanel.windowNumber
                context:nil characters:@" " charactersIgnoringModifiers:@" " isARepeat:NO keyCode:kVK_Space];
            if (down) [view keyDown:space]; else [view keyUp:space];
            assert(s->space==down && s->tool==SH_RECT);
        }
        [view act:shot_down(s,(ShotPoint){110,40},0)];
        [view act:shot_up(s,(ShotPoint){280,130})];
        testShotTextInput(view);
        [view act:shot_key(s,'F',0)];
        rightClick(view);
        assert(ct_shot_active() && s->selected && !s->tool && s->count==2);
        assert(ct_clip_sequence()==before);
        [view act:shot_key(s,13,0)];
        assert(!ct_shot_active() && ct_clip_sequence()!=before);
        NSData *png=[board() dataForType:NSPasteboardTypePNG];
        assert(ct_image_dimensions(png.bytes,png.length)==((200ULL<<32)|120));
        uint8_t data[120*200*4];
        assert(ct_decode_image_rgba(png.bytes,png.length,200,120,data,sizeof data)==sizeof data);
        assert(data[4*(10*200+40)]>220); // red stroke, relative to crop
        assert(data[4*(20*200+40)+1]>220 && data[4*(90*200+40)+2]>220);
        int top=0,bottom=0;
        for (int y=30;y<90;++y) for (int x=30;x<165;++x) {
            if (data[4*(y*200+x)]>180) { if (y<55) ++top; else ++bottom; }
        }
        assert(top>10 && bottom>10);
        assert(data[4*(40*200+155)+1]>220 && data[4*(80*200+155)+2]>220); // both text lines, away from the rectangle
        [view act:shot_key(s,'M',0)];
        [view act:shot_down(s,(ShotPoint){120,34},0)];
        [view act:shot_up(s,(ShotPoint){163,58})];
        checkMosaic(shotPNG(s,view->desktop));
        [view act:shot_key(s,'Z',1)];
        NSData *restored=shotPNG(s,view->desktop);
        uint8_t unmasked[sizeof data];
        assert(ct_decode_image_rgba(restored.bytes,restored.length,200,120,unmasked,sizeof data)==sizeof data);
        assert(!memcmp(unmasked,data,sizeof data));
        puts("OK: macOS mosaic on annotations, PNG and undo");
        view->picture=sample(5120,128);
        shot_source(s,SH_HISTORY,5120,128);
        NSData *full=shotPNG(s,view->picture);
        assert(ct_image_dimensions(full.bytes,full.length)==((5120ULL<<32)|128));
        before=ct_clip_sequence();
        activeShot=view;
        [view act:shot_key(s,27,0)];
        assert(!ct_shot_active() && ct_clip_sequence()==before);
        assert(!ct_shot_begin((const uint8_t *)"bad",3));
        repeatOverlay(png);
        [board() releaseGlobally];
    }
}

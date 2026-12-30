// A single, on-demand capture. No stream, event tap, background screen polling or scratch files.
#import "mac_common.h"
#import <Carbon/Carbon.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "../shot.h"

extern uint32_t ct_clip_write_png(const uint8_t *, uint64_t);
typedef struct { CGContextRef cg; } ShCanvas;
static CGRect frameOf(ShotRect r) { return CGRectMake(r.x,r.y,r.w,r.h); }
static void sh_push_clip(ShCanvas *c, ShotRect r) {
    CGContextSaveGState(c->cg);
    CGContextClipToRect(c->cg,frameOf(r));
}
static void sh_pop_clip(ShCanvas *c) { CGContextRestoreGState(c->cg); }
static void sh_fill(ShCanvas *c, ShotRect r, float rad, unsigned color) {
    if (r.w<=0 || r.h<=0) return;
    CGContextSetRGBFillColor(c->cg,((color>>16)&255)/255.,((color>>8)&255)/255.,(color&255)/255.,(color>>24)/255.);
    if (rad<=0) { CGContextFillRect(c->cg,frameOf(r)); return; }
    CGPathRef shape=CGPathCreateWithRoundedRect(frameOf(r),rad,rad,NULL);
    CGContextAddPath(c->cg,shape);
    CGContextFillPath(c->cg);
    CGPathRelease(shape);
}
static void sh_path(ShCanvas *c, const ShotPoint *p, unsigned n, float w, unsigned color, int fill) {
    CGFloat red=((color>>16)&255)/255., green=((color>>8)&255)/255., blue=(color&255)/255.;
    CGContextSetRGBStrokeColor(c->cg,red,green,blue,1);
    CGContextSetRGBFillColor(c->cg,red,green,blue,1);
    CGContextSetLineWidth(c->cg,w);
    CGContextSetLineCap(c->cg,kCGLineCapRound);
    CGContextSetLineJoin(c->cg,kCGLineJoinRound);
    CGContextBeginPath(c->cg);
    CGContextMoveToPoint(c->cg,p[0].x,p[0].y);
    for (unsigned i=1;i<n;++i) CGContextAddLineToPoint(c->cg,p[i].x,p[i].y);
    if (fill) CGContextFillPath(c->cg); else CGContextStrokePath(c->cg);
}
static void sh_label(ShCanvas *c, ShotRect r, const char *label, float size) {
    (void)c;
    NSString *title=[NSString stringWithUTF8String:label];
    NSDictionary *style=@{NSFontAttributeName:[NSFont systemFontOfSize:size weight:NSFontWeightMedium],
                          NSForegroundColorAttributeName:NSColor.whiteColor};
    NSSize text=[title sizeWithAttributes:style];
    [title drawAtPoint:NSMakePoint(round(r.x+(r.w-text.width)/2),round(r.y+(r.h-text.height)/2)) withAttributes:style];
}
static NSColor *shotColor(unsigned rgb) {
    return [NSColor colorWithSRGBRed:((rgb>>16)&255)/255. green:((rgb>>8)&255)/255. blue:(rgb&255)/255. alpha:1];
}
static const NSStringDrawingOptions textOptions=NSStringDrawingUsesLineFragmentOrigin|NSStringDrawingUsesFontLeading;
static NSSize textExtent(NSString *text, NSFont *font) {
    NSRect r=[text boundingRectWithSize:NSMakeSize(CGFLOAT_MAX,CGFLOAT_MAX) options:textOptions
                            attributes:@{NSFontAttributeName:font}];
    return NSMakeSize(ceil(r.size.width),ceil(r.size.height));
}
static void sh_text(ShCanvas *c, ShotPoint p, const uint16_t *text, unsigned n, float size, unsigned color) {
    (void)c; // The preview and the PNG context both have a flipped AppKit context.
    NSString *value=[NSString stringWithCharacters:text length:n];
    NSDictionary *style=@{NSFontAttributeName:[NSFont systemFontOfSize:size],
                          NSForegroundColorAttributeName:shotColor(color)};
    [value drawWithRect:NSMakeRect(p.x,p.y,65536,65536) options:textOptions attributes:style];
}
#include "../shot_draw.h"

static int shotVectors(void *context, const Shot *s, unsigned start, unsigned end) {
    CGContextRef ctx=context;
    sh_marks(&(ShCanvas){ctx},s,start,end,-s->crop.x,-s->crop.y,1);
    CGContextFlush(ctx);
    return 1;
}
static CGImageRef shotImage(const Shot *s, CGImageRef image, unsigned end) {
    if (!image || !shot_crop_valid(s) || CGImageGetWidth(image)!=(size_t)s->iw ||
        CGImageGetHeight(image)!=(size_t)s->ih) return NULL;
    CGImageRef part=CGImageCreateWithImageInRect(image,frameOf(s->crop));
    if (!part) return NULL;
    if (end) {
        size_t w=CGImageGetWidth(part), h=CGImageGetHeight(part);
        if (w!=(size_t)s->crop.w || h!=(size_t)s->crop.h) { CGImageRelease(part); return NULL; }
        CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx=CGBitmapContextCreate(NULL,w,h,8,0,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(space);
        if (!ctx) { CGImageRelease(part); return NULL; }
        CGContextDrawImage(ctx,CGRectMake(0,0,w,h),part);
        CGImageRelease(part);
        CGContextTranslateCTM(ctx,0,h);
        CGContextScaleCTM(ctx,1,-1);
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext=[NSGraphicsContext graphicsContextWithCGContext:ctx flipped:YES];
        CGContextFlush(ctx);
        ShotRaster raster={CGBitmapContextGetData(ctx),CGBitmapContextGetBytesPerRow(ctx),1};
        int ok=raster.data && sh_rasterize(raster,s,end,shotVectors,ctx);
        [NSGraphicsContext restoreGraphicsState];
        part=ok ? CGBitmapContextCreateImage(ctx) : NULL;
        CGContextRelease(ctx);
    }
    return part;
}
static NSData *shotPNG(const Shot *s, CGImageRef image) {
    CGImageRef part=shotImage(s,image,s->count);
    if (!part) return nil;
    NSMutableData *png=[NSMutableData data];
    CGImageDestinationRef dest=CGImageDestinationCreateWithData((__bridge CFMutableDataRef)png,
                                    (__bridge CFStringRef)UTTypePNG.identifier,1,NULL);
    if (dest) CGImageDestinationAddImage(dest,part,NULL);
    BOOL ok=dest && CGImageDestinationFinalize(dest);
    if (dest) CFRelease(dest);
    CGImageRelease(part);
    return ok ? png : nil;
}

// Pins outlive the capture session. Retain only the exported crop.
@interface CTPinView : NSView
@property(nonatomic,strong) NSData *png;
@property(nonatomic,strong) NSImage *image;
@property(nonatomic) ShotPoint base;
@property(nonatomic) float scale;
@property(nonatomic) CGFloat scroll;
@end
static NSMutableSet<NSPanel *> *pins;

@implementation CTPinView
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    [self.image drawInRect:self.bounds];
    [[NSColor colorWithWhite:0 alpha:.25] setStroke];
    NSFrameRect(self.bounds);
}
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:NSCursor.openHandCursor]; }
- (void)closePin:(id)sender {
    (void)sender;
    NSPanel *panel=(NSPanel *)self.window;
    [panel close];
    [pins removeObject:panel];
}
- (void)closeAll:(id)sender {
    (void)sender;
    for (NSPanel *panel in pins.allObjects) [panel close];
    [pins removeAllObjects];
}
- (void)mouseDown:(NSEvent *)event {
    if (event.clickCount==2) { [self closePin:nil]; return; }
    [self.window orderFront:nil];
    [self.window performWindowDragWithEvent:event];
}
- (void)zoomTo:(float)scale at:(NSPoint)p {
    NSRect f=self.window.frame;
    ShotRect r=sh_pin_frame((ShotRect){f.origin.x,f.origin.y,f.size.width,f.size.height},
                            self.base,(ShotPoint){p.x,p.y},scale);
    self.scale=scale;
    [self.window setFrame:frameOf(r) display:YES];
}
- (void)scrollWheel:(NSEvent *)event {
    if (event.momentumPhase!=NSEventPhaseNone) return;
    self.scroll+=event.scrollingDeltaY;
    CGFloat threshold=event.hasPreciseScrollingDeltas ? 16 : 1;
    if (fabs(self.scroll)<threshold) return;
    [self zoomTo:sh_pin_scale(self.scale,self.scroll>0 ? 1:-1)
              at:[self.window convertPointToScreen:event.locationInWindow]];
    self.scroll=0;
}
- (void)resetSize:(id)sender {
    (void)sender;
    NSRect f=self.window.frame;
    [self zoomTo:1 at:NSMakePoint(NSMidX(f),NSMidY(f))];
}
- (void)copyPin:(id)sender {
    (void)sender;
    if (!ct_clip_write_png(self.png.bytes,self.png.length)) NSBeep();
}
- (NSMenu *)menuForEvent:(NSEvent *)event {
    (void)event;
    NSMenu *menu=[[NSMenu alloc] initWithTitle:@"贴图"];
    [menu addItemWithTitle:@"复制图片" action:@selector(copyPin:) keyEquivalent:@""].target=self;
    [menu addItemWithTitle:@"恢复初始大小" action:@selector(resetSize:) keyEquivalent:@""].target=self;
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:@"关闭贴图" action:@selector(closePin:) keyEquivalent:@""].target=self;
    if (pins.count>1)
        [menu addItemWithTitle:@"关闭全部贴图" action:@selector(closeAll:) keyEquivalent:@""].target=self;
    return menu;
}
@end

static BOOL pinShot(NSData *png, Shot *s, NSScreen *screen) {
    NSImage *image=[[NSImage alloc] initWithData:png];
    if (!image || !screen) return NO;
    ShotRect r=sh_display(s);
    NSRect frame=NSMakeRect(NSMinX(screen.frame)+r.x/s->dpi,NSMaxY(screen.frame)-(r.y+r.h)/s->dpi,
                            MAX(1,r.w/s->dpi),MAX(1,r.h/s->dpi));
    NSPanel *panel=[[NSPanel alloc] initWithContentRect:frame
        styleMask:NSWindowStyleMaskBorderless|NSWindowStyleMaskNonactivatingPanel
        backing:NSBackingStoreBuffered defer:NO];
    if (!panel) return NO;
    panel.releasedWhenClosed=NO;
    panel.hidesOnDeactivate=NO;
    panel.level=NSFloatingWindowLevel;
    panel.collectionBehavior=NSWindowCollectionBehaviorCanJoinAllSpaces|NSWindowCollectionBehaviorFullScreenAuxiliary;
    panel.animationBehavior=NSWindowAnimationBehaviorNone;
    panel.hasShadow=YES;
    CTPinView *view=[[CTPinView alloc] initWithFrame:NSMakeRect(0,0,frame.size.width,frame.size.height)];
    view.png=png;
    view.image=image;
    view.scale=1;
    view.base=(ShotPoint){frame.size.width,frame.size.height};
    panel.contentView=view;
    if (!pins) pins=[NSMutableSet set];
    [pins addObject:panel];
    [panel orderFrontRegardless];
    return YES;
}

@interface CTShotWindow : NSPanel
@end
@implementation CTShotWindow
- (BOOL)canBecomeKeyWindow { return YES; }
@end

@interface CTShotView : NSView <NSWindowDelegate, NSTextViewDelegate> {
@public
    Shot *state;
    CGImageRef desktop, picture, mosaic;
    unsigned mosaicRevision;
    NSScreen *monitor;
    NSRunningApplication *previous;
    NSArray<SCWindow *> *targets;
    BOOL waiting, saving;
    NSTextView *editor;
    NSScrollView *editBox;
    NSUndoManager *typingUndo;
}
- (void)prepare;
- (void)present;
- (void)act:(ShotAction)action;
@end
static CTShotView *activeShot;
static CTShotWindow *shotPanel;

@implementation CTShotView
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (void)dealloc {
    CGImageRelease(desktop);
    CGImageRelease(picture);
    CGImageRelease(mosaic);
    free(state);
}
- (void)finish:(BOOL)restore {
    if (activeShot!=self) return;
    NSRunningApplication *target=previous;
    BOOL wasKey=shotPanel.isKeyWindow;
    shotPanel.delegate=nil;
    [shotPanel orderOut:nil];
    [shotPanel close];
    shotPanel=nil;
    activeShot=nil;
    if (!restore || !wasKey || !NSApp.isActive) return;
    if (ct_mac_window().visible) [ct_mac_window() makeKeyAndOrderFront:nil];
    else if (target && !target.terminated && target.processIdentifier!=getpid()) {
        [NSApp yieldActivationToApplication:target];
        [target activateWithOptions:0];
    }
}
- (void)windowDidResignKey:(NSNotification *)note {
    (void)note;
    state->space=0;
    if (!saving) [self finish:NO];
}
- (void)windowDidChangeScreen:(NSNotification *)note {
    (void)note;
    if (shotPanel.screen && shotPanel.screen!=monitor) [self finish:NO];
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    if (!desktop && !picture) return;
    CGContextRef ctx=NSGraphicsContext.currentContext.CGContext;
    CGContextSaveGState(ctx);
    CGContextScaleCTM(ctx,1/state->dpi,1/state->dpi);
    CGContextSetRGBFillColor(ctx,.075,.09,.115,1);
    CGContextFillRect(ctx,CGRectMake(0,0,state->width,state->height));
    unsigned end=sh_mosaic_end(state);
    if (mosaicRevision!=state->mosaic_revision) {
        CGImageRelease(mosaic);
        mosaic=NULL;
        mosaicRevision=state->mosaic_revision;
    }
    if (end && !mosaic) mosaic=shotImage(state,picture ?: desktop,end);
    if (!end || !picture) {
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx,state->ox,state->oy+state->ih*state->zoom);
        CGContextScaleCTM(ctx,state->zoom,-state->zoom);
        CGContextDrawImage(ctx,CGRectMake(0,0,state->iw,state->ih),picture ?: desktop);
        CGContextRestoreGState(ctx);
    }
    ShCanvas canvas={ctx};
    if (end) {
        ShotRect r=sh_display(state);
        if (mosaic) {
            CGContextSaveGState(ctx);
            CGContextTranslateCTM(ctx,r.x,r.y+r.h);
            CGContextScaleCTM(ctx,1,-1);
            CGContextDrawImage(ctx,CGRectMake(0,0,r.w,r.h),mosaic);
            CGContextRestoreGState(ctx);
        } else sh_fill(&canvas,r,0,0xff202020);
    }
    sh_overlay(&canvas,state);
    if (end && !mosaic) sh_preview_error(&canvas,state);
    CGContextRestoreGState(ctx);
}
- (ShotPoint)point:(NSPoint)location {
    NSPoint p=[self convertPoint:location fromView:nil];
    return (ShotPoint){roundf(p.x*state->dpi),roundf(p.y*state->dpi)};
}
- (void)present {
    if (activeShot!=self) return;
    // A nonactivating panel can take keyboard focus even while the previous
    // app is frontmost. Do not wait for an application activation handshake.
    NSWindowStyleMask style=NSWindowStyleMaskBorderless|NSWindowStyleMaskNonactivatingPanel;
    shotPanel=[[CTShotWindow alloc] initWithContentRect:monitor.frame styleMask:style
                                               backing:NSBackingStoreBuffered defer:NO screen:monitor];
    shotPanel.releasedWhenClosed=NO;
    shotPanel.becomesKeyOnlyIfNeeded=NO;
    shotPanel.hidesOnDeactivate=NO;
    shotPanel.opaque=NO;
    shotPanel.backgroundColor=NSColor.clearColor;
    shotPanel.level=NSScreenSaverWindowLevel;
    shotPanel.collectionBehavior=NSWindowCollectionBehaviorCanJoinAllSpaces|NSWindowCollectionBehaviorFullScreenAuxiliary;
    shotPanel.animationBehavior=NSWindowAnimationBehaviorNone;
    shotPanel.hasShadow=NO;
    shotPanel.acceptsMouseMovedEvents=YES;
    [shotPanel setFrame:monitor.frame display:NO];
    shotPanel.contentView=self;
    shotPanel.delegate=self;
    shotPanel.initialFirstResponder=self;
    [shotPanel makeKeyAndOrderFront:nil];
    [shotPanel makeFirstResponder:self];
}
- (void)awaitDesktop {
    // Own Esc before either ScreenCaptureKit callback. The panel stays clear
    // and ignores selection gestures until the first frame is ready.
    waiting=YES;
    [self present];
}
- (void)showDesktop:(CGImageRef)frame {
    if (activeShot!=self) return;
    desktop=CGImageRetain(frame);
    waiting=NO;
    shot_move(state,[self point:shotPanel.mouseLocationOutsideOfEventStream]);
    self.needsDisplay=YES;
}
- (void)capture:(SCContentFilter *)filter window:(BOOL)single {
    SCStreamConfiguration *config=[SCStreamConfiguration new];
    config.showsCursor=NO;
    config.ignoreShadowsSingleWindow=YES;
    config.width=single ? round(filter.contentRect.size.width*filter.pointPixelScale) : state->width;
    config.height=single ? round(filter.contentRect.size.height*filter.pointPixelScale) : state->height;
    if (!shot_valid((int)config.width,(int)config.height)) {
        if (single) { state->notice="窗口尺寸不受支持，请拖动框选"; return; }
        [self finish:NO]; return;
    }
    waiting=YES;
    if (single) state->notice="正在获取窗口…";
    [SCScreenshotManager captureImageWithFilter:filter configuration:config completionHandler:^(CGImageRef image, NSError *error) {
        CGImageRef frame=image ? CGImageRetain(image) : NULL;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (activeShot!=self) { CGImageRelease(frame); return; }
            self->waiting=NO;
            Shot *s=self->state;
            int width=frame ? (int)CGImageGetWidth(frame) : 0, height=frame ? (int)CGImageGetHeight(frame) : 0;
            if (error || !frame || !shot_valid(width,height) || (!single && (width!=s->width || height!=s->height))) {
                CGImageRelease(frame);
                if (single) {
                    s->notice="无法获取此窗口，请重新选择或拖动框选";
                    self.needsDisplay=YES;
                } else {
                    [self finish:NO];
                    ct_mac_notice(@"无法截图，请检查屏幕录制权限或显示器");
                }
                return;
            }
            if (single) {
                self->picture=frame;
                shot_source(s,SH_WINDOW,width,height);
                self.needsDisplay=YES;
            } else {
                [self showDesktop:frame];
                CGImageRelease(frame);
            }
        });
    }];
}
- (void)prepare {
    CGDirectDisplayID display=[monitor.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
    if (!CGPreflightScreenCaptureAccess() && !CGRequestScreenCaptureAccess()) {
        [self finish:NO];
        ct_mac_notice(@"请在系统设置 → 隐私与安全性 → 屏幕与系统录音中允许 cliptools 后重试");
        return;
    }
    [self awaitDesktop];
    [SCShareableContent getShareableContentExcludingDesktopWindows:YES onScreenWindowsOnly:YES
      completionHandler:^(SCShareableContent *content, NSError *error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (activeShot!=self) return;
            SCDisplay *screen=nil;
            for (SCDisplay *item in content.displays) if (item.displayID==display) { screen=item; break; }
            if (!screen || error) {
                [self finish:NO]; ct_mac_notice(@"无法读取屏幕，请检查录屏权限后重试"); return;
            }
            // The Window Server reports front-to-back order in global, top-left points.
            NSArray *list=CFBridgingRelease(CGWindowListCopyWindowInfo(
                kCGWindowListOptionOnScreenOnly|kCGWindowListExcludeDesktopElements,kCGNullWindowID));
            self->targets=content.windows;
            CGRect bounds=CGDisplayBounds(display);
            Shot *s=self->state;
            for (NSDictionary *info in list) {
                if ([info[(__bridge id)kCGWindowLayer] intValue]!=0 || [info[(__bridge id)kCGWindowAlpha] doubleValue]<=0) continue;
                CGRect r;
                if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)info[(__bridge id)kCGWindowBounds],&r)) continue;
                shot_target(s,[info[(__bridge id)kCGWindowNumber] unsignedIntValue],(ShotRect){
                    (r.origin.x-bounds.origin.x)*s->dpi,(r.origin.y-bounds.origin.y)*s->dpi,
                    r.size.width*s->dpi,r.size.height*s->dpi});
            }
            NSArray<SCWindow *> *excluded=@[];
            for (SCWindow *window in content.windows) {
                if (window.windowID==(CGWindowID)shotPanel.windowNumber) { excluded=@[window]; break; }
            }
            SCContentFilter *filter=[[SCContentFilter alloc] initWithDisplay:screen excludingWindows:excluded];
            filter.includeMenuBar=YES;
            [self capture:filter window:NO];
        });
    }];
}
- (NSUndoManager *)undoManagerForTextView:(NSTextView *)view { (void)view; return typingUndo; }
- (void)sizeEditor {
    CGFloat dpi=state->dpi;
    NSLayoutManager *layout=editor.layoutManager;
    [layout ensureLayoutForTextContainer:editor.textContainer];
    NSRect used=[layout usedRectForTextContainer:editor.textContainer];
    ShotRect box=sh_edit_box(state,NSWidth(used)*dpi,NSMaxY(used)*dpi);
    editBox.frame=NSMakeRect(box.x/dpi,box.y/dpi,box.w/dpi,box.h/dpi);
    [editor scrollRangeToVisible:editor.selectedRange];
}
- (void)textDidChange:(NSNotification *)note {
    (void)note;
    if (state->notice) { state->notice=NULL; self.needsDisplay=YES; }
    [self sizeEditor];
}
- (BOOL)textView:(NSTextView *)view shouldChangeTextInRange:(NSRange)range replacementString:(NSString *)value {
    if (value && value.length>range.length && view.string.length-range.length+value.length>SH_TEXT_LIMIT) {
        state->notice="文字过长，请缩短后再确认";
        self.needsDisplay=YES;
        return NO;
    }
    return YES;
}
- (void)editText {
    if (!editor) {
        // Keep the input method's candidate window above the screenshot.
        shotPanel.level=NSFloatingWindowLevel;
        typingUndo=[NSUndoManager new];
        editBox=[[NSScrollView alloc] initWithFrame:NSMakeRect(0,0,96,38)];
        editBox.drawsBackground=NO;
        editBox.contentView.drawsBackground=NO;
        editor=[[NSTextView alloc] initWithFrame:editBox.bounds];
        editor.drawsBackground=NO;
        editor.richText=NO;
        editor.allowsUndo=YES;
        editor.automaticQuoteSubstitutionEnabled=NO;
        editor.automaticDashSubstitutionEnabled=NO;
        editor.automaticSpellingCorrectionEnabled=NO;
        editor.automaticTextReplacementEnabled=NO;
        editor.textContainerInset=NSMakeSize(5,5);
        editor.textContainer.lineFragmentPadding=0;
        editor.horizontallyResizable=YES;
        editor.verticallyResizable=YES;
        editor.maxSize=NSMakeSize(65536,65536);
        editor.textContainer.widthTracksTextView=NO;
        editor.textContainer.containerSize=editor.maxSize;
        editor.delegate=self;
        editBox.documentView=editor;
        [self addSubview:editBox];
    }
    editor.font=[NSFont systemFontOfSize:sh_font(state)/state->dpi];
    editor.textColor=shotColor(sh_color(state));
    editor.insertionPointColor=editor.textColor;
    [self sizeEditor];
    [self.window makeFirstResponder:editor];
}
- (BOOL)finishText:(ShotAction)action {
    if (action!=SH_DISCARD && editor.hasMarkedText)
        return sh_text_error(state,"请先完成输入法选词");
    NSString *value=action==SH_DISCARD ? @"" : editor.string;
    uint16_t buffer[SH_TEXT_LIMIT];
    if (value.length>SH_TEXT_LIMIT) return sh_text_error(state,"文字过长，请缩短后再确认");
    [value getCharacters:buffer range:NSMakeRange(0,value.length)];
    NSSize extent=textExtent(value,[NSFont systemFontOfSize:sh_font(state)]);
    if (!sh_commit_text(state,buffer,value.length,extent.width,extent.height)) return NO;
    editor.delegate=nil;
    [self.window makeFirstResponder:self];
    [editBox removeFromSuperview];
    editBox=nil;
    editor=nil;
    typingUndo=nil;
    shotPanel.level=NSScreenSaverWindowLevel;
    return YES;
}
- (BOOL)textView:(NSTextView *)view doCommandBySelector:(SEL)command {
    if (view.hasMarkedText) return NO;
    if (command==@selector(cancelOperation:)) { [self act:SH_DISCARD]; return YES; }
    if (command==@selector(insertNewline:) || command==@selector(insertLineBreak:) ||
        command==@selector(insertNewlineIgnoringFieldEditor:)) {
        if (NSApp.currentEvent.modifierFlags & NSEventModifierFlagShift)
            [view insertText:@"\n" replacementRange:view.selectedRange];
        else [self act:SH_CONFIRM];
        return YES;
    }
    return NO;
}
- (void)act:(ShotAction)action {
    if (action==SH_CANCEL) { [self finish:YES]; return; }
    if (action==SH_EDIT) [self editText];
    if (state->editing && sh_end_edit(action) && ![self finishText:action]) {
        [self.window makeFirstResponder:editor];
        self.needsDisplay=YES;
        return;
    }
    if (editor && state->drag==SH_IDLE && self.window.firstResponder!=editor)
        [self.window makeFirstResponder:editor];
    if (action==SH_BACK) { CGImageRelease(picture); picture=NULL; }
    if (action==SH_OPEN_WINDOW) {
        SCWindow *found=nil;
        for (SCWindow *w in targets) if (w.windowID==state->candidate) { found=w; break; }
        if (found) [self capture:[[SCContentFilter alloc] initWithDesktopIndependentWindow:found] window:YES];
        else state->notice="无法获取此窗口，请拖动框选";
    }
    if (action==SH_PIN || action==SH_COPY || action==SH_SAVE) {
        CGImageRelease(mosaic);
        mosaic=NULL;
    }
    if (action==SH_PIN) {
        NSData *png=shotPNG(state,picture ?: desktop);
        if (png && pinShot(png,state,monitor)) { [self finish:YES]; return; }
        state->notice="钉住失败，请重试或保存文件";
    }
    if (action==SH_SAVE || action==SH_COPY) {
        NSURL *dest=nil;
        if (action==SH_SAVE) {
            saving=YES;
            NSSavePanel *save=[NSSavePanel savePanel];
            save.allowedContentTypes=@[UTTypePNG];
            save.nameFieldStringValue=@"截图.png";
            NSInteger level=shotPanel.level;
            shotPanel.level=NSNormalWindowLevel;
            if ([save runModal]==NSModalResponseOK) dest=save.URL;
            shotPanel.level=level;
            [shotPanel makeKeyAndOrderFront:nil];
            saving=NO;
            if (!dest) return;
        }
        NSData *png=shotPNG(state,picture ?: desktop);
        if (png && (dest ? [png writeToURL:dest options:NSDataWritingAtomic error:NULL] :
                          ct_clip_write_png(png.bytes,png.length))) {
            [self finish:YES]; return;
        }
        state->notice=dest?"保存失败，请重新选择位置":"复制失败，请重试或保存文件";
    }
    self.needsDisplay=YES;
}
- (void)mouseDown:(NSEvent *)e {
    if (!waiting) {
        ShotAction action=shot_down(state,[self point:e.locationInWindow],e.clickCount==2);
        if (state->drag==SH_MOVE) [NSCursor.closedHandCursor set];
        [self act:action];
    }
}
- (void)mouseDragged:(NSEvent *)e {
    if (!waiting && shot_move(state,[self point:e.locationInWindow])) self.needsDisplay=YES;
}
- (void)updateShotCursor {
    if (waiting || editor) return;
    ShotPoint p=state->mouse;
    NSCursor *cursor=NSCursor.crosshairCursor;
    if (sh_button(state,p) || sh_full_hit(state,p)) cursor=NSCursor.pointingHandCursor;
    else if (sh_edges(state,p)) cursor=(sh_edges(state,p)&3)?NSCursor.resizeLeftRightCursor:NSCursor.resizeUpDownCursor;
    else if (sh_move_cursor(state)) cursor=NSCursor.openHandCursor;
    else if (state->tool==SH_TEXT && sh_in(sh_display(state),p)) cursor=NSCursor.IBeamCursor;
    [cursor set];
}
- (void)mouseMoved:(NSEvent *)e { [self mouseDragged:e]; [self updateShotCursor]; }
- (void)mouseUp:(NSEvent *)e {
    if (!waiting) {
        ShotAction action=shot_up(state,[self point:e.locationInWindow]);
        [self updateShotCursor];
        [self act:action];
    }
}
- (void)rightMouseDown:(NSEvent *)e { (void)e; [self act:waiting ? SH_CANCEL : shot_key(state,27,0)]; }
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:NSCursor.crosshairCursor]; }
- (void)keyDown:(NSEvent *)e {
    if (e.isARepeat) return;
    if (e.keyCode==kVK_Escape) { [self cancelOperation:nil]; return; }
    if (e.keyCode==kVK_Space && !waiting && !editor && state->source==SH_DESKTOP) {
        state->space=1;
        self.needsDisplay=YES;
        if (state->drag==SH_IDLE) [self updateShotCursor];
        return;
    }
    NSString *chars=e.charactersIgnoringModifiers.uppercaseString;
    int key=chars.length==1 ? [chars characterAtIndex:0] : 0;
    if (key==NSEnterCharacter) key=13;
    if (!waiting) [self act:shot_key(state,key,(e.modifierFlags & NSEventModifierFlagCommand)!=0)];
    else if (key==27) [self finish:YES];
}
- (void)keyUp:(NSEvent *)e {
    if (e.keyCode!=kVK_Space) { [super keyUp:e]; return; }
    state->space=0;
    self.needsDisplay=YES;
    if (state->drag==SH_IDLE) [self updateShotCursor];
}
- (void)cancelOperation:(id)sender {
    (void)sender;
    if (!editor && !saving) [self act:waiting ? SH_CANCEL : shot_key(state,27,0)];
}
- (BOOL)performKeyEquivalent:(NSEvent *)e {
    if (!editor && !saving && e.keyCode==kVK_Escape) { [self keyDown:e]; return YES; }
    // This window has no Edit menu. While typing, the editor owns its usual
    // shortcuts, including copy and undo. Only Save commits and exports.
    if (editor && (e.modifierFlags & NSEventModifierFlagCommand)) {
        if (editor.hasMarkedText) return [super performKeyEquivalent:e];
        NSString *key=e.charactersIgnoringModifiers.lowercaseString;
        if ([key isEqualToString:@"a"]) [editor selectAll:nil];
        else if ([key isEqualToString:@"c"]) [editor copy:nil];
        else if ([key isEqualToString:@"x"]) [editor cut:nil];
        else if ([key isEqualToString:@"v"]) [editor pasteAsPlainText:nil];
        else if ([key isEqualToString:@"z"]) {
            if (e.modifierFlags & NSEventModifierFlagShift) [typingUndo redo]; else [typingUndo undo];
        } else if ([key isEqualToString:@"s"]) [self act:SH_SAVE];
        else return [super performKeyEquivalent:e];
        return YES;
    }
    if ((e.modifierFlags & NSEventModifierFlagCommand) &&
        [@[@"c",@"s",@"z"] containsObject:e.charactersIgnoringModifiers.lowercaseString]) {
        [self keyDown:e]; return YES;
    }
    return [super performKeyEquivalent:e];
}
@end

uint32_t ct_shot_active(void) { return activeShot!=nil; }
uint32_t ct_shot_begin(const uint8_t *bytes, uint64_t length) {
    @autoreleasepool {
        if (activeShot) return 1;
        NSScreen *screen=NSScreen.mainScreen;
        NSPoint mouse=NSEvent.mouseLocation;
        for (NSScreen *candidate in NSScreen.screens)
            if (NSPointInRect(mouse,candidate.frame)) { screen=candidate; break; }
        if (!screen) return 0;
        int w=round(screen.frame.size.width*screen.backingScaleFactor);
        int h=round(screen.frame.size.height*screen.backingScaleFactor);
        if (!shot_valid(w,h)) return 0;
        CTShotView *view=[[CTShotView alloc] initWithFrame:NSMakeRect(0,0,screen.frame.size.width,screen.frame.size.height)];
        view->state=calloc(1,sizeof(Shot));
        if (!view->state) return 0;
        shot_init(view->state,w,h,screen.backingScaleFactor);
        view->monitor=screen;
        view->previous=NSWorkspace.sharedWorkspace.frontmostApplication;
        if (length) {
            // Keep the original frame. No encode/decode round trip through a preview.
            view->picture=ct_mac_create_image([NSData dataWithBytes:bytes length:length]);
            if (!view->picture) return 0;
            int iw=(int)CGImageGetWidth(view->picture), ih=(int)CGImageGetHeight(view->picture);
            if (!shot_valid(iw,ih)) return 0;
            shot_source(view->state,SH_HISTORY,iw,ih);
        }
        activeShot=view;
        if (length) [view present]; else [view prepare];
        return 1;
    }
}

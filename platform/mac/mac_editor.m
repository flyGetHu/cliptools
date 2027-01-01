// Blood owns document contents and layout. AppKit owns selection, composition,
// undo history and scrolling. All entry points run on the main thread.
#import "mac_common.h"
#import "../editor_palette.h"
#import <Carbon/Carbon.h>
#import <QuartzCore/CALayer.h>

typedef NS_ENUM(uint32_t, CTEditorSlot) {
    CTSource, CTPreview, CTSecret, CTBody, CTDiff, CTVisit, CTSlotCount
};

static NSScrollView *containers[CTSlotCount];
static BOOL darkMode, reading;
static NSData *removedLines;

static NSString *lineFeeds(NSString *s) {
    if (![s containsString:@"\r"]) return s;
    return [[s stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n"]
               stringByReplacingOccurrencesOfString:@"\r" withString:@"\n"];
}

static const CTEditorPalette *palette(void) {
    return darkMode ? &editor_dark : &editor_light;
}

static NSColor *ink(uint32_t rgb) {
    return [NSColor colorWithSRGBRed:(rgb >> 16) / 255.0 green:((rgb >> 8) & 255) / 255.0
                                blue:(rgb & 255) / 255.0 alpha:1];
}

static NSFont *mono(CGFloat size) {
    return [NSFont fontWithName:@"JetBrainsMono-Regular" size:size]
        ?: [NSFont monospacedSystemFontOfSize:size weight:NSFontWeightRegular];
}

@interface CTSecretField : NSSecureTextField <NSTextFieldDelegate>
@property BOOL dirty;
@end

@implementation CTSecretField
- (void)controlTextDidChange:(NSNotification *)notification {
    self.dirty = YES;
}
@end

static CTSecretField *secret;

@interface CTDocument : NSTextView <NSTextViewDelegate, NSLayoutManagerDelegate>
@property CTEditorSlot slot;
@property BOOL dirty;
@property BOOL updating;
@property NSRange folded;
@property NSRange foldSuffix;
@property NSRange errorRange;
@property NSUInteger errorLine;
@property (strong) NSUndoManager *history;
@property (strong) NSMutableIndexSet *lineStarts;
- (void)configureLayout;
- (void)applyTheme;
- (void)highlight;
- (void)toggleFold:(NSUInteger)open;
- (void)unfold;
- (void)setDiagnostic:(NSString *)message;
@end

static CTDocument *document(uint32_t index) {
    return index < CTSlotCount ? (CTDocument *)containers[index].documentView : nil;
}

// An opening brace at the end of a line is foldable. A bracket embedded in a
// quoted JSON string never participates in matching.
static NSUInteger foldOpener(NSString *text, NSUInteger lineStart) {
    if (text.length >= 262144 || lineStart >= text.length) return NSNotFound;
    NSUInteger end;
    [text getLineStart:NULL end:NULL contentsEnd:&end forRange:NSMakeRange(lineStart, 0)];
    if (end == text.length) return NSNotFound;
    while (end > lineStart && [[NSCharacterSet whitespaceCharacterSet] characterIsMember:[text characterAtIndex:end - 1]]) --end;
    if (end == lineStart) return NSNotFound;
    unichar last = [text characterAtIndex:end - 1];
    if (last != '{' && last != '[') return NSNotFound;
    BOOL quoted = NO;
    for (NSUInteger i = lineStart; i < end - 1; i++) {
        unichar c = [text characterAtIndex:i];
        if (quoted && c == '\\') i++;
        else if (c == '"') quoted = !quoted;
    }
    return quoted ? NSNotFound : end - 1;
}

static NSUInteger closingBracket(NSString *text, NSUInteger open) {
    NSUInteger depth = 1;
    BOOL quoted = NO;
    for (NSUInteger i = open + 1; i < text.length; i++) {
        unichar c = [text characterAtIndex:i];
        if (quoted && c == '\\') i++;
        else if (c == '"') quoted = !quoted;
        else if (!quoted && (c == '{' || c == '[')) depth++;
        else if (!quoted && (c == '}' || c == ']') && --depth == 0) return i;
    }
    return NSNotFound;
}

@interface CTGutter : NSRulerView
@end

@implementation CTGutter
- (void)eachVisibleRow:(void (^)(NSUInteger, NSUInteger, NSRect))visit {
    CTDocument *text = self.scrollView.documentView;
    NSLayoutManager *layout = text.layoutManager;
    NSRect visible = text.visibleRect;
    NSPoint origin = text.textContainerOrigin;
    NSRange range = [layout glyphRangeForBoundingRect:NSOffsetRect(visible, -origin.x, -origin.y)
                                      inTextContainer:text.textContainer];
    NSUInteger previous = NSNotFound;
    for (NSUInteger glyph = range.location; glyph < NSMaxRange(range);) {
        NSRange fragment;
        NSRect r = [layout lineFragmentRectForGlyphAtIndex:glyph effectiveRange:&fragment];
        if (NSMaxRange(fragment) <= glyph) break;
        glyph = NSMaxRange(fragment);
        NSUInteger first = [layout characterIndexForGlyphAtIndex:fragment.location];
        NSUInteger start = [text.lineStarts indexLessThanOrEqualToIndex:first];
        if (start == NSNotFound || previous == start || NSLocationInRange(start, text.folded)) continue;
        previous = start;
        NSUInteger row = [text.lineStarts countOfIndexesInRange:NSMakeRange(0, start + 1)];
        NSRect box = [self convertRect:NSOffsetRect(r, origin.x, origin.y) fromView:text];
        visit(row, start, box);
    }
    if (layout.extraLineFragmentTextContainer && [text.lineStarts containsIndex:text.string.length]) {
        NSRect r = NSOffsetRect(layout.extraLineFragmentRect, origin.x, origin.y);
        if (NSIntersectsRect(r, visible)) visit(text.lineStarts.count, text.string.length, [self convertRect:r fromView:text]);
    }
}

- (void)drawRect:(NSRect)rect {
    CTDocument *text = self.scrollView.documentView;
    [ink(palette()->gutter) setFill];
    NSRectFill(rect);
    [ink(palette()->divider) setFill];
    NSRectFill(NSMakeRect(NSWidth(self.bounds) - 1, NSMinY(rect), 1, NSHeight(rect)));
    NSFont *font = mono(12);
    NSColor *error = ink(palette()->error);
    NSColor *normal = ink(palette()->muted);
    NSColor *accent = ink(palette()->accent);
    [self eachVisibleRow:^(NSUInteger row, NSUInteger start, NSRect r) {
        BOOL deleted = text.slot == CTPreview && row <= removedLines.length &&
                       ((const uint8_t *)removedLines.bytes)[row - 1] != 0;
        BOOL marked = deleted || row == text.errorLine;
        if (marked) {
            [error setFill];
            NSRectFill(NSMakeRect(0, NSMinY(r), 3, r.size.height));
        }
        NSDictionary *attrs = @{NSFontAttributeName:font, NSForegroundColorAttributeName:marked ? error : normal};
        NSString *label = @(row).stringValue;
        NSSize size = [label sizeWithAttributes:attrs];
        CGFloat y = round(NSMidY(r) - size.height / 2);
        [label drawAtPoint:NSMakePoint(NSWidth(self.bounds) - 19 - size.width, y) withAttributes:attrs];
        NSUInteger open = foldOpener(text.string, start);
        if (open != NSNotFound) {
            NSString *sign = text.folded.length && open + 1 == text.folded.location ? @"+" : @"−";
            [sign drawAtPoint:NSMakePoint(NSWidth(self.bounds) - 13, y)
               withAttributes:@{NSFontAttributeName:font, NSForegroundColorAttributeName:accent}];
        }
    }];
}

- (void)mouseDown:(NSEvent *)event {
    CTDocument *text = self.scrollView.documentView;
    if (text.hasMarkedText) return;
    CGFloat y = [self convertPoint:event.locationInWindow fromView:nil].y;
    __block NSUInteger open = NSNotFound;
    [self eachVisibleRow:^(NSUInteger row, NSUInteger start, NSRect r) {
        (void)row;
        if (y >= NSMinY(r) && y < NSMaxY(r)) open = foldOpener(text.string, start);
    }];
    if (open != NSNotFound) {
        [text toggleFold:open];
        [self.window makeFirstResponder:text];
    }
}

- (void)scrollWheel:(NSEvent *)event {
    [self.scrollView scrollWheel:event];
}
@end

static BOOL jsonAssist;
void ct_editor_json(uint32_t enabled) { jsonAssist = enabled != 0; }

@implementation CTDocument
- (void)keyDown:(NSEvent *)event {
    if (jsonAssist && self.slot == CTBody && !self.hasMarkedText && !self.selectedRange.length &&
        !(event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl))) {
        NSString *key = event.characters;
        if ([key isEqualToString:@"{"] || [key isEqualToString:@"["]) {
            NSRange range = self.selectedRange;
            [self insertText:[key isEqualToString:@"{"] ? @"{}" : @"[]" replacementRange:range];
            if (range.location < self.string.length) self.selectedRange = NSMakeRange(range.location + 1, 0);
            return;
        }
    }
    [super keyDown:event];
}

- (NSUndoManager *)undoManager {
    if (!_history) _history = [NSUndoManager new];
    return _history;
}

- (void)configureLayout {
    BOOL wrap = self.slot == CTPreview && reading;
    NSScrollView *scroll = self.enclosingScrollView;
    scroll.rulersVisible = !wrap;
    scroll.hasHorizontalScroller = !wrap;
    self.horizontallyResizable = !wrap;
    self.textContainer.widthTracksTextView = wrap;
    self.textContainer.containerSize = NSMakeSize(wrap ? scroll.contentSize.width : CGFLOAT_MAX, CGFLOAT_MAX);
    self.autoresizingMask = NSViewWidthSizable;
    self.font = wrap ? [NSFont systemFontOfSize:16] : mono(14);
    [self setFrameSize:scroll.contentSize];
    [self sizeToFit];
}

- (void)applyTheme {
    self.enclosingScrollView.appearance = [NSAppearance appearanceNamed:darkMode ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    self.backgroundColor = ink(palette()->surface);
    self.enclosingScrollView.backgroundColor = self.backgroundColor;
    self.enclosingScrollView.verticalRulerView.needsDisplay = YES;
    self.insertionPointColor = ink(palette()->accent);
    self.textColor = ink(palette()->text);
    [self highlight];
}

- (void)refreshLines {
    self.lineStarts = [NSMutableIndexSet indexSetWithIndex:0];
    if (self.slot == CTPreview && reading) return;
    NSString *s = self.string;
    NSUInteger at = 0;
    while (at < s.length) {
        NSUInteger end;
        [s getLineStart:NULL end:&at contentsEnd:&end forRange:NSMakeRange(at, 0)];
        if (end < at) [self.lineStarts addIndex:at];
    }
    [self.enclosingScrollView.verticalRulerView setNeedsDisplay:YES];
}

- (void)textDidChange:(NSNotification *)notification {
    if (self.updating) return;
    self.dirty = YES;
    [self refreshLines];
}

- (BOOL)textView:(NSTextView *)text shouldChangeTextInRange:(NSRange)range replacementString:(NSString *)replacement {
    [self unfold];
    return YES;
}

- (void)insertNewline:(id)sender {
    if ((self.slot == CTBody && !jsonAssist) || !self.editable) {
        [super insertNewline:sender];
        return;
    }
    NSUInteger pos = self.selectedRange.location;
    NSString *s = self.string;
    NSUInteger start;
    [s getLineStart:&start end:NULL contentsEnd:NULL forRange:NSMakeRange(pos, 0)];
    NSCharacterSet *spaces = NSCharacterSet.whitespaceCharacterSet;
    NSUInteger end = start;
    while (end < pos && [spaces characterIsMember:[s characterAtIndex:end]]) end++;
    while (pos > end && [spaces characterIsMember:[s characterAtIndex:pos - 1]]) pos--;
    unichar before = pos > end ? [s characterAtIndex:pos - 1] : 0;
    NSString *line = [@"\n" stringByAppendingString:[s substringWithRange:NSMakeRange(start, end - start)]];
    if (before == '{' || before == '[') line = [line stringByAppendingString:@"    "];
    [self insertText:line replacementRange:self.selectedRange];
}

- (void)insertTab:(id)sender {
    if (self.editable) [self insertText:self.slot == CTBody ? @"\t" : @"  " replacementRange:self.selectedRange];
    else [super insertTab:sender];
}

// Fold at layout time. The complete text remains available to copy, search,
// save, undo and the Blood dirty/read protocol.
- (NSUInteger)layoutManager:(NSLayoutManager *)layout shouldGenerateGlyphs:(const CGGlyph *)glyphs
                 properties:(const NSGlyphProperty *)properties characterIndexes:(const NSUInteger *)indexes
                       font:(NSFont *)font forGlyphRange:(NSRange)range {
    if (!self.folded.length || !range.length || indexes[0] >= NSMaxRange(self.folded) ||
        indexes[range.length - 1] < self.folded.location) return 0;
    NSMutableData *buffer = [NSMutableData dataWithBytes:properties length:range.length * sizeof(NSGlyphProperty)];
    NSGlyphProperty *next = buffer.mutableBytes;
    for (NSUInteger i = 0; i < range.length; i++) {
        if (NSLocationInRange(indexes[i], self.folded)) next[i] = NSGlyphPropertyNull;
    }
    [layout setGlyphs:glyphs properties:next characterIndexes:indexes font:font forGlyphRange:range];
    return range.length;
}

- (void)changeFold:(NSRange)range {
    NSRange old = self.folded;
    self.folded = range;
    NSRange changed = old.length && range.length ? NSUnionRange(old, range) : (old.length ? old : range);
    [self.layoutManager invalidateGlyphsForCharacterRange:changed changeInLength:0 actualCharacterRange:NULL];
    [self.layoutManager invalidateLayoutForCharacterRange:changed actualCharacterRange:NULL];
    [self.enclosingScrollView.verticalRulerView setNeedsDisplay:YES];
    [self setNeedsDisplay:YES];
}

- (void)unfold {
    if (self.folded.length) [self changeFold:NSMakeRange(0, 0)];
}

- (void)toggleFold:(NSUInteger)open {
    if (self.folded.length && self.folded.location == open + 1) {
        [self unfold];
        return;
    }
    NSUInteger close = closingBracket(self.string, open);
    if (close == NSNotFound) return;
    self.selectedRange = NSMakeRange(open, 0);
    // TextKit omits the first glyph after a null span at a paragraph
    // boundary. Paint the closing line's suffix with the marker, including
    // adjacent punctuation such as "]}," in partially formatted documents.
    NSUInteger end;
    [self.string getLineStart:NULL end:NULL contentsEnd:&end forRange:NSMakeRange(close, 0)];
    self.foldSuffix = NSMakeRange(close, end - close);
    [self changeFold:NSMakeRange(open + 1, end - open - 1)];
}

- (void)drawRect:(NSRect)dirty {
    [super drawRect:dirty];
    if (!self.folded.length) return;
    NSLayoutManager *layout = self.layoutManager;
    NSUInteger open = self.folded.location - 1;
    NSRange glyph = [layout glyphRangeForCharacterRange:NSMakeRange(open, 1) actualCharacterRange:NULL];
    NSRect r = [layout boundingRectForGlyphRange:glyph inTextContainer:self.textContainer];
    NSPoint origin = self.textContainerOrigin;
    NSString *suffix = [self.string substringWithRange:self.foldSuffix];
    NSUInteger lines = [self.lineStarts countOfIndexesInRange:self.folded];
    NSString *label = [NSString stringWithFormat:@" … %@   已折叠 %lu 行", suffix, (unsigned long)lines];
    [label drawAtPoint:NSMakePoint(origin.x + NSMaxX(r), origin.y + NSMinY(r))
        withAttributes:@{NSFontAttributeName:self.font, NSForegroundColorAttributeName:ink(palette()->accent)}];
}

- (void)highlight {
    if (self.hasMarkedText) return;
    NSString *s = self.string;
    NSLayoutManager *layout = self.layoutManager;
    NSRange all = NSMakeRange(0, s.length);
    [layout removeTemporaryAttribute:NSForegroundColorAttributeName forCharacterRange:all];
    if ((self.slot == CTPreview && reading) || s.length > 16384) return;
    NSColor *key = ink(palette()->key);
    NSColor *string = ink(palette()->string);
    NSColor *number = ink(palette()->number);
    NSColor *word = ink(palette()->literal);
    NSCharacterSet *digits = [NSCharacterSet characterSetWithCharactersInString:@"0123456789.eE+-"];
    NSCharacterSet *letters = [NSCharacterSet characterSetWithCharactersInString:@"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"];
    NSUInteger tokens = 0;
    for (NSUInteger pos = 0; pos < s.length && tokens < 512;) {
        NSUInteger start = pos;
        unichar c = [s characterAtIndex:pos++];
        NSColor *color;
        if (c == '"') {
            while (pos < s.length) {
                unichar next = [s characterAtIndex:pos++];
                if (next == '\\' && pos < s.length) pos++;
                else if (next == '"') break;
            }
            NSUInteger after = pos;
            while (after < s.length && [NSCharacterSet.whitespaceAndNewlineCharacterSet characterIsMember:[s characterAtIndex:after]]) after++;
            color = after < s.length && [s characterAtIndex:after] == ':' ? key : string;
        } else if ((c >= '0' && c <= '9') || c == '-') {
            while (pos < s.length && [digits characterIsMember:[s characterAtIndex:pos]]) pos++;
            color = number;
        } else if ([letters characterIsMember:c]) {
            while (pos < s.length && [letters characterIsMember:[s characterAtIndex:pos]]) pos++;
            color = word;
        } else continue;
        [layout addTemporaryAttribute:NSForegroundColorAttributeName value:color forCharacterRange:NSMakeRange(start, pos - start)];
        tokens++;
    }
}

- (void)setDiagnostic:(NSString *)message {
    NSLayoutManager *layout = self.layoutManager;
    NSRange all = NSMakeRange(0, self.string.length);
    [layout removeTemporaryAttribute:NSUnderlineStyleAttributeName forCharacterRange:all];
    [layout removeTemporaryAttribute:NSUnderlineColorAttributeName forCharacterRange:all];
    self.errorLine = 0;
    self.errorRange = NSMakeRange(0, 0);
    [self.enclosingScrollView.verticalRulerView setNeedsDisplay:YES];
    NSScanner *scan = [NSScanner scannerWithString:message];
    NSInteger row, col;
    if (![scan scanString:@"第" intoString:NULL] || ![scan scanInteger:&row] ||
        ![scan scanString:@"行，第" intoString:NULL] || ![scan scanInteger:&col] ||
        ![scan scanString:@"列" intoString:NULL] || row < 1 || col < 1 || (NSUInteger)row > self.lineStarts.count) return;
    [self unfold];
    NSString *s = self.string;
    NSUInteger at = 0;
    for (NSInteger i = 1; i < row; i++) at = [self.lineStarts indexGreaterThanIndex:at];
    if (at == NSNotFound) return;
    // json.line_col reports Unicode scalars; Cocoa selections count UTF-16.
    while (--col > 0 && at < s.length && [s characterAtIndex:at] != '\n') {
        if (CFStringIsSurrogateHighCharacter([s characterAtIndex:at])) at++;
        at++;
    }
    self.errorLine = row;
    if (!s.length) return;
    self.errorRange = [s rangeOfComposedCharacterSequenceAtIndex:MIN(at, s.length - 1)];
    [layout addTemporaryAttributes:@{NSUnderlineStyleAttributeName:@(NSUnderlineStyleThick | NSUnderlinePatternDot),
                                     NSUnderlineColorAttributeName:ink(palette()->error)}
                forCharacterRange:self.errorRange];
    // Validation runs on each edit. Locate the error without moving the caret.
    if (self.window.firstResponder != self) [self scrollRangeToVisible:self.errorRange];
}
@end

static BOOL editorCommand(NSEvent *event) {
    NSEventModifierFlags mods = event.modifierFlags &
        (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagShift);
    if (!mods) return event.keyCode == kVK_Escape || event.keyCode == kVK_F1;
    if (event.keyCode == kVK_Tab) return (mods & ~NSEventModifierFlagShift) == NSEventModifierFlagControl;
    if (mods & (NSEventModifierFlagOption | NSEventModifierFlagControl)) return NO;
    if (!(mods & NSEventModifierFlagCommand)) return NO;
    NSString *key = event.charactersIgnoringModifiers.lowercaseString;
    if (mods & NSEventModifierFlagShift) return key.length == 1 && [@"chmefd" containsString:key];
    return event.keyCode == kVK_Return || event.keyCode == kVK_ANSI_KeypadEnter ||
           (key.length == 1 && [@"123,nwpfs" containsString:key]);
}

// Forwarding Cmd+W temporarily moves focus to the canvas. Remember the
// source for one close request so cancelling can return to the same caret.
static BOOL closeFromBody;
static CTEditorSlot resumeSource = CTSlotCount;

uint32_t ct_editor_take_body_close(void) {
    BOOL pending = closeFromBody;
    closeFromBody = NO;
    return pending;
}

// The Blood loop sends events for native responders through NSApp. Return
// application commands to its event queue once the Metal view owns focus.
static void installEditorKeys(void) {
    static id monitor;
    if (monitor) return;
    monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent *(NSEvent *event) {
        if (event.window != ct_mac_window()) return event;
        NSResponder *responder = event.window.firstResponder;
        BOOL field = responder && responder == secret.currentEditor;
        if (!field && ![responder isKindOfClass:CTDocument.class]) return event;
        NSTextView *text = (NSTextView *)responder;
        if (text.hasMarkedText) return event;
        if (editorCommand(event)) {
            ct_mac_focus_ui();
            if (event.window.firstResponder == responder) return event;
            NSString *key = event.charactersIgnoringModifiers.lowercaseString;
            closeFromBody = responder == document(CTBody) && [key isEqualToString:@"w"];
            // Formatting and copying the result leave the JSON editor in place.
            BOOL resume = (responder == document(CTSource) || responder == document(CTVisit)) &&
                (event.keyCode == kVK_Return || event.keyCode == kVK_ANSI_KeypadEnter ||
                 ([key isEqualToString:@"c"] && (event.modifierFlags & NSEventModifierFlagShift)));
            resumeSource = resume ? ((CTDocument *)responder).slot : CTSlotCount;
            [NSApp postEvent:event atStart:YES];
            return nil;
        }
        // The panel has no standard Edit menu to supply these equivalents.
        NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
        if (mods != NSEventModifierFlagCommand && mods != (NSEventModifierFlagCommand | NSEventModifierFlagShift)) return event;
        NSString *key = event.charactersIgnoringModifiers.lowercaseString;
        if ([key isEqualToString:@"z"] || [key isEqualToString:@"y"]) {
            if (field) return event;
            [(CTDocument *)text unfold];
            if ((mods & NSEventModifierFlagShift) || [key isEqualToString:@"y"]) [text.undoManager redo];
            else [text.undoManager undo];
        } else if (mods & NSEventModifierFlagShift) return event;
        else if ([key isEqualToString:@"a"]) [text selectAll:nil];
        else if ([key isEqualToString:@"c"] && !field) [text copy:nil];
        else if ([key isEqualToString:@"x"] && !field && text.editable) [text cut:nil];
        else if ([key isEqualToString:@"v"] && text.editable) [text pasteAsPlainText:nil];
        else return event;
        return nil;
    }];
}

static NSScrollView *newContainer(CTEditorSlot slot, NSRect frame) {
    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:frame];
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.borderType = NSNoBorder;
    scroll.wantsLayer = YES;
    scroll.layer.cornerRadius = 9;
    scroll.layer.masksToBounds = YES;
    CTDocument *text = [[CTDocument alloc] initWithFrame:NSMakeRect(0, 0, NSWidth(frame), NSHeight(frame))];
    text.slot = slot;
    text.delegate = text;
    text.layoutManager.delegate = text;
    text.richText = NO;
    text.importsGraphics = NO;
    text.editable = slot != CTPreview;
    text.selectable = YES;
    text.allowsUndo = text.editable;
    text.automaticQuoteSubstitutionEnabled = NO;
    text.automaticDashSubstitutionEnabled = NO;
    text.automaticTextReplacementEnabled = NO;
    text.automaticSpellingCorrectionEnabled = NO;
    text.automaticLinkDetectionEnabled = NO;
    text.continuousSpellCheckingEnabled = NO;
    text.grammarCheckingEnabled = NO;
    text.smartInsertDeleteEnabled = NO;
    text.textContainerInset = NSMakeSize(6, 8);
    text.verticallyResizable = YES;
    text.minSize = NSMakeSize(0, 0);
    text.maxSize = NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);
    scroll.documentView = text;
    CTGutter *gutter = [[CTGutter alloc] initWithScrollView:scroll orientation:NSVerticalRuler];
    // A dirty rect can span the whole scroll view. Never paint over the text.
    gutter.clipsToBounds = YES;
    gutter.clientView = text;
    gutter.ruleThickness = 58;
    gutter.reservedThicknessForMarkers = 0;
    scroll.hasVerticalRuler = YES;
    scroll.hasHorizontalRuler = NO;
    scroll.verticalRulerView = gutter;
    [text configureLayout];
    [text refreshLines];
    [text applyTheme];
    return scroll;
}

static void applySecretTheme(void) {
    secret.appearance = [NSAppearance appearanceNamed:darkMode ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    secret.textColor = ink(palette()->text);
    secret.backgroundColor = ink(palette()->surface);
}

void ct_editor_theme(uint32_t dark) {
    @autoreleasepool {
        darkMode = dark != 0;
        for (uint32_t i = 0; i < CTSlotCount; i++) [document(i) applyTheme];
        applySecretTheme();
    }
}

void ct_editor_reading(uint32_t enabled) {
    @autoreleasepool {
        reading = enabled != 0;
        CTDocument *preview = document(CTPreview);
        [preview unfold];
        [preview configureLayout];
        [preview refreshLines];
        [preview highlight];
    }
}

uint32_t ct_editor_detached(void) { return 0; }

uint32_t ct_editor_show(uint32_t index, float x, float y, float w, float h, uint32_t focus) {
    @autoreleasepool {
        if (index >= CTSlotCount || !isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h) || w <= 0 || h <= 0) return 0;
        NSWindow *window = ct_mac_window();
        NSView *root = window.contentView;
        if (!root) return 0;
        installEditorKeys();
        NSRect frame = NSMakeRect(x, root.flipped ? y : NSHeight(root.bounds) - y - h, w, h);
        NSView *view;
        NSResponder *target;
        if (index == CTSecret) {
            if (!secret) {
                secret = [[CTSecretField alloc] initWithFrame:frame];
                secret.delegate = secret;
                secret.bezeled = NO;
                secret.drawsBackground = YES;
                secret.font = [NSFont systemFontOfSize:14];
                secret.focusRingType = NSFocusRingTypeNone;
                applySecretTheme();
            }
            view = secret;
            target = secret;
        } else {
            if (!containers[index]) containers[index] = newContainer(index, frame);
            view = containers[index];
            target = document(index);
        }
        if (view.superview != root) [root addSubview:view positioned:NSWindowAbove relativeTo:nil];
        if (!NSEqualRects(view.frame, frame)) view.frame = frame;
        if (view.hidden) view.hidden = NO;
        if (index == resumeSource) {
            focus = YES;
            resumeSource = CTSlotCount;
        }
        if (focus && window.firstResponder != target && !(index == CTSecret && secret.currentEditor)) {
            [window makeFirstResponder:target];
        }
        return 1;
    }
}

void ct_editor_hide(uint32_t index) {
    @autoreleasepool {
        if (index == CTBody) closeFromBody = NO;
        if (index == resumeSource) resumeSource = CTSlotCount;
        if (index >= CTSlotCount) return;
        NSView *view = index == CTSecret ? (NSView *)secret : containers[index];
        if (!view || view.hidden) return;
        NSResponder *target = index == CTSecret ? secret.currentEditor : document(index);
        if (target && view.window.firstResponder == target) ct_mac_focus_ui();
        view.hidden = YES;
    }
}

// The window host already dispatches these editors on its own event loop.
void ct_editor_pump(void) {}

uint32_t ct_editor_dirty(uint32_t index) {
    if (index == CTSecret) return secret.dirty && ![(NSTextView *)secret.currentEditor hasMarkedText];
    CTDocument *text = document(index);
    return text.dirty && !text.hasMarkedText;
}

uint64_t ct_editor_read(uint32_t index, uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        if (index >= CTSlotCount) return 0;
        CTDocument *text = document(index);
        NSString *value = index == CTSecret ? (secret.currentEditor.string ?: secret.stringValue) : text.string;
        if (index != CTSecret && index != CTPreview) value = lineFeeds(value);
        NSUInteger length = [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        // The first call only measures. An empty edit has no second call.
        if (length > cap || (length && !out)) return length;
        if (length && ![value getBytes:out maxLength:cap usedLength:NULL encoding:NSUTF8StringEncoding options:0
                                  range:NSMakeRange(0, value.length) remainingRange:NULL]) return 0;
        if (index == CTSecret) secret.dirty = NO;
        else {
            text.dirty = NO;
            [text highlight];
        }
        return length;
    }
}

void ct_editor_set(uint32_t index, uint32_t reset, const uint8_t *data, uint64_t len) {
    @autoreleasepool {
        if (index >= CTSlotCount || ct_editor_dirty(index)) return;
        NSString *value = ct_string(data, len);
        if (!value) return;
        if (index == CTSecret) {
            if ([(NSTextView *)secret.currentEditor hasMarkedText]) return;
            secret.stringValue = value;
            return;
        }
        CTDocument *text = document(index);
        if (!text || text.hasMarkedText) return;
        [text unfold];
        text.updating = YES;
        if (index != CTPreview) value = lineFeeds(value);
        if (reset || !text.editable) {
            text.string = value;
            [text.undoManager removeAllActions];
        } else {
            [text breakUndoCoalescing];
            [text insertText:value replacementRange:NSMakeRange(0, text.string.length)];
            [text breakUndoCoalescing];
        }
        text.selectedRange = NSMakeRange(0, 0);
        [text scrollRangeToVisible:text.selectedRange];
        [text refreshLines];
        [text setDiagnostic:@""];
        [text highlight];
        text.updating = NO;
    }
}

void ct_editor_diff_marks(const uint8_t *lines, uint64_t len) {
    @autoreleasepool {
        if ((len && !lines) || len > NSIntegerMax) return;
        if (removedLines.length == len && (!len || !memcmp(removedLines.bytes, lines, len))) return;
        removedLines = len ? [NSData dataWithBytes:lines length:len] : nil;
        [containers[CTPreview].verticalRulerView setNeedsDisplay:YES];
    }
}

void ct_editor_reveal(uint32_t index, const uint8_t *prefix, uint64_t len) {
    @autoreleasepool {
        if (index != CTPreview && index != CTDiff) return;
        CTDocument *text = document(index);
        NSString *s = ct_string(prefix, len);
        if (!s || !text || text.hasMarkedText) return;
        NSUInteger offset = index == CTPreview ? s.length : lineFeeds(s).length;
        if (offset > text.string.length) return;
        [text unfold];
        text.selectedRange = NSMakeRange(offset, 0);
        [text scrollRangeToVisible:text.selectedRange];
    }
}

// Position tokens stay in memory and use platform-local character offsets.
uint64_t ct_editor_position(uint32_t index, uint32_t restore, uint64_t value) {
    if (index != CTPreview && index != CTBody) return 0;
    CTDocument *text = document(index);
    if (!text || text.hasMarkedText) return value;
    if (restore) {
        text.selectedRange = NSMakeRange(MIN((NSUInteger)(uint32_t)value, text.string.length), 0);
        [text scrollPoint:NSMakePoint(0, value >> 32)];
        return value;
    }
    CGFloat y = text.enclosingScrollView.contentView.bounds.origin.y;
    return ((uint64_t)MAX(y, 0) << 32) | (uint32_t)text.selectedRange.location;
}

static uint32_t find_direction(uint32_t index, const uint8_t *data, uint64_t len, int backwards) {
    @autoreleasepool {
        if (index != CTSource && index != CTVisit && index != CTPreview && index != CTBody) return 0;
        CTDocument *text = document(index);
        NSString *query = ct_string(data, len);
        if (!text || text.hasMarkedText || !query.length) return 0;
        [text unfold];
        NSUInteger from = backwards ? text.selectedRange.location : NSMaxRange(text.selectedRange);
        NSStringCompareOptions flags = NSCaseInsensitiveSearch | (backwards ? NSBackwardsSearch : 0);
        NSString *s = text.string;
        NSRange hit = [s rangeOfString:query options:flags range:(backwards ? NSMakeRange(0, from) : NSMakeRange(from, s.length - from))];
        if (hit.location == NSNotFound) hit = [s rangeOfString:query options:flags];
        if (hit.location == NSNotFound) return 0;
        text.selectedRange = hit;
        [text scrollRangeToVisible:hit];
        return 1;
    }
}
uint32_t ct_editor_find(uint32_t index, const uint8_t *data, uint64_t len) {
    return find_direction(index, data, len, 0);
}
uint32_t ct_editor_previous(uint32_t index, const uint8_t *data, uint64_t len) {
    return find_direction(index, data, len, 1);
}


void ct_editor_error(uint32_t index, const uint8_t *data, uint64_t len) {
    @autoreleasepool {
        if (index != CTSource && index != CTVisit && index != CTBody && index != CTDiff) return;
        CTDocument *text = document(index);
        NSString *message = ct_string(data, len);
        if (text && message && !text.hasMarkedText) [text setDiagnostic:message];
    }
}

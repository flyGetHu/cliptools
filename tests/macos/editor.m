// clang -fobjc-arc -mmacosx-version-min=15.0 -framework AppKit tests/macos/editor.m -o build/editor-test
// Hidden native window, synthetic text only. Does not access the pasteboard.
#import "../../platform/mac/mac_editor.m"
#include <assert.h>

static NSWindow *panel;
NSWindow *ct_mac_window(void) { return panel; }
void ct_mac_focus_ui(void) { [panel makeFirstResponder:nil]; }

static void setText(CTEditorSlot slot, BOOL reset, NSString *s) {
    ct_editor_set(slot, reset, (const uint8_t *)s.UTF8String, [s lengthOfBytesUsingEncoding:NSUTF8StringEncoding]);
}

static NSString *readText(CTEditorSlot slot) {
    BOOL dirty = ct_editor_dirty(slot);
    NSUInteger need = ct_editor_read(slot, NULL, 0);
    NSMutableData *data = [NSMutableData dataWithLength:need];
    if (need) assert(ct_editor_dirty(slot) == dirty);
    assert(ct_editor_read(slot, data.mutableBytes, need) == need);
    assert(!ct_editor_dirty(slot));
    return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
}

static void testInput(void) {
    CTDocument *source = document(CTSource);
    assert(source.editable && !document(CTPreview).editable);
    assert(!ct_editor_dirty(CTSource));
    setText(CTSource, YES, @"{");
    source.selectedRange = NSMakeRange(1, 0);
    [source insertNewline:nil];
    assert(ct_editor_dirty(CTSource));
    setText(CTSource, NO, @"avoid overwriting edits");
    assert([readText(CTSource) isEqualToString:@"{\n    "]);
    [source insertTab:nil];
    assert([readText(CTSource) isEqualToString:@"{\n      "]);
    [source setMarkedText:@"zhong" selectedRange:NSMakeRange(5, 0) replacementRange:NSMakeRange(NSNotFound, 0)];
    assert(source.hasMarkedText && !ct_editor_dirty(CTSource));
    [source insertText:@"中" replacementRange:NSMakeRange(NSNotFound, 0)];
    assert(!source.hasMarkedText && ct_editor_dirty(CTSource));
    assert([readText(CTSource) isEqualToString:@"{\n      中"]);
    [source insertText:@"" replacementRange:NSMakeRange(0, source.string.length)];
    assert(ct_editor_dirty(CTSource));
    assert(ct_editor_read(CTSource, NULL, 0) == 0 && !ct_editor_dirty(CTSource));

    CTDocument *body = document(CTBody);
    setText(CTBody, YES, @"x\r\ny");
    assert([readText(CTBody) isEqualToString:@"x\ny"]);
    body.selectedRange = NSMakeRange(3, 0);
    [body insertNewline:nil];
    [body insertTab:nil];
    assert([readText(CTBody) isEqualToString:@"x\ny\n\t"]);
    [body.undoManager undo];
    assert(ct_editor_dirty(CTBody) && ![readText(CTBody) hasSuffix:@"\t"]);
    [body.undoManager redo];
    assert([readText(CTBody) hasSuffix:@"\t"]);
    setText(CTBody, YES, @"test");
    assert(!body.undoManager.canUndo);
    setText(CTBody, NO, @"formatted");
    assert(!ct_editor_dirty(CTBody) && body.undoManager.canUndo);
    [body.undoManager undo];
    assert([readText(CTBody) isEqualToString:@"test"]);
}

static void testCode(void) {
    CTDocument *source = document(CTSource);
    NSString *value = @"{\n  \"json\": [\n    \"\\\"} inside\", 1, true\n  ]\n}";
    setText(CTSource, YES, value);
    assert([source.lineStarts count] == 5);
    assert([source.layoutManager temporaryAttribute:NSForegroundColorAttributeName atCharacterIndex:4 effectiveRange:NULL]);
    assert(foldOpener(value, 0) == 0 && closingBracket(value, 0) == value.length - 1);
    assert(foldOpener(@"\"text[\n", 0) == NSNotFound);
    [source.layoutManager ensureLayoutForTextContainer:source.textContainer];
    CGFloat height = [source.layoutManager usedRectForTextContainer:source.textContainer].size.height;
    [source toggleFold:0];
    [source.layoutManager ensureLayoutForTextContainer:source.textContainer];
    assert([source.layoutManager usedRectForTextContainer:source.textContainer].size.height < height);
    assert([source.string isEqualToString:value] && !ct_editor_dirty(CTSource));
    assert(ct_editor_find(CTSource, (const uint8_t *)"jSoN", 4));
    assert(!source.folded.length && source.selectedRange.location == 5);
    assert(ct_editor_find(CTSource, (const uint8_t *)"json", 4));
    assert(source.selectedRange.location == 5);
    assert(!ct_editor_find(CTSource, (const uint8_t *)"none", 4));
    [source toggleFold:0];
    [source insertText:@" " replacementRange:NSMakeRange(0, 0)];
    assert(!source.folded.length && [readText(CTSource) hasPrefix:@" {"]);
    setText(CTSource, YES, @"{\n\"𠮷\":@}");
    const char error[] = "第 2 行，第 5 列，格式错误";
    ct_editor_error(CTSource, (const uint8_t *)error, strlen(error));
    assert(source.errorLine == 2 && [[source.string substringWithRange:source.errorRange] isEqualToString:@"@"]);
    assert(source.selectedRange.location == 0);
    ct_editor_error(CTSource, NULL, 0);
    assert(!source.errorLine);
    ct_editor_theme(1);
    assert(!ct_editor_dirty(CTSource));
    ct_editor_theme(0);
}

static void testTemporaryJSON(void) {
    CTDocument *draft = document(CTSource);
    NSString *source = [@"[\n" stringByPaddingToLength:1202 withString:@"  12345678,\n" startingAtIndex:0];
    setText(CTSource, YES, source);
    assert(ct_editor_show(CTSource, 20, 20, 400, 250, 1));
    [draft insertText:@"9" replacementRange:NSMakeRange(604, 1)];
    NSString *edited = readText(CTSource);
    assert(![source isEqualToString:edited] && draft.undoManager.canUndo);
    draft.selectedRange = NSMakeRange(604, 2);
    [draft.layoutManager ensureLayoutForTextContainer:draft.textContainer];
    [draft scrollRangeToVisible:draft.selectedRange];
    NSPoint scroll = draft.visibleRect.origin;
    assert(scroll.y > 0);

    ct_editor_hide(CTSource);
    assert(ct_editor_show(CTVisit, 20, 20, 400, 200, 1));
    CTDocument *visit = document(CTVisit);
    assert(visit.editable && panel.firstResponder == visit && !visit.undoManager.canUndo);
    NSString *value = @"{\n  \"rows\": [\n    1\n  ],\n  \"ok\": true\n}";
    setText(CTVisit, YES, value);
    [visit toggleFold:[value rangeOfString:@"["].location];
    assert([visit.lineStarts countOfIndexesInRange:visit.folded] == 2);
    assert([value characterAtIndex:NSMaxRange(visit.folded) - 1] == ',');
    assert([readText(CTVisit) isEqualToString:value]);
    assert(ct_editor_find(CTVisit, (const uint8_t *)"rows", 4));
    assert(!visit.folded.length && visit.selectedRange.location == 5);
    [visit insertText:@"items" replacementRange:visit.selectedRange];
    assert([readText(CTVisit) containsString:@"items"]);
    NSString *compact = @"{\n  \"rows\": [\n    1\n  ]}";
    setText(CTVisit, YES, compact);
    [visit toggleFold:[compact rangeOfString:@"["].location];
    assert([[compact substringWithRange:visit.foldSuffix] isEqualToString:@"]}"]);
    assert([readText(CTVisit) isEqualToString:compact]);
    ct_editor_hide(CTVisit);
    setText(CTVisit, YES, @"");
    assert(ct_editor_show(CTSource, 20, 20, 400, 250, 1));
    assert(panel.firstResponder == draft && [draft.string isEqualToString:edited]);
    assert(NSEqualRanges(draft.selectedRange, NSMakeRange(604, 2)));
    assert(NSEqualPoints(scroll, draft.visibleRect.origin));
    [draft.undoManager undo];
    assert([readText(CTSource) isEqualToString:source]);
}

static void testPreview(void) {
    NSString *value = @"𠮷\r\nabc";
    const char prefix[] = "𠮷\r\n";
    setText(CTPreview, YES, value);
    setText(CTDiff, YES, value);
    ct_editor_reveal(CTPreview, (const uint8_t *)prefix, strlen(prefix));
    ct_editor_reveal(CTDiff, (const uint8_t *)prefix, strlen(prefix));
    assert(document(CTPreview).selectedRange.location == 4 && document(CTDiff).selectedRange.location == 3);
    uint8_t marks[] = {0, 1};
    ct_editor_diff_marks(marks, 2);
    marks[1] = 0;
    assert(((const uint8_t *)removedLines.bytes)[1] == 1);
    ct_editor_diff_marks(NULL, 0);
    assert(!removedLines);
    ct_editor_reading(1);
    assert(!containers[CTPreview].rulersVisible && document(CTPreview).textContainer.widthTracksTextView);
    assert(ct_editor_find(CTPreview, (const uint8_t *)"abc", 3));
    assert(ct_editor_previous(CTPreview, (const uint8_t *)"abc", 3));
    ct_editor_position(CTPreview, 1, 2);
    assert((uint32_t)ct_editor_position(CTPreview, 0, 0) == 2);
    ct_editor_reading(0);
    assert(containers[CTPreview].rulersVisible && !document(CTPreview).textContainer.widthTracksTextView);
}

static void testSecret(void) {
    setText(CTSecret, YES, @"example");
    assert([secret isKindOfClass:NSSecureTextField.class] && !ct_editor_dirty(CTSecret));
    assert([readText(CTSecret) isEqualToString:@"example"]);
    [panel makeFirstResponder:secret];
    NSTextView *field = (NSTextView *)secret.currentEditor;
    assert(field);
    [field insertText:@"sample" replacementRange:NSMakeRange(0, field.string.length)];
    assert(ct_editor_dirty(CTSecret) && [readText(CTSecret) isEqualToString:@"sample"]);
    ct_editor_hide(CTSecret);
    assert(secret.hidden && panel.firstResponder != field);
}

static void testRouting(void) {
    [panel makeFirstResponder:document(CTSource)];
    NSEvent *command = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:NSEventModifierFlagCommand | NSEventModifierFlagShift timestamp:0
        windowNumber:panel.windowNumber context:nil characters:@"M" charactersIgnoringModifiers:@"M"
        isARepeat:NO keyCode:kVK_ANSI_M];
    NSEvent *removedShortcut = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:NSEventModifierFlagCommand timestamp:0 windowNumber:panel.windowNumber context:nil
        characters:@"4" charactersIgnoringModifiers:@"4" isARepeat:NO keyCode:kVK_ANSI_4];
    assert(!editorCommand(removedShortcut));
    for (NSNumber *flags in @[@(NSEventModifierFlagControl), @(NSEventModifierFlagControl | NSEventModifierFlagShift),
                               @(NSEventModifierFlagCommand)]) {
        NSEvent *tab = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
            modifierFlags:flags.unsignedIntegerValue timestamp:0 windowNumber:panel.windowNumber context:nil
            characters:@"\t" charactersIgnoringModifiers:@"\t" isARepeat:NO keyCode:kVK_Tab];
        assert(editorCommand(tab) == (flags.unsignedIntegerValue != NSEventModifierFlagCommand));
    }
    for (NSNumber *shift in @[@NO, @YES]) {
        NSEventModifierFlags flags = NSEventModifierFlagCommand | (shift.boolValue ? NSEventModifierFlagShift : 0);
        NSEvent *close = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
            modifierFlags:flags timestamp:0 windowNumber:panel.windowNumber context:nil
            characters:@"w" charactersIgnoringModifiers:@"w" isARepeat:NO keyCode:kVK_ANSI_W];
        assert(editorCommand(close) == !shift.boolValue);
        if (!shift.boolValue) {
            CTDocument *body = document(CTBody);
            [panel makeFirstResponder:body];
            body.selectedRange = NSMakeRange(2, 0);
            [NSApp sendEvent:close];
            assert(panel.firstResponder != body);
            NSEvent *forwarded = [NSApp nextEventMatchingMask:NSEventMaskKeyDown untilDate:NSDate.distantPast
                inMode:NSDefaultRunLoopMode dequeue:YES];
            assert(forwarded.keyCode == kVK_ANSI_W);
            assert(ct_editor_take_body_close() && !ct_editor_take_body_close());
            assert(ct_editor_show(CTBody, 0, 0, 200, 100, 1));
            assert(panel.firstResponder == body && body.selectedRange.location == 2);
            [panel makeFirstResponder:document(CTSource)];
        }
    }
    for (NSString *key in @[@"\r", @"C", @"f"]) {
        BOOL copy = [key isEqualToString:@"C"];
        BOOL find = [key isEqualToString:@"f"];
        NSEvent *shortcut = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
            modifierFlags:NSEventModifierFlagCommand | (copy ? NSEventModifierFlagShift : 0)
            timestamp:0 windowNumber:panel.windowNumber context:nil characters:key charactersIgnoringModifiers:key
            isARepeat:NO keyCode:copy ? kVK_ANSI_C : (find ? kVK_ANSI_F : kVK_Return)];
        CTDocument *source = document(CTSource);
        [panel makeFirstResponder:source];
        [NSApp sendEvent:shortcut];
        assert(panel.firstResponder != source);
        NSEvent *forwarded = [NSApp nextEventMatchingMask:NSEventMaskKeyDown untilDate:NSDate.distantPast
            inMode:NSDefaultRunLoopMode dequeue:YES];
        assert(forwarded.keyCode == shortcut.keyCode);
        assert(ct_editor_show(CTSource, 20, 20, 400, 250, 0));
        assert((panel.firstResponder == source) == !find);
        ct_mac_focus_ui();
        assert(ct_editor_show(CTSource, 20, 20, 400, 250, 0));
        assert(panel.firstResponder != source);
    }
    [panel makeFirstResponder:document(CTSource)];
    assert(editorCommand(command));
    [NSApp sendEvent:command];
    assert(panel.firstResponder != document(CTSource));
    NSEvent *next = [NSApp nextEventMatchingMask:NSEventMaskKeyDown untilDate:NSDate.distantPast
        inMode:NSDefaultRunLoopMode dequeue:YES];
    assert(next.keyCode == kVK_ANSI_M);
    assert(![NSApp nextEventMatchingMask:NSEventMaskKeyDown untilDate:NSDate.distantPast
        inMode:NSDefaultRunLoopMode dequeue:YES]);
}

static void testLayout(void) {
    NSScrollView *scroll = containers[CTSource];
    CTGutter *gutter = (CTGutter *)scroll.verticalRulerView;
    setText(CTSource, YES, @"{\n    \"k\": 12\n}\n");
    [scroll layoutSubtreeIfNeeded];
    __block NSUInteger rows = 0;
    [gutter eachVisibleRow:^(NSUInteger row, NSUInteger start, NSRect rect) {
        assert(row == ++rows);
        assert(start <= document(CTSource).string.length && NSHeight(rect) > 0);
    }];
    assert(rows == 4);
    NSBitmapImageRep *bitmap = [scroll bitmapImageRepForCachingDisplayInRect:scroll.bounds];
    [scroll cacheDisplayInRect:scroll.bounds toBitmapImageRep:bitmap];
    // The ruler draws last. A full-width invalidation must leave the blue
    // JSON key visible to the right of the gutter.
    BOOL blueKey = NO;
    for (NSInteger x = bitmap.pixelsWide / 5; x < bitmap.pixelsWide / 2 && !blueKey; x++) {
        for (NSInteger y = 0; y < bitmap.pixelsHigh; y++) {
            NSColor *color = [[bitmap colorAtX:x y:y] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            if (color.blueComponent - color.redComponent > 0.25) { blueKey = YES; break; }
        }
    }
    assert(blueKey);
    assert(ct_editor_show(CTSource, 25, 45, 650, 200, 0));
    assert(NSEqualRects(scroll.frame, NSMakeRect(25, 455, 650, 200)));
    assert(ct_editor_show(CTPreview, 25, 45, 200, 300, 0));
    ct_editor_reading(1);
    NSString *longText = [@"abcdefghijklmnopqrst" stringByPaddingToLength:2000 withString:@"半角，换行。" startingAtIndex:0];
    setText(CTPreview, YES, longText);
    CTDocument *preview = document(CTPreview);
    [preview.layoutManager ensureLayoutForTextContainer:preview.textContainer];
    assert([preview.layoutManager usedRectForTextContainer:preview.textContainer].size.height > 300);
    assert([readText(CTPreview) isEqualToString:longText]);
}

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        panel = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 900, 700)
                                            styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
        for (CTEditorSlot i = CTSource; i < CTSlotCount; i++) {
            assert(ct_editor_show(i, 20, 20, 400, 250, i == CTSource));
        }
        assert(panel.firstResponder == document(CTSource));
        assert(!ct_editor_show(CTSlotCount, 0, 0, 10, 10, 1));
        testInput();
        testCode();
        testTemporaryJSON();
        testPreview();
        testSecret();
        testLayout();
        testRouting();
        puts("macOS editor tests passed");
    }
    return 0;
}

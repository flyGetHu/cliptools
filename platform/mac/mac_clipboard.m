#import "mac_common.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

// Everything below runs on the UI thread. No clipboard object or copied payload
// survives the capture, except the revision used to guard deferred paste.
static NSArray<NSPasteboardItem *> *capture;
static NSData *capturedImage;
static NSInteger writtenSequence = -1;

static NSPasteboard *board(void) {
#ifdef CT_TESTING
    static NSPasteboard *privateBoard;
    if (!privateBoard) privateBoard = NSPasteboard.pasteboardWithUniqueName;
    return privateBoard;
#else
    return NSPasteboard.generalPasteboard;
#endif
}

NSInteger ct_mac_written_sequence(void) { return writtenSequence; }

uint32_t ct_clip_sequence(void) {
    @autoreleasepool { return (uint32_t)board().changeCount; }
}

uint32_t ct_clip_capture_blocked(void) {
    @autoreleasepool {
        if (@available(macOS 15.4, *)) {
            NSPasteboardAccessBehavior policy = board().accessBehavior;
            return policy == NSPasteboardAccessBehaviorAlwaysDeny || policy == NSPasteboardAccessBehaviorAsk;
        }
        return 0;
    }
}

uint32_t ct_clip_begin_capture(void) {
    @autoreleasepool {
        if (capture || ct_clip_capture_blocked()) return 0;
        capture = board().pasteboardItems ?: @[];
        return 1;
    }
}

void ct_clip_end_capture(void) {
    capturedImage = nil;
    capture = nil;
}

static NSString *const concealedType = @"org.nspasteboard.ConcealedType";

static BOOL sensitiveType(NSString *type) {
    return [type caseInsensitiveCompare:concealedType] == NSOrderedSame ||
           [type caseInsensitiveCompare:@"dyn.com.todesk.owner"] == NSOrderedSame ||
           [type caseInsensitiveCompare:@"Clipboard Viewer Ignore"] == NSOrderedSame ||
           [type caseInsensitiveCompare:@"ExcludeClipboardContentFromMonitorProcessing"] == NSOrderedSame;
}

static BOOL excludesHistory(NSData *flag) {
    uint32_t value = 0;
    [flag getBytes:&value length:MIN(flag.length, sizeof(value))];
    return value == 0 || value == '0';
}

uint32_t ct_clip_is_concealed(void) {
    @autoreleasepool {
        for (NSPasteboardItem *item in capture ?: board().pasteboardItems) {
            for (NSString *type in item.types) {
                if (sensitiveType(type)) return 1;
                if ([type caseInsensitiveCompare:@"CanIncludeInClipboardHistory"] == NSOrderedSame) {
                    if (excludesHistory([item dataForType:type])) return 1;
                }
            }
        }
        return 0;
    }
}

uint64_t ct_clip_source(uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        NSRunningApplication *app = NSWorkspace.sharedWorkspace.frontmostApplication;
        NSString *name = app.executableURL.lastPathComponent ?: app.localizedName;
        return ct_copy([name dataUsingEncoding:NSUTF8StringEncoding], out, cap);
    }
}

uint64_t ct_clip_read_text(uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        NSString *text = capture ? [capture.firstObject stringForType:NSPasteboardTypeString]
                                 : [board() stringForType:NSPasteboardTypeString];
        return ct_copy([text dataUsingEncoding:NSUTF8StringEncoding], out, cap);
    }
}

enum { CT_HTML = 1, CT_RTF = 2 };
uint64_t ct_clip_read_format(int32_t which, uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        NSPasteboardItem *item = (capture ?: board().pasteboardItems).firstObject;
        if (which == CT_HTML) {
            NSString *html = [item stringForType:NSPasteboardTypeHTML];
            return ct_copy([html dataUsingEncoding:NSUTF8StringEncoding], out, cap);
        }
        if (which != CT_RTF) return 0;
        NSData *rtf = [item dataForType:NSPasteboardTypeRTF];
        if (!rtf.length) return 0;
        // RTF can contain arbitrary eight-bit data. Preserve it one byte per scalar.
        NSString *raw = [[NSString alloc] initWithData:rtf encoding:NSISOLatin1StringEncoding];
        return ct_copy([raw dataUsingEncoding:NSUTF8StringEncoding], out, cap);
    }
}

uint64_t ct_clip_read_files(uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        NSMutableData *data = [NSMutableData data];
        for (NSPasteboardItem *item in capture ?: board().pasteboardItems) {
            NSString *file = [item stringForType:NSPasteboardTypeFileURL];
            NSURL *url = file ? [NSURL URLWithString:file] : nil;
            if (!url.isFileURL || !url.path.isAbsolutePath) continue;
            NSData *path = [url.path dataUsingEncoding:NSUTF8StringEncoding];
            if (!path.length || memchr(path.bytes, 0, path.length)) continue;
            if (data.length) [data appendBytes:"" length:1];
            [data appendData:path];
        }
        return ct_copy(data, out, cap);
    }
}

uint64_t ct_clip_read_png(uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        if (capturedImage) return ct_copy(capturedImage, out, cap);
        NSPasteboardItem *item = (capture ?: board().pasteboardItems).firstObject;
        for (NSString *type in @[NSPasteboardTypePNG, NSPasteboardTypeTIFF, UTTypeJPEG.identifier,
                                  UTTypeHEIC.identifier, UTTypeWebP.identifier, UTTypeBMP.identifier, UTTypeGIF.identifier]) {
            if (![item.types containsObject:type]) continue;
            NSData *png = ct_mac_png([item dataForType:type]);
            if (png) {
                if (capture) capturedImage = png;
                return ct_copy(png, out, cap);
            }
        }
        return 0;
    }
}

static uint32_t publish(NSArray<id<NSPasteboardWriting>> *items) {
    if (!items.count) return 0;
    NSPasteboard *pb = board();
    [pb clearContents];
    if (![pb writeObjects:items]) return 0;
    writtenSequence = pb.changeCount;
    return 1;
}

uint32_t ct_clip_write_text(const uint8_t *data, uint64_t length) {
    @autoreleasepool {
        NSString *text = ct_string(data, length);
        return text && publish(@[text]);
    }
}

uint32_t ct_clip_write_concealed_text(const uint8_t *data, uint64_t length) {
    @autoreleasepool {
        NSString *text = ct_string(data, length);
        if (!text.length || memchr(data, 0, length)) return 0;
        NSPasteboardItem *item = [NSPasteboardItem new];
        if (![item setData:[NSData data] forType:concealedType] ||
            ![item setString:text forType:NSPasteboardTypeString]) return 0;
        return publish(@[item]);
    }
}

// Expire only our own concealed copy. A newer pasteboard always wins.
void ct_clear_vault_copy(uint32_t expected) {
    @autoreleasepool {
        NSPasteboard *pb = board();
        if (expected && expected == (uint32_t)writtenSequence && pb.changeCount == writtenSequence &&
            [pb.types containsObject:concealedType] && pb.changeCount == writtenSequence) {
            [pb clearContents];
            writtenSequence = -1;
        }
    }
}

uint32_t ct_clip_write_rich(const uint8_t *text, uint64_t nt, const uint8_t *html, uint64_t nh,
                            const uint8_t *rtf, uint64_t nr) {
    @autoreleasepool {
        NSPasteboardItem *item = [NSPasteboardItem new];
        if (nt && ![item setString:ct_string(text, nt) forType:NSPasteboardTypeString]) return 0;
        if (nh && ![item setString:ct_string(html, nh) forType:NSPasteboardTypeHTML]) return 0;
        if (nr) {
            NSData *bytes = [ct_string(rtf, nr) dataUsingEncoding:NSISOLatin1StringEncoding];
            if (!bytes || ![item setData:bytes forType:NSPasteboardTypeRTF]) return 0;
        }
        return item.types.count && publish(@[item]);
    }
}

uint32_t ct_clip_write_files(const uint8_t *bytes, uint64_t length) {
    @autoreleasepool {
        NSMutableArray *urls = [NSMutableArray array];
        for (NSString *path in [ct_string(bytes, length) componentsSeparatedByString:@"\0"]) {
            if (!path.isAbsolutePath) return 0;
            [urls addObject:[NSURL fileURLWithPath:path isDirectory:NO]];
        }
        return publish(urls);
    }
}

uint32_t ct_clip_write_png(const uint8_t *data, uint64_t length) {
    @autoreleasepool {
        NSPasteboardItem *item = [NSPasteboardItem new];
        NSData *png = [NSData dataWithBytes:data length:length];
        return length && [item setData:png forType:NSPasteboardTypePNG] && publish(@[item]);
    }
}

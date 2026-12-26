// All tests use an anonymous pasteboard. Never clear or read the user's clipboard.
#define CT_TESTING 1
#import "../../platform/mac/mac_clipboard.m"
#import "../../platform/mac/mac_image.m"
#include <assert.h>

static void checkPrivacy(void) {
    // AppKit rejects legacy names containing spaces before publishing.
    assert(sensitiveType(@"Clipboard Viewer Ignore"));
    assert(sensitiveType(@"ExcludeClipboardContentFromMonitorProcessing"));
    assert(excludesHistory([NSMutableData dataWithLength:4]));
    assert(!excludesHistory([NSData dataWithBytes:"\1\0\0\0" length:4]));
    for (NSString *type in @[@"org.nspasteboard.ConcealedType", @"dyn.com.todesk.owner"]) {
        NSPasteboardItem *first = [NSPasteboardItem new];
        NSPasteboardItem *private = [NSPasteboardItem new];
        assert([first setString:@"ordinary" forType:NSPasteboardTypeString]);
        assert([private setData:[NSMutableData dataWithLength:4] forType:type]);
        assert(publish(@[first, private]));
        assert(ct_clip_begin_capture() && ct_clip_is_concealed());
        ct_clip_end_capture();
    }
}

static void checkConcealedCopy(void) {
    NSString *command = @"curl -H 'X-Demo: 测试'";
    NSData *bytes = [command dataUsingEncoding:NSUTF8StringEncoding];
    assert(ct_clip_write_concealed_text(bytes.bytes, bytes.length));
    assert([board().types containsObject:@"org.nspasteboard.ConcealedType"]);
    assert([[board() stringForType:NSPasteboardTypeString] isEqualToString:command]);
    assert(ct_clip_begin_capture() && ct_clip_is_concealed());
    ct_clip_end_capture();

    uint32_t before = ct_clip_sequence();
    assert(!ct_clip_write_concealed_text(NULL, 0));
    assert(!ct_clip_write_concealed_text((const uint8_t *)"a\0b", 3));
    assert(!ct_clip_write_concealed_text((const uint8_t *)"\xff", 1));
    assert(ct_clip_sequence() == before);
    ct_clear_vault_copy(before);
    assert(![board().types containsObject:NSPasteboardTypeString]);
    assert(ct_clip_write_concealed_text(bytes.bytes, bytes.length));
    before = ct_clip_sequence();
    assert(ct_clip_write_text(bytes.bytes, bytes.length));
    ct_clear_vault_copy(before);
    assert([[board() stringForType:NSPasteboardTypeString] isEqualToString:command]);
    assert(ct_clip_begin_capture() && !ct_clip_is_concealed());
    ct_clip_end_capture();
}

static void checkText(void) {
    const uint8_t text[] = "中文\n📝";
    const uint8_t html[] = "<b>中文</b>";
    const uint8_t rtf[] = "{\\rtf1 test}";
    assert(ct_clip_write_rich(text, sizeof(text)-1, html, sizeof(html)-1, rtf, sizeof(rtf)-1));
    assert(ct_clip_begin_capture() && !ct_clip_is_concealed());
    uint8_t output[128];
    assert(ct_clip_read_text(NULL, 0) == sizeof(text)-1);
    assert(ct_clip_read_text(output, 1) == 0);
    assert(ct_clip_read_text(output, sizeof(output)) == sizeof(text)-1);
    assert(!memcmp(output, text, sizeof(text)-1));
    assert(ct_clip_read_format(CT_HTML, output, sizeof(output)) == sizeof(html)-1);
    assert(!memcmp(output, html, sizeof(html)-1));
    assert(ct_clip_read_format(CT_RTF, output, sizeof(output)) == sizeof(rtf)-1);
    assert(!memcmp(output, rtf, sizeof(rtf)-1));
    uint32_t before = ct_clip_sequence();
    assert(ct_clip_write_text(text, sizeof(text)-1));
    assert(ct_clip_sequence() != before);
    ct_clip_end_capture();
}

static void checkFiles(void) {
    const uint8_t paths[] = "/tmp/文 件.txt\0/tmp/example % (1).png";
    assert(ct_clip_write_files(paths, sizeof(paths)-1));
    assert(ct_clip_begin_capture());
    uint8_t output[128];
    assert(ct_clip_read_files(output, sizeof(output)) == sizeof(paths)-1);
    assert(!memcmp(output, paths, sizeof(paths)-1));
    ct_clip_end_capture();
}

static void checkImage(void) {
    assert(ct_clip_write_png(ct_icon_png_64, sizeof ct_icon_png_64));
    assert(ct_clip_begin_capture());
    size_t n = ct_clip_read_png(NULL, 0);
    assert(n > 0);
    NSMutableData *copy = [NSMutableData dataWithLength:n];
    assert(ct_clip_read_png(copy.mutableBytes, n) == n);
    ct_clip_end_capture();
    assert(ct_image_dimensions(copy.bytes, n) == (64ULL << 32 | 64));
    uint8_t rgba[32 * 32 * 4];
    assert(!ct_decode_image_rgba(copy.bytes, n, 32, 32, rgba, sizeof(rgba)-1));
    assert(ct_decode_image_rgba(copy.bytes, n, 32, 32, rgba, sizeof rgba) == sizeof rgba);
    uint8_t pixels[] = {0,0,0,0, 128,0,0,128};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(pixels, 2, 1, 8, 8, space, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGImageRef sample = CGBitmapContextCreateImage(ctx);
    NSMutableData *image = [NSMutableData data];
    CGImageDestinationRef dest = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)image,
        (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL);
    CGImageDestinationAddImage(dest, sample, NULL);
    assert(CGImageDestinationFinalize(dest));
    CFRelease(dest);
    CGImageRelease(sample);
    CGContextRelease(ctx);
    CGColorSpaceRelease(space);
    assert(ct_decode_image_rgba(image.bytes, image.length, 2, 1, rgba, sizeof rgba) == 8);
    assert(rgba[3] == 0 && rgba[4] >= 250 && rgba[7] >= 126 && rgba[7] <= 129);
    assert(!ct_image_dimensions((const uint8_t *)"bad", 3));
}

int main(void) {
    @autoreleasepool {
        checkPrivacy();
        checkConcealedCopy();
        checkText();
        checkFiles();
        checkImage();
        [board() releaseGlobally];
        puts("clipboard: private markers, UTF-8, HTML, RTF, files, image OK");
    }
}

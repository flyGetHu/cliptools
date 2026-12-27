#import "mac_common.h"
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import "../win/cliptools_icon.h"

static CGImageSourceRef image_source(NSData *data) {
    if (!data.length) return NULL;
    return CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
}

static uint64_t dimensions(CGImageSourceRef source) {
    NSDictionary *info = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, 0, NULL));
    uint64_t w = [info[(__bridge NSString *)kCGImagePropertyPixelWidth] unsignedIntValue];
    uint64_t h = [info[(__bridge NSString *)kCGImagePropertyPixelHeight] unsignedIntValue];
    unsigned orientation = [info[(__bridge NSString *)kCGImagePropertyOrientation] unsignedIntValue];
    if (!w || !h) return 0;
    return orientation >= 5 && orientation <= 8 ? (h << 32) | w : (w << 32) | h;
}

uint64_t ct_image_dimensions(const uint8_t *bytes, uint64_t length) {
    @autoreleasepool {
        CGImageSourceRef source = image_source([NSData dataWithBytesNoCopy:(void *)bytes length:length freeWhenDone:NO]);
        if (!source) return 0;
        uint64_t result = dimensions(source);
        CFRelease(source);
        return result;
    }
}

// Decode only the first frame and apply the container's orientation before scaling.
static CGImageRef frame(CGImageSourceRef source, size_t longest) {
    NSDictionary *options = @{
        (__bridge NSString *)kCGImageSourceCreateThumbnailFromImageAlways: @YES,
        (__bridge NSString *)kCGImageSourceCreateThumbnailWithTransform: @YES,
        (__bridge NSString *)kCGImageSourceThumbnailMaxPixelSize: @(longest)
    };
    return CGImageSourceCreateThumbnailAtIndex(source, 0, (__bridge CFDictionaryRef)options);
}

CGImageRef ct_mac_create_image(NSData *data) {
    CGImageSourceRef source = image_source(data);
    if (!source) return NULL;
    uint64_t dims = dimensions(source);
    uint64_t w = dims >> 32, h = (uint32_t)dims;
    // Bound allocation for untrusted compressed clipboard representations.
    if (!dims || w * h > 64ULL * 1024 * 1024) {
        CFRelease(source);
        return NULL;
    }
    CGImageRef image = frame(source, MAX(w, h));
    CFRelease(source);
    return image;
}

NSData *ct_mac_png(NSData *data) {
    CGImageRef image = ct_mac_create_image(data);
    if (!image) return nil;
    NSMutableData *png = [NSMutableData data];
    CGImageDestinationRef dest = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)png,
        (__bridge CFStringRef)UTTypePNG.identifier, 1, NULL);
    if (dest) CGImageDestinationAddImage(dest, image, NULL);
    BOOL ok = dest && CGImageDestinationFinalize(dest);
    if (dest) CFRelease(dest);
    CGImageRelease(image);
    return ok ? png : nil;
}

uint64_t ct_decode_image_rgba(const uint8_t *bytes, uint64_t length, uint32_t w, uint32_t h,
                              uint8_t *out, uint64_t cap) {
    @autoreleasepool {
        if (!bytes || !out || !w || !h || w > 4096 || h > 4096 || cap < w * h * 4ULL) return 0;
        CGImageSourceRef source = image_source([NSData dataWithBytesNoCopy:(void *)bytes length:length freeWhenDone:NO]);
        if (!source) return 0;
        CGImageRef image = frame(source, MAX(w, h));
        CFRelease(source);
        if (!image) return 0;
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(out, w, h, 8, w * 4, space,
            kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(space);
        if (!ctx) { CGImageRelease(image); return 0; }
        CGContextSetBlendMode(ctx, kCGBlendModeCopy);
        CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
        CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
        CGContextRelease(ctx);
        CGImageRelease(image);
        // Blood uploads straight-alpha RGBA, unlike CoreGraphics bitmap contexts.
        for (size_t p = 0; p < w * h * 4ULL; p += 4) {
            unsigned a = out[p + 3];
            if (!a || a == 255) continue;
            for (unsigned k = 0; k < 3; k++) out[p+k] = MIN(255u, (out[p+k] * 255u + a / 2) / a);
        }
        return w * h * 4ULL;
    }
}

uint64_t ct_app_icon_rgba(uint32_t size, uint8_t *out, uint64_t cap) {
    return ct_decode_image_rgba(ct_icon_png_64, sizeof(ct_icon_png_64), size, size, out, cap);
}

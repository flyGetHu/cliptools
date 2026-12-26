// File access is confined to explicit user choices. The server cannot specify
// a destination and the request model receives no reusable local path.
#import <AppKit/AppKit.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

enum { PICK_CANCELLED = 0, PICK_FAILED = -1, PICK_TOO_LARGE = -2 };

static int64_t snapshot(NSURL *file, uint8_t *name, uint64_t nameCap, uint8_t *data, uint64_t cap) {
    NSData *base = [file.lastPathComponent dataUsingEncoding:NSUTF8StringEncoding];
    if (!file.isFileURL || !base.length || base.length > nameCap) return PICK_FAILED;
    int fd = open(file.fileSystemRepresentation, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) return PICK_FAILED;
    struct stat info;
    int64_t result = PICK_FAILED;
    if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size >= 0) {
        size_t size = (size_t)info.st_size;
        if (size > cap) {
            result = PICK_TOO_LARGE;
        } else {
            size_t offset = 0;
            while (offset < size) {
                ssize_t count = read(fd, data + offset, size - offset);
                if (count < 0 && errno == EINTR) continue;
                if (count <= 0) break;
                offset += count;
            }
            if (offset == size && fstat(fd, &info) == 0 && (size_t)info.st_size == size) {
                memcpy(name, base.bytes, base.length);
                result = ((int64_t)base.length << 32) | size;
            }
        }
    }
    close(fd);
    return result;
}

// In the manually pumped Blood event loop AppKit can leave the workspace
// without a key window once the open/save panel finishes, even on cancellation.
static NSModalResponse runFilePanel(NSSavePanel *panel) {
    NSWindow *owner = NSApp.keyWindow ?: NSApp.mainWindow;
    NSModalResponse result = [panel runModal];
    [panel orderOut:nil];
    if (owner.visible && !owner.miniaturized && NSApp.active && !NSApp.keyWindow) {
        [owner makeKeyWindow];
    }
    return result;
}

int64_t ct_upload_pick(uint8_t *name, uint64_t nameCap, uint8_t *data, uint64_t cap) {
    if (!name || !nameCap || !data || cap > UINT32_MAX || !NSThread.isMainThread) return PICK_FAILED;
    @autoreleasepool {
        NSOpenPanel *panel = NSOpenPanel.openPanel;
        panel.title = @"选择要上传的文件";
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        if (runFilePanel(panel) != NSModalResponseOK) return PICK_CANCELLED;
        return snapshot(panel.URL, name, nameCap, data, cap);
    }
}

uint32_t ct_upload_boundary(uint8_t *out, uint64_t cap) {
    uint8_t bytes[16];
    if (!out || cap < sizeof(bytes) * 2) return 0;
    arc4random_buf(bytes, sizeof(bytes));
    const char *hex = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        out[i * 2] = hex[bytes[i] >> 4];
        out[i * 2 + 1] = hex[bytes[i] & 15];
    }
    return sizeof(bytes) * 2;
}

static NSString *response_name(NSData *data) {
    const uint8_t *bytes = data.bytes;
    if (data.length && (memchr(bytes, 0, data.length) ||
        ![[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding])) return @"response.bin";
    size_t i = 0;
    while (i < data.length && strchr(" \t\r\n", bytes[i])) ++i;
    if (i < data.length && (bytes[i] == '{' || bytes[i] == '[')) return @"response.json";
    return @"response.txt";
}

static BOOL save_response(NSURL *file, NSData *data) {
    return file.isFileURL && [data writeToURL:file options:NSDataWritingAtomic error:NULL];
}

int32_t ct_response_save(const uint8_t *bytes, uint64_t len) {
    if ((len && !bytes) || len > INT_MAX || !NSThread.isMainThread) return -1;
    @autoreleasepool {
        NSData *data = [NSData dataWithBytes:bytes length:len];
        NSSavePanel *panel = NSSavePanel.savePanel;
        panel.title = @"响应另存为";
        panel.nameFieldStringValue = response_name(data);
        if (runFilePanel(panel) != NSModalResponseOK) return 0;
        return save_response(panel.URL, data) ? 1 : -1;
    }
}

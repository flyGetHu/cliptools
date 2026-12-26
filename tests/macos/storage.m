// clang -fobjc-arc -std=c23 -framework Security -framework Foundation tests/macos/storage.m -o "$tmp/storage"
#import "../../platform/mac/mac_library.m"
#include <assert.h>

static const char sample[] = "测试 cURL · sample body";

static bool matches(const uint8_t *sealed, uint64_t size) {
    uint8_t plain[4096];
    return ct_library_unprotect(sealed, size, plain, sizeof plain) == sizeof(sample) &&
           !memcmp(plain, sample, sizeof sample);
}

static bool read_in_other_process(const uint8_t *sealed, uint64_t size) {
    uint8_t path[PROC_PIDPATHINFO_MAXSIZE];
    uint64_t len = ct_app_path(path, sizeof(path) - 1);
    if (!len) return false;
    path[len] = 0;
    NSTask *task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:@((char *)path)];
    task.arguments = @[@"--read-test"];
    NSMutableDictionary *environment = [NSProcessInfo.processInfo.environment mutableCopy];
    char canonical[PATH_MAX];
    if (!realpath(getenv("CLIPTOOLS_DATA_DIR"), canonical)) return false;
    environment[@"CLIPTOOLS_DATA_DIR"] = @(canonical);
    task.environment = environment;
    NSPipe *pipe = [NSPipe pipe];
    task.standardInput = pipe;
    if (![task launchAndReturnError:nil]) return false;
    [pipe.fileHandleForWriting writeData:[NSData dataWithBytes:sealed length:size]];
    [pipe.fileHandleForWriting closeFile];
    [task waitUntilExit];
    return !task.terminationStatus;
}

static bool round_trip(NSDictionary *identity) {
    uint8_t sealed[4096], other[4096], plain[4096];
    uint64_t size = ct_library_protect((const uint8_t *)sample, sizeof(sample) - 1, sealed, sizeof sealed);
    if (!size || size > sizeof sealed) return false;
    if (sealed[size - 1] || strstr((char *)sealed, sample)) return false;
    if (ct_library_protect((const uint8_t *)sample, sizeof(sample) - 1, other, sizeof other) != size ||
        !memcmp(other, sealed, size)) return false;
    if (!matches(sealed, size - 1) || !read_in_other_process(sealed, size - 1)) return false;
    // Corrupt an authenticated byte without invalidating the base64.
    sealed[size / 2] = sealed[size / 2] == 'A' ? 'B' : 'A';
    if (ct_library_unprotect(sealed, size - 1, plain, sizeof plain)) return false;
    if (SecItemDelete((__bridge CFDictionaryRef)identity) != errSecSuccess) return false;
    if (ct_library_unprotect(other, size - 1, plain, sizeof plain)) return false;
    if (SecItemCopyMatching((__bridge CFDictionaryRef)identity, NULL) != errSecItemNotFound) return false;
    // Existing unusable key material must cause a write failure, never a replacement.
    NSMutableDictionary *broken = [identity mutableCopy];
    broken[(__bridge id)kSecValueData] = [NSData dataWithBytes:"bad" length:3];
    if (SecItemAdd((__bridge CFDictionaryRef)broken, NULL) != errSecSuccess) return false;
    return !ct_library_protect((const uint8_t *)sample, sizeof sample - 1, sealed, sizeof sealed);
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc == 2 && !strcmp(argv[1], "--read-test")) {
            if (!getenv("CLIPTOOLS_DATA_DIR")) return 1;
            NSData *bytes = [NSFileHandle.fileHandleWithStandardInput readDataToEndOfFile];
            return !matches(bytes.bytes, bytes.length);
        }
        char directory[] = "/tmp/cliptools-storage.XXXXXX";
        if (!mkdtemp(directory) || setenv("CLIPTOOLS_DATA_DIR", directory, 1)) return 1;
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/http_library.lock", directory);
        uint64_t handle = ct_library_lock((const uint8_t *)path, strlen(path));
        assert(handle && !ct_library_lock((const uint8_t *)path, strlen(path)));
        assert(ct_library_stamp((const uint8_t *)path, strlen(path)));
        ct_library_unlock(handle);
        handle = ct_library_lock((const uint8_t *)path, strlen(path));
        assert(handle);
        ct_library_unlock(handle);
        unlink(path);
        NSDictionary *identity = key_identity(false);
        if (!identity || SecItemCopyMatching((__bridge CFDictionaryRef)identity, NULL) != errSecItemNotFound) {
            rmdir(directory);
            return 2;
        }
        bool ok = round_trip(identity);
        OSStatus status = SecItemDelete((__bridge CFDictionaryRef)identity);
        if (status != errSecSuccess && status != errSecItemNotFound) return 3;
        assert(!rmdir(directory));
        if (!ok) return 4;
        puts("Cross-process Keychain round-trip, tamper, key loss, corruption and lock checks passed");
    }
    return 0;
}

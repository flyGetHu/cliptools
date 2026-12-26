// API documents share the same protected envelope in the desktop and stdio processes.
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <libproc.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

uint64_t ct_app_path(uint8_t *out, uint64_t cap) {
    char path[PROC_PIDPATHINFO_MAXSIZE];
    if (!out || proc_pidpath(getpid(), path, sizeof path) <= 0) return 0;
    size_t len = strlen(path);
    if (cap < len) return 0;
    memcpy(out, path, len);
    return len;
}

static bool copy_path(char out[PATH_MAX], const uint8_t *bytes, uint64_t len) {
    if (!bytes || !len || len >= PATH_MAX || memchr(bytes, 0, len)) return false;
    memcpy(out, bytes, len);
    out[len] = 0;
    return true;
}

// Leave the companion inode in place. Unlinking it would let a new writer
// acquire a different lock while the previous file descriptor is still live.
uint64_t ct_library_lock(const uint8_t *bytes, uint64_t len) {
    char path[PATH_MAX];
    if (!copy_path(path, bytes, len)) return 0;
    int fd = open(path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (fd < 0) return 0;
    struct stat info;
    if (fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
        flock(fd, LOCK_EX | LOCK_NB)) {
        close(fd);
        return 0;
    }
    return (uint64_t)fd + 1;
}

void ct_library_unlock(uint64_t handle) {
    if (handle && handle <= (uint64_t)INT_MAX + 1) close((int)(handle - 1));
}

uint64_t ct_library_stamp(const uint8_t *bytes, uint64_t len) {
    char path[PATH_MAX];
    struct stat info;
    if (!copy_path(path, bytes, len) || stat(path, &info)) return 0;
    // Atomic replacements change the inode even if mtime granularity is coarse.
    return ((uint64_t)info.st_mtimespec.tv_sec * 1000000000 + info.st_mtimespec.tv_nsec) ^ info.st_ino;
}

static NSDictionary *key_identity(bool create) {
    NSString *account = @"default";
    const char *custom = getenv("CLIPTOOLS_DATA_DIR");
    if (custom && *custom) {
        // A CLI client may start before the GUI has created the data directory.
        // Resolve aliases such as /tmp and /private/tmp to a single account.
        char canonical[PATH_MAX];
        if (!realpath(custom, canonical)) {
            if (errno != ENOENT || !create) return nil;
            NSString *path = [NSString stringWithUTF8String:custom];
            if (!path || ![NSFileManager.defaultManager createDirectoryAtPath:path
                                                  withIntermediateDirectories:YES
                                                                   attributes:@{NSFilePosixPermissions: @0700}
                                                                        error:nil] ||
                !realpath(custom, canonical)) return nil;
        }
        unsigned char hash[CC_SHA256_DIGEST_LENGTH];
        CC_SHA256(canonical, (CC_LONG)strlen(canonical), hash);
        NSMutableString *hex = [NSMutableString stringWithCapacity:sizeof(hash) * 2];
        for (size_t i = 0; i < sizeof(hash); ++i) [hex appendFormat:@"%02x", hash[i]];
        account = hex;
    }
    return @{
        (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService: @"com.flygethu.cliptools.http.v1",
        (__bridge id)kSecAttrAccount: account
    };
}

// A generic password gives us an atomic, unique (service, account) insertion.
// Two concurrent first saves must use the winner's key. Never replace a missing
// key during decryption, or an inaccessible/invalid key on either path.
static SecKeyRef copy_private_key(bool create) CF_RETURNS_RETAINED {
    NSDictionary *identity = key_identity(create);
    if (!identity) return NULL;
    NSMutableDictionary *query = [identity mutableCopy];
    query[(__bridge id)kSecReturnData] = @YES;
    NSDictionary *params = @{
        (__bridge id)kSecAttrKeyType: (__bridge id)kSecAttrKeyTypeECSECPrimeRandom,
        (__bridge id)kSecAttrKeySizeInBits: @384,
        (__bridge id)kSecAttrKeyClass: (__bridge id)kSecAttrKeyClassPrivate
    };
    CFTypeRef data = NULL;
    OSStatus status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &data);
    if (status == errSecItemNotFound && create) {
        SecKeyRef fresh = SecKeyCreateRandomKey((__bridge CFDictionaryRef)params, NULL);
        if (!fresh) return NULL;
        NSData *bytes = CFBridgingRelease(SecKeyCopyExternalRepresentation(fresh, NULL));
        if (bytes) {
            NSMutableDictionary *item = [identity mutableCopy];
            item[(__bridge id)kSecValueData] = bytes;
            status = SecItemAdd((__bridge CFDictionaryRef)item, NULL);
            if (status == errSecSuccess) return fresh;
        }
        CFRelease(fresh);
        if (status != errSecDuplicateItem) return NULL;
        status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &data);
    }
    if (status != errSecSuccess || !data) return NULL;
    SecKeyRef key = SecKeyCreateWithData(data, (__bridge CFDictionaryRef)params, NULL);
    CFRelease(data);
    return key;
}

// ECIES uses a new ephemeral key and a derived AES-256-GCM key and IV per
// document. The Security framework authenticates the entire message on open.
static SecKeyAlgorithm document_algorithm(void) {
    return kSecKeyAlgorithmECIESEncryptionStandardVariableIVX963SHA256AESGCM;
}

static uint64_t copy_result(NSData *result, uint8_t *out, uint64_t cap) {
    if (!result) return 0;
    uint64_t need = result.length + 1;
    if (out && cap >= need) {
        [result getBytes:out length:result.length];
        out[result.length] = 0;
    }
    return need;
}

uint64_t ct_library_protect(const uint8_t *data, uint64_t size, uint8_t *out, uint64_t cap) {
    if ((!data && size) || size > UINT32_MAX) return 0;
    @autoreleasepool {
        SecKeyRef key = copy_private_key(true);
        if (!key) return 0;
        SecKeyRef publicKey = SecKeyCopyPublicKey(key);
        CFRelease(key);
        if (!publicKey) return 0;
        NSData *plain = size ? [NSData dataWithBytesNoCopy:(void *)data length:size freeWhenDone:NO] : NSData.data;
        NSData *encrypted = CFBridgingRelease(SecKeyCreateEncryptedData(publicKey, document_algorithm(),
                                                                       (__bridge CFDataRef)plain, NULL));
        CFRelease(publicKey);
        return copy_result([encrypted base64EncodedDataWithOptions:0], out, cap);
    }
}

uint64_t ct_library_unprotect(const uint8_t *data, uint64_t size, uint8_t *out, uint64_t cap) {
    if (!data || !size || size % 4 || size > UINT32_MAX) return 0;
    @autoreleasepool {
        NSData *encoded = [NSData dataWithBytesNoCopy:(void *)data length:size freeWhenDone:NO];
        NSData *encrypted = [[NSData alloc] initWithBase64EncodedData:encoded options:0];
        if (!encrypted.length) return 0;
        SecKeyRef key = copy_private_key(false);
        if (!key) return 0;
        NSData *plain = CFBridgingRelease(SecKeyCreateDecryptedData(key, document_algorithm(),
                                                                   (__bridge CFDataRef)encrypted, NULL));
        CFRelease(key);
        return copy_result(plain, out, cap);
    }
}

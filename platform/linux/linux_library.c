// Shared by the API window and --mcp. The per-account key stays outside
// the project library. Never fall back to plaintext or replace a bad key.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static bool copy_path(char *out, const uint8_t *bytes, uint64_t len) {
    if (!bytes || !len || len >= PATH_MAX || memchr(bytes, 0, len)) return false;
    memcpy(out, bytes, len);
    out[len] = 0;
    return true;
}

uint64_t ct_library_lock(const uint8_t *path, uint64_t len) {
    char name[PATH_MAX];
    if (!copy_path(name, path, len)) return 0;
    int fd = open(name, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (fd < 0) return 0;
    struct stat s;
    if (fstat(fd, &s) || !S_ISREG(s.st_mode) || s.st_uid != geteuid() || flock(fd, LOCK_EX | LOCK_NB)) {
        close(fd);
        return 0;
    }
    return (uint64_t)fd + 1;
}

void ct_library_unlock(uint64_t handle) {
    if (handle && handle <= (uint64_t)INT_MAX + 1) close((int)(handle - 1));
}

uint64_t ct_library_stamp(const uint8_t *path, uint64_t len) {
    char name[PATH_MAX];
    struct stat s;
    if (!copy_path(name, path, len) || stat(name, &s)) return 0;
    return ((uint64_t)s.st_mtim.tv_sec * 1000000000 + s.st_mtim.tv_nsec) ^ s.st_ino;
}

enum { KEY = 32, NONCE = 12, TAG = 16, OVERHEAD = NONCE + TAG };

// Concurrent first writes serialize on the directory. Only publish a
// complete, synced key and never follow a link or read a shared file.
static bool load_key(unsigned char *key, bool create) {
    const char *config = getenv("XDG_CONFIG_HOME");
    char base[PATH_MAX];
    if (!config || *config != '/') {
        const char *home = getenv("HOME");
        if (!home || *home != '/' || snprintf(base, sizeof base, "%s/.config", home) >= PATH_MAX) return false;
        config = base;
    }
    if (create && mkdir(config, 0700) && errno != EEXIST) return false;
    int parent = open(config, O_DIRECTORY | O_CLOEXEC);
    if (parent < 0) return false;
    const char *sub = "com.flygethu.cliptools";
    if (create) (void)mkdirat(parent, sub, 0700);
    int dir = openat(parent, sub, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(parent);
    if (dir < 0) return false;
    bool ok = false;
    struct stat s;
    int flags = O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
    if (fstat(dir, &s) || s.st_uid != geteuid() || (s.st_mode & 0077) || flock(dir, LOCK_EX)) goto done;
    const char *name = "http-v1.key";
    int fd = openat(dir, name, flags | O_RDONLY);
    if (fd >= 0) {
        ok = !fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_uid == geteuid() && !(s.st_mode & 0077)
            && s.st_size == KEY && read(fd, key, KEY) == KEY;
        close(fd);
    } else if (create && errno == ENOENT && RAND_bytes(key, KEY) == 1) {
        fd = openat(dir, ".", O_TMPFILE | O_WRONLY | O_CLOEXEC, 0600);
        if (fd >= 0) {
            ok = write(fd, key, KEY) == KEY && !fsync(fd) && !linkat(fd, "", dir, name, AT_EMPTY_PATH);
            close(fd);
        } else {
            fd = openat(dir, name, flags | O_WRONLY | O_EXCL | O_CREAT, 0600);
            if (fd >= 0) {
                ok = write(fd, key, KEY) == KEY && !fsync(fd);
                if (!ok) unlinkat(dir, name, 0);
                close(fd);
            }
        }
        if (ok) ok = !fsync(dir);
    }
done:
    close(dir);
    return ok;
}

uint64_t ct_library_protect(const uint8_t *data, uint64_t n, uint8_t *out, uint64_t cap) {
    if (!out || (!data && n) || n > INT_MAX / 2 || 4 * ((n + OVERHEAD + 2) / 3) >= cap) return 0;
    unsigned char key[KEY], *buf = malloc(n + OVERHEAD);
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int written = 0, extra = 0;
    uint64_t result = 0;
    if (ctx && buf && load_key(key, true) && RAND_bytes(buf, NONCE) == 1 &&
        EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, key, buf) &&
        EVP_EncryptUpdate(ctx, buf + NONCE, &written, data, (int)n) &&
        EVP_EncryptFinal_ex(ctx, buf + NONCE + written, &extra) &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, TAG, buf + NONCE + n)) {
        int encoded = EVP_EncodeBlock(out, buf, (int)n + OVERHEAD);
        if (encoded > 0) result = (uint64_t)encoded + 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(key, KEY);
    free(buf);
    return result;
}

uint64_t ct_library_unprotect(const uint8_t *data, uint64_t n, uint8_t *out, uint64_t cap) {
    if (!data || !out || n < 40 || n > INT_MAX / 2 || n % 4) return 0;
    unsigned char key[KEY], *buf = malloc(n);
    if (!buf) return 0;
    int len = EVP_DecodeBlock(buf, data, (int)n);
    if (data[n - 1] == '=') --len;
    if (data[n - 2] == '=') --len;
    int written = 0, extra = 0;
    uint64_t result = 0;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (ctx && len >= OVERHEAD && (uint64_t)(len - OVERHEAD) < cap && load_key(key, false) &&
        EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, key, buf) &&
        EVP_DecryptUpdate(ctx, buf + NONCE, &written, buf + NONCE, len - OVERHEAD) &&
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, TAG, buf + len - TAG) &&
        EVP_DecryptFinal_ex(ctx, buf + NONCE + written, &extra)) {
        memcpy(out, buf + NONCE, written);
        out[written] = 0;
        result = (uint64_t)written + 1;
    }
    EVP_CIPHER_CTX_free(ctx);
    OPENSSL_cleanse(key, KEY);
    OPENSSL_cleanse(buf, n);
    free(buf);
    return result;
}

// A launcher and an API process may coexist per data directory. The launcher
// hands off imported cURL only in memory, never as an argument or temporary file.
#import "mac_common.h"
#include <CommonCrypto/CommonDigest.h>
#include <crt_externs.h>
#include <fcntl.h>
#include <libproc.h>
#include <os/lock.h>
#include <poll.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

enum Role { Launcher, Workspace };
enum Command { Activate = 1, Import, CloseWorkspace };
enum { MaxCurl = 4 * 1024 * 1024, TransferMS = 10000 };

typedef struct {
    uint32_t command;
    uint32_t length;
} Message;

typedef struct {
    char lockPath[PATH_MAX];
    struct sockaddr_un address;
} Endpoint;

static enum Role role;
static Endpoint endpoints[2];
static int instanceLock = -1;
static dispatch_source_t listener;
static char executable[PROC_PIDPATHINFO_MAXSIZE];
static NSTask *launched;
static atomic_bool sending, stopping;
static os_unfair_lock inboxLock = OS_UNFAIR_LOCK_INIT;
static bool activatePending, closePending;
static NSMutableData *incoming;

uint32_t ct_has_arg(const uint8_t *arg, uint64_t len) {
    if (!arg || !len) return 0;
    char **args = *_NSGetArgv();
    for (int i = 1; i < *_NSGetArgc(); ++i) {
        if (strlen(args[i]) == len && !memcmp(args[i], arg, len)) return 1;
    }
    return 0;
}

static uint64_t now_ms(void) {
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / NSEC_PER_MSEC;
}

// AF_UNIX names have a 104-byte limit. Put short names in Darwin's private
// per-user temporary directory, so a read-only history can still be opened.
static bool init_endpoints(NSString *directory) {
    if (!directory.length || !directory.fileSystemRepresentation) return false;
    char root[PATH_MAX], temp[PATH_MAX];
    if (!realpath(directory.fileSystemRepresentation, root)) {
        NSFileManager *files = NSFileManager.defaultManager;
        if (errno != ENOENT || ![files createDirectoryAtPath:directory withIntermediateDirectories:YES
                                                   attributes:@{NSFilePosixPermissions: @0700} error:nil] ||
            !realpath(directory.fileSystemRepresentation, root)) return false;
    }
    size_t count = confstr(_CS_DARWIN_USER_TEMP_DIR, temp, sizeof temp);
    if (!count || count > sizeof temp) return false;
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(root, (CC_LONG)strlen(root), digest);
    char prefix[33];
    for (int i = 0; i < 16; ++i) snprintf(prefix + 2 * i, 3, "%02x", digest[i]);
    for (enum Role which = Launcher; which <= Workspace; ++which) {
        Endpoint *ep = &endpoints[which];
        struct sockaddr_un *address = &ep->address;
        int len = snprintf(address->sun_path, sizeof address->sun_path, "%sct-%s-%d", temp, prefix, which);
        if (len <= 0 || (size_t)len >= sizeof address->sun_path) return false;
        address->sun_family = AF_UNIX;
        address->sun_len = SUN_LEN(address);
        len = snprintf(ep->lockPath, sizeof ep->lockPath, "%s.lock", address->sun_path);
        if (len <= 0 || (size_t)len >= sizeof ep->lockPath) return false;
    }
    return proc_pidpath(getpid(), executable, sizeof executable) > 0;
}

// F_GETLK ties the kernel-supplied peer PID to this directory and role. Never
// open our own role's lock again: closing another fd drops POSIX record locks.
static pid_t owner(enum Role which) {
    int fd = open(endpoints[which].lockPath, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return 0;
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    bool held = !fcntl(fd, F_GETLK, &lock) && lock.l_type == F_WRLCK;
    close(fd);
    return held ? lock.l_pid : 0;
}

static pid_t verified_peer(int fd) {
    uid_t uid;
    gid_t gid;
    pid_t pid = 0;
    socklen_t len = sizeof pid;
    char path[PROC_PIDPATHINFO_MAXSIZE];
    if (getpeereid(fd, &uid, &gid) || uid != geteuid() ||
        getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &len) || pid <= 0 || pid == getpid() ||
        proc_pidpath(pid, path, sizeof path) <= 0 || strcmp(path, executable)) return 0;
    return pid;
}

static bool configure_socket(int fd) {
    int enabled = 1;
    return !fcntl(fd, F_SETFD, FD_CLOEXEC) && !fcntl(fd, F_SETFL, O_NONBLOCK) &&
           !setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof enabled);
}

static bool transfer(int fd, void *bytes, size_t size, bool writing, uint64_t deadline) {
    uint8_t *at = bytes;
    while (size && now_ms() < deadline) {
        struct pollfd event = {fd, writing ? POLLOUT : POLLIN, 0};
        int ready = poll(&event, 1, 25);
        if (!ready || (ready < 0 && errno == EINTR)) continue;
        if (ready < 0) return false;
        ssize_t n = writing ? send(fd, at, size, 0) : recv(fd, at, size, 0);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (n <= 0) return false;
        at += n;
        size -= n;
    }
    return !size;
}

static bool send_message(enum Role target, enum Command command, NSMutableData *payload, uint64_t deadline) {
    struct sockaddr_un *address = &endpoints[target].address;
    while (now_ms() < deadline && (command == CloseWorkspace || !atomic_load(&stopping))) {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return false;
        if (!configure_socket(fd)) {
            close(fd);
            return false;
        }
        if (connect(fd, (struct sockaddr *)address, address->sun_len)) {
            int reason = errno;
            close(fd);
            if (reason != ENOENT && reason != ECONNREFUSED && reason != EAGAIN) return false;
            usleep(20000);
            continue;
        }
        pid_t peer = verified_peer(fd);
        Message header = {command, (uint32_t)payload.length};
        uint8_t accepted = 0;
        bool ok = peer && peer == owner(target) &&
                  transfer(fd, &header, sizeof header, true, deadline) &&
                  transfer(fd, payload.mutableBytes, header.length, true, deadline) &&
                  transfer(fd, &accepted, 1, false, deadline) && accepted;
        close(fd);
        return ok;
    }
    return false;
}

static void receive_message(int fd, pid_t peer, uint64_t deadline) {
    Message header;
    if (!transfer(fd, &header, sizeof header, false, deadline)) return;
    if (header.command == Activate && !header.length) {
        os_unfair_lock_lock(&inboxLock);
        activatePending = true;
        os_unfair_lock_unlock(&inboxLock);
        uint8_t accepted = 1;
        transfer(fd, &accepted, 1, true, deadline);
        return;
    }
    if (role != Workspace || owner(Launcher) != peer) return;
    NSMutableData *payload = nil;
    if (header.command == Import && header.length && header.length <= MaxCurl) {
        payload = [NSMutableData dataWithLength:header.length];
        if (!payload || !transfer(fd, payload.mutableBytes, header.length, false, deadline)) return;
    } else if (header.command != CloseWorkspace || header.length) {
        return;
    }
    uint8_t accepted = 0;
    os_unfair_lock_lock(&inboxLock);
    if (header.command == CloseWorkspace) {
        closePending = true;
        accepted = 1;
    } else if (!incoming && !closePending) {
        incoming = payload;
        activatePending = true;
        accepted = 1;
    }
    os_unfair_lock_unlock(&inboxLock);
    transfer(fd, &accepted, 1, true, deadline);
}

// The API process may still be opening its first Metal window when the
// launcher exits. Receive Close immediately and act on it once the UI is ready.
static void accept_messages(int socketFd) {
    for (int i = 0; i < 4; ++i) {
        int fd = accept(socketFd, NULL, NULL);
        if (fd < 0) break;
        pid_t peer = verified_peer(fd);
        if (!peer || !configure_socket(fd)) {
            close(fd);
            continue;
        }
        uint64_t deadline = now_ms() + TransferMS;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            @autoreleasepool { receive_message(fd, peer, deadline); }
            close(fd);
        });
    }
}

uint32_t ct_single_instance(const uint8_t *key, uint64_t len) {
    if (instanceLock >= 0) return 1;
    if (!key || !len || len >= PATH_MAX || memchr(key, 0, len)) return 0;
    @autoreleasepool {
        if (!init_endpoints(ct_string(key, len))) return 0;
    }
    static const uint8_t flag[] = "--http-window";
    role = ct_has_arg(flag, sizeof flag - 1) ? Workspace : Launcher;
    Endpoint *ep = &endpoints[role];
    int lockFd = -1;
    struct stat info;
    for (int attempt = 0; attempt < 2; ++attempt) {
        lockFd = open(ep->lockPath, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
        if (lockFd < 0) return 0;
        struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
        if (fcntl(lockFd, F_SETLK, &lock)) {
            int reason = errno;
            close(lockFd);
            if (reason == EACCES || reason == EAGAIN) send_message(role, Activate, nil, now_ms() + 1500);
            return 0;
        }
        if (fstat(lockFd, &info) || !S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_nlink > 1) {
            close(lockFd);
            return 0;
        }
        // The previous owner may have unlinked its lock between our open and
        // F_SETLK. Only publish a socket for the inode still visible by name.
        if (info.st_nlink) break;
        close(lockFd);
        lockFd = -1;
    }
    if (lockFd < 0) return 0;
    // Only the exclusive owner may remove a stale socket after a crash.
    struct sockaddr_un *address = &ep->address;
    if (!lstat(address->sun_path, &info) &&
        (!S_ISSOCK(info.st_mode) || info.st_uid != geteuid() || unlink(address->sun_path))) {
        unlink(ep->lockPath);
        close(lockFd);
        return 0;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0 || !configure_socket(fd) || bind(fd, (struct sockaddr *)address, address->sun_len)) {
        if (fd >= 0) close(fd);
        unlink(ep->lockPath);
        close(lockFd);
        return 0;
    }
    if (!listen(fd, 8)) {
        listener = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, fd, 0,
                                          dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0));
    }
    if (!listener) {
        unlink(address->sun_path);
        close(fd);
        unlink(ep->lockPath);
        close(lockFd);
        return 0;
    }
    instanceLock = lockFd;
    dispatch_source_set_event_handler(listener, ^{ accept_messages(fd); });
    dispatch_source_set_cancel_handler(listener, ^{ close(fd); });
    dispatch_resume(listener);
    return 1;
}

uint32_t ct_instance_activate_poll(void) {
    if (!listener || (role == Workspace && !ct_mac_window())) return 0;
    os_unfair_lock_lock(&inboxLock);
    bool activate = activatePending, quit = closePending;
    activatePending = closePending = false;
    os_unfair_lock_unlock(&inboxLock);
    if (role == Workspace && (activate || quit)) {
        NSWindow *window = ct_mac_window();
        if (quit) [window performClose:nil];
        else {
            if (window.isMiniaturized) [window deminiaturize:nil];
            [NSApp activate];
            [window makeKeyAndOrderFront:nil];
        }
    }
    return activate && !quit;
}

uint64_t ct_workspace_curl(uint8_t *out, uint64_t cap) {
    if (role != Workspace) return 0;
    os_unfair_lock_lock(&inboxLock);
    uint64_t size = incoming.length;
    if (size && out && cap >= size) {
        memcpy(out, incoming.bytes, size);
        [incoming resetBytesInRange:NSMakeRange(0, size)];
        incoming = nil;
    }
    os_unfair_lock_unlock(&inboxLock);
    return size;
}

uint32_t ct_workspace_open(const uint8_t *curl, uint64_t len) {
    if (role != Launcher || instanceLock < 0 || len > MaxCurl || (len && !curl)) return 0;
    if (atomic_exchange(&sending, true)) return !len;
    @autoreleasepool {
        pid_t pid = owner(Workspace);
        if (!pid && !launched.running) {
            launched = [NSTask new];
            launched.executableURL = [NSURL fileURLWithFileSystemRepresentation:executable
                                                                   isDirectory:NO relativeToURL:nil];
            launched.arguments = @[@"--http-window"];
            if (![launched launchAndReturnError:nil]) {
                launched = nil;
                atomic_store(&sending, false);
                return 0;
            }
        }
        if (NSApp.isActive) {
            NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:
                                         pid ? pid : launched.processIdentifier];
            if ([app.executableURL.path isEqualToString:@(executable)]) [NSApp yieldActivationToApplication:app];
            else if (!pid && NSBundle.mainBundle.bundleIdentifier)
                [NSApp yieldActivationToApplicationWithBundleIdentifier:NSBundle.mainBundle.bundleIdentifier];
        }
        NSMutableData *payload = len ? [NSMutableData dataWithBytes:curl length:len] : nil;
        uint64_t deadline = now_ms() + TransferMS;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            bool ok = send_message(Workspace, len ? Import : Activate, payload, deadline);
            [payload resetBytesInRange:NSMakeRange(0, payload.length)];
            if (!ok && !atomic_load(&stopping)) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    ct_mac_event("workspace_transfer_failed");
                    ct_mac_notice(@"API 窗口未确认接收，请检查后再试");
                });
            }
            atomic_store(&sending, false);
        });
    }
    return 1;
}

void ct_workspace_minimize(void) {
    if (role == Workspace) [ct_mac_window() miniaturize:nil];
}

void ct_workspace_close(void) {
    if (!listener) return;
    atomic_store(&stopping, true);
    if (role == Launcher && (launched.running || owner(Workspace))) {
        // A freshly spawned process may not have bound its socket yet. Keep
        // our role lock until the child has authenticated and accepted Close.
        send_message(Workspace, CloseWorkspace, nil, now_ms() + 2500);
    }
    dispatch_source_cancel(listener);
    listener = nil;
    unlink(endpoints[role].address.sun_path);
    unlink(endpoints[role].lockPath);
    close(instanceLock);
    instanceLock = -1;
}

#import "mac_transport.h"
#include "../grpc_frame.h"
#include <fcntl.h>
#include <crt_externs.h>
#include <signal.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { GRPC_REPLY_LIMIT = 6 * 1024 * 1024 };

// Only the helper shipped with this bundle may run. No PATH search, shell,
// arguments or temporary files. Both ends of the socket are private.
static const char *helper_path(void) {
    NSURL *bundle = NSBundle.mainBundle.bundleURL.URLByResolvingSymlinksInPath;
    if (![bundle.pathExtension.lowercaseString isEqualToString:@"app"]) return NULL;
    NSURL *file = [bundle URLByAppendingPathComponent:@"Contents/Helpers/cliptools-grpc"];
    if (![file.path isEqualToString:file.URLByResolvingSymlinksInPath.path]) return NULL;
    return file.path.fileSystemRepresentation;
}

static pid_t launch_helper(int channel, char *mode) {
    const char *path = helper_path();
    if (!path || access(path, X_OK)) return -1;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) return -1;
    posix_spawnattr_t attrs;
    pid_t pid = -1;
    if (posix_spawnattr_init(&attrs) == 0) {
        char *argv[] = { (char *)path, mode, NULL };
        if (!posix_spawnattr_setflags(&attrs, POSIX_SPAWN_CLOEXEC_DEFAULT) &&
            !posix_spawn_file_actions_adddup2(&actions, channel, STDIN_FILENO) &&
            !posix_spawn_file_actions_adddup2(&actions, channel, STDOUT_FILENO) &&
            !posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0)) {
            if (posix_spawn(&pid, path, &actions, &attrs, argv, mode ? *_NSGetEnviron() : NULL)) pid = -1;
        }
        posix_spawnattr_destroy(&attrs);
    }
    posix_spawn_file_actions_destroy(&actions);
    return pid;
}

// The Go client consumes its entire request before writing a response. Poll
// both phases so cancelling a blocked large write is as quick as a blocked read.
static BOOL exchange(CTRequest *request, int fd, NSData *frame, NSMutableData *reply, uint64_t deadline) {
    size_t sent = 0;
    uint8_t buffer[16384];
    while (!atomic_load(&request->cancelled) && clock_gettime_nsec_np(CLOCK_MONOTONIC) < deadline) {
        BOOL writing = sent < frame.length;
        struct pollfd target = {fd, writing ? POLLOUT : POLLIN, 0};
        int ready = poll(&target, 1, 30);
        if (ready == 0 || (ready < 0 && errno == EINTR)) continue;
        if (ready < 0) return NO;
        ssize_t n = writing ? write(fd, (const uint8_t *)frame.bytes + sent, frame.length - sent)
                            : read(fd, buffer, sizeof(buffer));
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n < 0) return NO;
        if (!n) return !writing && reply.length >= 48;
        if (writing) {
            sent += n;
            if (sent == frame.length) shutdown(fd, SHUT_WR);
        } else {
            if (reply.length + n > GRPC_REPLY_LIMIT) return NO;
            [reply appendBytes:buffer length:n];
        }
    }
    return NO;
}

void ct_mac_grpc(CTRequest *request) {
    NSData *url = [request.url dataUsingEncoding:NSUTF8StringEncoding];
    NSData *headers = [request.headers dataUsingEncoding:NSUTF8StringEncoding];
    CTGrpcRequest fields = {
        .timeout_ms = request.timeoutMS, .insecure = request.insecure,
        .url = {url.bytes, url.length}, .headers = {headers.bytes, headers.length},
        .body = {request.body.bytes, request.body.length}
    };
    size_t length;
    uint8_t *encoded = ct_grpc_encode(fields, &length);
    if (!encoded) {
        [request fail:CT_REQUEST_FAILED message:@"无法编码 gRPC 请求，请检查地址、元数据、正文大小和超时"];
        return;
    }
    NSData *frame = [NSData dataWithBytesNoCopy:encoded length:length freeWhenDone:YES];

    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) {
        [request fail:CT_REQUEST_FAILED message:@"无法创建 gRPC 通信通道"];
        return;
    }
    pid_t pid = -1;
    if (!fcntl(pair[0], F_SETNOSIGPIPE, 1) && !fcntl(pair[0], F_SETFL, O_NONBLOCK) &&
        !atomic_load(&request->cancelled)) pid = launch_helper(pair[1], NULL);
    close(pair[1]);
    if (pid <= 0) {
        close(pair[0]);
        [request fail:CT_REQUEST_FAILED message:@"无法启动内置 gRPC 客户端，请检查应用包是否完整"];
        return;
    }

    // Let grpc-go report DeadlineExceeded before forcing a stalled client down.
    uint64_t deadline = clock_gettime_nsec_np(CLOCK_MONOTONIC) + (request.timeoutMS + 1000ull) * NSEC_PER_MSEC;
    NSMutableData *reply = [NSMutableData data];
    BOOL ok = exchange(request, pair[0], frame, reply, deadline);
    close(pair[0]);
    if (!ok) kill(pid, SIGKILL);
    int status;
    pid_t result;
    do {
        result = waitpid(pid, &status, 0);
    } while (result < 0 && errno == EINTR);
    if (ok && result == pid && WIFEXITED(status) && !WEXITSTATUS(status)) {
        request.result = reply;
    } else if (clock_gettime_nsec_np(CLOCK_MONOTONIC) >= deadline) {
        [request fail:CT_REQUEST_TIMEOUT message:@"gRPC 请求超时"];
    } else {
        [request fail:CT_REQUEST_FAILED message:@"内置 gRPC 客户端通信失败"];
    }
}

// Vault commands use the same verified bundle location. The public executable
// does not forward the host-only management mode.
int32_t ct_vault_cli(void) {
    char **args = *_NSGetArgv();
    if (*_NSGetArgc() < 2 || (strcmp(args[1], "--vault-mcp") &&
        strcmp(args[1], "run") && strcmp(args[1], "env"))) return -1;
    @autoreleasepool {
        const char *path = helper_path();
        if (path) execv(path, args);
    }
    fprintf(stderr, "cliptools: use the installed app executable with its helper\n");
    return 1;
}

static int vault_fd = -1;
static pid_t vault_pid = -1;

void ct_vault_close(void) {
    if (vault_fd != -1) { close(vault_fd); vault_fd = -1; }
    if (vault_pid > 0) {
        for (int i = 0; i < 80; ++i) {
            if (waitpid(vault_pid, NULL, WNOHANG) == vault_pid) { vault_pid = -1; return; }
            usleep(10000);
        }
        kill(vault_pid, SIGTERM);
        waitpid(vault_pid, NULL, 0);
        vault_pid = -1;
    }
}

static bool vault_start(void) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) return false;
    struct timeval timeout = {.tv_sec = 12};
    if (!fcntl(pair[0], F_SETNOSIGPIPE, 1) && !fcntl(pair[0], F_SETFD, FD_CLOEXEC) &&
        !setsockopt(pair[0], SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) &&
        !setsockopt(pair[0], SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout))) {
        vault_pid = launch_helper(pair[1], "--vault-host");
    }
    close(pair[1]);
    if (vault_pid <= 0) { close(pair[0]); return false; }
    vault_fd = pair[0];
    return true;
}

static bool transfer_bytes(const void *send_bytes, void *receive_bytes, size_t count) {
    for (size_t pos = 0; pos < count;) {
        ssize_t n = send_bytes ? write(vault_fd, (const uint8_t *)send_bytes + pos, count - pos)
                               : read(vault_fd, (uint8_t *)receive_bytes + pos, count - pos);
        if (n == -1 && errno == EINTR) continue;
        if (n <= 0) return false;
        pos += n;
    }
    return true;
}

uint64_t ct_vault_call(const uint8_t *request, uint64_t length, uint8_t *out, uint64_t capacity) {
    if (!request || length == 0 || length >= 2 * 1024 * 1024 || memchr(request, '\n', length) || !out) return 0;
    @autoreleasepool {
        if (vault_fd == -1 && !vault_start()) return 0;
        uint32_t n = 0;
        if (transfer_bytes(request, NULL, length) && transfer_bytes("\n", NULL, 1) &&
            transfer_bytes(NULL, &n, sizeof(n)) && n && n <= capacity &&
            transfer_bytes(NULL, out, n)) return n;
        // The last write may have committed. Never replay it after a timeout.
        ct_vault_close();
        return 0;
    }
}

#include "../update_channel.h"
uint32_t ct_update_step(uint32_t action) {
    if (action==1 && update_socket<0) {
        int pair[2];
        if (socketpair(AF_UNIX,SOCK_STREAM,0,pair)) return 0;
        if (fcntl(pair[0],F_SETFD,FD_CLOEXEC) || fcntl(pair[1],F_SETFD,FD_CLOEXEC)) {
            close(pair[0]); close(pair[1]); return 0;
        }
        update_child=launch_helper(pair[1],"--desktop-update");
        close(pair[1]);
        if (update_child<0) { close(pair[0]); return 0; }
        update_socket=pair[0];
    }
    return update_channel(action);
}

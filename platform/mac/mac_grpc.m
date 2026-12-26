#import "mac_transport.h"
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

enum { GRPC_REPLY_LIMIT = 6 * 1024 * 1024 };

// Only the helper shipped with this bundle may run. No PATH search, shell,
// arguments or temporary files. Both ends of the socket are private.
static pid_t launch_helper(int channel) {
    NSURL *bundle = NSBundle.mainBundle.bundleURL.URLByResolvingSymlinksInPath;
    if (![bundle.pathExtension.lowercaseString isEqualToString:@"app"]) return -1;
    NSURL *file = [bundle URLByAppendingPathComponent:@"Contents/Helpers/cliptools-grpc"];
    if (![file.path isEqualToString:file.URLByResolvingSymlinksInPath.path]) return -1;
    const char *path = file.fileSystemRepresentation;
    if (!path || access(path, X_OK)) return -1;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) return -1;
    posix_spawnattr_t attrs;
    pid_t pid = -1;
    if (posix_spawnattr_init(&attrs) == 0) {
        char *argv[] = { (char *)path, NULL };
        if (!posix_spawnattr_setflags(&attrs, POSIX_SPAWN_CLOEXEC_DEFAULT) &&
            !posix_spawn_file_actions_adddup2(&actions, channel, STDIN_FILENO) &&
            !posix_spawn_file_actions_adddup2(&actions, channel, STDOUT_FILENO) &&
            !posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0)) {
            if (posix_spawn(&pid, path, &actions, &attrs, argv, NULL)) pid = -1;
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
    if (url.length > 65536 || headers.length > (1 << 20) || request.body.length > CT_BODY_LIMIT) {
        [request fail:CT_REQUEST_FAILED message:@"gRPC 地址、元数据和正文上限分别为 64 KiB、1 MiB 和 4 MiB"];
        return;
    }
    uint32_t lengths[] = {request.timeoutMS, request.insecure, (uint32_t)url.length,
                          (uint32_t)headers.length, (uint32_t)request.body.length};
    NSMutableData *frame = [NSMutableData dataWithBytes:lengths length:sizeof(lengths)];
    [frame appendData:url];
    [frame appendData:headers];
    if (request.body) [frame appendData:request.body];

    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) {
        [request fail:CT_REQUEST_FAILED message:@"无法创建 gRPC 通信通道"];
        return;
    }
    pid_t pid = -1;
    if (!fcntl(pair[0], F_SETNOSIGPIPE, 1) && !fcntl(pair[0], F_SETFL, O_NONBLOCK) &&
        !atomic_load(&request->cancelled)) pid = launch_helper(pair[1]);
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

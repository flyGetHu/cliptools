// One private, nonblocking connection to the bundled helper per request.
// Neither command-line arguments, the environment nor temporary files carry request data.
#define _GNU_SOURCE
#include "linux_grpc.h"
#include "../grpc_frame.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { MAX_REPLY = 6 << 20 };
static struct {
    pid_t pid;
    int fd;
    uint64_t deadline;
    uint8_t *request, *reply;
    size_t sent, total, received, capacity;
} rpc = { .fd = -1 };

static uint64_t now_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

void linux_grpc_cancel(void) {
    if (rpc.fd >= 0) close(rpc.fd);
    if (rpc.pid > 0) {
        kill(rpc.pid, SIGKILL);
        while (waitpid(rpc.pid, NULL, 0) < 0 && errno == EINTR) {}
    }
    free(rpc.request);
    free(rpc.reply);
    memset(&rpc, 0, sizeof rpc);
    rpc.fd = -1;
}

#include "../update_channel.h"
extern char **environ;
static bool launch_process(int *fd,pid_t *pid,bool updating) {
    char file[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", file, sizeof file);
    if (n <= 0 || n >= PATH_MAX) return false;
    file[n] = 0;
    char *base = strrchr(file, '/');
    if (!base || (size_t)(base + 1 - file) + sizeof "cliptools-grpc" > sizeof file) return false;
    strcpy(base + 1, "cliptools-grpc");
    struct stat st;
    if (lstat(file, &st) || !S_ISREG(st.st_mode) || (st.st_mode & 0022) ||
        (st.st_uid != geteuid() && st.st_uid != 0)) return false;

    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) return false;
    *fd = pair[0];
    posix_spawn_file_actions_t actions;
    bool ok = false;
    if (!posix_spawn_file_actions_init(&actions)) {
        char *args[] = {file, updating ? "--desktop-update":NULL, NULL}, *env[] = {NULL};
        pid_t child;
        ok = !fcntl(pair[0], F_SETFL, O_NONBLOCK) &&
             !posix_spawn_file_actions_adddup2(&actions, pair[1], STDIN_FILENO) &&
             !posix_spawn_file_actions_adddup2(&actions, pair[1], STDOUT_FILENO) &&
             !posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) &&
             !posix_spawn_file_actions_addclosefrom_np(&actions, 3) &&
             !posix_spawn(&child, file, &actions, NULL, args, updating ? environ:env);
        if (ok) *pid = child;
        posix_spawn_file_actions_destroy(&actions);
    }
    close(pair[1]);
    return ok;
}

static bool launch(void) { return launch_process(&rpc.fd,&rpc.pid,false); }

uint32_t ct_update_step(uint32_t action) {
    if (action==1 && update_socket<0 && !launch_process(&update_socket,&update_child,true)) {
        if (update_socket>=0) close(update_socket);
        update_socket=-1;
    }
    return update_channel(action);
}

bool linux_grpc_start(const uint8_t *url, size_t ul, const uint8_t *headers, size_t hl,
                      const uint8_t *body, size_t bl, uint32_t timeout, uint32_t insecure) {
    CTGrpcRequest request = {
        .timeout_ms = timeout, .insecure = insecure,
        .url = {url, ul}, .headers = {headers, hl}, .body = {body, bl}
    };
    rpc.request = ct_grpc_encode(request, &rpc.total);
    if (!rpc.request) return false;
    rpc.deadline = now_ms() + timeout + 1500; // the helper enforces the RPC's own deadline
    return launch();
}

// Limit work per UI frame. Transfer ownership only after EOF and a clean exit.
int linux_grpc_poll(uint8_t **result, size_t *len) {
    if (now_ms() >= rpc.deadline) return -2;
    for (int i = 0; i < 16; ++i) {
        if (rpc.sent < rpc.total) {
            ssize_t n = send(rpc.fd, rpc.request + rpc.sent, rpc.total - rpc.sent, MSG_NOSIGNAL);
            if (n <= 0) return n < 0 && (errno == EAGAIN || errno == EINTR) ? 1 : -1;
            rpc.sent += n;
            if (rpc.sent == rpc.total) {
                free(rpc.request);
                rpc.request = NULL;
                shutdown(rpc.fd, SHUT_WR);
            }
            continue;
        }
        if (rpc.received == rpc.capacity) {
            size_t cap = rpc.capacity ? rpc.capacity * 2 : 16384;
            if (cap > MAX_REPLY) cap = MAX_REPLY + 1;
            uint8_t *buf = realloc(rpc.reply, cap);
            if (!buf) return -1;
            rpc.reply = buf;
            rpc.capacity = cap;
        }
        ssize_t n = recv(rpc.fd, rpc.reply + rpc.received, rpc.capacity - rpc.received, 0);
        if (n < 0) return errno == EAGAIN || errno == EINTR ? 1 : -1;
        if (n > 0) {
            rpc.received += n;
            if (rpc.received > MAX_REPLY) return -1;
            continue;
        }
        int status;
        pid_t ended = waitpid(rpc.pid, &status, WNOHANG);
        if (!ended || (ended < 0 && errno == EINTR)) return 1;
        rpc.pid = 0;
        if (ended < 0 || !WIFEXITED(status) || WEXITSTATUS(status) || rpc.received < 48) return -1;
        *result = rpc.reply;
        *len = rpc.received;
        rpc.reply = NULL;
        return 2;
    }
    return 1;
}

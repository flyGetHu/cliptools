#define _GNU_SOURCE
#include <stdint.h>
#include <stdbool.h>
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
#include "../update_channel.h"
extern char **environ;
static bool launch_process(int *fd,pid_t *pid) {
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
        char *args[] = {file, "--desktop-update", NULL};
        pid_t child;
        ok = !fcntl(pair[0], F_SETFL, O_NONBLOCK) &&
             !posix_spawn_file_actions_adddup2(&actions, pair[1], STDIN_FILENO) &&
             !posix_spawn_file_actions_adddup2(&actions, pair[1], STDOUT_FILENO) &&
             !posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) &&
             !posix_spawn_file_actions_addclosefrom_np(&actions, 3) &&
             !posix_spawn(&child, file, &actions, NULL, args, environ);
        if (ok) *pid = child;
        posix_spawn_file_actions_destroy(&actions);
    }
    close(pair[1]);
    return ok;
}
uint32_t ct_update_step(uint32_t action) {
    if (action==1 && update_socket<0 && !launch_process(&update_socket,&update_child)) {
        if (update_socket>=0) close(update_socket);
        update_socket=-1;
    }
    return update_channel(action);
}

// One short, non-interactive CLI check, owned and polled by the UI thread.
#pragma once
#include "update.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

static pid_t update_pid;
static int update_pipe = -1;

static int32_t start_update_check(const char *gh) {
    if (update_pid || !gh) return -1;
    char *args[] = {(char *)gh, "api", "--hostname", "github.com", CT_RELEASE_API,
                    "--jq", CT_RELEASE_QUERY, NULL};
    // Use the local CLI login. Never inherit API keys or per-command gh token overrides.
    const char *names[] = {"HOME", "XDG_CONFIG_HOME", "GH_CONFIG_DIR", "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS"};
    char *env[] = {"PATH=/usr/bin:/bin", "GH_PROMPT_DISABLED=1", "GH_NO_UPDATE_NOTIFIER=1",
                   "GH_NO_EXTENSION_UPDATE_NOTIFIER=1", "GH_NO_INTERACTIVE=1",
                   NULL, NULL, NULL, NULL, NULL, NULL};
    int count = 5;
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        const char *value = getenv(names[i]);
        if (!value || !*value) continue;
        char *entry = malloc(strlen(names[i]) + strlen(value) + 2);
        if (!entry) break;
        strcpy(entry, names[i]);
        strcat(entry, "=");
        strcat(entry, value);
        env[count++] = entry;
    }
    int fd[2];
    int32_t result = -1;
    if (pipe(fd) == 0) {
        posix_spawn_file_actions_t actions;
        posix_spawnattr_t attrs;
        if (fd[0] > STDERR_FILENO && fd[1] > STDERR_FILENO &&
            fcntl(fd[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(fd[1], F_SETFD, FD_CLOEXEC) == 0 &&
            fcntl(fd[0], F_SETFL, O_NONBLOCK) == 0 && posix_spawn_file_actions_init(&actions) == 0) {
            if (posix_spawnattr_init(&attrs) == 0) {
                pid_t pid;
                if (!posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) &&
                    !posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) &&
                    !posix_spawn_file_actions_adddup2(&actions, fd[1], STDOUT_FILENO) &&
#ifdef __APPLE__
                    !posix_spawnattr_setflags(&attrs, POSIX_SPAWN_CLOEXEC_DEFAULT) &&
#else
                    !posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1) &&
#endif
                    !posix_spawn(&pid, gh, &actions, &attrs, args, env)) {
                    update_pid = pid;
                    update_pipe = fd[0];
                    result = 1;
                }
                posix_spawnattr_destroy(&attrs);
            }
            posix_spawn_file_actions_destroy(&actions);
        }
        close(fd[1]);
        if (result < 0) close(fd[0]);
    }
    for (int i = 5; i < count; ++i) free(env[i]);
    return result;
}

static int32_t launch_update_check(void) {
    const char *paths[] = {"/usr/bin/gh", "/usr/local/bin/gh", "/opt/homebrew/bin/gh"};
    for (size_t i = 0; i < sizeof(paths) / sizeof(*paths); ++i) {
        if (access(paths[i], X_OK) == 0) return start_update_check(paths[i]);
    }
    return -2;
}

static void close_update_check(void) {
    if (update_pipe >= 0) close(update_pipe);
    update_pipe = -1;
    update_pid = 0;
}

static void stop_update_check(void) {
    if (!update_pid) return;
    int status;
    pid_t pid;
    do { pid = waitpid(update_pid, &status, WNOHANG); } while (pid < 0 && errno == EINTR);
    if (pid == 0) {
        kill(update_pid, SIGKILL);
        while (waitpid(update_pid, &status, 0) < 0 && errno == EINTR) {}
    }
    close_update_check();
}

// 0 pending, negative on failure, positive byte count on success. Reject truncated output.
static int32_t poll_update_check(uint8_t *out, uint64_t cap) {
    if (!update_pid) return -1;
    int status;
    pid_t pid = waitpid(update_pid, &status, WNOHANG);
    if (!pid || (pid < 0 && errno == EINTR)) return 0;
    ssize_t n = -1;
    if (pid > 0 && WIFEXITED(status) && !WEXITSTATUS(status) && out && cap && cap <= INT32_MAX) {
        n = read(update_pipe, out, cap);
    }
    close_update_check();
    return n > 0 && (uint64_t)n < cap ? (int32_t)n : -1;
}

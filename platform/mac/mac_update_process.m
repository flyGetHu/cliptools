#import "mac_transport.h"
#include <fcntl.h>
#include <crt_externs.h>
#include <signal.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
// Only the helper shipped with this bundle may run. No PATH search, shell,
// arguments or temporary files. Both ends of the socket are private.
static const char *helper_path(void) {
    NSURL *bundle = NSBundle.mainBundle.bundleURL.URLByResolvingSymlinksInPath;
    if (![bundle.pathExtension.lowercaseString isEqualToString:@"app"]) return NULL;
    NSURL *file = [bundle URLByAppendingPathComponent:@"Contents/Helpers/cliptools-update"];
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

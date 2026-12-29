// The helper sends R only after verification and staging. Only the desktop
// loop can acknowledge it. Closing the socket without Y aborts the update.
#pragma once
#include <errno.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
static pid_t update_child;
static int update_socket=-1;

static uint32_t update_channel(uint32_t action) {
    if (update_socket<0) return 0;
    if (action==3) {
        int ok=send(update_socket,"Y",1,MSG_NOSIGNAL)==1;
        close(update_socket);
        update_socket=-1;
        return ok ? 2:0;
    }
    char byte;
    ssize_t got=recv(update_socket,&byte,1,MSG_PEEK|MSG_DONTWAIT);
    if (got==1 && byte=='R') return 2;
    if (got<0 && (errno==EAGAIN || errno==EINTR)) return 1;
    if (waitpid(update_child,NULL,WNOHANG)==0) return 1;
    close(update_socket);
    update_socket=-1;
    return 0;
}

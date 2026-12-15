/*
 * net_posix.c - socket per git-shared-live su POSIX. Vedi net.h.
 */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE /* INADDR_LOOPBACK, nascosto da _POSIX_C_SOURCE */
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "net.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

int net_start(void)
{
    /* una connessione chiusa dal browser non deve fermare live */
    (void)signal(SIGPIPE, SIG_IGN);
    return 0;
}

void net_stop(void)
{
}

static int nonblocking(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);

    return ((fl >= 0) && (fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0)) ? 0 : -1;
}

int net_listen(unsigned port, NetSock_t *out, unsigned *bound)
{
    struct sockaddr_in a;
    socklen_t len = (socklen_t)sizeof a;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0) {
        return -1;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((unsigned short)port);
    if ((bind(fd, (struct sockaddr *)&a, (socklen_t)sizeof a) != 0) ||
        (listen(fd, 16) != 0) || (nonblocking(fd) != 0) ||
        (getsockname(fd, (struct sockaddr *)&a, &len) != 0)) {
        (void)close(fd);
        return -1;
    }
    *bound = ntohs(a.sin_port);
    *out = (NetSock_t)fd;
    return 0;
}

int net_accept(NetSock_t l, NetSock_t *c)
{
    int fd = accept((int)l, NULL, NULL);

    if (fd < 0) {
        return 0;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (nonblocking(fd) != 0) {
        (void)close(fd);
        return 0;
    }
    *c = (NetSock_t)fd;
    return 1;
}

long net_recv(NetSock_t s, char *buf, size_t n)
{
    ssize_t got = recv((int)s, buf, n, 0);

    if (got >= 0) {
        return (long)got;
    }
    return ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == EINTR))
               ? NET_AGAIN
               : NET_ERROR;
}

long net_send(NetSock_t s, const char *buf, size_t n)
{
    ssize_t put = send((int)s, buf, n, MSG_NOSIGNAL);

    if (put >= 0) {
        return (long)put;
    }
    return ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == EINTR))
               ? NET_AGAIN
               : NET_ERROR;
}

void net_close(NetSock_t s)
{
    if (s != NET_NONE) {
        (void)shutdown((int)s, SHUT_RDWR);
        (void)close((int)s);
    }
}

int net_wait(const NetSock_t *rd, size_t nrd, const NetSock_t *wr, size_t nwr,
             unsigned ms, unsigned char *rd_ok, unsigned char *wr_ok)
{
    fd_set r;
    fd_set w;
    struct timeval tv;
    size_t i;
    int top = -1;
    int n;

    FD_ZERO(&r);
    FD_ZERO(&w);
    for (i = 0U; i < nrd; i++) {
        FD_SET((int)rd[i], &r);
        top = ((int)rd[i] > top) ? (int)rd[i] : top;
    }
    for (i = 0U; i < nwr; i++) {
        FD_SET((int)wr[i], &w);
        top = ((int)wr[i] > top) ? (int)wr[i] : top;
    }
    tv.tv_sec = (time_t)(ms / 1000U);
    tv.tv_usec = (suseconds_t)(ms % 1000U) * 1000;
    n = select(top + 1, &r, &w, NULL, &tv);
    if (n < 0) {
        return (errno == EINTR) ? 0 : -1;
    }
    for (i = 0U; i < nrd; i++) {
        rd_ok[i] = FD_ISSET((int)rd[i], &r) ? 1U : 0U;
    }
    for (i = 0U; i < nwr; i++) {
        wr_ok[i] = FD_ISSET((int)wr[i], &w) ? 1U : 0U;
    }
    return n;
}

int net_open_browser(const char *url)
{
#ifdef __APPLE__
    const char *prog = "open";
#else
    const char *prog = "xdg-open";
#endif
    pid_t pid = fork();
    pid_t child;

    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        /* doppio fork: live non aspetta il browser e non lascia zombie */
        child = fork();
        if (child == 0) {
            (void)execlp(prog, prog, url, (char *)NULL);
        }
        _exit(0);
    }
    (void)waitpid(pid, NULL, 0);
    return 0;
}

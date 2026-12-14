/*
 * net_win.c - socket per git-shared-live su Windows (Winsock 2). Vedi
 * net.h.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <stdlib.h>
#include <string.h>

#include "net.h"

int net_start(void)
{
    WSADATA wd;

    return (WSAStartup(MAKEWORD(2, 2), &wd) == 0) ? 0 : -1;
}

void net_stop(void)
{
    (void)WSACleanup();
}

static int nonblocking(SOCKET s)
{
    u_long on = 1UL;

    return (ioctlsocket(s, FIONBIO, &on) == 0) ? 0 : -1;
}

int net_listen(unsigned port, NetSock_t *out, unsigned *bound)
{
    struct sockaddr_in a;
    int len = (int)sizeof a;
    BOOL excl = TRUE;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    if (s == INVALID_SOCKET) {
        return -1;
    }
    /* nessun altro processo sulla stessa porta (SO_REUSEADDR di Windows
     * lo permetterebbe) */
    (void)setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl,
                     (int)sizeof excl);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((u_short)port);
    if ((bind(s, (struct sockaddr *)&a, (int)sizeof a) != 0) ||
        (listen(s, 16) != 0) || (nonblocking(s) != 0) ||
        (getsockname(s, (struct sockaddr *)&a, &len) != 0)) {
        (void)closesocket(s);
        return -1;
    }
    *bound = ntohs(a.sin_port);
    *out = (NetSock_t)s;
    return 0;
}

int net_accept(NetSock_t l, NetSock_t *c)
{
    SOCKET s = accept((SOCKET)l, NULL, NULL);

    if (s == INVALID_SOCKET) {
        return 0;
    }
    if (nonblocking(s) != 0) {
        (void)closesocket(s);
        return 0;
    }
    *c = (NetSock_t)s;
    return 1;
}

long net_recv(NetSock_t s, char *buf, size_t n)
{
    int got = recv((SOCKET)s, buf, (n > 65536U) ? 65536 : (int)n, 0);

    if (got >= 0) {
        return (long)got;
    }
    return (WSAGetLastError() == WSAEWOULDBLOCK) ? NET_AGAIN : NET_ERROR;
}

long net_send(NetSock_t s, const char *buf, size_t n)
{
    int put = send((SOCKET)s, buf, (n > 65536U) ? 65536 : (int)n, 0);

    if (put >= 0) {
        return (long)put;
    }
    return (WSAGetLastError() == WSAEWOULDBLOCK) ? NET_AGAIN : NET_ERROR;
}

void net_close(NetSock_t s)
{
    if (s != NET_NONE) {
        (void)shutdown((SOCKET)s, SD_BOTH);
        (void)closesocket((SOCKET)s);
    }
}

int net_wait(const NetSock_t *rd, size_t nrd, const NetSock_t *wr, size_t nwr,
             unsigned ms, unsigned char *rd_ok, unsigned char *wr_ok)
{
    fd_set r;
    fd_set w;
    struct timeval tv;
    size_t i;
    int n;

    if ((nrd + nwr) == 0U) {
        Sleep((DWORD)ms); /* select di Winsock non accetta insiemi vuoti */
        return 0;
    }
    FD_ZERO(&r);
    FD_ZERO(&w);
    for (i = 0U; i < nrd; i++) {
        FD_SET((SOCKET)rd[i], &r);
    }
    for (i = 0U; i < nwr; i++) {
        FD_SET((SOCKET)wr[i], &w);
    }
    tv.tv_sec = (long)(ms / 1000U);
    tv.tv_usec = (long)(ms % 1000U) * 1000L;
    n = select(0, &r, &w, NULL, &tv);
    if (n == SOCKET_ERROR) {
        return -1;
    }
    for (i = 0U; i < nrd; i++) {
        rd_ok[i] = FD_ISSET((SOCKET)rd[i], &r) ? 1U : 0U;
    }
    for (i = 0U; i < nwr; i++) {
        wr_ok[i] = FD_ISSET((SOCKET)wr[i], &w) ? 1U : 0U;
    }
    return n;
}

int net_open_browser(const char *url)
{
    int len = MultiByteToWideChar(CP_UTF8, 0, url, -1, NULL, 0);
    wchar_t *w;
    HINSTANCE h;

    if (len <= 0) {
        return -1;
    }
    w = malloc((size_t)len * sizeof *w);
    if (w == NULL) {
        return -1;
    }
    (void)MultiByteToWideChar(CP_UTF8, 0, url, -1, w, len);
    h = ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    free(w);
    return ((INT_PTR)h > 32) ? 0 : -1;
}

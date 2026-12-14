/*
 * net.h - socket del sistema per il server di git-shared-live (D-149,
 * REQ-F-045): net_win.c su Winsock, net_posix.c su POSIX.
 *
 * Solo quello che serve a un server HTTP minimo su 127.0.0.1: una socket
 * in ascolto, connessioni non bloccanti, un'attesa su tutte con select.
 * In live/ e non in utils/: il core non usa la rete e non deve portarsi
 * dietro la libreria delle socket.
 */
#ifndef GS_LIVE_NET_H
#define GS_LIVE_NET_H

#include <stddef.h>
#include <stdint.h>

/* Una socket: SOCKET su Windows, descrittore su POSIX. */
typedef uintptr_t NetSock_t;
#define NET_NONE (~(NetSock_t)0)

/* Esito di net_recv e net_send oltre ai byte. */
#define NET_AGAIN  (-1L) /* niente adesso: si riprova */
#define NET_ERROR  (-2L)

/* All'avvio e alla fine (WSAStartup, WSACleanup). 0 = riuscito. */
int net_start(void);
void net_stop(void);

/* Socket in ascolto su 127.0.0.1:port (0 = la sceglie il sistema), non
 * bloccante; *bound = la porta. 0 = riuscito. */
int net_listen(unsigned port, NetSock_t *s, unsigned *bound);

/* Una connessione in attesa, non bloccante: 1 = in *c, 0 = nessuna. */
int net_accept(NetSock_t l, NetSock_t *c);

/* Byte letti (0 = chiusa dall'altra parte), NET_AGAIN o NET_ERROR. */
long net_recv(NetSock_t s, char *buf, size_t n);

/* Byte scritti, NET_AGAIN o NET_ERROR. */
long net_send(NetSock_t s, const char *buf, size_t n);

void net_close(NetSock_t s);

/*
 * Attende al piu' ms millisecondi che una socket di rd sia leggibile o
 * una di wr scrivibile; rd_ok[i], wr_ok[i] = 1 per quelle pronte (al piu'
 * 64 in tutto). Ritorna il numero di pronte, 0 allo scadere, -1 errore.
 */
int net_wait(const NetSock_t *rd, size_t nrd, const NetSock_t *wr, size_t nwr,
             unsigned ms, unsigned char *rd_ok, unsigned char *wr_ok);

/* Apre url nel browser dell'utente, senza aspettare. 0 = lanciato. */
int net_open_browser(const char *url);

#endif /* GS_LIVE_NET_H */

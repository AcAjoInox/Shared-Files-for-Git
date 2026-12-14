/*
 * http.h - server HTTP minimo di git-shared-live (D-149, REQ-F-045).
 *
 * Solo 127.0.0.1, solo GET, una richiesta per connessione (Connection:
 * close), al piu' HTTP_CLIENTS connessioni insieme e HTTP_REQ_MAX byte per
 * richiesta. Ogni richiesta deve avere il token (?t=<token>) e un header
 * Host 127.0.0.1:<porta> o localhost:<porta> (DNS rebinding); nessun
 * header CORS. Percorsi:
 *   /                    la pagina, incorporata (live_page)
 *   /state               lo stato in JSON
 *   /events?since=<n>    gli eventi dopo n, in JSON; se non ce ne sono la
 *                        risposta aspetta fino a poll_ms (long polling)
 * Un thread solo: http_serve attende sulle socket e torna.
 */
#ifndef GS_LIVE_HTTP_H
#define GS_LIVE_HTTP_H

#include <stddef.h>

#include "net.h"
#include "str.h"

/* Byte al piu' di una richiesta (riga e header). */
#define HTTP_REQ_MAX 8192U
/* Connessioni aperte insieme; le altre si chiudono subito. */
#define HTTP_CLIENTS 16U
/* Tempo per mandare la richiesta, in ms. */
#define HTTP_READ_MS 10000U
/* Cifre esadecimali del token. */
#define HTTP_TOKEN_LEN 32U

/* Che cosa live da' al server. */
typedef struct {
    /* lo stato intero, JSON, in *json */
    void (*state)(void *ctx, Str_t *json);
    /* gli eventi dopo since, JSON, in *json: 1 se c'e' una risposta,
     * 0 se non c'e' ancora niente (con force = 1 risponde comunque) */
    int (*events)(void *ctx, unsigned long long since, int force, Str_t *json);
    void *ctx;
} HttpApi_t;

typedef struct {
    NetSock_t s;
    Str_t in;                 /* la richiesta letta */
    Str_t out;                /* la risposta da mandare */
    size_t sent;
    int st;                   /* HTTP_ST_* in http.c */
    unsigned long long since; /* /events in attesa */
    unsigned long long until; /* ms: fine dell'attesa o della lettura */
} HttpConn_t;

typedef struct {
    NetSock_t l;
    unsigned port;
    char token[HTTP_TOKEN_LEN + 1U];
    unsigned poll_ms;         /* attesa di /events */
    HttpConn_t c[HTTP_CLIENTS];
    size_t n;
} HttpSrv_t;

/* In ascolto su 127.0.0.1:port (0 = la sceglie il sistema), con un token
 * nuovo. 0 = riuscito. */
int http_open(HttpSrv_t *s, unsigned port, unsigned poll_ms);

void http_close(HttpSrv_t *s);

/* Attende al piu' ms le socket, poi accetta, legge, risponde, scrive. */
void http_serve(HttpSrv_t *s, const HttpApi_t *api, unsigned ms);

/* Aggiunge s a out come stringa JSON, tra virgolette. */
void http_json_str(Str_t *out, const char *s);

#endif /* GS_LIVE_HTTP_H */

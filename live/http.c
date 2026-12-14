/*
 * http.c - server HTTP minimo di git-shared-live (D-149). Vedi http.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "sys.h"

/* La pagina, incorporata da tools/embed.c (live/page.html). */
extern const char *const live_page[];

enum {
    HTTP_ST_READ = 0, /* si legge la richiesta */
    HTTP_ST_POLL,     /* /events aspetta eventi */
    HTTP_ST_WRITE     /* si manda la risposta, poi si chiude */
};

/* Cosa la pagina puo' fare: solo il suo script e le richieste a questo
 * server. Il token nell'indirizzo non esce con il Referer. */
static const char page_headers[] =
    "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; "
    "style-src 'unsafe-inline'; connect-src 'self'; img-src data:\r\n"
    "Referrer-Policy: no-referrer\r\n";

int http_open(HttpSrv_t *s, unsigned port, unsigned poll_ms)
{
    static const char hex[] = "0123456789abcdef";
    uint8_t raw[HTTP_TOKEN_LEN / 2U];
    size_t i;

    memset(s, 0, sizeof *s);
    s->l = NET_NONE;
    s->poll_ms = poll_ms;
    if (sys_random(raw, sizeof raw) != GS_OK) {
        return -1;
    }
    for (i = 0U; i < sizeof raw; i++) {
        s->token[2U * i] = hex[raw[i] >> 4];
        s->token[(2U * i) + 1U] = hex[raw[i] & 0x0FU];
    }
    s->token[HTTP_TOKEN_LEN] = '\0';
    if (net_start() != 0) {
        return -1;
    }
    if (net_listen(port, &s->l, &s->port) != 0) {
        net_stop();
        return -1;
    }
    return 0;
}

static void conn_drop(HttpSrv_t *s, size_t k)
{
    net_close(s->c[k].s);
    str_free(&s->c[k].in);
    str_free(&s->c[k].out);
    s->c[k] = s->c[s->n - 1U];
    s->n--;
}

void http_close(HttpSrv_t *s)
{
    while (s->n > 0U) {
        conn_drop(s, 0U);
    }
    if (s->l != NET_NONE) {
        net_close(s->l);
        s->l = NET_NONE;
        net_stop();
    }
}

void http_json_str(Str_t *out, const char *p)
{
    unsigned char c;

    str_addch(out, '"');
    for (; *p != '\0'; p++) {
        c = (unsigned char)*p;
        if ((c == '"') || (c == '\\')) {
            str_addch(out, '\\');
            str_addch(out, (char)c);
        } else if ((c < 0x20U) || (c == '<') || (c == '>') || (c == '&')) {
            str_addf(out, "\\u%04x", (unsigned)c);
        } else {
            str_addch(out, (char)c);
        }
    }
    str_addch(out, '"');
}

/* La risposta in c->out, da mandare. */
static void respond(HttpConn_t *c, int code, const char *reason, const char *type,
                    const char *extra, const char *const *parts, const char *body)
{
    size_t len = 0U;
    size_t i;

    for (i = 0U; (parts != NULL) && (parts[i] != NULL); i++) {
        len += strlen(parts[i]);
    }
    if (body != NULL) {
        len += strlen(body);
    }
    str_reset(&c->out);
    str_addf(&c->out,
             "HTTP/1.1 %d %s\r\n"
             "Content-Type: %s\r\n"
             "Content-Length: %u\r\n"
             "Cache-Control: no-store\r\n"
             "X-Content-Type-Options: nosniff\r\n"
             "Connection: close\r\n"
             "%s\r\n",
             code, reason, type, (unsigned)len, (extra != NULL) ? extra : "");
    for (i = 0U; (parts != NULL) && (parts[i] != NULL); i++) {
        str_add(&c->out, parts[i]);
    }
    if (body != NULL) {
        str_add(&c->out, body);
    }
    c->sent = 0U;
    c->st = HTTP_ST_WRITE;
}

static void respond_text(HttpConn_t *c, int code, const char *reason)
{
    char body[64];

    (void)snprintf(body, sizeof body, "%d %s\n", code, reason);
    respond(c, code, reason, "text/plain; charset=utf-8",
            (code == 405) ? "Allow: GET\r\n" : NULL, NULL, body);
}

static void respond_json(HttpConn_t *c, const Str_t *json)
{
    respond(c, 200, "OK", "application/json; charset=utf-8", NULL, NULL,
            str_cstr(json));
}

/* Il valore dell'header name (minuscole, con i due punti) in out. 0 se
 * manca. */
static int header(const char *head, const char *name, Str_t *out)
{
    const size_t nl = strlen(name);
    const char *p = strstr(head, "\r\n");
    const char *e;
    size_t i;

    while ((p != NULL) && (p[2] != '\r') && (p[2] != '\0')) {
        p += 2;
        e = strstr(p, "\r\n");
        if (e == NULL) {
            break;
        }
        for (i = 0U; (i < nl) && ((size_t)(e - p) > i); i++) {
            char c = p[i];

            if ((c >= 'A') && (c <= 'Z')) {
                c = (char)(c - 'A' + 'a');
            }
            if (c != name[i]) {
                break;
            }
        }
        if (i == nl) {
            p += nl;
            while ((*p == ' ') || (*p == '\t')) {
                p++;
            }
            str_reset(out);
            str_addn(out, p, (size_t)(e - p));
            while ((out->len > 0U) && ((out->buf[out->len - 1U] == ' ') ||
                                       (out->buf[out->len - 1U] == '\t'))) {
                str_setlen(out, out->len - 1U);
            }
            return 1;
        }
        p = e;
    }
    return 0;
}

/* Il parametro name della query (fino a '&'), in out. 0 se manca. */
static int param(const char *query, const char *name, Str_t *out)
{
    const size_t nl = strlen(name);
    const char *p = query;
    const char *e;

    while ((p != NULL) && (*p != '\0')) {
        e = strchr(p, '&');
        if ((strncmp(p, name, nl) == 0) && (p[nl] == '=')) {
            str_reset(out);
            str_addn(out, p + nl + 1U, (e != NULL) ? (size_t)(e - (p + nl + 1U))
                                                    : strlen(p + nl + 1U));
            return 1;
        }
        p = (e != NULL) ? (e + 1) : NULL;
    }
    return 0;
}

/* Confronto del token in tempo costante. */
static int token_ok(const HttpSrv_t *s, const Str_t *t)
{
    unsigned diff = 0U;
    size_t i;

    if (t->len != HTTP_TOKEN_LEN) {
        return 0;
    }
    for (i = 0U; i < HTTP_TOKEN_LEN; i++) {
        diff |= (unsigned)(unsigned char)(t->buf[i] ^ s->token[i]);
    }
    return diff == 0U;
}

static int host_ok(const HttpSrv_t *s, const Str_t *host)
{
    char a[40];
    char b[40];

    (void)snprintf(a, sizeof a, "127.0.0.1:%u", s->port);
    (void)snprintf(b, sizeof b, "localhost:%u", s->port);
    return str_eq(host, a) || str_eq(host, b);
}

/* Una richiesta completa in c->in: la risposta, o l'attesa di /events. */
static void handle(HttpSrv_t *s, HttpConn_t *c, const HttpApi_t *api,
                   unsigned long long now)
{
    Str_t method = STR_INIT;
    Str_t path = STR_INIT;
    Str_t value = STR_INIT;
    Str_t json = STR_INIT;
    const char *p = str_cstr(&c->in);
    const char *sp1 = strchr(p, ' ');
    const char *sp2 = (sp1 != NULL) ? strchr(sp1 + 1, ' ') : NULL;
    const char *eol = strstr(p, "\r\n");
    const char *q;
    unsigned long long since = 0ULL;
    size_t i;

    if ((sp1 == NULL) || (sp2 == NULL) || (eol == NULL) || (sp2 > eol) ||
        (strncmp(sp2 + 1, "HTTP/1.", 7U) != 0)) {
        respond_text(c, 400, "Bad Request");
        goto exit;
    }
    str_addn(&method, p, (size_t)(sp1 - p));
    str_addn(&path, sp1 + 1, (size_t)(sp2 - (sp1 + 1)));
    if (!str_eq(&method, "GET")) {
        respond_text(c, 405, "Method Not Allowed");
        goto exit;
    }
    if (!header(p, "host:", &value) || !host_ok(s, &value)) {
        respond_text(c, 403, "Forbidden");
        goto exit;
    }
    q = strchr(str_cstr(&path), '?');
    if ((q == NULL) || !param(q + 1, "t", &value) || !token_ok(s, &value)) {
        respond_text(c, 403, "Forbidden");
        goto exit;
    }
    str_setlen(&path, (size_t)(q - str_cstr(&path)));
    if (str_eq(&path, "/")) {
        respond(c, 200, "OK", "text/html; charset=utf-8", page_headers, live_page,
                NULL);
    } else if (str_eq(&path, "/state")) {
        api->state(api->ctx, &json);
        respond_json(c, &json);
    } else if (str_eq(&path, "/events")) {
        if (!param(q + 1, "since", &value) || (value.len == 0U) || (value.len > 19U)) {
            respond_text(c, 400, "Bad Request");
            goto exit;
        }
        for (i = 0U; i < value.len; i++) {
            if ((value.buf[i] < '0') || (value.buf[i] > '9')) {
                respond_text(c, 400, "Bad Request");
                goto exit;
            }
            since = (since * 10ULL) + (unsigned long long)(value.buf[i] - '0');
        }
        if (api->events(api->ctx, since, 0, &json)) {
            respond_json(c, &json);
        } else {
            c->st = HTTP_ST_POLL;
            c->since = since;
            c->until = now + s->poll_ms;
        }
    } else {
        respond_text(c, 404, "Not Found");
    }

exit:
    str_free(&json);
    str_free(&value);
    str_free(&path);
    str_free(&method);
}

/* Manda quello che si puo'; 0 se la connessione e' finita. */
static int flush_out(HttpConn_t *c)
{
    long put;

    while (c->sent < c->out.len) {
        put = net_send(c->s, c->out.buf + c->sent, c->out.len - c->sent);
        if (put == NET_AGAIN) {
            return 1;
        }
        if (put <= 0L) {
            return 0;
        }
        c->sent += (size_t)put;
    }
    return 0; /* tutta mandata: si chiude */
}

void http_serve(HttpSrv_t *s, const HttpApi_t *api, unsigned ms)
{
    NetSock_t rd[HTTP_CLIENTS + 1U];
    NetSock_t wr[HTTP_CLIENTS];
    size_t rk[HTTP_CLIENTS + 1U];
    size_t wk[HTTP_CLIENTS];
    unsigned char rok[HTTP_CLIENTS + 1U];
    unsigned char wok[HTTP_CLIENTS];
    unsigned char drop[HTTP_CLIENTS];
    char buf[2048];
    Str_t json = STR_INIT;
    unsigned long long now;
    NetSock_t ns;
    HttpConn_t *c;
    size_t nrd = 0U;
    size_t nwr = 0U;
    size_t k;
    long got;
    int listen_ok = 0;

    rd[nrd] = s->l;
    rk[nrd] = HTTP_CLIENTS;
    nrd++;
    for (k = 0U; k < s->n; k++) {
        if (s->c[k].st == HTTP_ST_WRITE) {
            wr[nwr] = s->c[k].s;
            wk[nwr] = k;
            nwr++;
        } else {
            rd[nrd] = s->c[k].s; /* anche chi aspetta: si vede se chiude */
            rk[nrd] = k;
            nrd++;
        }
    }
    memset(rok, 0, sizeof rok);
    memset(wok, 0, sizeof wok);
    memset(drop, 0, sizeof drop);
    if (net_wait(rd, nrd, wr, nwr, ms, rok, wok) < 0) {
        goto exit;
    }
    now = sys_now_ms();
    for (k = 0U; k < nwr; k++) {
        if (wok[k] && !flush_out(&s->c[wk[k]])) {
            drop[wk[k]] = 1U;
        }
    }
    for (k = 1U; k < nrd; k++) {
        if (!rok[k]) {
            continue;
        }
        c = &s->c[rk[k]];
        got = net_recv(c->s, buf, sizeof buf);
        if ((got == 0L) || (got == NET_ERROR)) {
            drop[rk[k]] = 1U; /* chiusa dall'altra parte */
        } else if ((got > 0L) && (c->st == HTTP_ST_READ)) {
            str_addn(&c->in, buf, (size_t)got);
            if (c->in.len > HTTP_REQ_MAX) {
                respond_text(c, 431, "Request Header Fields Too Large");
            } else if (strstr(str_cstr(&c->in), "\r\n\r\n") != NULL) {
                handle(s, c, api, now);
            } else {
                /* il resto arriva dopo */
            }
        } else {
            /* dopo la richiesta: si ignora */
        }
    }
    listen_ok = rok[0];
    /* attese di /events: eventi nuovi o tempo scaduto */
    for (k = 0U; k < s->n; k++) {
        c = &s->c[k];
        if (drop[k]) {
            continue;
        }
        if ((c->st == HTTP_ST_READ) && (now >= c->until)) {
            drop[k] = 1U;
        } else if ((c->st == HTTP_ST_POLL) &&
                   api->events(api->ctx, c->since, now >= c->until, &json)) {
            respond_json(c, &json);
            str_reset(&json);
        } else {
            /* ancora in attesa */
        }
        if ((c->st == HTTP_ST_WRITE) && (c->sent == 0U) && !flush_out(c)) {
            drop[k] = 1U; /* risposta corta: mandata subito */
        }
    }
    for (k = s->n; k > 0U; k--) {
        if (drop[k - 1U]) {
            conn_drop(s, k - 1U);
        }
    }
    /* connessioni nuove, dopo i drop: gli indici sopra non cambiano */
    while (listen_ok && net_accept(s->l, &ns)) {
        if (s->n >= HTTP_CLIENTS) {
            net_close(ns); /* troppe insieme */
            continue;
        }
        c = &s->c[s->n];
        memset(c, 0, sizeof *c);
        c->s = ns;
        c->st = HTTP_ST_READ;
        c->until = now + HTTP_READ_MS;
        s->n++;
    }

exit:
    str_free(&json);
}

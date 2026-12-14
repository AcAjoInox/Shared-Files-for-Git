/*
 * live.c - git-shared-live (D-149, REQ-F-045): il gruppo dal vivo
 * ("git shared live", con il dispatch di D-124).
 *
 * Un processo che resta acceso. All'avvio visita il gruppo come maps
 * (group.h): status --porcelain in ogni repo. Poi guarda, ogni
 * LIVE_TICK_MS, senza lanciare processi se nulla cambia:
 *   - il registro degli eventi di ogni repo (.git/shared/events,
 *     REQ-F-044), con dimensione e data del file;
 *   - .gitshared e .git/config di ogni repo (un file nuovo, un peer nuovo);
 *   - il file della verita' del mutex di ogni file, nella cartella che le
 *     repo dichiarano con "# mutex-dir" (REQ-F-043);
 *   - la scadenza del mutex che le repo hanno detto.
 * Quando qualcosa cambia rilancia status nelle repo interessate, al piu'
 * una volta ogni LIVE_REFRESH_MS per repo, fino a MAPS_PARALLEL insieme.
 * Gli stati e le scadenze li calcola il core: live li confronta e basta.
 *
 * Ogni cosa che vede e' una riga numerata (formato nella pagina di
 * aiuto). Con --porcelain le righe vanno su stdout; altrimenti live tiene
 * le ultime LIVE_KEEP e le serve con un server HTTP minimo su 127.0.0.1
 * (http.h) alla pagina nel browser (live/page.html, incorporata): /state
 * e' lo stato di adesso come righe, /events le righe dopo un numero.
 *
 * Guarda soltanto: non scrive nelle repo, non riceve (status
 * --no-receive), non usa la rete. Testo scritto da altre repo (path, nomi,
 * campi degli eventi) solo nei caratteri sicuri (S-07).
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "err.h"
#include "group.h"
#include "help_text.h"
#include "http.h"
#include "mem.h"
#include "porc.h"
#include "proc.h"
#include "str.h"
#include "sys.h"

/* Ogni quanto si guardano i file. */
#define LIVE_TICK_MS 100U
/* Status di una repo al piu' una volta in questo intervallo. */
#define LIVE_REFRESH_MS 300U
/* Byte letti al piu' da un registro: 128 righe da GS_EVENT_LINE_MAX
 * (bounds.h del core, che live non include) per events ed events.1. */
#define LIVE_EVENTS_READ_MAX (2U * 128U * (4096U + 512U))
/* Righe tenute per /events: chi resta indietro di piu' rilegge /state. */
#define LIVE_KEEP 1024U
/* Attesa di /events senza eventi, in secondi. Per i test:
 * GIT_SHARED_TEST_LIVE_POLL. */
#define LIVE_POLL_S 25U

static const char usage_text[] =
    "usage: git shared live [--port <n>] [--no-browser] [--timeout <seconds>]\n"
    "   or: git shared live --porcelain [--timeout <seconds>]\n"
    "\n"
    "    --port <n>      listen on 127.0.0.1:<n> (default: a free port)\n"
    "    --no-browser    print the address, do not open the browser\n"
    "    --porcelain     no page: the lines on standard output\n"
    "    --timeout <seconds>  stop after that many seconds\n";

/* Una repo del gruppo, oltre a quello che ne tiene la mappa. */
typedef struct {
    unsigned long long out;  /* numero nelle righe, 0 = non ancora detta */
    SysStamp_t ev;           /* .git/shared/events */
    SysStamp_t ev1;          /* .git/shared/events.1 */
    SysStamp_t gs;           /* .gitshared */
    SysStamp_t cfg;          /* .git/config */
    unsigned long long seq;  /* ultimo evento del registro gia' visto */
    unsigned long long due;  /* ms: status da rilanciare da allora; 0 = no */
    unsigned long long last; /* ms dell'ultimo status */
} LiveRepo_t;

/* Il mutex di un file, dall'ultimo status che ne ha parlato. */
typedef struct {
    char id[PORC_ID_LEN + 1U];
    Str_t truth;             /* <mutex-dir>/<id>, "" se nessuna repo la dice */
    SysStamp_t truth_st;
    Str_t holder;            /* forma normale, "" = libero */
    unsigned long expires;   /* secondi dal 1970 */
    unsigned long asked;     /* scadenza per cui si e' gia' chiesto status */
    Str_t queue;             /* forma normale, elenco compatto */
    Str_t name;              /* come detto nella riga "file" */
} LiveFile_t;

/* Un legame repo-file e l'ultima riga detta. */
typedef struct {
    size_t ri;
    size_t fi;
    Str_t said;
} LiveLink_t;

/* Un evento letto in questo giro, detto dopo quelli piu' vecchi. */
typedef struct {
    unsigned long long ms;
    Str_t text;              /* "event <k> <resto>" */
} LiveEvent_t;

typedef struct {
    Map_t m;
    LiveRepo_t *r;           /* stesso indice di m.v */
    size_t rcap;
    LiveFile_t *f;
    size_t nf;
    LiveLink_t *l;
    size_t nl;
    unsigned long long n;    /* ultima riga detta */
    unsigned long long nrepo; /* repo dette */
    Str_t exe;
    int porcelain;           /* righe su stdout */
    Str_t keep[LIVE_KEEP];   /* le ultime righe, keep[n % LIVE_KEEP] */
    LiveEvent_t *ev;         /* eventi del giro, in attesa di essere detti */
    size_t nev;
    size_t evcap;
} Live_t;

/* ------------------------------------------------------------------------
 * Uscita
 * ------------------------------------------------------------------------ */

/* Una riga numerata: <n> <ms> <testo>. */
static void say(Live_t *lv, unsigned long long ms, const char *fmt, ...)
    GS_PRINTF(3, 4);

static void say(Live_t *lv, unsigned long long ms, const char *fmt, ...)
{
    Str_t line = STR_INIT;
    va_list ap;

    lv->n++;
    str_addf(&line, "%llu %llu ", lv->n, ms);
    va_start(ap, fmt);
    str_vaddf(&line, fmt, ap);
    va_end(ap);
    if (lv->porcelain) {
        puts(str_cstr(&line));
    }
    str_reset(&lv->keep[lv->n % LIVE_KEEP]);
    str_add(&lv->keep[lv->n % LIVE_KEEP], str_cstr(&line));
    str_free(&line);
}

static void printable(const char *p, Str_t *out)
{
    str_reset(out);
    str_add_printable(out, p);
}

/* ------------------------------------------------------------------------
 * Repo e file
 * ------------------------------------------------------------------------ */

static int repo_live(const Live_t *lv, size_t i)
{
    return lv->m.v[i].ok && !lv->m.v[i].dup;
}

static const char *repo_top(const Live_t *lv, size_t i)
{
    return str_cstr(&lv->m.v[i].porc.top);
}

/* Le strutture di live per le repo aggiunte alla mappa. */
static void repos_grow(Live_t *lv)
{
    size_t i;

    if (lv->m.n > lv->rcap) {
        lv->r = xrealloc(lv->r, lv->m.n * sizeof *lv->r);
        for (i = lv->rcap; i < lv->m.n; i++) {
            memset(&lv->r[i], 0, sizeof lv->r[i]);
        }
        lv->rcap = lv->m.n;
    }
}

static size_t file_find(const Live_t *lv, const char *id)
{
    size_t i;

    for (i = 0U; i < lv->nf; i++) {
        if (strcmp(lv->f[i].id, id) == 0) {
            return i;
        }
    }
    return lv->nf;
}

/* Il file con quell'ID; nuovo: la riga "file". */
static size_t file_get(Live_t *lv, const PorcFile_t *pf, unsigned long long ms)
{
    Str_t name = STR_INIT;
    size_t i = file_find(lv, pf->id);

    if (i == lv->nf) {
        lv->f = xrealloc(lv->f, (lv->nf + 1U) * sizeof *lv->f);
        memset(&lv->f[i], 0, sizeof lv->f[i]);
        memcpy(lv->f[i].id, pf->id, sizeof lv->f[i].id);
        lv->nf++;
        printable((pf->name.len > 0U) ? str_cstr(&pf->name) : str_cstr(&pf->path),
                  &name);
        str_add(&lv->f[i].name, (name.len > 0U) ? str_cstr(&name) : "-");
        say(lv, ms, "file %s %s", pf->id, str_cstr(&lv->f[i].name));
    }
    str_free(&name);
    return i;
}

/* Un file della porcelain che live segue: con un ID valido. */
static int file_followed(const PorcFile_t *pf)
{
    return !pf->invalid && (strlen(pf->id) == PORC_ID_LEN);
}

/* ------------------------------------------------------------------------
 * Registro degli eventi (REQ-F-044)
 * ------------------------------------------------------------------------ */

static void read_all(const char *path, Str_t *out)
{
    char buf[4096];
    FILE *f = sys_fopen(path, "rb");
    size_t got;

    str_reset(out);
    if (f == NULL) {
        return;
    }
    while (((got = fread(buf, 1U, sizeof buf, f)) > 0U) &&
           (out->len < LIVE_EVENTS_READ_MAX)) {
        str_addn(out, buf, got);
    }
    (void)fclose(f);
}

/* Numero in testa a p, fino allo spazio; 0 se non c'e'. */
static unsigned long long lead_number(const char **p)
{
    unsigned long long n = 0ULL;
    int digits = 0;

    while ((**p >= '0') && (**p <= '9') && (digits < 19)) {
        n = (n * 10ULL) + (unsigned long long)(**p - '0');
        (*p)++;
        digits++;
    }
    if ((digits == 0) || (**p != ' ')) {
        return 0ULL;
    }
    (*p)++;
    return n;
}

/* Il primo campo di p in out (fino allo spazio); p avanza oltre. */
static void field(const char **p, Str_t *out)
{
    str_reset(out);
    while ((**p != '\0') && (**p != ' ')) {
        str_addch(out, **p);
        (*p)++;
    }
    if (**p == ' ') {
        (*p)++;
    }
}

static void mark(Live_t *lv, size_t i, unsigned long long now)
{
    unsigned long long at = lv->r[i].last + LIVE_REFRESH_MS;

    if (lv->r[i].due == 0ULL) {
        lv->r[i].due = (at > now) ? at : now;
    }
}

/* Le repo che hanno il file id: status da rilanciare. */
static void mark_file(Live_t *lv, const char *id, unsigned long long now)
{
    size_t i;

    for (i = 0U; i < lv->m.n; i++) {
        if (repo_live(lv, i) && (porc_find(&lv->m.v[i].porc, id) != NULL)) {
            mark(lv, i, now);
        }
    }
}

/* Un evento da dire alla fine del giro. */
static void event_add(Live_t *lv, unsigned long long ms, unsigned long long k,
                      const char *rest)
{
    if (lv->nev == lv->evcap) {
        lv->evcap = (lv->evcap == 0U) ? 16U : (lv->evcap * 2U);
        lv->ev = xrealloc(lv->ev, lv->evcap * sizeof *lv->ev);
    }
    lv->ev[lv->nev].ms = ms;
    lv->ev[lv->nev].text = (Str_t)STR_INIT;
    str_addf(&lv->ev[lv->nev].text, "event %llu %s", k, rest);
    lv->nev++;
}

/*
 * Gli eventi del giro, in ordine di ora. Le repo si leggono una dopo
 * l'altra: senza ordinare, "D passa il turno ad A" uscirebbe dopo "A
 * prende il turno" se A viene prima nella mappa. Un evento scritto dopo la
 * lettura finisce nel giro dopo, con un'ora piu' tarda. Ordinamento per
 * inserzione, stabile: a parita' di ora resta l'ordine del registro.
 */
static void events_flush(Live_t *lv)
{
    size_t i;
    size_t j;
    LiveEvent_t e;

    for (i = 1U; i < lv->nev; i++) {
        e = lv->ev[i];
        for (j = i; (j > 0U) && (lv->ev[j - 1U].ms > e.ms); j--) {
            lv->ev[j] = lv->ev[j - 1U];
        }
        lv->ev[j] = e;
    }
    for (i = 0U; i < lv->nev; i++) {
        say(lv, lv->ev[i].ms, "%s", str_cstr(&lv->ev[i].text));
        str_free(&lv->ev[i].text);
    }
    lv->nev = 0U;
}

/*
 * Le righe di un registro (events.1 poi events) con numero > seq: in fila
 * per la fine del giro (speak != 0) e seguite da uno status dove serve.
 * Ritorna il numero piu' alto letto. Righe fuori forma: saltate (D-107).
 */
static unsigned long long events_scan(Live_t *lv, size_t i, const Str_t *text,
                                      unsigned long long seq, int speak,
                                      unsigned long long now)
{
    Str_t line = STR_INIT;
    Str_t ev = STR_INIT;
    Str_t id = STR_INIT;
    Str_t safe = STR_INIT;
    const char *p = str_cstr(text);
    const char *nl;
    const char *q;
    unsigned long long n;
    unsigned long long ms;
    unsigned long long top = 0ULL;

    while (*p != '\0') {
        nl = strchr(p, '\n');
        if (nl == NULL) {
            break; /* riga a meta': la si legge quando e' finita */
        }
        str_reset(&line);
        str_addn(&line, p, (size_t)(nl - p));
        p = nl + 1;
        q = str_cstr(&line);
        n = lead_number(&q);
        ms = lead_number(&q);
        if ((n == 0ULL) || (ms == 0ULL)) {
            continue;
        }
        top = (n > top) ? n : top;
        if (n <= seq) {
            continue;
        }
        printable(q, &safe);
        field(&q, &ev);
        field(&q, &id);
        if ((ev.len == 0U) || (id.len != PORC_ID_LEN)) {
            continue;
        }
        if (!speak) {
            continue; /* la storia di prima dell'avvio */
        }
        event_add(lv, ms, lv->r[i].out, str_cstr(&safe));
        mark(lv, i, now);
        /* Una versione nuova o un ingresso: cambia lo stato dei peer, che
         * nel loro registro non scrivono niente. */
        if (str_eq(&ev, "publish") || str_eq(&ev, "update") ||
            str_eq(&ev, "link") || str_eq(&ev, "unlink")) {
            mark_file(lv, str_cstr(&id), now);
        }
    }
    str_free(&safe);
    str_free(&id);
    str_free(&ev);
    str_free(&line);
    return top;
}

/* Il registro della repo i, se e' cambiato: le righe nuove. */
static void events_check(Live_t *lv, size_t i, int speak, unsigned long long now)
{
    Str_t path = STR_INIT;
    Str_t path1 = STR_INIT;
    Str_t text = STR_INIT;
    SysStamp_t st;
    SysStamp_t st1;
    unsigned long long top;
    unsigned long long t2;

    str_addf(&path, "%s/.git/shared/events", repo_top(lv, i));
    str_addf(&path1, "%s/.git/shared/events.1", repo_top(lv, i));
    (void)sys_file_stamp(str_cstr(&path), &st);
    (void)sys_file_stamp(str_cstr(&path1), &st1);
    if ((st.size == lv->r[i].ev.size) && (st.mtime == lv->r[i].ev.mtime) &&
        (st1.size == lv->r[i].ev1.size) && (st1.mtime == lv->r[i].ev1.mtime)) {
        goto exit;
    }
    lv->r[i].ev = st;
    lv->r[i].ev1 = st1;
    read_all(str_cstr(&path1), &text);
    top = events_scan(lv, i, &text, lv->r[i].seq, speak, now);
    read_all(str_cstr(&path), &text);
    t2 = events_scan(lv, i, &text, lv->r[i].seq, speak, now);
    top = (t2 > top) ? t2 : top;
    /* Un registro ripartito da capo (cancellato): si riparte dal suo. */
    lv->r[i].seq = top;

exit:
    str_free(&text);
    str_free(&path1);
    str_free(&path);
}

/* .gitshared e .git/config: un file o un peer nuovo. */
static void config_check(Live_t *lv, size_t i, unsigned long long now)
{
    Str_t path = STR_INIT;
    SysStamp_t gs;
    SysStamp_t cfg;

    str_addf(&path, "%s/.gitshared", repo_top(lv, i));
    (void)sys_file_stamp(str_cstr(&path), &gs);
    str_reset(&path);
    str_addf(&path, "%s/.git/config", repo_top(lv, i));
    (void)sys_file_stamp(str_cstr(&path), &cfg);
    if ((gs.size != lv->r[i].gs.size) || (gs.mtime != lv->r[i].gs.mtime) ||
        (cfg.size != lv->r[i].cfg.size) || (cfg.mtime != lv->r[i].cfg.mtime)) {
        lv->r[i].gs = gs;
        lv->r[i].cfg = cfg;
        mark(lv, i, now);
    }
    str_free(&path);
}

/* ------------------------------------------------------------------------
 * Mutex e legami
 * ------------------------------------------------------------------------ */

/* Il mutex dei file della repo i, dal suo status appena letto. */
static void mutex_take(Live_t *lv, size_t i)
{
    const PorcRepo_t *pr = &lv->m.v[i].porc;
    const PorcFile_t *pf;
    LiveFile_t *f;
    Str_t k = STR_INIT;
    const char *q;
    size_t j;
    size_t fi;

    for (j = 0U; j < pr->n; j++) {
        pf = &pr->files[j];
        fi = file_followed(pf) ? file_find(lv, pf->id) : lv->nf;
        if (fi == lv->nf) {
            continue;
        }
        f = &lv->f[fi];
        map_norm_path(str_cstr(&pf->mutex_holder), &f->holder);
        f->expires = (pf->mutex_holder.len > 0U) ? pf->mutex_expires : 0UL;
        str_reset(&f->queue);
        for (q = str_znext(&pf->mutex_queue, NULL); q != NULL;
             q = str_znext(&pf->mutex_queue, q)) {
            map_norm_path(q, &k);
            str_addz(&f->queue, str_cstr(&k));
        }
        if ((f->truth.len == 0U) && (pr->mutex_dir.len > 0U)) {
            str_addf(&f->truth, "%s/%s", str_cstr(&pr->mutex_dir), f->id);
            (void)sys_file_stamp(str_cstr(&f->truth), &f->truth_st);
        }
    }
    str_free(&k);
}

/* Il ruolo della repo i nel mutex del file f: -, holder:<scadenza>,
 * queue:<posto>. */
static void mutex_role(const Live_t *lv, size_t i, const LiveFile_t *f, Str_t *out)
{
    const char *q;
    size_t pos = 0U;

    if ((f->holder.len > 0U) &&
        (str_eq(&lv->m.v[i].top_key, str_cstr(&f->holder)) ||
         str_eq(&lv->m.v[i].key, str_cstr(&f->holder)))) {
        str_addf(out, "holder:%lu", f->expires);
        return;
    }
    for (q = str_znext(&f->queue, NULL); q != NULL; q = str_znext(&f->queue, q)) {
        pos++;
        if (str_eq(&lv->m.v[i].top_key, q) || str_eq(&lv->m.v[i].key, q)) {
            str_addf(out, "queue:%u", (unsigned)pos);
            return;
        }
    }
    str_addch(out, '-');
}

/* Il legame repo-file, o NULL. */
static LiveLink_t *link_find(Live_t *lv, size_t ri, size_t fi)
{
    size_t k;

    for (k = 0U; k < lv->nl; k++) {
        if ((lv->l[k].ri == ri) && (lv->l[k].fi == fi)) {
            return &lv->l[k];
        }
    }
    return NULL;
}

static LiveLink_t *link_new(Live_t *lv, size_t ri, size_t fi)
{
    lv->l = xrealloc(lv->l, (lv->nl + 1U) * sizeof *lv->l);
    lv->l[lv->nl].ri = ri;
    lv->l[lv->nl].fi = fi;
    str_init(&lv->l[lv->nl].said);
    lv->nl++;
    return &lv->l[lv->nl - 1U];
}

/*
 * Ogni legame che non e' piu' quello detto: la riga
 * "link <id> <repo> <stato> <versione> <mutex> <avviso>". Un legame che
 * sparisce (unlink, file tolto) diventa "none - - -".
 */
static void links_say(Live_t *lv, unsigned long long ms)
{
    static const char gone[] = "none - - -";
    Str_t now = STR_INIT;
    Str_t safe = STR_INIT;
    const PorcFile_t *pf;
    LiveLink_t *l;
    size_t i;
    size_t fi;

    for (i = 0U; i < lv->m.n; i++) {
        if (!repo_live(lv, i) || (lv->r[i].out == 0ULL)) {
            continue;
        }
        for (fi = 0U; fi < lv->nf; fi++) {
            pf = porc_find(&lv->m.v[i].porc, lv->f[fi].id);
            l = link_find(lv, i, fi);
            str_reset(&now);
            if ((pf != NULL) && file_followed(pf)) {
                printable(str_cstr(&pf->state), &safe);
                str_addf(&now, "%s %s ", str_cstr(&safe),
                         (pf->tip[0] != '\0') ? pf->tip : "-");
                mutex_role(lv, i, &lv->f[fi], &now);
                /* una versione annunciata da un peer e non ancora
                 * ricevuta (status --no-receive): la repo e' indietro */
                str_add(&now, (pf->announced.len > 0U) ? " announced" : " -");
            } else if ((l != NULL) && (l->said.len > 0U)) {
                str_add(&now, gone);
            } else {
                continue; /* nessun legame, ne' prima ne' ora */
            }
            if (l == NULL) {
                l = link_new(lv, i, fi);
            }
            if (!str_eq(&l->said, str_cstr(&now))) {
                str_reset(&l->said);
                str_add(&l->said, str_cstr(&now));
                say(lv, ms, "link %s %llu %s", lv->f[fi].id, lv->r[i].out,
                    str_cstr(&now));
            }
        }
    }
    str_free(&safe);
    str_free(&now);
}

/* Verita' dei mutex cambiate e scadenze passate: status in una repo del
 * file, che le applica. */
static void mutex_check(Live_t *lv, unsigned long long now)
{
    const unsigned long secs = (unsigned long)(now / 1000ULL);
    SysStamp_t st;
    LiveFile_t *f;
    size_t fi;
    size_t i;
    int go;

    for (fi = 0U; fi < lv->nf; fi++) {
        f = &lv->f[fi];
        go = 0;
        if (f->truth.len > 0U) {
            (void)sys_file_stamp(str_cstr(&f->truth), &st);
            if ((st.size != f->truth_st.size) || (st.mtime != f->truth_st.mtime)) {
                f->truth_st = st;
                go = 1;
            }
        }
        if ((f->holder.len > 0U) && (f->expires != 0UL) && (secs >= f->expires) &&
            (f->asked != f->expires)) {
            f->asked = f->expires;
            go = 1;
        }
        for (i = 0U; go && (i < lv->m.n); i++) {
            if (repo_live(lv, i) && (porc_find(&lv->m.v[i].porc, f->id) != NULL)) {
                mark(lv, i, now);
                go = 0; /* una basta: la verita' e' una */
            }
        }
    }
}

/* ------------------------------------------------------------------------
 * Status
 * ------------------------------------------------------------------------ */

/* Una repo appena letta: la riga "repo", i file nuovi, il mutex, le
 * repo nuove tra i peer, il registro e le impronte. */
static void repo_read(Live_t *lv, size_t i, unsigned long long ms)
{
    Str_t safe = STR_INIT;
    const PorcRepo_t *pr;
    size_t j;
    size_t k;

    for (k = 0U; k < i; k++) {
        if (repo_live(lv, k) &&
            str_eq(&lv->m.v[k].top_key, str_cstr(&lv->m.v[i].top_key))) {
            lv->m.v[i].dup = 1; /* la stessa repo, da un altro path */
            goto exit;
        }
    }
    if (lv->r[i].out == 0ULL) {
        lv->nrepo++;
        lv->r[i].out = lv->nrepo;
        printable(repo_top(lv, i), &safe);
        say(lv, ms, "repo %llu %s", lv->r[i].out, str_cstr(&safe));
        events_check(lv, i, 0, ms); /* la storia di prima non si dice */
        config_check(lv, i, ms);
        lv->r[i].due = 0ULL;
    }
    pr = &lv->m.v[i].porc;
    for (j = 0U; j < pr->n; j++) {
        if (file_followed(&pr->files[j])) {
            (void)file_get(lv, &pr->files[j], ms);
        }
    }
    mutex_take(lv, i);
    k = lv->m.n;
    map_discover(&lv->m, i);
    repos_grow(lv);
    for (; k < lv->m.n; k++) {
        lv->r[k].due = ms; /* nuove: da leggere subito */
    }

exit:
    str_free(&safe);
}

/* status nelle repo con due <= now, MAPS_PARALLEL alla volta. */
static void refresh(Live_t *lv, unsigned long long now)
{
    Proc_t procs[MAPS_PARALLEL];
    size_t which[MAPS_PARALLEL];
    int started[MAPS_PARALLEL];
    PorcRepo_t fresh;
    static const PorcRepo_t empty = PORCREPO_INIT;
    Str_t out = STR_INIT;
    MapRepo_t *r;
    const char *dir;
    size_t n = 0U;
    size_t i;
    size_t k;
    int code;
    int any = 0;

    for (i = 0U; i < lv->m.n; i++) {
        if ((lv->r[i].due == 0ULL) || (lv->r[i].due > now) || lv->m.v[i].dup) {
            continue;
        }
        lv->r[i].due = 0ULL;
        lv->r[i].last = now;
        r = &lv->m.v[i];
        dir = r->ok ? str_cstr(&r->porc.top) : str_cstr(&r->via);
        started[n] = (map_status_start(str_cstr(&lv->exe), dir, PROC_STDERR_NULL,
                                       &procs[n]) == GS_OK);
        which[n] = i;
        n++;
        if (n == MAPS_PARALLEL) {
            break; /* le altre al giro dopo */
        }
    }
    for (k = 0U; k < n; k++) {
        r = &lv->m.v[which[k]];
        fresh = empty;
        str_reset(&out);
        code = GS_EXIT_FATAL;
        if (started[k] && (proc_collect(&procs[k], &out, &code) == GS_OK) &&
            porc_parse(out.buf, out.len, &fresh)) {
            porc_free(&r->porc);
            r->porc = fresh;
            r->ok = 1;
            map_norm_path(str_cstr(&r->porc.top), &r->top_key);
            any = 1;
        } else {
            porc_free(&fresh); /* la lettura di prima resta */
        }
    }
    for (k = 0U; k < n; k++) {
        if (lv->m.v[which[k]].ok) {
            repo_read(lv, which[k], now);
        }
    }
    if (any) {
        links_say(lv, now);
    }
    str_free(&out);
}

/* ------------------------------------------------------------------------
 * Le risposte del server (http.h)
 * ------------------------------------------------------------------------ */

static void json_head(const Live_t *lv, Str_t *json)
{
    str_addf(json, "{\"n\":%llu,\"now\":%llu,", lv->n, sys_now_ms());
}

/* /state: lo stato di adesso come righe senza numero e ora, nell'ordine
 * in cui la pagina le applica (repo, file, legami). */
static void api_state(void *ctx, Str_t *json)
{
    const Live_t *lv = ctx;
    Str_t line = STR_INIT;
    size_t i;
    int first = 1;

    json_head(lv, json);
    str_add(json, "\"lines\":[");
    for (i = 0U; i < lv->m.n; i++) {
        if (repo_live(lv, i) && (lv->r[i].out != 0ULL)) {
            str_reset(&line);
            str_addf(&line, "repo %llu ", lv->r[i].out);
            str_add_printable(&line, repo_top(lv, i));
            str_add(json, first ? "" : ",");
            http_json_str(json, str_cstr(&line));
            first = 0;
        }
    }
    for (i = 0U; i < lv->nf; i++) {
        str_reset(&line);
        str_addf(&line, "file %s %s", lv->f[i].id, str_cstr(&lv->f[i].name));
        str_add(json, first ? "" : ",");
        http_json_str(json, str_cstr(&line));
        first = 0;
    }
    for (i = 0U; i < lv->nl; i++) {
        if ((lv->l[i].said.len == 0U) || (strncmp(str_cstr(&lv->l[i].said), "none ", 5U) == 0)) {
            continue;
        }
        str_reset(&line);
        str_addf(&line, "link %s %llu %s", lv->f[lv->l[i].fi].id,
                 lv->r[lv->l[i].ri].out, str_cstr(&lv->l[i].said));
        str_add(json, first ? "" : ",");
        http_json_str(json, str_cstr(&line));
        first = 0;
    }
    str_add(json, "]}");
    str_free(&line);
}

/* /events: le righe dopo since. Se since e' piu' vecchio delle righe
 * tenute, "reset": la pagina rilegge /state. */
static int api_events(void *ctx, unsigned long long since, int force, Str_t *json)
{
    const Live_t *lv = ctx;
    const unsigned long long oldest = (lv->n > LIVE_KEEP) ? (lv->n - LIVE_KEEP + 1ULL) : 1ULL;
    unsigned long long k;
    int reset = (since > lv->n) || ((since + 1ULL) < oldest);

    if (!reset && (since == lv->n) && !force) {
        return 0;
    }
    json_head(lv, json);
    str_addf(json, "\"reset\":%s,\"lines\":[", reset ? "true" : "false");
    for (k = since + 1ULL; !reset && (k <= lv->n); k++) {
        if (k > (since + 1ULL)) {
            str_addch(json, ',');
        }
        http_json_str(json, str_cstr(&lv->keep[k % LIVE_KEEP]));
    }
    str_add(json, "]}");
    return 1;
}

/* ------------------------------------------------------------------------
 * main
 * ------------------------------------------------------------------------ */

/* La pagina di aiuto nella lingua di shared.lang (come il core, D-088). */
static void print_help(void)
{
    const char *args[] = { "git", "config", "--get", "shared.lang", NULL };
    const HelpPage_t *page = NULL;
    Str_t out = STR_INIT;
    const char *lang = "en";
    size_t i;
    int code = 1;

    if ((proc_capture(args, PROC_STDERR_NULL, &out, &code) == GS_OK) &&
        (code == 0)) {
        str_trim_eol(&out);
        if (str_eq(&out, "it")) {
            lang = "it";
        }
    }
    for (i = 0U; i < help_page_count; i++) {
        if ((strcmp(help_pages[i].lang, lang) == 0) ||
            ((page == NULL) && (strcmp(help_pages[i].lang, "en") == 0))) {
            page = &help_pages[i];
        }
    }
    for (i = 0U; (page != NULL) && (page->parts[i] != NULL); i++) {
        fputs(page->parts[i], stdout);
    }
    str_free(&out);
}

static void live_free(Live_t *lv)
{
    size_t i;

    for (i = 0U; i < lv->nf; i++) {
        str_free(&lv->f[i].truth);
        str_free(&lv->f[i].holder);
        str_free(&lv->f[i].queue);
        str_free(&lv->f[i].name);
    }
    free(lv->f);
    for (i = 0U; i < LIVE_KEEP; i++) {
        str_free(&lv->keep[i]);
    }
    for (i = 0U; i < lv->nl; i++) {
        str_free(&lv->l[i].said);
    }
    free(lv->l);
    for (i = 0U; i < lv->nev; i++) {
        str_free(&lv->ev[i].text);
    }
    free(lv->ev);
    free(lv->r);
    map_free(&lv->m);
    str_free(&lv->exe);
}

/* Un numero in arg, al piu' max. 0 se non lo e'. */
static int number_arg(const char *opt, const char *arg, unsigned long max,
                      unsigned long *out)
{
    char *end = NULL;

    *out = strtoul(arg, &end, 10);
    if ((arg[0] < '0') || (arg[0] > '9') || (*end != '\0') || (*out > max)) {
        fprintf(stderr, "error: %s: '%s' is not a valid number\n", opt, arg);
        fputs(usage_text, stderr);
        return 0;
    }
    return 1;
}

/* Il tempo di /events: LIVE_POLL_S, o GIT_SHARED_TEST_LIVE_POLL. */
static unsigned poll_ms(void)
{
    char *v = sys_getenv("GIT_SHARED_TEST_LIVE_POLL");
    char *end = NULL;
    unsigned long s = LIVE_POLL_S;

    if ((v != NULL) && (v[0] >= '0') && (v[0] <= '9')) {
        s = strtoul(v, &end, 10);
        if ((*end != '\0') || (s > 3600UL)) {
            s = LIVE_POLL_S;
        }
    }
    free(v);
    return (unsigned)(s * 1000UL);
}

/* Le repo: il registro, le configurazioni, i mutex, poi status dove
 * serve. */
static void watch(Live_t *lv, unsigned long long now)
{
    size_t i;

    for (i = 0U; i < lv->m.n; i++) {
        if (repo_live(lv, i) && (lv->r[i].out != 0ULL)) {
            events_check(lv, i, 1, now);
            config_check(lv, i, now);
        }
    }
    events_flush(lv);
    mutex_check(lv, now);
    refresh(lv, now);
}

int main(int argc, char **argv)
{
    Live_t lv;
    HttpSrv_t srv;
    HttpApi_t api;
    Str_t url = STR_INIT;
    unsigned long long now;
    unsigned long long next;
    unsigned long long stop = 0ULL;
    unsigned long timeout = 0UL;
    unsigned long port = 0UL;
    size_t i;
    int port_set = 0;
    int browser = 1;
    int serving = 0;
    int code = 0;
    int rc = GS_EXIT_USAGE;

    memset(&lv, 0, sizeof lv);
    memset(&srv, 0, sizeof srv);
    str_init(&lv.exe);
    sys_init(&argc, &argv);
    for (i = 1U; i < (size_t)argc; i++) {
        if (strcmp(argv[i], "--porcelain") == 0) {
            lv.porcelain = 1;
        } else if (strcmp(argv[i], "--no-browser") == 0) {
            browser = 0;
        } else if ((strcmp(argv[i], "--timeout") == 0) ||
                   (strcmp(argv[i], "--port") == 0)) {
            if ((i + 1U) >= (size_t)argc) {
                fprintf(stderr, "error: option '%s' requires a value\n", argv[i]);
                fputs(usage_text, stderr);
                goto exit;
            }
            if (argv[i][2] == 't') {
                if (!number_arg(argv[i], argv[i + 1U], 1000000000UL, &timeout)) {
                    goto exit;
                }
            } else {
                if (!number_arg(argv[i], argv[i + 1U], 65535UL, &port)) {
                    goto exit;
                }
                port_set = 1;
            }
            i++;
        } else if (strcmp(argv[i], "-h") == 0) {
            fputs(usage_text, stdout);
            rc = GS_EXIT_OK;
            goto exit;
        } else if (strcmp(argv[i], "--help") == 0) {
            print_help();
            rc = GS_EXIT_OK;
            goto exit;
        } else {
            fprintf(stderr, "error: %s: '%s'\n",
                    (argv[i][0] == '-') ? "unknown option" : "unexpected argument",
                    argv[i]);
            fputs(usage_text, stderr);
            goto exit;
        }
    }
    if (lv.porcelain && (port_set || (browser == 0))) {
        fputs("error: --porcelain has no page: --port and --no-browser do not apply\n",
              stderr);
        fputs(usage_text, stderr);
        goto exit;
    }

    map_core_exe(&lv.exe);
    if (map_explore(&lv.m, str_cstr(&lv.exe), 1, &code) != GS_OK) {
        /* status ha gia' detto perche' (fuori da una repo, ...) */
        rc = (code >= GS_EXIT_FATAL) ? code : GS_EXIT_FATAL;
        goto exit;
    }
    if (!lv.porcelain) {
        if (http_open(&srv, (unsigned)port, poll_ms()) != 0) {
            fprintf(stderr, "error: cannot listen on 127.0.0.1:%lu\n", port);
            rc = GS_EXIT_ERROR;
            goto exit;
        }
        serving = 1;
    }
    repos_grow(&lv);
    now = sys_now_ms();
    if (timeout > 0UL) {
        stop = now + ((unsigned long long)timeout * 1000ULL);
    }
    if (lv.porcelain) {
        puts("# live 1");
    }
    for (i = 0U; i < lv.m.n; i++) {
        if (repo_live(&lv, i)) {
            repo_read(&lv, i, now);
        }
    }
    repos_grow(&lv);
    links_say(&lv, now);
    if (lv.porcelain) {
        puts("# ready");
    } else {
        str_addf(&url, "http://127.0.0.1:%u/?t=%s", srv.port, srv.token);
        printf("git shared live: %s\n", str_cstr(&url));
        puts("Ctrl-C to stop.");
        if (browser && (net_open_browser(str_cstr(&url)) != 0)) {
            fputs("warning: cannot open the browser: open the address above\n", stderr);
        }
    }
    rc = GS_EXIT_OK;
    api.state = api_state;
    api.events = api_events;
    api.ctx = &lv;

    next = now;
    while ((fflush(stdout) == 0) && (!lv.porcelain || !ferror(stdout))) {
        now = sys_now_ms();
        if ((stop != 0ULL) && (now >= stop)) {
            goto exit;
        }
        if (now >= next) {
            watch(&lv, now);
            next = now + LIVE_TICK_MS;
            now = sys_now_ms();
        }
        if (serving) {
            /* le socket fino al prossimo giro di guardia */
            http_serve(&srv, &api, (next > now) ? (unsigned)(next - now) : 0U);
        } else {
            sys_sleep_ms((next > now) ? (unsigned)(next - now) : 0U);
        }
    }

exit:
    (void)fflush(stdout);
    if (serving) {
        http_close(&srv);
    }
    str_free(&url);
    live_free(&lv);
    return rc;
}

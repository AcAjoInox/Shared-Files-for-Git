/*
 * maps.c - git-shared-maps (D-123): la mappa delle repo che condividono
 * file con questa ("git shared maps", con il dispatch di D-124).
 *
 * Un eseguibile a parte, sopra il core, che il core non conosce
 * (frontiera.md, "Git shared maps"). Non ricava stati: in ogni repo lancia
 * "git-shared status --porcelain -z --peers --no-receive" e legge le
 * righe (porc.h). --no-receive: guardare la mappa non cambia nessuna
 * repo (niente fetch, niente attese completate).
 *
 * Ambiti (D-127): --all, il predefinito, e' --local piu' --remote;
 * --remote da solo guarda solo la repo corrente (remote.h). Se nessun
 * file ha un creatore, la parte remota e' una nota.
 *
 * --local: si parte dalla repo corrente e si seguono i peer di ogni file,
 * un livello alla volta, con fino a MAPS_PARALLEL repo lette insieme. Le repo si riconoscono dal path in
 * forma normale (separatore '/', minuscole su Windows): quello con cui si
 * raggiungono e la radice che dicono di avere.
 *
 * Uscita: una matrice repo x file con lo stato e la versione (T, il
 * commit di refs/shared/<id>, abbreviato come in git shared log), poi le
 * anomalie: peer da una parte sola (A-13), peer spariti o usciti (prune),
 * avvisi fermi, attese da committare, catene mancanti, voci non valide,
 * cambi di autorita' da decidere. Testo scritto da altre repo (nomi, path)
 * stampato solo nei caratteri sicuri (S-07).
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "err.h"
#include "help_text.h"
#include "mem.h"
#include "out.h"
#include "porc.h"
#include "proc.h"
#include "remote.h"
#include "str.h"
#include "sys.h"
#include "term.h"

/* Repo al piu' nella mappa: 32 peer per file (REQ-NF-011) per qualche
 * file bastano a riempirla. */
#define MAPS_MAX_REPOS 256U
/* Repo lette insieme: un processo ciascuna. */
#define MAPS_PARALLEL 16U
/* Cifre della versione nella matrice, come git shared log. */
#define MAPS_TIP_SHORT 7U
/* Livelli di ".." oltre i quali si mostra il path assoluto. */
#define MAPS_MAX_UP 3U

#ifdef _WIN32
#define EXE_SUFFIX ".exe"
#else
#define EXE_SUFFIX ""
#endif

static const char usage_text[] =
    "usage: git shared maps [--all | --local | --remote] [--no-pager]\n"
    "                       [--color[=<when>] | --no-color]\n"
    "\n"
    "Show the repositories that share files with this one, following the\n"
    "peers, with the state and the version of each file in each of them;\n"
    "for the files shared through a remote, the tree of their authority\n"
    "and its history; and what looks wrong. Nothing is changed in any\n"
    "repository, and the network is never used.\n"
    "\n"
    "    --all      both parts (the default)\n"
    "    --local    only the repositories on this machine\n"
    "    --remote   only the remote part, for the files of this repository\n"
    "    --no-pager      do not page the map through less\n"
    "    --color[=<when>]  colors: always, never or auto (the default)\n"
    "    --no-color      same as --color=never\n";

/* Ambiti (D-127). */
typedef enum { SCOPE_ALL = 0, SCOPE_LOCAL, SCOPE_REMOTE } eScope_t;

typedef struct {
    Str_t via;     /* path con cui la si raggiunge; "" per la prima */
    Str_t key;     /* via in forma normale */
    Str_t top_key; /* "# repo" in forma normale, dopo la lettura */
    Str_t label;   /* come si mostra */
    PorcRepo_t porc;
    int ok;        /* status ha risposto con il formato atteso */
    int dup;       /* la stessa repo di una prima, raggiunta da un altro path */
} MapRepo_t;

typedef struct {
    MapRepo_t *v;
    size_t n;
    int truncated; /* altre repo oltre MAPS_MAX_REPOS */
} Map_t;

/* Colonna della matrice: un file. */
typedef struct {
    const char *id;
    Str_t head;
} Col_t;

/* ------------------------------------------------------------------------
 * Path
 * ------------------------------------------------------------------------ */

/* Forma normale per i confronti: '/', senza '/' finali, minuscole su
 * Windows (come i path dei peer in REQ-F-024). */
static void norm_path(const char *p, Str_t *out)
{
    char c;

    str_reset(out);
    for (; *p != '\0'; p++) {
        c = (*p == '\\') ? '/' : *p;
#ifdef _WIN32
        if ((c >= 'A') && (c <= 'Z')) {
            c = (char)(c - 'A' + 'a');
        }
#endif
        str_addch(out, c);
    }
    while ((out->len > 1U) && (out->buf[out->len - 1U] == '/')) {
        str_setlen(out, out->len - 1U);
    }
}

/* Inizio e lunghezza dei componenti di p (separati da '/'). */
static size_t split_comps(const char *p, const char **start, size_t *len,
                          size_t max)
{
    size_t n = 0U;
    const char *s = p;
    const char *slash;

    while (n < max) {
        slash = strchr(s, '/');
        start[n] = s;
        len[n] = (slash != NULL) ? (size_t)(slash - s) : strlen(s);
        n++;
        if (slash == NULL) {
            break;
        }
        s = slash + 1;
    }
    return n;
}

#define MAX_COMPS 128U

/*
 * target come lo si vede da base (entrambi assoluti): "." se coincidono,
 * "../B" per una cartella vicina, il path assoluto se sono su radici
 * diverse o troppo lontani. Confronto in forma normale, uscita con le
 * maiuscole di target.
 */
static void rel_path(const char *base, const char *target, Str_t *out)
{
    static const char *bs[MAX_COMPS];
    static size_t bl[MAX_COMPS];
    static const char *ts[MAX_COMPS];
    static size_t tl[MAX_COMPS];
    static const char *os[MAX_COMPS];
    static size_t ol[MAX_COMPS];
    Str_t nb = STR_INIT;
    Str_t nt = STR_INIT;
    Str_t orig = STR_INIT;
    size_t nbc;
    size_t ntc;
    size_t common = 0U;
    size_t i;

    norm_path(base, &nb);
    norm_path(target, &nt);
    /* target con '/' e senza '/' finali, maiuscole com'erano */
    for (i = 0U; target[i] != '\0'; i++) {
        str_addch(&orig, (target[i] == '\\') ? '/' : target[i]);
    }
    while ((orig.len > 1U) && (orig.buf[orig.len - 1U] == '/')) {
        str_setlen(&orig, orig.len - 1U);
    }
    nbc = split_comps(str_cstr(&nb), bs, bl, MAX_COMPS);
    ntc = split_comps(str_cstr(&nt), ts, tl, MAX_COMPS);
    (void)split_comps(str_cstr(&orig), os, ol, MAX_COMPS);
    while ((common < nbc) && (common < ntc) && (bl[common] == tl[common]) &&
           (memcmp(bs[common], ts[common], bl[common]) == 0)) {
        common++;
    }
    str_reset(out);
    if ((common == 0U) || ((nbc - common) > MAPS_MAX_UP)) {
        str_add_printable(out, str_cstr(&orig)); /* radici diverse, o lontano */
        goto exit;
    }
    for (i = common; i < nbc; i++) {
        str_add(out, (out->len > 0U) ? "/.." : "..");
    }
    for (i = common; i < ntc; i++) {
        if (out->len > 0U) {
            str_addch(out, '/');
        }
        str_addn(out, os[i], ol[i]);
    }
    if (out->len == 0U) {
        str_addch(out, '.');
    }

exit:
    str_free(&nb);
    str_free(&nt);
    str_free(&orig);
}

/* ------------------------------------------------------------------------
 * La mappa
 * ------------------------------------------------------------------------ */

static MapRepo_t *map_add(Map_t *m, const char *via)
{
    static const PorcRepo_t empty = PORCREPO_INIT;
    MapRepo_t *r;

    m->v = xrealloc(m->v, (m->n + 1U) * sizeof *m->v);
    r = &m->v[m->n];
    m->n++;
    str_init(&r->via);
    str_init(&r->key);
    str_init(&r->top_key);
    str_init(&r->label);
    r->porc = empty;
    r->ok = 0;
    r->dup = 0;
    str_add(&r->via, via);
    norm_path(via, &r->key);
    return r;
}

static void map_free(Map_t *m)
{
    size_t i;

    for (i = 0U; i < m->n; i++) {
        str_free(&m->v[i].via);
        str_free(&m->v[i].key);
        str_free(&m->v[i].top_key);
        str_free(&m->v[i].label);
        porc_free(&m->v[i].porc);
    }
    free(m->v);
    m->v = NULL;
    m->n = 0U;
}

/* La repo con quel path (in forma normale), o NULL. */
static MapRepo_t *map_find(const Map_t *m, const char *path)
{
    Str_t k = STR_INIT;
    MapRepo_t *found = NULL;
    size_t i;

    norm_path(path, &k);
    for (i = 0U; (i < m->n) && (found == NULL); i++) {
        if (!m->v[i].dup && (str_eq(&m->v[i].key, str_cstr(&k)) ||
                             str_eq(&m->v[i].top_key, str_cstr(&k)))) {
            found = &m->v[i];
        }
    }
    str_free(&k);
    return found;
}

/* Da visitare: i peer che esistono come repo (non gone ne' unreachable). */
static int peer_worth_visit(const char *state)
{
    return (strcmp(state, "gone") != 0) && (strcmp(state, "unreachable") != 0);
}

/* I peer di r non ancora nella mappa, in coda. */
static void map_discover(Map_t *m, size_t ri)
{
    const PorcFile_t *f;
    const char *st;
    const char *path;
    size_t i;

    for (i = 0U; i < m->v[ri].porc.n; i++) {
        f = &m->v[ri].porc.files[i];
        for (st = str_znext(&f->peer_state, NULL),
            path = str_znext(&f->peer_path, NULL);
             (st != NULL) && (path != NULL);
             st = str_znext(&f->peer_state, st),
            path = str_znext(&f->peer_path, path)) {
            if (!peer_worth_visit(st) || (map_find(m, path) != NULL)) {
                continue;
            }
            if (m->n >= MAPS_MAX_REPOS) {
                m->truncated = 1;
                continue;
            }
            (void)map_add(m, path);
        }
    }
}

/* Avvia status in una repo. dir = NULL: la cartella corrente. */
static eGsErr_t start_status(const char *exe, const char *dir, unsigned flags,
                             Proc_t *p)
{
    const char *args[] = { exe, "status", "--porcelain", "-z", "--peers",
                           "--no-receive", NULL };
    eGsErr_t err = GS_ERR_SYS;

    if ((dir == NULL) || (sys_chdir(dir) == 0)) {
        err = proc_start(p, args, PROC_CLEAN_ENV | flags);
    }
    return err;
}

/* Legge l'uscita di status in r; il codice di uscita in *code. */
static void finish_status(Proc_t *p, int started, MapRepo_t *r, int *code)
{
    Str_t out = STR_INIT;

    *code = GS_EXIT_FATAL;
    if (started && (proc_collect(p, &out, code) == GS_OK) &&
        porc_parse(out.buf, out.len, &r->porc)) {
        r->ok = 1;
        norm_path(str_cstr(&r->porc.top), &r->top_key);
    }
    str_free(&out);
}

/* Segna come doppione una repo gia' raggiunta da un altro path. */
static void mark_dup(Map_t *m, size_t ri)
{
    size_t i;

    for (i = 0U; (i < ri) && !m->v[ri].dup; i++) {
        if (!m->v[i].dup && m->v[i].ok &&
            str_eq(&m->v[i].top_key, str_cstr(&m->v[ri].top_key))) {
            m->v[ri].dup = 1;
        }
    }
}

/*
 * Visita: la repo corrente, poi un livello di peer alla volta. GS_OK se la
 * repo corrente ha risposto; *code e' il codice di status se non ha
 * risposto.
 */
static eGsErr_t map_explore(Map_t *m, const char *exe, int follow, int *code)
{
    Proc_t procs[MAPS_PARALLEL];
    int started[MAPS_PARALLEL];
    size_t next;
    size_t end;
    size_t i;
    int c;
    eGsErr_t err = GS_ERR_GIT;

    /* La prima: errori di status a schermo, sono della repo dell'utente. */
    (void)map_add(m, "");
    started[0] = (start_status(exe, NULL, 0U, &procs[0]) == GS_OK);
    finish_status(&procs[0], started[0], &m->v[0], code);
    if (!m->v[0].ok) {
        goto exit;
    }
    str_reset(&m->v[0].via);
    str_add(&m->v[0].via, str_cstr(&m->v[0].porc.top));
    str_reset(&m->v[0].key);
    str_add(&m->v[0].key, str_cstr(&m->v[0].top_key));
    if (follow) {
        map_discover(m, 0U);
    }
    err = GS_OK;

    for (next = 1U; next < m->n; next = end) {
        end = ((m->n - next) > MAPS_PARALLEL) ? (next + MAPS_PARALLEL) : m->n;
        for (i = next; i < end; i++) {
            started[i - next] = (start_status(exe, str_cstr(&m->v[i].via),
                                              PROC_STDERR_NULL,
                                              &procs[i - next]) == GS_OK);
        }
        for (i = next; i < end; i++) {
            finish_status(&procs[i - next], started[i - next], &m->v[i], &c);
            if (m->v[i].ok) {
                mark_dup(m, i);
            }
        }
        for (i = next; i < end; i++) {
            if (m->v[i].ok && !m->v[i].dup) {
                map_discover(m, i);
            }
        }
    }

exit:
    return err;
}

/* Come si mostra una repo: relativa alla prima. */
static void map_labels(Map_t *m)
{
    const char *base = str_cstr(&m->v[0].porc.top);
    size_t i;

    for (i = 0U; i < m->n; i++) {
        rel_path(base, m->v[i].ok ? str_cstr(&m->v[i].porc.top)
                                  : str_cstr(&m->v[i].via),
                 &m->v[i].label);
    }
}

/* Nome di una repo nelle anomalie: "this repository" per la prima, che
 * nella matrice e' ".". */
static const char *repo_name(const Map_t *m, const MapRepo_t *r)
{
    return (r == &m->v[0]) ? "this repository" : str_cstr(&r->label);
}

/* Un path di peer come lo si mostra: il nome della repo se e' nella
 * mappa, altrimenti relativo alla prima. */
static void peer_label(const Map_t *m, const char *path, Str_t *out)
{
    const MapRepo_t *r = map_find(m, path);

    str_reset(out);
    if (r != NULL) {
        str_add(out, repo_name(m, r));
    } else {
        rel_path(str_cstr(&m->v[0].porc.top), path, out);
    }
}

/* ------------------------------------------------------------------------
 * Colonne e matrice
 * ------------------------------------------------------------------------ */

/* Intestazione di un file: il nome, o l'ultimo componente del path, o
 * l'inizio dell'ID; il primo che una repo dichiara, dalla prima repo. */
static void col_head(const Map_t *m, const char *id, Str_t *out)
{
    const PorcFile_t *f;
    const char *slash;
    const char *src = NULL;
    size_t i;

    for (i = 0U; (i < m->n) && (src == NULL); i++) {
        f = (m->v[i].ok && !m->v[i].dup) ? porc_find(&m->v[i].porc, id) : NULL;
        if ((f != NULL) && (f->name.len > 0U)) {
            src = str_cstr(&f->name);
        }
    }
    for (i = 0U; (i < m->n) && (src == NULL); i++) {
        f = (m->v[i].ok && !m->v[i].dup) ? porc_find(&m->v[i].porc, id) : NULL;
        if ((f != NULL) && (f->path.len > 0U)) {
            slash = strrchr(str_cstr(&f->path), '/');
            src = (slash != NULL) ? (slash + 1) : str_cstr(&f->path);
        }
    }
    str_reset(out);
    if (src != NULL) {
        str_add_printable(out, src);
    } else {
        str_addn(out, id, 8U);
    }
}

/* I file della mappa, nell'ordine in cui compaiono (prima repo prima). */
static Col_t *map_cols(const Map_t *m, size_t *ncols)
{
    Col_t *cols = NULL;
    const PorcFile_t *f;
    size_t n = 0U;
    size_t i;
    size_t k;
    size_t c;
    int seen;

    for (i = 0U; i < m->n; i++) {
        if (!m->v[i].ok || m->v[i].dup) {
            continue;
        }
        for (k = 0U; k < m->v[i].porc.n; k++) {
            f = &m->v[i].porc.files[k];
            if (f->invalid) {
                continue; /* solo tra le anomalie */
            }
            seen = 0;
            for (c = 0U; (c < n) && !seen; c++) {
                seen = (strcmp(cols[c].id, f->id) == 0);
            }
            if (!seen) {
                cols = xrealloc(cols, (n + 1U) * sizeof *cols);
                cols[n].id = f->id;
                str_init(&cols[n].head);
                col_head(m, f->id, &cols[n].head);
                n++;
            }
        }
    }
    /* Due file con la stessa intestazione: l'inizio dell'ID li distingue. */
    for (c = 0U; c < n; c++) {
        seen = 0;
        for (k = 0U; k < n; k++) {
            seen = seen || ((k != c) && (strcmp(str_cstr(&cols[k].head),
                                                str_cstr(&cols[c].head)) == 0));
        }
        if (seen) {
            str_addf(&cols[c].head, " (%.7s)", cols[c].id);
        }
    }
    *ncols = n;
    return cols;
}

/* Una cella: lo stato, "-" se la repo non ha il file, "?" se non si e'
 * potuta leggere; e la versione, "" se non c'e'. */
static void cell_parts(const MapRepo_t *r, const char *id, Str_t *state, Str_t *tip)
{
    const PorcFile_t *f = r->ok ? porc_find(&r->porc, id) : NULL;

    str_reset(state);
    str_reset(tip);
    if (!r->ok) {
        str_addch(state, '?');
    } else if (f == NULL) {
        str_addch(state, '-');
    } else {
        str_add_printable(state, f->suspended ? "suspended" : str_cstr(&f->state));
        if (f->tip[0] != '\0') {
            str_addf(tip, "%.*s", (int)MAPS_TIP_SHORT, f->tip);
        }
    }
}

/*
 * La matrice repo x file, come tabella: intestazione, riga di
 * separazione, una riga per repo ("*" per la corrente). In ogni cella lo
 * stato, colorato, e la versione, allineata nella colonna.
 */
static void print_matrix(const Map_t *m, const Col_t *cols, size_t ncols)
{
    static const char repo_head[] = "REPOSITORY";
    size_t *sw = xmalloc(((ncols > 0U) ? ncols : 1U) * sizeof *sw);
    size_t *w = xmalloc(((ncols > 0U) ? ncols : 1U) * sizeof *w);
    Str_t st = STR_INIT;
    Str_t tip = STR_INIT;
    size_t lw = out_width(repo_head);
    size_t c;
    size_t i;
    size_t x;
    int cur;

    for (i = 0U; i < m->n; i++) {
        if (!m->v[i].dup && (out_width(str_cstr(&m->v[i].label)) > lw)) {
            lw = out_width(str_cstr(&m->v[i].label));
        }
    }
    for (c = 0U; c < ncols; c++) {
        sw[c] = 0U;
        x = 0U; /* larghezza delle versioni */
        for (i = 0U; i < m->n; i++) {
            if (!m->v[i].dup) {
                cell_parts(&m->v[i], cols[c].id, &st, &tip);
                sw[c] = (out_width(str_cstr(&st)) > sw[c]) ? out_width(str_cstr(&st)) : sw[c];
                x = (tip.len > x) ? tip.len : x;
            }
        }
        w[c] = sw[c] + ((x > 0U) ? (2U + x) : 0U);
        x = out_width(str_cstr(&cols[c].head));
        w[c] = (x > w[c]) ? x : w[c];
    }

    (void)fputs("  ", stdout);
    out_cell(TC_BOLD, repo_head, lw);
    for (c = 0U; c < ncols; c++) {
        (void)fputs("  ", stdout);
        out_cell(TC_BOLD, str_cstr(&cols[c].head),
                 ((c + 1U) < ncols) ? w[c] : 0U);
    }
    putchar('\n');
    (void)fputs(tc(TC_DIM), stdout);
    (void)fputs("  ", stdout);
    term_rep(TG_RULE, lw);
    for (c = 0U; c < ncols; c++) {
        (void)fputs("  ", stdout);
        term_rep(TG_RULE, w[c]);
    }
    (void)fputs(tc(TC_RESET), stdout);
    putchar('\n');

    for (i = 0U; i < m->n; i++) {
        if (m->v[i].dup) {
            continue;
        }
        cur = (i == 0U);
        term_put(cur ? TC_BOLD : TC_RESET, cur ? "*" : " ");
        putchar(' ');
        out_cell(cur ? TC_BOLD : TC_RESET, str_cstr(&m->v[i].label), lw);
        for (c = 0U; c < ncols; c++) {
            cell_parts(&m->v[i], cols[c].id, &st, &tip);
            (void)fputs("  ", stdout);
            if (tip.len == 0U) {
                out_cell(term_state_color(str_cstr(&st)), str_cstr(&st),
                         ((c + 1U) < ncols) ? w[c] : 0U);
            } else {
                out_cell(term_state_color(str_cstr(&st)), str_cstr(&st), sw[c]);
                (void)fputs("  ", stdout);
                out_cell(TC_DIM, str_cstr(&tip),
                         ((c + 1U) < ncols) ? (w[c] - sw[c] - 2U) : 0U);
            }
        }
        putchar('\n');
    }
    str_free(&st);
    str_free(&tip);
    free(sw);
    free(w);
}

/* ------------------------------------------------------------------------
 * Anomalie
 * ------------------------------------------------------------------------ */

/* 1 se il file f della repo r elenca come peer la repo me. */
static int lists_back(const PorcFile_t *f, const MapRepo_t *me)
{
    Str_t k = STR_INIT;
    const char *p;
    int found = 0;

    for (p = str_znext(&f->peer_path, NULL); (p != NULL) && !found;
         p = str_znext(&f->peer_path, p)) {
        norm_path(p, &k);
        found = str_eq(&k, str_cstr(&me->top_key)) || str_eq(&k, str_cstr(&me->key));
    }
    str_free(&k);
    return found;
}

/* Le anomalie dei peer di un file in una repo. */
static void peer_anomalies(const Map_t *m, const MapRepo_t *r,
                           const PorcFile_t *f, const char *head)
{
    Str_t lab = STR_INIT;
    const MapRepo_t *pr;
    const PorcFile_t *pf;
    const char *st;
    const char *path;

    for (st = str_znext(&f->peer_state, NULL),
        path = str_znext(&f->peer_path, NULL);
         (st != NULL) && (path != NULL); st = str_znext(&f->peer_state, st),
        path = str_znext(&f->peer_path, path)) {
        peer_label(m, path, &lab);
        pr = map_find(m, path);
        if (strcmp(st, "gone") == 0) {
            out_anomaly(head,
                    "%s lists %s as a peer, which no longer exists "
                    "(git shared prune)",
                    repo_name(m, r), str_cstr(&lab));
        } else if (strcmp(st, "left") == 0) {
            out_anomaly(head,
                    "%s lists %s as a peer, which no longer shares the file "
                    "(git shared prune)",
                    repo_name(m, r), str_cstr(&lab));
        } else if (strcmp(st, "unreachable") == 0) {
            out_anomaly(head, "%s lists %s as a peer, which cannot be read",
                    repo_name(m, r), str_cstr(&lab));
        } else if ((pr != NULL) && pr->ok &&
                   ((pf = porc_find(&pr->porc, f->id)) != NULL) &&
                   (pf->pending_on.len == 0U) &&
                   (strcmp(str_cstr(&pf->state), "pending") != 0) &&
                   !lists_back(pf, r)) {
            /* A-13: un annuncio perso, o un peer che non vuole esserlo */
            out_anomaly(head, "%s lists %s as a peer, which does not list it back",
                    repo_name(m, r), str_cstr(&lab));
        } else {
            /* peer in ordine */
        }
    }
    str_free(&lab);
}

/* Avvisi rimasti: elenco compatto di repo, una riga ciascuna. */
static void notice_anomalies(const Map_t *m, const MapRepo_t *r,
                             const Str_t *list, const char *head,
                             const char *fmt)
{
    Str_t lab = STR_INIT;
    const char *p;

    for (p = str_znext(list, NULL); p != NULL; p = str_znext(list, p)) {
        peer_label(m, p, &lab);
        out_anomaly(head, fmt, repo_name(m, r), str_cstr(&lab));
    }
    str_free(&lab);
}

static void print_anomalies(const Map_t *m, const Col_t *cols, size_t ncols)
{
    Str_t name = STR_INIT;
    const MapRepo_t *r;
    const PorcFile_t *f;
    const char *b;
    size_t i;
    size_t c;
    size_t k;

    for (i = 0U; i < m->n; i++) {
        if (!m->v[i].ok) {
            out_anomaly(str_cstr(&m->v[i].label),
                    "cannot be read (try git shared status there)");
        }
    }
    if (m->truncated) {
        out_anomaly("map", "more than %u repositories: the map stops here",
                (unsigned)MAPS_MAX_REPOS);
    }
    for (i = 0U; i < m->n; i++) {
        r = &m->v[i];
        for (k = 0U; r->ok && !r->dup && (k < r->porc.n); k++) {
            f = &r->porc.files[k];
            if (f->invalid) {
                str_reset(&name);
                str_add_printable(&name, str_cstr(&f->name));
                out_anomaly(".gitshared", "%s has an invalid entry '%s'",
                        repo_name(m, r), str_cstr(&name));
            }
        }
    }
    for (c = 0U; c < ncols; c++) {
        for (i = 0U; i < m->n; i++) {
            r = &m->v[i];
            f = (r->ok && !r->dup) ? porc_find(&r->porc, cols[c].id) : NULL;
            if (f == NULL) {
                continue;
            }
            peer_anomalies(m, r, f, str_cstr(&cols[c].head));
            notice_anomalies(m, r, &f->announced, str_cstr(&cols[c].head),
                             "%s has a version announced by %s, not received "
                             "yet (git shared update)");
            notice_anomalies(m, r, &f->strangers, str_cstr(&cols[c].head),
                             "%s has a version announced by %s, which is not "
                             "a peer");
            notice_anomalies(m, r, &f->to_merge, str_cstr(&cols[c].head),
                             "%s has a version of %s to merge "
                             "(git shared update)");
            if (strcmp(str_cstr(&f->state), "pending") == 0) {
                out_anomaly(str_cstr(&cols[c].head),
                        "%s is waiting for a commit (set, link, unlink or mv)",
                        repo_name(m, r));
            }
            for (b = str_znext(&f->pending_on, NULL); b != NULL;
                 b = str_znext(&f->pending_on, b)) {
                str_reset(&name);
                str_add_printable(&name, b);
                out_anomaly(str_cstr(&cols[c].head),
                        "%s is waiting for a commit on branch %s",
                        repo_name(m, r), str_cstr(&name));
            }
            if (f->chain_missing) {
                out_anomaly(str_cstr(&cols[c].head),
                        "%s is missing the version chain (git shared status)",
                        repo_name(m, r));
            }
            if (f->auth_changes > 0U) {
                out_anomaly(str_cstr(&cols[c].head),
                        "%s has a change of authority to accept or reject "
                        "(git shared crown)",
                        repo_name(m, r));
            }
        }
    }
    str_free(&name);
}

/* ------------------------------------------------------------------------
 * Parte remota (D-127)
 * ------------------------------------------------------------------------ */

/*
 * I file con creatore, uno per colonna, ognuno visto dalla prima repo che
 * lo ha con un creatore (la corrente, se ce l'ha). Puntano dentro m e
 * cols: si liberano solo l'elenco.
 */
static RemoteFile_t *remote_files(const Map_t *m, const Col_t *cols,
                                  size_t ncols, size_t *n)
{
    RemoteFile_t *rf = NULL;
    const PorcFile_t *f;
    size_t k = 0U;
    size_t c;
    size_t i;
    int found;

    for (c = 0U; c < ncols; c++) {
        found = 0;
        for (i = 0U; (i < m->n) && !found; i++) {
            f = (m->v[i].ok && !m->v[i].dup) ? porc_find(&m->v[i].porc, cols[c].id)
                                             : NULL;
            if ((f != NULL) && (f->creator.len > 0U)) {
                rf = xrealloc(rf, (k + 1U) * sizeof *rf);
                rf[k].f = f;
                rf[k].head = str_cstr(&cols[c].head);
                rf[k].top = str_cstr(&m->v[i].porc.top);
                rf[k].who = repo_name(m, &m->v[i]);
                rf[k].where = (i == 0U) ? "" : str_cstr(&m->v[i].label);
                k++;
                found = 1;
            }
        }
    }
    *n = k;
    return rf;
}

/* ------------------------------------------------------------------------
 * main
 * ------------------------------------------------------------------------ */

/* git-shared accanto a questo eseguibile, se c'e'; altrimenti dal PATH. */
static void core_exe(Str_t *exe)
{
    Str_t self = STR_INIT;
    FILE *f;
    size_t i;
    size_t cut = 0U;

    str_reset(exe);
    if (sys_self_exe(&self) == GS_OK) {
        for (i = 0U; i < self.len; i++) {
            if ((self.buf[i] == '/') || (self.buf[i] == '\\')) {
                cut = i + 1U;
            }
        }
        str_addn(exe, self.buf, cut);
        str_add(exe, "git-shared" EXE_SUFFIX);
        f = (cut > 0U) ? sys_fopen(str_cstr(exe), "rb") : NULL;
        if (f != NULL) {
            (void)fclose(f);
        } else {
            str_reset(exe);
        }
    }
    if (exe->len == 0U) {
        str_add(exe, "git-shared"); /* dal PATH */
    }
    str_free(&self);
}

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

int main(int argc, char **argv)
{
    Map_t m = { NULL, 0U, 0 };
    Str_t exe = STR_INIT;
    Col_t *cols = NULL;
    RemoteFile_t *rf = NULL;
    size_t nrf = 0U;
    size_t ncols = 0U;
    eScope_t scope = SCOPE_ALL;
    int scopes = 0;
    size_t c;
    size_t i;
    size_t shown = 0U;
    int code = 0;
    int unread = 0;
    int rc = GS_EXIT_USAGE;
    TermOpts_t topts = { -1, -1 };
    int flushed;
    const char *when;

    sys_init(&argc, &argv);
    for (i = 1U; i < (size_t)argc; i++) {
        if ((strcmp(argv[i], "--all") == 0) || (strcmp(argv[i], "--local") == 0) ||
            (strcmp(argv[i], "--remote") == 0)) {
            scope = (argv[i][2] == 'a')   ? SCOPE_ALL
                    : (argv[i][2] == 'l') ? SCOPE_LOCAL
                                          : SCOPE_REMOTE;
            scopes++;
        } else if (strcmp(argv[i], "--no-pager") == 0) {
            topts.pager = 0;
        } else if ((strcmp(argv[i], "--color") == 0) ||
                   (strncmp(argv[i], "--color=", 8U) == 0)) {
            when = (argv[i][7] == '=') ? (argv[i] + 8) : "always";
            if ((strcmp(when, "always") != 0) && (strcmp(when, "never") != 0) &&
                (strcmp(when, "auto") != 0)) {
                fprintf(stderr, "error: --color: '%s': use always, never or auto\n",
                        when);
                fputs(usage_text, stderr);
                goto exit;
            }
            topts.color = (when[0] == 'a') ? ((when[1] == 'l') ? 1 : -1) : 0;
        } else if (strcmp(argv[i], "--no-color") == 0) {
            topts.color = 0;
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

    if (scopes > 1) {
        fputs("error: --all, --local and --remote cannot be used together\n", stderr);
        fputs(usage_text, stderr);
        goto exit;
    }

    core_exe(&exe);
    if (map_explore(&m, str_cstr(&exe), scope != SCOPE_REMOTE, &code) != GS_OK) {
        /* status ha gia' detto perche' (fuori da una repo, ...) */
        rc = (code >= GS_EXIT_FATAL) ? code : GS_EXIT_FATAL;
        goto exit;
    }
    map_labels(&m);
    cols = map_cols(&m, &ncols);
    for (i = 0U; i < m.n; i++) {
        shown += m.v[i].dup ? 0U : 1U;
        unread = unread || !m.v[i].ok;
    }
    if (ncols == 0U) {
        puts("No shared files in this repository.");
        rc = GS_EXIT_OK;
        goto exit;
    }
    rc = GS_EXIT_OK;
    term_start(&topts);
    if (scope != SCOPE_REMOTE) {
        out_section("LOCAL", "%u repositor%s, %u shared file%s, from %s",
                    (unsigned)shown, (shown == 1U) ? "y" : "ies", (unsigned)ncols,
                    (ncols == 1U) ? "" : "s", str_cstr(&m.v[0].porc.top));
        putchar('\n');
        print_matrix(&m, cols, ncols);
        print_anomalies(&m, cols, ncols);
        rc = unread ? GS_EXIT_ERROR : GS_EXIT_OK;
    }
    if (scope != SCOPE_LOCAL) {
        rf = remote_files(&m, cols, ncols, &nrf);
        if (nrf == 0U) {
            out_section("REMOTE", "no shared file has a creator yet: the remote "
                        "part starts with 'git shared push'");
        } else if (!remote_print(str_cstr(&exe), rf, nrf, scope == SCOPE_REMOTE)) {
            rc = GS_EXIT_ERROR;
        } else {
            /* stampata */
        }
    }
    out_anomalies_print();

exit:
    free(rf);
    for (c = 0U; c < ncols; c++) {
        str_free(&cols[c].head);
    }
    free(cols);
    map_free(&m);
    str_free(&exe);
    flushed = (fflush(stdout) == 0);
    /* Con il pager, chi lo chiude prima della fine non e' un errore. */
    if (!term_end() && !flushed) {
        rc = GS_EXIT_FATAL;
    }
    return rc;
}

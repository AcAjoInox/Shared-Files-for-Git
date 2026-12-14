/*
 * maps.c - git-shared-maps (D-123): la mappa delle repo che condividono
 * file con questa ("git shared maps", con il dispatch di D-124).
 *
 * Un eseguibile a parte, sopra il core, che il core non conosce
 * (frontiera.md, "Git shared maps"). Non ricava stati: in ogni repo lancia
 * "git-shared status --porcelain -z --peers --no-receive" e legge le
 * righe (porc.h). --no-receive: guardare la mappa non cambia nessuna
 * repo (niente fetch, niente attese completate). --vectors: il vettore
 * dell'ultima versione di ogni file (D-145), per la sezione VERSIONS.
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
#include <time.h>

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
#include "vec.h"

/* Repo al piu' nella mappa: 32 peer per file (REQ-NF-011) per qualche
 * file bastano a riempirla. */
#define MAPS_MAX_REPOS 256U
/* Repo lette insieme: un processo ciascuna. */
#define MAPS_PARALLEL 16U
/* Cifre della versione nella matrice, come git shared log. */
#define MAPS_TIP_SHORT 7U
/* Livelli di ".." oltre i quali si mostra il path assoluto. */
#define MAPS_MAX_UP 3U
/* Assi detti per nome in una riga di VERSIONS; gli altri si contano. */
#define MAPS_AXES_SHOWN 4U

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

/* Il mutex di un file come lo mostra la mappa (D-148, sezione MUTEX). */
typedef struct {
    const PorcFile_t *f;          /* il resoconto scelto; NULL: libero */
    const MapRepo_t *from;        /* la repo che l'ha dato */
    const MapRepo_t *dir_ref;     /* la prima repo con il file che dice la
                                   * sua cartella dei mutex, o NULL */
    const PorcFile_t *other;      /* un detentore diverso, visto da una repo
                                   * che guarda un'altra cartella, o NULL */
    const MapRepo_t *other_from;
} Mx_t;

static int mx_holds(const Mx_t *mx, const MapRepo_t *r);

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
                           "--no-receive", "--vectors", NULL };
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
 * stato, colorato, e la versione, allineata nella colonna; dopo la
 * versione "M" se la repo tiene il mutex del file (D-148), spiegato sotto.
 */
static void print_matrix(const Map_t *m, const Col_t *cols, size_t ncols, const Mx_t *mx)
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
    size_t t;
    int cur;
    int held;
    int marks = 0;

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
                t = tip.len + (mx_holds(&mx[c], &m->v[i]) ? 2U : 0U);
                x = (t > x) ? t : x;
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
            held = mx_holds(&mx[c], &m->v[i]);
            marks = marks || held;
            (void)fputs("  ", stdout);
            if ((tip.len == 0U) && !held) {
                out_cell(term_state_color(str_cstr(&st)), str_cstr(&st),
                         ((c + 1U) < ncols) ? w[c] : 0U);
            } else {
                out_cell(term_state_color(str_cstr(&st)), str_cstr(&st), sw[c]);
                (void)fputs("  ", stdout);
                out_cell(TC_DIM, str_cstr(&tip), 0U);
                t = tip.len;
                if (held) {
                    (void)fputs((tip.len > 0U) ? " " : "", stdout);
                    term_put(TC_BOLD, "M");
                    t += (tip.len > 0U) ? 2U : 1U;
                }
                if ((c + 1U) < ncols) {
                    out_pad(((w[c] - sw[c] - 2U) > t) ? (w[c] - sw[c] - 2U - t) : 0U);
                }
            }
        }
        putchar('\n');
    }
    if (marks) {
        printf("%s  M: holds the mutex of the file (MUTEX)%s\n", tc(TC_DIM), tc(TC_RESET));
    }
    str_free(&st);
    str_free(&tip);
    free(sw);
    free(w);
}

/* ------------------------------------------------------------------------
 * Versioni (D-145): le versioni diverse di un file tra le repo della mappa,
 * confrontate dai vettori che status --vectors ha dato.
 * ------------------------------------------------------------------------ */

/* Una versione di un file, e le repo che l'hanno come ultima. */
typedef struct {
    const char *tip;     /* oid completo */
    const MapVec_t *vec; /* il suo vettore; n = 0 se non e' arrivato */
    Str_t repos;         /* le etichette, separate da ", " */
    size_t nrepos;
} Ver_t;

/* Le versioni diverse del file id, nell'ordine in cui le repo compaiono;
 * *ref = quella di questa repo, o la prima se questa repo non ha il file. */
static Ver_t *versions_of(const Map_t *m, const char *id, size_t *n, size_t *ref)
{
    Ver_t *v = NULL;
    const PorcFile_t *f;
    size_t i;
    size_t k;

    *n = 0U;
    *ref = 0U;
    for (i = 0U; i < m->n; i++) {
        f = (m->v[i].ok && !m->v[i].dup) ? porc_find(&m->v[i].porc, id) : NULL;
        if ((f == NULL) || (f->tip[0] == '\0')) {
            continue;
        }
        for (k = 0U; (k < *n) && (strcmp(v[k].tip, f->tip) != 0); k++) {
            /* cerca */
        }
        if (k == *n) {
            v = xrealloc(v, (*n + 1U) * sizeof *v);
            v[k].tip = f->tip;
            v[k].vec = &f->vec;
            str_init(&v[k].repos);
            v[k].nrepos = 0U;
            (*n)++;
        }
        if (v[k].nrepos > 0U) {
            str_add(&v[k].repos, ", ");
        }
        str_add(&v[k].repos, str_cstr(&m->v[i].label));
        v[k].nrepos++;
        if (i == 0U) {
            *ref = k;
        }
    }
    return v;
}

static void versions_free(Ver_t *v, size_t n)
{
    size_t k;

    for (k = 0U; k < n; k++) {
        str_free(&v[k].repos);
    }
    free(v);
}

/* "<quante> <autore> (<asse>), ...": le versioni di more, asse per asse.
 * L'autore e' scritto da un'altra repo: solo caratteri sicuri (S-07). */
static void axes_text(const MapVec_t *more, Str_t *out)
{
    size_t i;

    for (i = 0U; (i < more->n) && (i < MAPS_AXES_SHOWN); i++) {
        str_addf(out, "%s%lu ", (i > 0U) ? ", " : "", more->v[i].n);
        if (more->v[i].author[0] != '\0') {
            str_add_printable(out, more->v[i].author);
            str_addch(out, ' ');
        }
        str_addf(out, "(%.*s)", (int)MAPS_TIP_SHORT, more->v[i].axis);
    }
    if (more->n > MAPS_AXES_SHOWN) {
        str_addf(out, ", +%u more", (unsigned)(more->n - MAPS_AXES_SHOWN));
    }
}

/*
 * Come sta la versione v rispetto a quella di riferimento: in word la
 * parola che decide il colore, in out il testo. "ahead": versioni che v ha
 * e il riferimento no; "behind": il contrario. *forked = 1 se le due sono
 * versioni diverse con le stesse coordinate.
 */
static void version_text(const Ver_t *v, const Ver_t *ref, const char **word,
                         Str_t *out, int *forked)
{
    MapVec_t more = MAPVEC_INIT;
    MapVec_t less = MAPVEC_INIT;
    unsigned long ahead;
    unsigned long behind;

    str_reset(out);
    *forked = 0;
    if (v == ref) {
        *word = "same";
        str_add(out, "reference");
    } else if ((v->vec->n == 0U) || (ref->vec->n == 0U)) {
        *word = "?";
        str_add(out, "?");
    } else {
        ahead = mv_ahead(v->vec, ref->vec, &more);
        behind = mv_ahead(ref->vec, v->vec, &less);
        if ((ahead == 0UL) && (behind == 0UL)) {
            *word = "diverged";
            *forked = 1;
            str_add(out, "the same coordinates, another version");
        } else {
            *word = ((ahead > 0UL) && (behind > 0UL)) ? "diverged"
                    : (ahead > 0UL)                   ? "ahead"
                                                      : "behind";
            if ((ahead > 0UL) && (behind > 0UL)) {
                str_add(out, "diverged, ");
            }
            if (ahead > 0UL) {
                str_addf(out, "%lu ahead: ", ahead);
                axes_text(&more, out);
            }
            if (behind > 0UL) {
                str_addf(out, "%s%lu behind: ", (ahead > 0UL) ? "; " : "", behind);
                axes_text(&less, out);
            }
        }
    }
    mv_free(&more);
    mv_free(&less);
}

/* Le due righe sotto le versioni di un file: la storia che hanno tutte, e
 * la versione che contiene tutte le altre, se c'e'. Solo se tutti i
 * vettori sono arrivati. */
static void versions_foot(const Ver_t *v, size_t n)
{
    MapVec_t meet = MAPVEC_INIT;
    char date[32];
    time_t t;
    struct tm *tm;
    unsigned long common;
    unsigned long until = 0UL;
    size_t i;
    size_t k;
    size_t top = n; /* la versione che contiene le altre */
    int all = 1;

    for (k = 0U; k < n; k++) {
        if (v[k].vec->n == 0U) {
            return;
        }
    }
    mv_join(&meet, v[0].vec);
    for (k = 1U; k < n; k++) {
        mv_meet(&meet, v[k].vec);
    }
    common = mv_total(&meet);
    for (i = 0U; i < meet.n; i++) {
        until = (meet.v[i].at > until) ? meet.v[i].at : until;
    }
    t = (time_t)until;
    tm = localtime(&t);
    if ((tm == NULL) || (strftime(date, sizeof date, "%Y-%m-%d", tm) == 0U)) {
        (void)snprintf(date, sizeof date, "?");
    }
    printf("    common to all: %lu version%s, until %s (declared date)\n", common,
           (common == 1UL) ? "" : "s", date);
    for (k = 0U; (k < n) && (top == n); k++) {
        all = 1;
        for (i = 0U; (i < n) && (all != 0); i++) {
            eMvRel_t rel = mv_cmp(v[k].vec, v[i].vec);

            all = (i == k) || (rel == MV_AFTER);
        }
        if (all != 0) {
            top = k;
        }
    }
    if (top < n) {
        printf("    contains all the others: %.*s (%s)\n", (int)MAPS_TIP_SHORT,
               v[top].tip, str_cstr(&v[top].repos));
    } else {
        puts("    no version contains all the others");
    }
    mv_free(&meet);
}

/*
 * La sezione VERSIONS: per ogni file che tra le repo della mappa ha piu' di
 * una versione, le versioni, chi le ha e come stanno rispetto a quella di
 * questa repo. Nessuna sezione se ogni file ha una versione sola.
 */
static void print_versions(const Map_t *m, const Col_t *cols, size_t ncols)
{
    Str_t text = STR_INIT;
    Ver_t *v;
    const char *word;
    size_t n;
    size_t ref;
    size_t c;
    size_t k;
    size_t lw;
    size_t nrepos;
    size_t files = 0U;
    int forked;
    int pass;

    /* due giri: prima si contano i file, per il titolo */
    for (pass = 0; pass < 2; pass++) {
        if ((pass == 1) && (files > 0U)) {
            out_section("VERSIONS", "%u file%s with more than one version",
                        (unsigned)files, (files == 1U) ? "" : "s");
        }
        for (c = 0U; c < ncols; c++) {
            v = versions_of(m, cols[c].id, &n, &ref);
            if (n > 1U) {
                if (pass == 0) {
                    files++;
                } else {
                    lw = 0U;
                    nrepos = 0U;
                    for (k = 0U; k < n; k++) {
                        lw = (out_width(str_cstr(&v[k].repos)) > lw)
                                 ? out_width(str_cstr(&v[k].repos)) : lw;
                        nrepos += v[k].nrepos;
                    }
                    putchar('\n');
                    term_put(TC_BOLD, str_cstr(&cols[c].head));
                    printf("  %u versions in %u repositories\n", (unsigned)n,
                           (unsigned)nrepos);
                    for (k = 0U; k < n; k++) {
                        version_text(&v[k], &v[ref], &word, &text, &forked);
                        (void)fputs("    ", stdout);
                        printf("%s%.*s%s  ", tc(TC_DIM), (int)MAPS_TIP_SHORT, v[k].tip,
                               tc(TC_RESET));
                        out_cell(TC_RESET, str_cstr(&v[k].repos), lw);
                        (void)fputs("  ", stdout);
                        out_cell((k == ref) ? TC_RESET : term_state_color(word),
                                 str_cstr(&text), 0U);
                        putchar('\n');
                        if (forked != 0) {
                            out_anomaly(str_cstr(&cols[c].head),
                                        "%.*s and %.*s have the same coordinates in "
                                        "two different versions: a copied repository, "
                                        "or a forged version vector",
                                        (int)MAPS_TIP_SHORT, v[k].tip,
                                        (int)MAPS_TIP_SHORT, v[ref].tip);
                        }
                    }
                    versions_foot(v, n);
                }
            }
            versions_free(v, n);
        }
    }
    str_free(&text);
}

/* ------------------------------------------------------------------------
 * Mutex (D-148): chi tiene il turno su ogni file, la coda, e i guasti del
 * patto che da una repo sola non si vedono. Tutto dalle righe mutex,
 * mutex-queue e "# mutex-dir" di status --porcelain: maps non legge la
 * cartella dei mutex.
 * ------------------------------------------------------------------------ */

/* Un'attesa: la repo from e' in coda per il file col, che tiene la repo to. */
typedef struct {
    Str_t from;     /* path come lo dice status */
    Str_t to;
    Str_t from_key; /* in forma normale */
    Str_t to_key;
    size_t col;
} MxEdge_t;

/* La cartella dei mutex di r in forma normale, "" se status non la dice. */
static void mx_dir_key(const MapRepo_t *r, Str_t *out)
{
    norm_path(str_cstr(&r->porc.mutex_dir), out);
}

/* Il file id di r, se r si e' letta e non e' un doppione. */
static const PorcFile_t *mx_file(const MapRepo_t *r, const char *id)
{
    return (r->ok && !r->dup) ? porc_find(&r->porc, id) : NULL;
}

/*
 * Il mutex del file id. Le repo che guardano la stessa cartella dicono la
 * stessa verita', ma le letture non sono simultanee: un passaggio tra due
 * letture da' resoconti diversi, e vale quello con il "da quando" piu'
 * recente. La cartella di riferimento e' quella della prima repo che ha il
 * file; un detentore diverso detto da una repo con un'altra cartella va in
 * other. Una repo che non dice la cartella conta come quella di riferimento.
 */
static void mx_of(const Map_t *m, const char *id, Mx_t *mx)
{
    Str_t ref = STR_INIT;
    Str_t k = STR_INIT;
    Str_t h1 = STR_INIT;
    Str_t h2 = STR_INIT;
    const PorcFile_t *f;
    const MapRepo_t *r;
    size_t i;

    mx->f = NULL;
    mx->from = NULL;
    mx->dir_ref = NULL;
    mx->other = NULL;
    mx->other_from = NULL;
    for (i = 0U; (i < m->n) && (mx->dir_ref == NULL); i++) {
        r = &m->v[i];
        if ((mx_file(r, id) != NULL) && (r->porc.mutex_dir.len > 0U)) {
            mx_dir_key(r, &ref);
            mx->dir_ref = r;
        }
    }
    for (i = 0U; i < m->n; i++) {
        r = &m->v[i];
        f = mx_file(r, id);
        if ((f == NULL) || (f->mutex_holder.len == 0U)) {
            continue;
        }
        mx_dir_key(r, &k);
        if ((mx->dir_ref == NULL) || (k.len == 0U) || str_eq(&k, str_cstr(&ref))) {
            if ((mx->f == NULL) || (f->mutex_since > mx->f->mutex_since)) {
                mx->f = f;
                mx->from = r;
            }
        } else if ((mx->other == NULL) || (f->mutex_since > mx->other->mutex_since)) {
            mx->other = f;
            mx->other_from = r;
        } else {
            /* un resoconto piu' vecchio dell'altra cartella */
        }
    }
    if ((mx->f == NULL) && (mx->other != NULL)) {
        mx->f = mx->other; /* solo l'altra cartella ha un detentore */
        mx->from = mx->other_from;
        mx->other = NULL;
        mx->other_from = NULL;
    } else if ((mx->f != NULL) && (mx->other != NULL)) {
        /* Con la verita' libera status riporta la vista, che e' uguale in
         * tutte le repo: lo stesso detentore non e' un secondo. */
        norm_path(str_cstr(&mx->f->mutex_holder), &h1);
        norm_path(str_cstr(&mx->other->mutex_holder), &h2);
        if (str_eq(&h1, str_cstr(&h2))) {
            mx->other = NULL;
            mx->other_from = NULL;
        }
    } else {
        /* libero, o un detentore solo */
    }
    str_free(&ref);
    str_free(&k);
    str_free(&h1);
    str_free(&h2);
}

/* 1 se il path p, in forma normale, e' quello della repo r. */
static int mx_is(const char *p, const MapRepo_t *r)
{
    Str_t k = STR_INIT;
    int is;

    norm_path(p, &k);
    is = str_eq(&k, str_cstr(&r->top_key)) || str_eq(&k, str_cstr(&r->key));
    str_free(&k);
    return is;
}

/* 1 se la repo r tiene il mutex secondo mx. */
static int mx_holds(const Mx_t *mx, const MapRepo_t *r)
{
    return ((mx->f != NULL) && mx_is(str_cstr(&mx->f->mutex_holder), r)) ||
           ((mx->other != NULL) && mx_is(str_cstr(&mx->other->mutex_holder), r));
}

/* 1 se la repo con path p e' nella mappa e condivide il file id. */
static int mx_member(const Map_t *m, const char *p, const char *id)
{
    const MapRepo_t *r = map_find(m, p);

    return (r != NULL) && (mx_file(r, id) != NULL);
}

/* Una repo detta da un resoconto del mutex, solo nei caratteri sicuri
 * (S-07): il nome nella mappa, o il path relativo alla prima. */
static void mx_label(const Map_t *m, const char *p, Str_t *out)
{
    Str_t lab = STR_INIT;

    peer_label(m, p, &lab);
    str_reset(out);
    str_add_printable(out, str_cstr(&lab));
    str_free(&lab);
}

/* Una durata leggibile: "45 s", "7 min", "1 h 05 min". */
static void dur_text(unsigned long s, Str_t *out)
{
    str_reset(out);
    if (s < 60UL) {
        str_addf(out, "%lu s", s);
    } else if (s < 3600UL) {
        str_addf(out, "%lu min", s / 60UL);
    } else {
        str_addf(out, "%lu h %02lu min", s / 3600UL, (s / 60UL) % 60UL);
    }
}

/* Un istante come ora locale "HH:MM". */
static void clock_text(unsigned long t, Str_t *out)
{
    time_t tt = (time_t)t;
    const struct tm *tm = localtime(&tt);
    char buf[16];

    str_reset(out);
    if ((tm != NULL) && (strftime(buf, sizeof buf, "%H:%M", tm) > 0U)) {
        str_add(out, buf);
    } else {
        str_add(out, "?");
    }
}

/* Secondi da a a b, 0 se b non viene dopo a. */
static unsigned long secs_between(unsigned long a, unsigned long b)
{
    return (b > a) ? (b - a) : 0UL;
}

/*
 * La sezione MUTEX: per ogni file il cui mutex e' tenuto, chi lo tiene, da
 * quanto, fino a quando, e la coda. Nessuna sezione se sono tutti liberi.
 */
static void print_mutex(const Map_t *m, const Col_t *cols, size_t ncols, const Mx_t *mx)
{
    Str_t lab = STR_INIT;
    Str_t t1 = STR_INIT;
    Str_t t2 = STR_INIT;
    const PorcFile_t *f;
    const char *q;
    const char *at;
    unsigned long now = (unsigned long)time(NULL);
    size_t held = 0U;
    size_t hw = 0U;
    size_t c;
    size_t k;

    for (c = 0U; c < ncols; c++) {
        if (mx[c].f != NULL) {
            held++;
            hw = (out_width(str_cstr(&cols[c].head)) > hw) ? out_width(str_cstr(&cols[c].head)) : hw;
        }
    }
    if (held == 0U) {
        goto exit;
    }
    out_section("MUTEX", "%u file%s held", (unsigned)held, (held == 1U) ? "" : "s");
    putchar('\n');
    for (c = 0U; c < ncols; c++) {
        f = mx[c].f;
        if (f == NULL) {
            continue;
        }
        mx_label(m, str_cstr(&f->mutex_holder), &lab);
        dur_text(secs_between(f->mutex_since, now), &t1);
        out_cell(TC_BOLD, str_cstr(&cols[c].head), hw);
        printf("  held by %s for %s, until ", str_cstr(&lab), str_cstr(&t1));
        clock_text(f->mutex_expires, &t1);
        (void)fputs(str_cstr(&t1), stdout);
        if (f->mutex_expires > now) {
            dur_text(f->mutex_expires - now, &t2);
            printf(" (%s left)\n", str_cstr(&t2));
        } else {
            puts(" (expired: it passes to the next)");
        }
        if (f->mutex_queue.len > 0U) {
            out_pad(hw);
            (void)fputs("  queue: ", stdout);
            k = 0U;
            for (q = str_znext(&f->mutex_queue, NULL), at = str_znext(&f->mutex_asked, NULL);
                 (q != NULL) && (at != NULL);
                 q = str_znext(&f->mutex_queue, q), at = str_znext(&f->mutex_asked, at)) {
                mx_label(m, q, &lab);
                dur_text(secs_between(strtoul(at, NULL, 10), now), &t1);
                k++;
                printf("%s%u %s (waiting %s)", (k > 1U) ? ", " : "", (unsigned)k,
                       str_cstr(&lab), str_cstr(&t1));
            }
            putchar('\n');
        }
        if (mx[c].other != NULL) {
            mx_label(m, str_cstr(&mx[c].other->mutex_holder), &lab);
            out_pad(hw);
            printf("  %salso held by %s, which looks at another mutex folder%s\n",
                   tc(TC_RED), str_cstr(&lab), tc(TC_RESET));
        }
    }

exit:
    str_free(&lab);
    str_free(&t1);
    str_free(&t2);
}

/* Le attese tra repo: ogni repo in coda aspetta chi tiene il mutex. */
static MxEdge_t *mx_edges(const Col_t *cols, size_t ncols, const Mx_t *mx, size_t *n)
{
    MxEdge_t *e = NULL;
    const PorcFile_t *f;
    const char *q;
    size_t k = 0U;
    size_t c;

    (void)cols;
    for (c = 0U; c < ncols; c++) {
        f = mx[c].f;
        if (f == NULL) {
            continue;
        }
        for (q = str_znext(&f->mutex_queue, NULL); q != NULL; q = str_znext(&f->mutex_queue, q)) {
            e = xrealloc(e, (k + 1U) * sizeof *e);
            str_init(&e[k].from);
            str_init(&e[k].to);
            str_init(&e[k].from_key);
            str_init(&e[k].to_key);
            str_add(&e[k].from, q);
            str_add(&e[k].to, str_cstr(&f->mutex_holder));
            norm_path(q, &e[k].from_key);
            norm_path(str_cstr(&f->mutex_holder), &e[k].to_key);
            e[k].col = c;
            k++;
        }
    }
    *n = k;
    return e;
}

static void mx_edges_free(MxEdge_t *e, size_t n)
{
    size_t i;

    for (i = 0U; i < n; i++) {
        str_free(&e[i].from);
        str_free(&e[i].to);
        str_free(&e[i].from_key);
        str_free(&e[i].to_key);
    }
    free(e);
}

/* Lo stato della ricerca dei cicli. */
typedef struct {
    const Map_t *m;
    const Col_t *cols;
    const Mx_t *mx;
    MxEdge_t *e;
    size_t ne;
    size_t *path; /* indici di e, il cammino che si sta seguendo */
    Str_t seen;   /* cicli gia' detti: le repo, ordinate (elenco compatto) */
} MxCycles_t;

static int cmp_cstr(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Un ciclo trovato: lo dice, se non e' gia' stato detto. */
static void mx_cycle_report(MxCycles_t *s, size_t len)
{
    const char **keys = xmalloc(len * sizeof *keys);
    Str_t key = STR_INIT;
    Str_t names = STR_INIT;
    Str_t why = STR_INIT;
    Str_t lab = STR_INIT;
    Str_t lab2 = STR_INIT;
    Str_t when = STR_INIT;
    const MxEdge_t *x;
    const char *p;
    unsigned long first = 0UL;
    unsigned long exp;
    size_t i;
    int dup = 0;

    for (i = 0U; i < len; i++) {
        keys[i] = str_cstr(&s->e[s->path[i]].from_key);
    }
    qsort(keys, len, sizeof *keys, cmp_cstr);
    for (i = 0U; i < len; i++) {
        str_addf(&key, "%s\n", keys[i]);
    }
    for (p = str_znext(&s->seen, NULL); (p != NULL) && !dup; p = str_znext(&s->seen, p)) {
        dup = (strcmp(p, str_cstr(&key)) == 0);
    }
    if (dup) {
        goto exit;
    }
    str_addz(&s->seen, str_cstr(&key));
    for (i = 0U; i < len; i++) {
        x = &s->e[s->path[i]];
        mx_label(s->m, str_cstr(&x->from), &lab);
        mx_label(s->m, str_cstr(&x->to), &lab2);
        str_addf(&names, "%s%s", (i == 0U) ? "" : ((i + 1U) == len) ? " and " : ", ",
                 str_cstr(&lab));
        str_addf(&why, "%s%s waits for %s, held by %s", (i == 0U) ? "" : "; ",
                 str_cstr(&lab), str_cstr(&s->cols[x->col].head), str_cstr(&lab2));
        exp = s->mx[x->col].f->mutex_expires;
        first = ((i == 0U) || (exp < first)) ? exp : first;
    }
    clock_text(first, &when);
    out_anomaly("mutex",
                "%s wait for each other: %s. Nobody moves until the first turn "
                "runs out, at %s",
                str_cstr(&names), str_cstr(&why), str_cstr(&when));

exit:
    free(keys);
    str_free(&key);
    str_free(&names);
    str_free(&why);
    str_free(&lab);
    str_free(&lab2);
    str_free(&when);
}

/* Segue le attese dal cammino lungo depth; un ciclo torna alla prima repo. */
static void mx_cycle_walk(MxCycles_t *s, size_t depth)
{
    const Str_t *cur = &s->e[s->path[depth - 1U]].to_key;
    const Str_t *start = &s->e[s->path[0]].from_key;
    size_t j;
    size_t i;
    int on_path;

    if (str_eq(cur, str_cstr(start))) {
        mx_cycle_report(s, depth);
        return;
    }
    if (depth >= s->ne) {
        return;
    }
    for (j = 0U; j < s->ne; j++) {
        if (!str_eq(&s->e[j].from_key, str_cstr(cur))) {
            continue;
        }
        on_path = 0;
        for (i = 0U; (i < depth) && !on_path; i++) {
            on_path = str_eq(&s->e[s->path[i]].from_key, str_cstr(&s->e[j].from_key));
        }
        if (!on_path) {
            s->path[depth] = j;
            mx_cycle_walk(s, depth + 1U);
        }
    }
}

/*
 * Le anomalie del mutex: repo che guardano cartelle diverse, due detentori
 * insieme, repo fuori dal gruppo che tengono o aspettano, e repo che si
 * aspettano a vicenda.
 */
static void mutex_anomalies(const Map_t *m, const Col_t *cols, size_t ncols, const Mx_t *mx)
{
    Str_t ref = STR_INIT;
    Str_t k = STR_INIT;
    Str_t lab = STR_INIT;
    Str_t lab2 = STR_INIT;
    Str_t when = STR_INIT;
    MxCycles_t cy;
    const char *head;
    const PorcFile_t *f;
    const MapRepo_t *r;
    const char *q;
    size_t c;
    size_t i;

    for (c = 0U; c < ncols; c++) {
        head = str_cstr(&cols[c].head);
        if (mx[c].dir_ref != NULL) {
            mx_dir_key(mx[c].dir_ref, &ref);
            for (i = 0U; i < m->n; i++) {
                r = &m->v[i];
                if ((r == mx[c].dir_ref) || (mx_file(r, cols[c].id) == NULL)) {
                    continue;
                }
                mx_dir_key(r, &k);
                if ((k.len > 0U) && !str_eq(&k, str_cstr(&ref))) {
                    out_anomaly(head,
                                "%s looks at another mutex folder than %s: its lock does "
                                "not queue with theirs (the same shared.mutexDir for all)",
                                repo_name(m, r), repo_name(m, mx[c].dir_ref));
                }
            }
        }
        if (mx[c].other != NULL) {
            mx_label(m, str_cstr(&mx[c].f->mutex_holder), &lab);
            mx_label(m, str_cstr(&mx[c].other->mutex_holder), &lab2);
            out_anomaly(head,
                        "%s and %s hold the mutex at the same time: they can publish "
                        "two versions to merge",
                        str_cstr(&lab), str_cstr(&lab2));
        }
        f = mx[c].f;
        if (f == NULL) {
            continue;
        }
        if (!mx_member(m, str_cstr(&f->mutex_holder), cols[c].id)) {
            mx_label(m, str_cstr(&f->mutex_holder), &lab);
            clock_text(f->mutex_expires, &when);
            out_anomaly(head,
                        "%s holds the mutex but does not share the file in the map "
                        "(removed, or pruned): the others wait until %s",
                        str_cstr(&lab), str_cstr(&when));
        }
        for (q = str_znext(&f->mutex_queue, NULL); q != NULL; q = str_znext(&f->mutex_queue, q)) {
            if (!mx_member(m, q, cols[c].id)) {
                mx_label(m, q, &lab);
                out_anomaly(head,
                            "%s is in the mutex queue but does not share the file in "
                            "the map: when its turn comes, the others wait until it "
                            "runs out",
                            str_cstr(&lab));
            }
        }
    }

    cy.m = m;
    cy.cols = cols;
    cy.mx = mx;
    cy.e = mx_edges(cols, ncols, mx, &cy.ne);
    cy.path = xmalloc(((cy.ne > 0U) ? cy.ne : 1U) * sizeof *cy.path);
    str_init(&cy.seen);
    for (i = 0U; i < cy.ne; i++) {
        cy.path[0] = i;
        mx_cycle_walk(&cy, 1U);
    }
    free(cy.path);
    str_free(&cy.seen);
    mx_edges_free(cy.e, cy.ne);

    str_free(&ref);
    str_free(&k);
    str_free(&lab);
    str_free(&lab2);
    str_free(&when);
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

static void print_anomalies(const Map_t *m, const Col_t *cols, size_t ncols,
                            const Mx_t *mx)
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
    mutex_anomalies(m, cols, ncols, mx);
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
    Mx_t *mx = NULL;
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
    mx = xmalloc(ncols * sizeof *mx);
    for (c = 0U; c < ncols; c++) {
        mx_of(&m, cols[c].id, &mx[c]);
    }
    rc = GS_EXIT_OK;
    term_start(&topts);
    if (scope != SCOPE_REMOTE) {
        out_section("LOCAL", "%u repositor%s, %u shared file%s, from %s",
                    (unsigned)shown, (shown == 1U) ? "y" : "ies", (unsigned)ncols,
                    (ncols == 1U) ? "" : "s", str_cstr(&m.v[0].porc.top));
        putchar('\n');
        print_matrix(&m, cols, ncols, mx);
        print_mutex(&m, cols, ncols, mx);
        print_versions(&m, cols, ncols);
        print_anomalies(&m, cols, ncols, mx);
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
    free(mx);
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

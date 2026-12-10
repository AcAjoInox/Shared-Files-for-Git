/*
 * remote.c - la parte remota di git-shared-maps (remote.h, D-127).
 */
#include "remote.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "mem.h"
#include "out.h"
#include "proc.h"
#include "str.h"
#include "sys.h"

/* Profondita' massima dell'albero: creatore + 16 sovrani, ognuno con i
 * suoi eredi (REQ-NF-011); oltre si smette di scendere. */
#define TREE_DEPTH_MAX 40U

/* Un cambio della storia dell'autorita' (log --porcelain). */
typedef struct {
    int creator;     /* 1: riga creator; 0: riga authority */
    Str_t url;
    long long at;    /* data della versione, secondi dal 1970 */
} Event_t;

typedef struct {
    Event_t *v;
    size_t n;
    int ok;          /* log ha risposto */
} History_t;

/* File con lo stesso albero e la stessa storia: indici in files. */
typedef struct {
    Str_t key;
    size_t *idx;
    size_t n;
} Group_t;

/* ------------------------------------------------------------------------
 * Storia dell'autorita': git-shared log --porcelain -z --no-receive
 * ------------------------------------------------------------------------ */

static void history_free(History_t *h)
{
    size_t i;

    for (i = 0U; i < h->n; i++) {
        str_free(&h->v[i].url);
    }
    free(h->v);
    h->v = NULL;
    h->n = 0U;
}

static void history_add(History_t *h, int creator, const char *url, long long at)
{
    h->v = xrealloc(h->v, (h->n + 1U) * sizeof *h->v);
    h->v[h->n].creator = creator;
    str_init(&h->v[h->n].url);
    str_add(&h->v[h->n].url, url);
    h->v[h->n].at = at;
    h->n++;
}

/* Le righe di log: version (la data), creator, authority. Ordine di
 * git log --topo-order, dalla piu' recente: si rovescia alla fine. */
static void history_parse(const char *buf, size_t len, History_t *h)
{
    const char *p = buf;
    const char *end = buf + len;
    const char *nul;
    const char *sp;
    const char *rest;
    Str_t rec = STR_INIT;
    long long at = 0;
    Event_t tmp;
    size_t i;
    int head = 0;

    while (p < end) {
        nul = memchr(p, '\0', (size_t)(end - p));
        str_reset(&rec);
        str_addn(&rec, p, (nul != NULL) ? (size_t)(nul - p) : (size_t)(end - p));
        p = (nul != NULL) ? (nul + 1) : end;
        if (head == 0) {
            head = str_eq(&rec, "# porcelain 1") ? 1 : -1;
            if (head < 0) {
                break;
            }
            continue;
        }
        /* "<tipo> <commit> <resto>" */
        sp = strchr(str_cstr(&rec), ' ');
        rest = (sp != NULL) ? strchr(sp + 1, ' ') : NULL;
        if (rest == NULL) {
            continue;
        }
        rest++;
        if (strncmp(str_cstr(&rec), "version ", 8U) == 0) {
            sp = strchr(rest, ' '); /* <blob> <data> <autore> */
            at = (sp != NULL) ? strtoll(sp + 1, NULL, 10) : 0;
        } else if (strncmp(str_cstr(&rec), "creator ", 8U) == 0) {
            history_add(h, 1, rest, at);
        } else if (strncmp(str_cstr(&rec), "authority ", 10U) == 0) {
            history_add(h, 0, rest, at);
        } else {
            /* altre righe: non servono */
        }
    }
    h->ok = (head > 0);
    for (i = 0U; i < (h->n / 2U); i++) {
        tmp = h->v[i];
        h->v[i] = h->v[h->n - 1U - i];
        h->v[h->n - 1U - i] = tmp;
    }
    str_free(&rec);
}

/* La storia di ogni file, un processo ciascuno, nella repo da cui lo si
 * vede. */
static void read_histories(const char *exe, const RemoteFile_t *files, size_t n,
                           History_t *hs)
{
    const char *args[] = { exe, "log", "--porcelain", "-z", "--no-receive",
                           "--", NULL, NULL };
    Str_t out = STR_INIT;
    Proc_t p;
    size_t i;
    int code;

    for (i = 0U; i < n; i++) {
        hs[i].v = NULL;
        hs[i].n = 0U;
        hs[i].ok = 0;
        args[6] = files[i].f->id;
        if ((sys_chdir(files[i].top) == 0) &&
            (proc_start(&p, args, PROC_CLEAN_ENV | PROC_STDERR_NULL) == GS_OK) &&
            (proc_collect(&p, &out, &code) == GS_OK) && (code == 0)) {
            history_parse(out.buf, out.len, &hs[i]);
        }
    }
    str_free(&out);
}

/* ------------------------------------------------------------------------
 * Gruppi
 * ------------------------------------------------------------------------ */

static void key_list(Str_t *key, const Str_t *list)
{
    const char *p;

    for (p = str_znext(list, NULL); p != NULL; p = str_znext(list, p)) {
        str_add(key, p);
        str_addch(key, '\n');
    }
    str_addch(key, '\x01');
}

/* La chiave di un file: albero, autorita' e sequenza dei cambi (senza le
 * date, che possono differire di poco tra file incoronati insieme). */
static void group_key(const RemoteFile_t *rf, const History_t *h, Str_t *key)
{
    size_t i;

    str_reset(key);
    str_add(key, str_cstr(&rf->f->creator));
    str_addch(key, '\x01');
    key_list(key, &rf->f->sovereigns);
    key_list(key, &rf->f->desc_parent);
    key_list(key, &rf->f->desc_heir);
    str_add(key, str_cstr(&rf->f->authority));
    str_addch(key, '\x01');
    for (i = 0U; i < h->n; i++) {
        str_addf(key, "%c%s\n", h->v[i].creator ? 'c' : 'a', str_cstr(&h->v[i].url));
    }
}

static Group_t *make_groups(const RemoteFile_t *files, const History_t *hs,
                            size_t n, size_t *ngroups)
{
    Group_t *g = NULL;
    Str_t key = STR_INIT;
    size_t ng = 0U;
    size_t i;
    size_t k;
    size_t found;

    for (i = 0U; i < n; i++) {
        group_key(&files[i], &hs[i], &key);
        found = ng;
        for (k = 0U; (k < ng) && (found == ng); k++) {
            if (str_eq(&g[k].key, str_cstr(&key))) {
                found = k;
            }
        }
        if (found == ng) {
            g = xrealloc(g, (ng + 1U) * sizeof *g);
            str_init(&g[ng].key);
            str_add(&g[ng].key, str_cstr(&key));
            g[ng].idx = NULL;
            g[ng].n = 0U;
            ng++;
        }
        g[found].idx = xrealloc(g[found].idx, (g[found].n + 1U) * sizeof *g[found].idx);
        g[found].idx[g[found].n] = i;
        g[found].n++;
    }
    str_free(&key);
    *ngroups = ng;
    return g;
}

/* ------------------------------------------------------------------------
 * Stampa
 * ------------------------------------------------------------------------ */

/* Data locale: "2026-11-27 10:32" (with_time) o "2026-11-27". */
static void fmt_time(long long at, int with_time, char *buf, size_t size)
{
    time_t t = (time_t)at;
    struct tm *tm = localtime(&t);

    if ((tm == NULL) ||
        (strftime(buf, size, with_time ? "%Y-%m-%d %H:%M" : "%Y-%m-%d", tm) == 0U)) {
        (void)snprintf(buf, size, "?");
    }
}

static const char *cmp_text(const Str_t *cmp)
{
    return str_eq(cmp, "same")       ? "same version"
           : str_eq(cmp, "ahead")    ? "ahead: versions to push"
           : str_eq(cmp, "behind")   ? "newer version on the authority"
           : str_eq(cmp, "diverged") ? "diverged"
           : str_eq(cmp, "unseen")   ? "never seen"
           : str_eq(cmp, "missing")  ? "the file is no longer there"
                                     : "?";
}

/* Posizione di url in un elenco compatto (1 = il primo), 0 se non c'e'. */
static unsigned list_pos(const Str_t *list, const char *url)
{
    const char *p;
    unsigned k = 1U;
    unsigned found = 0U;

    for (p = str_znext(list, NULL); (p != NULL) && (found == 0U);
         p = str_znext(list, p), k++) {
        if (strcmp(p, url) == 0) {
            found = k;
        }
    }
    return found;
}

/* ------------------------------------------------------------------------
 * URL: la base comune si dice una volta, sotto il titolo
 * ------------------------------------------------------------------------ */

/* Base comune a tutti gli URL: fino all'ultimo '/' che hanno in comune. */
static Str_t s_base = STR_INIT;
static int s_base_set = 0;

static void base_add(const char *url)
{
    size_t n = 0U;

    if (!s_base_set) {
        str_add(&s_base, url);
        s_base_set = 1;
    }
    while ((n < s_base.len) && (url[n] == s_base.buf[n])) {
        n++;
    }
    str_setlen(&s_base, n);
}

static void base_add_list(const Str_t *list)
{
    const char *p;

    for (p = str_znext(list, NULL); p != NULL; p = str_znext(list, p)) {
        base_add(p);
    }
}

/* La base: tutti gli URL dei file e delle storie; poi si taglia all'ultimo
 * '/', e la si tiene solo se dopo lo schema ("https://") dice qualcosa. */
static void base_find(const RemoteFile_t *files, size_t n, const History_t *hs)
{
    const char *t;
    const char *sl;
    size_t i;
    size_t e;

    str_reset(&s_base);
    s_base_set = 0;
    for (i = 0U; i < n; i++) {
        base_add(str_cstr(&files[i].f->creator));
        base_add(str_cstr(&files[i].f->authority));
        base_add_list(&files[i].f->succession);
        base_add_list(&files[i].f->sovereigns);
        base_add_list(&files[i].f->desc_heir);
        base_add_list(&files[i].f->desc_parent);
        for (e = 0U; e < hs[i].n; e++) {
            base_add(str_cstr(&hs[i].v[e].url));
        }
    }
    t = str_cstr(&s_base);
    sl = strrchr(t, '/');
    str_setlen(&s_base, (sl != NULL) ? (size_t)(sl - t) + 1U : 0U);
    t = strstr(str_cstr(&s_base), "://");
    if ((s_base.len < 2U) || ((t != NULL) && (t[3] == '\0'))) {
        str_reset(&s_base);
    }
}

/* Un URL come lo si mostra: senza la base, nei caratteri sicuri. */
static void url_show(const char *url, Str_t *out)
{
    str_reset(out);
    str_add_printable(out, url + (((s_base.len > 0U) &&
                                   (strncmp(url, s_base.buf, s_base.len) == 0))
                                      ? s_base.len
                                      : 0U));
}

/* ------------------------------------------------------------------------
 * Righe allineate: albero e storia
 * ------------------------------------------------------------------------ */

typedef struct {
    Str_t lead;      /* rami dell'albero, o la data */
    Str_t word;      /* creator, sovereign, 1, 2; o l'evento */
    Str_t url;       /* gia' mostrabile */
    Str_t note;      /* ruoli: authority, sovereign, succession k */
    int auth;        /* la riga dell'autorita' attuale */
} Row_t;

typedef struct {
    Row_t *v;
    size_t n;
} Rows_t;

static Row_t *rows_add(Rows_t *r)
{
    Row_t *x;

    r->v = xrealloc(r->v, (r->n + 1U) * sizeof *r->v);
    x = &r->v[r->n++];
    str_init(&x->lead);
    str_init(&x->word);
    str_init(&x->url);
    str_init(&x->note);
    x->auth = 0;
    return x;
}

/*
 * Stampa le righe in colonne: rami o data (tenui), parola, URL (l'autorita'
 * in ciano), note. tree: i rami e la parola formano una colonna sola.
 */
static void rows_print(Rows_t *r, int tree)
{
    size_t lw = 0U;
    size_t ww = 0U;
    size_t uw = 0U;
    size_t x;
    size_t i;
    Row_t *y;

    for (i = 0U; i < r->n; i++) {
        y = &r->v[i];
        x = out_width(str_cstr(&y->lead)) + (tree ? out_width(str_cstr(&y->word)) : 0U);
        lw = (x > lw) ? x : lw;
        x = out_width(str_cstr(&y->word));
        ww = (x > ww) ? x : ww;
        x = out_width(str_cstr(&y->url));
        uw = (x > uw) ? x : uw;
    }
    for (i = 0U; i < r->n; i++) {
        y = &r->v[i];
        (void)fputs("    ", stdout);
        if (tree) {
            term_put(TC_DIM, str_cstr(&y->lead));
            out_cell(TC_RESET, str_cstr(&y->word),
                     lw - out_width(str_cstr(&y->lead)));
        } else {
            out_cell(TC_DIM, str_cstr(&y->lead), lw);
            (void)fputs("  ", stdout);
            out_cell(TC_RESET, str_cstr(&y->word), ww);
        }
        (void)fputs("  ", stdout);
        out_cell(y->auth ? TC_CYAN : TC_RESET, str_cstr(&y->url),
                 (y->note.len > 0U) ? uw : 0U);
        if (y->note.len > 0U) {
            (void)fputs("  ", stdout);
            term_put(y->auth ? TC_CYAN : TC_DIM, str_cstr(&y->note));
        }
        putchar('\n');
        str_free(&y->lead);
        str_free(&y->word);
        str_free(&y->url);
        str_free(&y->note);
    }
    free(r->v);
    r->v = NULL;
    r->n = 0U;
}

/* Un nodo e i suoi eredi. pos: 1 o 2 tra gli eredi del padre, 0 per una
 * radice (role: "creator" o "sovereign"). */
static void tree_node(Rows_t *rows, const PorcFile_t *f, const char *url,
                      const char *prefix, int last, unsigned pos,
                      const char *role, unsigned depth)
{
    Str_t next = STR_INIT;
    const char *ph;
    const char *pp;
    const char *child[2] = { NULL, NULL };
    unsigned nc = 0U;
    unsigned succ;
    int sov = (role == NULL) && (list_pos(&f->sovereigns, url) > 0U);
    unsigned c;
    Row_t *y = rows_add(rows);

    str_add(&y->lead, prefix);
    if (role != NULL) {
        str_add(&y->word, role);
    } else {
        str_add(&y->lead, tg(last ? TG_ELBOW : TG_TEE));
        str_addf(&y->word, "%u", pos);
    }
    url_show(url, &y->url);
    y->auth = (strcmp(url, str_cstr(&f->authority)) == 0);
    if (sov) {
        str_add(&y->note, "sovereign");
    }
    if (y->auth) {
        str_addf(&y->note, "%sauthority", (y->note.len > 0U) ? ", " : "");
    }
    succ = list_pos(&f->succession, url);
    if (succ > 0U) {
        str_addf(&y->note, "%ssuccession %u", (y->note.len > 0U) ? ", " : "", succ);
    }

    /* gli eredi di url, nell'ordine del blob: Adamo, poi Eva */
    for (ph = str_znext(&f->desc_heir, NULL), pp = str_znext(&f->desc_parent, NULL);
         (ph != NULL) && (pp != NULL) && (nc < 2U);
         ph = str_znext(&f->desc_heir, ph), pp = str_znext(&f->desc_parent, pp)) {
        if (strcmp(pp, url) == 0) {
            child[nc++] = ph;
        }
    }
    if (depth >= TREE_DEPTH_MAX) {
        nc = 0U;
    }
    str_add(&next, prefix);
    if (role == NULL) {
        str_add(&next, last ? "    " : tg(TG_PIPE));
    }
    for (c = 0U; c < nc; c++) {
        tree_node(rows, f, child[c], str_cstr(&next), (c + 1U) == nc, c + 1U, NULL,
                  depth + 1U);
    }
    str_free(&next);
}

/* L'albero: il creatore, poi ogni sovrano che non e' erede di nessuno
 * (una discendenza a parte). */
static void print_tree(const PorcFile_t *f)
{
    Rows_t rows = { NULL, 0U };
    const char *s;

    printf("\n    %sTREE%s\n", tc(TC_BOLD), tc(TC_RESET));
    tree_node(&rows, f, str_cstr(&f->creator), "", 1, 0U, "creator", 0U);
    for (s = str_znext(&f->sovereigns, NULL); s != NULL; s = str_znext(&f->sovereigns, s)) {
        if ((strcmp(s, str_cstr(&f->creator)) != 0) &&
            (list_pos(&f->desc_heir, s) == 0U)) {
            tree_node(&rows, f, s, "", 1, 0U, "sovereign", 0U);
        }
    }
    rows_print(&rows, 1);
}

/* La cronologia di un gruppo: i cambi della prima storia, con le date di
 * tutti i file (un intervallo se differiscono). */
static void print_history(const Group_t *g, const History_t *hs)
{
    const History_t *h0 = &hs[g->idx[0]];
    Rows_t rows = { NULL, 0U };
    Row_t *y;
    char d1[32];
    char d2[32];
    long long lo;
    long long hi;
    size_t e;
    size_t k;

    printf("\n    %sHISTORY%s\n", tc(TC_BOLD), tc(TC_RESET));
    if (!h0->ok) {
        puts("    (not available)");
        return;
    }
    for (e = 0U; e < h0->n; e++) {
        lo = h0->v[e].at;
        hi = lo;
        for (k = 1U; k < g->n; k++) {
            if (e < hs[g->idx[k]].n) {
                lo = (hs[g->idx[k]].v[e].at < lo) ? hs[g->idx[k]].v[e].at : lo;
                hi = (hs[g->idx[k]].v[e].at > hi) ? hs[g->idx[k]].v[e].at : hi;
            }
        }
        fmt_time(lo, 0, d1, sizeof d1);
        fmt_time(hi, 0, d2, sizeof d2);
        y = rows_add(&rows);
        str_add(&y->lead, d1);
        if (strcmp(d1, d2) != 0) {
            str_addf(&y->lead, "%s%s", tg(TG_RANGE), d2);
        }
        str_add(&y->word, h0->v[e].creator ? "creator" : "authority");
        url_show(str_cstr(&h0->v[e].url), &y->url);
    }
    rows_print(&rows, 0);
}

/* I file del gruppo: confronto con l'autorita', quando la si e' vista e,
 * se non dalla repo corrente, da dove. */
static void print_files(const Group_t *g, const RemoteFile_t *files)
{
    static const char h_file[] = "FILE";
    static const char h_cmp[] = "COMPARED WITH THE AUTHORITY";
    static const char h_seen[] = "LAST SEEN";
    static const char h_from[] = "FROM";
    const RemoteFile_t *rf;
    char seen[32];
    size_t fw = out_width(h_file);
    size_t cw = out_width(h_cmp);
    size_t sw = out_width(h_seen);
    size_t x;
    size_t k;
    int from = 0;

    for (k = 0U; k < g->n; k++) {
        rf = &files[g->idx[k]];
        x = out_width(rf->head);
        fw = (x > fw) ? x : fw;
        x = out_width(cmp_text(&rf->f->auth_cmp));
        cw = (x > cw) ? x : cw;
        from = from || (rf->where[0] != '\0');
    }
    sw = (16U > sw) ? 16U : sw; /* "2026-11-27 10:32" */

    (void)fputs("\n    ", stdout);
    out_cell(TC_BOLD, h_file, fw);
    (void)fputs("  ", stdout);
    out_cell(TC_BOLD, h_cmp, cw);
    (void)fputs("  ", stdout);
    out_cell(TC_BOLD, h_seen, from ? sw : 0U);
    if (from) {
        (void)fputs("  ", stdout);
        term_put(TC_BOLD, h_from);
    }
    printf("\n    %s", tc(TC_DIM));
    term_rep(TG_RULE, fw);
    (void)fputs("  ", stdout);
    term_rep(TG_RULE, cw);
    (void)fputs("  ", stdout);
    term_rep(TG_RULE, sw);
    if (from) {
        (void)fputs("  ", stdout);
        term_rep(TG_RULE, out_width(h_from));
    }
    printf("%s\n", tc(TC_RESET));

    for (k = 0U; k < g->n; k++) {
        rf = &files[g->idx[k]];
        (void)fputs("    ", stdout);
        out_cell(TC_RESET, rf->head, fw);
        (void)fputs("  ", stdout);
        out_cell(term_state_color(str_cstr(&rf->f->auth_cmp)),
                 cmp_text(&rf->f->auth_cmp), cw);
        (void)fputs("  ", stdout);
        if (rf->f->auth_seen > 0) {
            fmt_time(rf->f->auth_seen, 1, seen, sizeof seen);
        } else {
            (void)snprintf(seen, sizeof seen, "never");
        }
        out_cell((rf->f->auth_seen > 0) ? TC_RESET : TC_DIM, seen,
                 (rf->where[0] != '\0') ? sw : 0U);
        if (rf->where[0] != '\0') {
            printf("  %s", rf->where);
        }
        putchar('\n');
    }
}

static void print_group(const Group_t *g, const RemoteFile_t *files,
                        const History_t *hs)
{
    const PorcFile_t *f0 = files[g->idx[0]].f;
    Str_t url = STR_INIT;
    size_t k;

    (void)fputs("\n  ", stdout);
    for (k = 0U; k < g->n; k++) {
        if (k > 0U) {
            (void)fputs(", ", stdout);
        }
        term_put(TC_BOLD, files[g->idx[k]].head);
    }
    putchar('\n');
    url_show(str_cstr(&f0->authority), &url);
    (void)fputs("    authority  ", stdout);
    term_put(TC_CYAN, str_cstr(&url));
    putchar('\n');
    print_files(g, files);
    print_tree(f0);
    print_history(g, hs);
    str_free(&url);
}

static void print_anomalies(const RemoteFile_t *files, size_t n, int auth_changes)
{
    const RemoteFile_t *rf;
    size_t i;

    for (i = 0U; i < n; i++) {
        rf = &files[i];
        if (str_eq(&rf->f->auth_cmp, "unseen")) {
            out_anomaly(rf->head,
                        "%s has never seen the authority (git shared status --remote)",
                        rf->who);
        } else if (str_eq(&rf->f->auth_cmp, "ahead")) {
            out_anomaly(rf->head,
                        "%s has versions the authority does not have (git shared push)",
                        rf->who);
        } else if (str_eq(&rf->f->auth_cmp, "diverged")) {
            out_anomaly(rf->head,
                        "%s has diverged from the authority "
                        "(git shared update, then git shared push)",
                        rf->who);
        } else if (str_eq(&rf->f->auth_cmp, "missing")) {
            out_anomaly(rf->head,
                        "%s found the authority without the file "
                        "(git shared status --remote)",
                        rf->who);
        } else {
            /* same, behind (la versione nuova arriva con la ricezione) */
        }
        if (auth_changes && (rf->f->auth_changes > 0U)) {
            out_anomaly(rf->head,
                        "%s has a change of authority to accept or reject "
                        "(git shared crown)",
                        rf->who);
        }
        if (rf->f->succession.len == 0U) {
            out_anomaly(rf->head,
                        "nobody is in the line of succession: if the authority "
                        "stops answering, the file has no heir to follow");
        }
    }
}

int remote_print(const char *exe, const RemoteFile_t *files, size_t n,
                 int auth_changes)
{
    History_t *hs = xmalloc(n * sizeof *hs);
    Group_t *g;
    Str_t safe = STR_INIT;
    size_t ng = 0U;
    size_t i;
    int all_ok = 1;

    read_histories(exe, files, n, hs);
    for (i = 0U; i < n; i++) {
        all_ok = all_ok && hs[i].ok;
    }
    g = make_groups(files, hs, n, &ng);
    base_find(files, n, hs);
    out_section("REMOTE", "%u shared file%s with a creator, %u authority tree%s",
                (unsigned)n, (n == 1U) ? "" : "s", (unsigned)ng, (ng == 1U) ? "" : "s");
    if (s_base.len > 0U) {
        str_reset(&safe);
        str_add_printable(&safe, str_cstr(&s_base));
        printf("  %sURLs relative to%s %s\n", tc(TC_DIM), tc(TC_RESET), str_cstr(&safe));
    }
    for (i = 0U; i < ng; i++) {
        print_group(&g[i], files, hs);
    }
    print_anomalies(files, n, auth_changes);

    for (i = 0U; i < ng; i++) {
        str_free(&g[i].key);
        free(g[i].idx);
    }
    free(g);
    for (i = 0U; i < n; i++) {
        history_free(&hs[i]);
    }
    free(hs);
    str_free(&safe);
    str_free(&s_base);
    return all_ok;
}

/*
 * cmd_compare.c - "git shared compare" (REQ-F-039, D-143).
 *
 * Confronto tra due versioni dello stesso file, dai soli vettori (D-142):
 * la relazione (la stessa, una contiene l'altra, divergenti), quante
 * versioni ha in piu' ciascuna asse per asse, quanta storia hanno in comune
 * e fino a quale data, la parentela (storia comune su storia totale).
 *
 * Una versione si nomina come la mostra log (il nome breve), o con le
 * parole latest, authority, base. Senza versioni: base contro latest; con
 * una: quella contro latest.
 *
 * Il comando mostra e non decide: non riceve, non completa le attese, non
 * scrive nulla, non usa la rete, ed esce con 0 qualunque sia l'esito del
 * confronto. Le versioni della catena locale hanno un vettore verificato
 * (controllo all'ingresso); una versione presente nella repo ma fuori dalla
 * catena si confronta lo stesso, e il comando dice che il suo vettore non
 * e' verificato.
 */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bounds.h"
#include "chain.h"
#include "cmd.h"
#include "cmd_common.h"
#include "err.h"
#include "git.h"
#include "msg.h"
#include "receive.h"
#include "shared.h"
#include "vector.h"

/* Nome breve di una versione: le cifre da cui si parte, come git. */
#define ABBREV_MIN 7U
/* Il nome piu' corto che git accetta per un oggetto. */
#define NAME_MIN   4U

/* Una delle due versioni. */
typedef struct {
    Oid_t v;
    Vec_t vec;
    char abbrev[OID_HEX_SIZE];
    int verified; /* 1 se e' della catena locale */
} Side_t;

typedef struct {
    const Repo_t *r;
    const SharedEntry_t *e;
    GitBatch_t *b;
    const char *file;   /* il file, per i messaggi: path o id */
    Oid_t tip;          /* refs/shared/<id> */
    Oid_t auth_tip;     /* ultima versione vista sull'autorita'; len 0 */
    Oid_t base;         /* base di questo branch; len 0 se non c'e' */
    int base_read;      /* 1 se base e' gia' stata cercata */
    int base_changed;
    int porcelain;
    int eol;
} CmpCtx_t;

/* Il nome piu' corto che in questa repo indica solo v. Domande al cat-file
 * gia' aperto. Se non si trova, il nome intero. */
static void short_name(GitBatch_t *b, const Oid_t *v, char out[OID_HEX_SIZE])
{
    char hex[OID_HEX_SIZE];
    Oid_t got;
    size_t len;
    size_t n;
    int done = 0;

    oid_to_hex(v, hex);
    len = strlen(hex);
    for (n = ABBREV_MIN; (done == 0) && (n < len); n++) {
        eGitObj_t t;

        (void)memcpy(out, hex, n);
        out[n] = '\0';
        t = git_batch_query(b, out, &got);
        if (t == GIT_OBJ_ERROR) {
            n = len; /* dialogo interrotto: il nome intero */
        } else if ((t != GIT_OBJ_MISSING) && oid_eq(&got, v)) {
            done = 1;
        } else {
            /* ambiguo: una cifra in piu' */
        }
    }
    if (done == 0) {
        (void)strcpy(out, hex);
    }
}

/* La base di questo branch, cercata una volta sola. E' l'unica lettura
 * della catena del comando, la stessa di log: serve per la parola "base" e
 * per il segno "this branch"; il confronto usa solo i due vettori. */
static void read_base(CmpCtx_t *c)
{
    if (c->base_read == 0) {
        c->base_read = 1;
        if (cmd_branch_base(c->r, c->e, c->b, &c->base, &c->base_changed) != GS_OK) {
            c->base.len = 0U;
        }
    }
}

/* Versione nominata dall'utente: una parola, o un nome di sole cifre
 * esadecimali come lo mostra log. 0 con l'errore stampato. */
static int resolve(CmpCtx_t *c, const char *name, Oid_t *out)
{
    Str_t q = STR_INIT;
    size_t len = strlen(name);
    int ok = 0;

    out->len = 0U;
    if (strcmp(name, "latest") == 0) {
        *out = c->tip;
        ok = 1;
    } else if (strcmp(name, "authority") == 0) {
        if (c->auth_tip.len > 0U) {
            *out = c->auth_tip;
            ok = 1;
        } else {
            msg_error(MSG_ERR_COMPARE_NO_AUTHORITY, c->file);
        }
    } else if (strcmp(name, "base") == 0) {
        read_base(c);
        if (c->base.len > 0U) {
            *out = c->base;
            ok = 1;
        } else {
            msg_error(MSG_ERR_COMPARE_NO_BASE, c->file);
        }
    } else if ((len >= NAME_MIN) && (len <= GS_OID_HEX_MAX) &&
               (strspn(name, "0123456789abcdefABCDEF") == len)) {
        str_addf(&q, "%s^{commit}", name);
        if (git_batch_query(c->b, str_cstr(&q), out) == GIT_OBJ_COMMIT) {
            ok = 1;
        } else {
            msg_error(MSG_ERR_COMPARE_NOT_VERSION, name, c->file);
        }
    } else {
        msg_error(MSG_ERR_COMPARE_NOT_VERSION, name, c->file);
    }
    str_free(&q);
    return ok;
}

/*
 * Riempie un lato: il vettore, il nome breve, se la versione e' della
 * catena locale. tipv: il vettore di T. Una versione fuori dalla catena e'
 * dello stesso file solo se il suo primo asse e' quello di T (l'asse di chi
 * ha creato il file: lo hanno tutte le sue versioni, nello stesso posto).
 * 0 con l'errore stampato; name e' la versione come l'ha scritta l'utente.
 */
static int load(const CmpCtx_t *c, const char *name, const Vec_t *tipv, Side_t *s)
{
    int has = 0;
    int ok = 0;

    if ((vec_of(c->b, &s->v, &s->vec, &has) != GS_OK) || (has == 0) ||
        (s->vec.n == 0U)) {
        msg_error(MSG_ERR_COMPARE_NOT_VERSION, name, c->file);
    } else {
        s->verified = (chain_is_ancestor(c->b, &s->v, &c->tip) == 1);
        if ((s->verified == 0) &&
            ((tipv->n == 0U) || !oid_eq(&s->vec.v[0].axis, &tipv->v[0].axis))) {
            msg_error(MSG_ERR_COMPARE_NOT_VERSION, name, c->file);
        } else {
            short_name(c->b, &s->v, s->abbrev);
            ok = 1;
        }
    }
    return ok;
}

/* Autore dichiarato della versione che fonda l'asse (user.name di chi l'ha
 * creata: senza firme non e' verificato). out vuoto se non si legge. */
static void axis_author(GitBatch_t *b, const Oid_t *axis, Str_t *out)
{
    Str_t body = STR_INIT;
    Str_t name = STR_INIT;
    const char *p;
    const char *end;

    str_reset(out);
    if (git_batch_read(b, axis, &body) == GIT_OBJ_COMMIT) {
        /* intestazione del commit: righe "chiave valore" fino alla riga
         * vuota; "author <nome> <<email>> <data> <fuso>" */
        p = str_cstr(&body);
        while ((*p != '\0') && (*p != '\n') && (strncmp(p, "author ", 7U) != 0)) {
            p = strchr(p, '\n');
            p = (p != NULL) ? (p + 1) : "";
        }
        if (strncmp(p, "author ", 7U) == 0) {
            p += 7;
            end = strstr(p, " <");
            if ((end != NULL) && (memchr(p, '\n', (size_t)(end - p)) == NULL)) {
                str_addn(&name, p, (size_t)(end - p));
                str_add_printable(out, str_cstr(&name));
            }
        }
    }
    str_free(&name);
    str_free(&body);
}

/* Parentela: storia comune su storia totale, in percentuale. 100 solo se
 * sono uguali, 0 solo se non hanno nulla in comune. */
static unsigned kinship(unsigned long common, unsigned long total)
{
    unsigned long pct;

    if ((total == 0UL) || (common >= total)) {
        return 100U;
    }
    while (total > (ULONG_MAX / 200UL)) {
        total >>= 1;
        common >>= 1;
    }
    pct = ((200UL * common) + total) / (2UL * total); /* arrotondata */
    if ((pct == 0UL) && (common > 0UL)) {
        pct = 1UL;
    }
    if (pct >= 100UL) {
        pct = 99UL;
    }
    return (unsigned)pct;
}

/* "<nome breve> (<segni>)": i segni di log, se la versione ne ha. */
static void label(const CmpCtx_t *c, const Side_t *s, Str_t *out)
{
    Str_t marks = STR_INIT;

    if (oid_eq(&s->v, &c->tip)) {
        str_add(&marks, msg(MSG_LOG_LATEST));
    }
    if ((c->auth_tip.len > 0U) && oid_eq(&s->v, &c->auth_tip)) {
        if (marks.len > 0U) {
            str_add(&marks, ", ");
        }
        str_add(&marks, msg(MSG_LOG_AUTHORITY));
    }
    if ((c->base.len > 0U) && oid_eq(&s->v, &c->base)) {
        if (marks.len > 0U) {
            str_add(&marks, ", ");
        }
        str_add(&marks, msg((c->base_changed != 0) ? MSG_LOG_HERE_CHANGED : MSG_LOG_HERE));
    }
    str_reset(out);
    str_add(out, s->abbrev);
    if (marks.len > 0U) {
        str_addf(out, " (%s)", str_cstr(&marks));
    }
    str_free(&marks);
}

static const char *versions_word(unsigned long n)
{
    return msg((n == 1UL) ? MSG_COMPARE_VERSION : MSG_COMPARE_VERSIONS);
}

/* Le versioni che un lato ha in piu', asse per asse. */
static void print_only(const CmpCtx_t *c, const Side_t *s, const Vec_t *more,
                       unsigned long sum)
{
    char hex[OID_HEX_SIZE];
    char axis[OID_HEX_SIZE];
    Str_t author = STR_INIT;
    size_t i;

    oid_to_hex(&s->v, hex);
    if (c->porcelain != 0) {
        cmd_porc(c->eol, "only", hex, "%lu", sum);
    } else if (sum > 0UL) {
        printf(msg(MSG_COMPARE_ONLY), s->abbrev, sum, versions_word(sum));
        putchar('\n');
    } else {
        /* niente in piu': nessuna riga */
    }
    for (i = 0U; i < more->n; i++) {
        axis_author(c->b, &more->v[i].axis, &author);
        if (c->porcelain != 0) {
            oid_to_hex(&more->v[i].axis, axis);
            cmd_porc(c->eol, "axis", hex, "%s %lu %s", axis, more->v[i].n,
                     str_cstr(&author));
        } else {
            short_name(c->b, &more->v[i].axis, axis);
            if (author.len > 0U) {
                printf("      %lu  %s (%s)\n", more->v[i].n, str_cstr(&author), axis);
            } else {
                printf("      %lu  %s\n", more->v[i].n, axis);
            }
        }
    }
    str_free(&author);
}

static void print_all(const CmpCtx_t *c, const Side_t *a, const Side_t *b)
{
    static const char *const rel_porc[] = { "same", "second-contains",
                                            "first-contains", "diverged" };
    char hex_a[OID_HEX_SIZE];
    char hex_b[OID_HEX_SIZE];
    char date[32];
    Vec_t meet = VEC_INIT;
    Vec_t join = VEC_INIT;
    Vec_t more_a = VEC_INIT;
    Vec_t more_b = VEC_INIT;
    Str_t la = STR_INIT;
    Str_t lb = STR_INIT;
    eVecRel_t rel = vec_cmp(&a->vec, &b->vec);
    int forked = (rel == VEC_EQUAL) && !oid_eq(&a->v, &b->v);
    unsigned long only_a = vec_ahead(&a->vec, &b->vec, &more_a);
    unsigned long only_b = vec_ahead(&b->vec, &a->vec, &more_b);
    unsigned long common;
    unsigned long total;
    unsigned long until = 0UL;
    size_t i;

    vec_join(&meet, &a->vec);
    vec_meet(&meet, &b->vec);
    vec_join(&join, &a->vec);
    vec_join(&join, &b->vec);
    common = vec_total(&meet);
    total = vec_total(&join);
    for (i = 0U; i < meet.n; i++) {
        if (meet.v[i].at > until) {
            until = meet.v[i].at;
        }
    }
    oid_to_hex(&a->v, hex_a);
    oid_to_hex(&b->v, hex_b);

    if (c->porcelain != 0) {
        printf("# porcelain 1%c", c->eol);
        printf("# id %s%c", c->e->id, c->eol);
        printf("# path %s%c", c->e->in_gitshared ? str_cstr(&c->e->path) : "", c->eol);
        cmd_porc(c->eol, "version", hex_a, "%s",
                 (a->verified != 0) ? "verified" : "unverified");
        cmd_porc(c->eol, "version", hex_b, "%s",
                 (b->verified != 0) ? "verified" : "unverified");
        cmd_porc(c->eol, "relation", NULL, "%s",
                 (forked != 0) ? "forked" : rel_porc[rel]);
        cmd_porc(c->eol, "common", NULL, "%lu %lu", common, until);
        cmd_porc(c->eol, "total", NULL, "%lu", total);
        cmd_porc(c->eol, "kinship", NULL, "%u", kinship(common, total));
    } else {
        label(c, a, &la);
        label(c, b, &lb);
        printf(msg(MSG_COMPARE_HEAD), c->file, str_cstr(&la), str_cstr(&lb));
        putchar('\n');
        if (forked != 0) {
            puts(msg(MSG_COMPARE_FORKED));
        } else if (rel == VEC_EQUAL) {
            puts(msg(MSG_COMPARE_SAME));
        } else if (rel == VEC_DIVERGED) {
            puts(msg(MSG_COMPARE_DIVERGED));
        } else {
            printf(msg(MSG_COMPARE_CONTAINS), (rel == VEC_AFTER) ? a->abbrev : b->abbrev,
                   (rel == VEC_AFTER) ? b->abbrev : a->abbrev);
            putchar('\n');
        }
        printf(msg(MSG_COMPARE_COMMON), common, versions_word(common),
               cmd_local_date(until, date, sizeof date));
        putchar('\n');
    }
    print_only(c, a, &more_a, only_a);
    if (!oid_eq(&a->v, &b->v)) {
        print_only(c, b, &more_b, only_b);
    }
    if (c->porcelain == 0) {
        printf(msg(MSG_COMPARE_KINSHIP), kinship(common, total));
        putchar('\n');
        if (a->verified == 0) {
            printf(msg(MSG_COMPARE_UNVERIFIED), a->abbrev);
            putchar('\n');
        }
        if ((b->verified == 0) && !oid_eq(&a->v, &b->v)) {
            printf(msg(MSG_COMPARE_UNVERIFIED), b->abbrev);
            putchar('\n');
        }
    }
    vec_free(&meet);
    vec_free(&join);
    vec_free(&more_a);
    vec_free(&more_b);
    str_free(&la);
    str_free(&lb);
}

int cmd_compare(int argc, char **argv)
{
    Repo_t repo = REPO_INIT;
    GitBatch_t batch;
    Received_t rv = RECEIVED_INIT;
    CmpCtx_t c;
    Side_t a = { { 0U, { 0U } }, VEC_INIT, "", 0 };
    Side_t b = { { 0U, { 0U } }, VEC_INIT, "", 0 };
    Vec_t tipv = VEC_INIT;
    Str_t ref = STR_INIT;
    const char *pos[3] = { NULL, NULL, NULL };
    const char *file = NULL;
    const char *name_a = "base";
    const char *name_b = "latest";
    size_t npos = 0U;
    size_t first = 0U;
    int batch_open = 0;
    int end_opts = 0;
    int i;
    int rc = GS_EXIT_USAGE;
    eGsErr_t err;

    c.porcelain = 0;
    c.eol = '\n';
    for (i = 1; i < argc; i++) {
        if ((end_opts == 0) && (strcmp(argv[i], "--") == 0)) {
            end_opts = 1;
        } else if ((end_opts == 0) && ((strcmp(argv[i], "--porcelain") == 0) ||
                                       (strcmp(argv[i], "--porcelain=1") == 0))) {
            c.porcelain = 1;
        } else if ((end_opts == 0) && (strcmp(argv[i], "-z") == 0)) {
            c.porcelain = 1;
            c.eol = '\0';
        } else if ((end_opts == 0) && (argv[i][0] == '-') && (argv[i][1] != '\0')) {
            msg_error(MSG_ERR_UNKNOWN_OPT, argv[i]);
            goto usage;
        } else if (npos < 3U) {
            pos[npos++] = argv[i];
        } else {
            msg_error(MSG_ERR_TOO_MANY_ARGS);
            goto usage;
        }
    }

    rc = GS_EXIT_FATAL;
    err = repo_open(&repo);
    if (err != GS_OK) {
        msg_fatal((err == GS_ERR_NOT_REPO)  ? MSG_ERR_NOT_REPO
                  : (err == GS_ERR_FORMAT) ? cmd_gitshared_unreadable(&repo)
                                           : MSG_ERR_PROC,
                  "git");
        goto exit;
    }
    if (git_batch_open(&batch) != GS_OK) {
        msg_fatal(MSG_ERR_PROC, "git cat-file");
        goto exit;
    }
    batch_open = 1;
    rc = GS_EXIT_ERROR;

    /* Il primo argomento e' il file se indica un file shared; con tre
     * argomenti deve esserlo. Gli altri sono le versioni. */
    if ((npos > 0U) && ((npos == 3U) || (cmd_find_file(&repo, pos[0]) != NULL))) {
        file = pos[0];
        first = 1U;
    }
    c.e = cmd_pick_file(&repo, file, "compare");
    if (c.e == NULL) {
        goto exit;
    }
    if ((npos - first) == 2U) {
        name_a = pos[first];
        name_b = pos[first + 1U];
    } else if ((npos - first) == 1U) {
        name_a = pos[first];
    } else {
        /* base contro latest */
    }
    c.r = &repo;
    c.b = &batch;
    c.file = c.e->in_gitshared ? str_cstr(&c.e->path) : c.e->id;
    c.base.len = 0U;
    c.base_read = 0;
    c.base_changed = 0;
    chain_ref(&ref, c.e->id);
    if (git_batch_query(&batch, str_cstr(&ref), &c.tip) != GIT_OBJ_COMMIT) {
        msg_error(MSG_ERR_LOG_NO_CHAIN, c.file);
        goto exit;
    }
    /* L'ultima versione vista sull'autorita', con la regola di status:
     * receive_peek guarda soltanto, non scrive nulla (D-123). */
    if ((c.e->pending == SHARED_PENDING_NONE) &&
        (receive_peek(&repo, c.e, &batch, &rv) != GS_OK)) {
        /* nessuna versione vista: lo dice resolve, se serve */
    }
    c.auth_tip = rv.auth_tip;
    /* T e' la punta della catena locale: verificata per induzione */
    vec_trust(&c.tip);
    if (vec_of(&batch, &c.tip, &tipv, NULL) != GS_OK) {
        tipv.n = 0U;
    }
    if (!resolve(&c, name_a, &a.v) || !resolve(&c, name_b, &b.v) ||
        !load(&c, name_a, &tipv, &a) || !load(&c, name_b, &tipv, &b)) {
        goto exit;
    }
    read_base(&c); /* per il segno "this branch", come log */
    print_all(&c, &a, &b);
    rc = GS_EXIT_OK;
    goto exit;

usage:
    fputs(msg(MSG_USAGE_COMPARE), stderr);
    rc = GS_EXIT_USAGE;

exit:
    if (batch_open != 0) {
        git_batch_close(&batch);
    }
    vec_free(&a.vec);
    vec_free(&b.vec);
    vec_free(&tipv);
    received_free(&rv);
    repo_close(&repo);
    str_free(&ref);
    return rc;
}

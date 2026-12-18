/*
 * porc.c - lettura di status --porcelain -z (porc.h).
 */
#include "porc.h"

#include <stdlib.h>
#include <string.h>

#include "mem.h"

/* Un record "<tipo> <id> <resto>": i tre pezzi, senza copiarli. */
typedef struct {
    const char *kw;
    size_t kw_len;
    const char *id;
    size_t id_len;
    const char *rest; /* terminato da '\0' (il NUL del record) */
} Rec_t;

static void split_rec(const char *rec, Rec_t *r)
{
    const char *sp = strchr(rec, ' ');

    r->kw = rec;
    r->kw_len = (sp != NULL) ? (size_t)(sp - rec) : strlen(rec);
    r->id = (sp != NULL) ? (sp + 1) : (rec + r->kw_len);
    sp = strchr(r->id, ' ');
    r->id_len = (sp != NULL) ? (size_t)(sp - r->id) : strlen(r->id);
    r->rest = (sp != NULL) ? (sp + 1) : (r->id + r->id_len);
}

static int kw_is(const Rec_t *r, const char *kw)
{
    return (strlen(kw) == r->kw_len) && (memcmp(r->kw, kw, r->kw_len) == 0);
}

static void file_init(PorcFile_t *f, const char *id, size_t id_len)
{
    size_t n = (id_len <= PORC_ID_LEN) ? id_len : PORC_ID_LEN;

    memset(f, 0, sizeof *f);
    memcpy(f->id, id, n);
    f->id[n] = '\0';
    str_init(&f->state);
    str_init(&f->path);
    str_init(&f->name);
    str_init(&f->peer_state);
    str_init(&f->peer_path);
    str_init(&f->announced);
    str_init(&f->strangers);
    str_init(&f->to_merge);
    str_init(&f->pending_on);
    str_init(&f->creator);
    str_init(&f->authority);
    str_init(&f->auth_cmp);
    str_init(&f->succession);
    str_init(&f->sovereigns);
    str_init(&f->desc_heir);
    str_init(&f->desc_parent);
    str_init(&f->mutex_holder);
    str_init(&f->mutex_queue);
    str_init(&f->mutex_asked);
}

static void file_free(PorcFile_t *f)
{
    str_free(&f->creator);
    str_free(&f->authority);
    str_free(&f->auth_cmp);
    str_free(&f->succession);
    str_free(&f->sovereigns);
    str_free(&f->desc_heir);
    str_free(&f->desc_parent);
    str_free(&f->state);
    str_free(&f->path);
    str_free(&f->name);
    str_free(&f->peer_state);
    str_free(&f->peer_path);
    str_free(&f->announced);
    str_free(&f->strangers);
    str_free(&f->to_merge);
    str_free(&f->pending_on);
    str_free(&f->mutex_holder);
    str_free(&f->mutex_queue);
    str_free(&f->mutex_asked);
    mv_free(&f->vec);
}

/* Il file con quell'ID; con create = 1 lo aggiunge se manca. */
static PorcFile_t *file_get(PorcRepo_t *r, const char *id, size_t id_len,
                            int create)
{
    PorcFile_t *f = NULL;
    size_t i;

    for (i = 0U; (i < r->n) && (f == NULL); i++) {
        if ((strlen(r->files[i].id) == id_len) &&
            (memcmp(r->files[i].id, id, id_len) == 0)) {
            f = &r->files[i];
        }
    }
    if ((f == NULL) && (create != 0)) {
        r->files = xrealloc(r->files, (r->n + 1U) * sizeof *r->files);
        f = &r->files[r->n];
        r->n++;
        file_init(f, id, id_len);
    }
    return f;
}

/* 1 se s e' un numero in cifre decimali, non vuoto. */
static int all_digits(const Str_t *s)
{
    size_t i;
    int ok = (s->len > 0U);

    for (i = 0U; ok && (i < s->len); i++) {
        ok = (s->buf[i] >= '0') && (s->buf[i] <= '9');
    }
    return ok;
}

/* Primo campo di s (fino allo spazio) in out; ritorna il resto. */
static const char *first_field(const char *s, Str_t *out)
{
    const char *sp = strchr(s, ' ');
    size_t n = (sp != NULL) ? (size_t)(sp - s) : strlen(s);

    str_reset(out);
    str_addn(out, s, n);
    return (sp != NULL) ? (sp + 1) : (s + n);
}

static void parse_file_line(PorcFile_t *f, const char *rest)
{
    Str_t mode = STR_INIT;

    rest = first_field(rest, &f->state);
    rest = first_field(rest, &mode);
    f->suspended = str_eq(&mode, "suspended");
    str_reset(&f->path);
    str_add(&f->path, rest);
    str_free(&mode);
}

static void parse_rec(PorcRepo_t *r, const char *rec)
{
    Rec_t x;
    PorcFile_t *f;
    Str_t field = STR_INIT;
    const char *rest;

    if (strncmp(rec, "# repo ", 7U) == 0) {
        str_reset(&r->top);
        str_add(&r->top, rec + 7);
        goto exit;
    }
    if (strncmp(rec, "# branch ", 9U) == 0) {
        str_reset(&r->branch);
        str_add(&r->branch, rec + 9);
        goto exit;
    }
    if (strcmp(rec, "# detached") == 0) {
        r->detached = 1;
        goto exit;
    }
    if (strncmp(rec, "# mutex-dir ", 12U) == 0) {
        str_reset(&r->mutex_dir);
        str_add(&r->mutex_dir, rec + 12);
        goto exit;
    }
    if (rec[0] == '#') {
        goto exit; /* altre intestazioni: non servono */
    }
    split_rec(rec, &x);
    if (x.id_len == 0U) {
        goto exit;
    }
    /* La riga file viene per prima (patto D-119); le altre la seguono. */
    f = file_get(r, x.id, x.id_len, kw_is(&x, "file") || kw_is(&x, "invalid"));
    if (f == NULL) {
        goto exit;
    }
    if (kw_is(&x, "file")) {
        parse_file_line(f, x.rest);
    } else if (kw_is(&x, "invalid")) {
        f->invalid = 1;
        str_reset(&f->name);
        str_add(&f->name, x.rest);
    } else if (kw_is(&x, "name")) {
        str_reset(&f->name);
        str_add(&f->name, x.rest);
    } else if (kw_is(&x, "tip")) {
        rest = first_field(x.rest, &field);
        if ((field.len <= PORC_OID_MAX) && (strlen(rest) <= PORC_OID_MAX)) {
            memcpy(f->tip, str_cstr(&field), field.len + 1U);
            memcpy(f->tip_blob, rest, strlen(rest) + 1U);
        }
    } else if (kw_is(&x, "head")) {
        if (strlen(x.rest) <= PORC_OID_MAX) {
            memcpy(f->head, x.rest, strlen(x.rest) + 1U);
        }
    } else if (kw_is(&x, "birth")) {
        if (strlen(x.rest) <= PORC_OID_MAX) {
            memcpy(f->birth, x.rest, strlen(x.rest) + 1U);
        }
    } else if (kw_is(&x, "peer")) {
        rest = first_field(x.rest, &field);
        str_addz(&f->peer_state, str_cstr(&field));
        str_addz(&f->peer_path, rest);
    } else if (kw_is(&x, "announced")) {
        str_addz(&f->announced, x.rest);
    } else if (kw_is(&x, "stranger")) {
        str_addz(&f->strangers, x.rest);
    } else if (kw_is(&x, "to-merge")) {
        str_addz(&f->to_merge, x.rest);
    } else if (kw_is(&x, "pending-on")) {
        str_addz(&f->pending_on, x.rest);
    } else if (kw_is(&x, "chain-missing")) {
        f->chain_missing = 1;
    } else if (kw_is(&x, "auth-change")) {
        f->auth_changes++;
    } else if (kw_is(&x, "creator")) {
        str_reset(&f->creator);
        str_add(&f->creator, x.rest);
    } else if (kw_is(&x, "authority")) {
        /* <confronto> <visto> <url> */
        rest = first_field(x.rest, &f->auth_cmp);
        rest = first_field(rest, &field);
        f->auth_seen = strtoll(str_cstr(&field), NULL, 10);
        str_reset(&f->authority);
        str_add(&f->authority, rest);
    } else if (kw_is(&x, "heir") || kw_is(&x, "sovereign") ||
               kw_is(&x, "descent") || kw_is(&x, "descent-parent")) {
        /* <n> <url>: le righe arrivano in ordine di n */
        rest = first_field(x.rest, &field);
        str_addz(kw_is(&x, "heir")        ? &f->succession
                 : kw_is(&x, "sovereign") ? &f->sovereigns
                 : kw_is(&x, "descent")   ? &f->desc_heir
                                          : &f->desc_parent,
                 rest);
    } else if (kw_is(&x, "mutex")) {
        /* <da quando> <scadenza> <repo> (D-147); fuori forma si scarta */
        Str_t exp = STR_INIT;

        rest = first_field(x.rest, &field);
        rest = first_field(rest, &exp);
        if (all_digits(&field) && all_digits(&exp) && (rest[0] != '\0')) {
            f->mutex_since = strtoul(str_cstr(&field), NULL, 10);
            f->mutex_expires = strtoul(str_cstr(&exp), NULL, 10);
            str_reset(&f->mutex_holder);
            str_add(&f->mutex_holder, rest);
        }
        str_free(&exp);
    } else if (kw_is(&x, "mutex-queue")) {
        /* <ora della richiesta> <repo>, nell'ordine della coda */
        rest = first_field(x.rest, &field);
        if (all_digits(&field) && (rest[0] != '\0')) {
            str_addz(&f->mutex_asked, str_cstr(&field));
            str_addz(&f->mutex_queue, rest);
        }
    } else if (kw_is(&x, "vector")) {
        /* <asse> <contatore> <data> <autore>: nell'ordine del vettore */
        Str_t axis = STR_INIT;
        Str_t n = STR_INIT;

        rest = first_field(x.rest, &axis);
        rest = first_field(rest, &n);
        rest = first_field(rest, &field);
        (void)mv_add(&f->vec, str_cstr(&axis), strtoul(str_cstr(&n), NULL, 10),
                     strtoul(str_cstr(&field), NULL, 10), rest);
        str_free(&axis);
        str_free(&n);
    } else {
        /* riga che la mappa non usa, o sconosciuta: si ignora */
    }

exit:
    str_free(&field);
}

int porc_parse(const char *buf, size_t len, PorcRepo_t *r)
{
    static const char head[] = "# porcelain 1";
    const char *p = buf;
    const char *end = buf + len;
    const char *nul;
    Str_t rec = STR_INIT;
    int ok = 0;

    while (p < end) {
        nul = memchr(p, '\0', (size_t)(end - p));
        str_reset(&rec);
        str_addn(&rec, p, (nul != NULL) ? (size_t)(nul - p) : (size_t)(end - p));
        if (ok == 0) {
            ok = str_eq(&rec, head);
            if (ok == 0) {
                break; /* la prima riga dice il formato */
            }
        } else {
            parse_rec(r, str_cstr(&rec));
        }
        p = (nul != NULL) ? (nul + 1) : end;
    }
    str_free(&rec);
    return ok && (r->top.len > 0U);
}

void porc_free(PorcRepo_t *r)
{
    size_t i;

    for (i = 0U; i < r->n; i++) {
        file_free(&r->files[i]);
    }
    free(r->files);
    r->files = NULL;
    r->n = 0U;
    str_free(&r->top);
    str_free(&r->branch);
    str_free(&r->mutex_dir);
}

const PorcFile_t *porc_find(const PorcRepo_t *r, const char *id)
{
    const PorcFile_t *f = NULL;
    size_t i;

    for (i = 0U; (i < r->n) && (f == NULL); i++) {
        if (strcmp(r->files[i].id, id) == 0) {
            f = &r->files[i];
        }
    }
    return f;
}

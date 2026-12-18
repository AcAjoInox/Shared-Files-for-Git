/*
 * gfile.c - il file del gruppo (gfile.h).
 */
#include "gfile.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"
#include "path.h"
#include "sha.h"

static const char s_magic[] = "# git-shared group ";
static const char s_header[] = "# git-shared group 1";

#define SHA1_HEX 40U

void gfile_free(GFile_t *g)
{
    size_t i;

    for (i = 0U; i < g->n; i++) {
        str_free(&g->v[i].path);
    }
    free(g->v);
    g->v = NULL;
    g->n = 0U;
    str_free(&g->label);
    str_free(&g->note);
    g->check[0] = '\0';
    g->check_ok = 0;
}

int gfile_is_group(const char *text)
{
    return strncmp(text, s_magic, sizeof s_magic - 1U) == 0;
}

int gfile_named(const char *name)
{
    static const char ext[] = ".group";
    size_t len = strlen(name);
    size_t n = sizeof ext - 1U;
    char before;

    if (len <= n) {
        return 0;
    }
    before = name[len - n - 1U];
    return (strcmp(name + len - n, ext) == 0) && (before != '/') && (before != '\\');
}

/* 1 se s sono n cifre esadecimali minuscole, e basta. */
static int is_hex(const char *s, size_t n)
{
    return (strlen(s) == n) && (strspn(s, "0123456789abcdef") == n);
}

static int is_oid(const char *s)
{
    return is_hex(s, SHA1_HEX) || is_hex(s, PORC_OID_MAX);
}

int gfile_path_ok(const char *path)
{
    const unsigned char *c;
    int ok = (path[0] != '\0') && (strlen(path) <= GFILE_PATH_MAX) &&
             !path_is_absolute(path) && path_is_plain(path);

    for (c = (const unsigned char *)path; ok && (*c != 0U); c++) {
        ok = (*c >= 0x20U) && (*c != 0x7FU) && (*c != (unsigned char)'\\') &&
             (*c != (unsigned char)':');
    }
    return ok;
}

GMember_t *gfile_find(const GFile_t *g, const char *id)
{
    GMember_t *m = NULL;
    size_t i;

    for (i = 0U; (i < g->n) && (m == NULL); i++) {
        if (strcmp(g->v[i].id, id) == 0) {
            m = &g->v[i];
        }
    }
    return m;
}

/* Mette il membro all'indice at; i campi sono gia' della misura giusta. */
static void insert_at(GFile_t *g, size_t at, const char *id, const char *birth,
                      const char *version, const char *blob, const char *path)
{
    GMember_t *m;

    g->v = xrealloc(g->v, (g->n + 1U) * sizeof *g->v);
    memmove(&g->v[at + 1U], &g->v[at], (g->n - at) * sizeof *g->v);
    g->n++;
    m = &g->v[at];
    (void)snprintf(m->id, sizeof m->id, "%s", id);
    (void)snprintf(m->birth, sizeof m->birth, "%s", birth);
    (void)snprintf(m->version, sizeof m->version, "%s", version);
    (void)snprintf(m->blob, sizeof m->blob, "%s", blob);
    str_init(&m->path);
    str_add(&m->path, path);
}

int gfile_add(GFile_t *g, const char *id, const char *birth, const char *version,
              const char *blob, const char *path)
{
    size_t at = 0U;
    int ok;

    while ((at < g->n) && (strcmp(g->v[at].id, id) < 0)) {
        at++;
    }
    ok = (at == g->n) || (strcmp(g->v[at].id, id) != 0);
    if (ok) {
        insert_at(g, at, id, birth, version, blob, path);
    }
    return ok;
}

void gfile_birth_of(const char *birth, const char *version,
                    char out[PORC_OID_MAX + 1U])
{
    size_t n = strlen(version);

    if ((birth != NULL) && (strlen(birth) == n)) {
        (void)strcpy(out, birth);
    } else {
        memset(out, '0', n);
        out[n] = '\0';
    }
}

int gfile_birth_known(const GMember_t *m)
{
    return strspn(m->birth, "0") != strlen(m->birth);
}

void gfile_remove(GFile_t *g, const char *id)
{
    size_t at = 0U;

    while ((at < g->n) && (strcmp(g->v[at].id, id) != 0)) {
        at++;
    }
    if (at < g->n) {
        str_free(&g->v[at].path);
        memmove(&g->v[at], &g->v[at + 1U], (g->n - at - 1U) * sizeof g->v[0]);
        g->n--;
    }
}

/* Le righe member, come nel file. */
static void member_lines(const GFile_t *g, Str_t *out)
{
    size_t i;

    str_reset(out);
    for (i = 0U; i < g->n; i++) {
        str_addf(out, "member %s %s %s %s %s\n", g->v[i].id, g->v[i].birth,
                 g->v[i].version, g->v[i].blob, str_cstr(&g->v[i].path));
    }
}

/* Il check delle righe member, con l'algoritmo degli oid delle versioni. */
static void compute_check(const GFile_t *g, char out[PORC_OID_MAX + 1U])
{
    static const char digits[] = "0123456789abcdef";
    uint8_t raw[SHA256_LEN];
    Str_t lines = STR_INIT;
    char head[40];
    Sha_t sha;
    size_t i;
    unsigned len = SHA1_LEN;

    if ((g->n > 0U) && (strlen(g->v[0].version) != SHA1_HEX)) {
        len = SHA256_LEN;
    }
    member_lines(g, &lines);
    (void)snprintf(head, sizeof head, "blob %zu", lines.len);
    sha_init(&sha, len);
    sha_update(&sha, head, strlen(head) + 1U); /* anche il '\0' */
    sha_update(&sha, str_cstr(&lines), lines.len);
    sha_final(&sha, raw);
    for (i = 0U; i < len; i++) {
        out[2U * i] = digits[raw[i] >> 4];
        out[(2U * i) + 1U] = digits[raw[i] & 0x0FU];
    }
    out[2U * (size_t)len] = '\0';
    str_free(&lines);
}

void gfile_format(GFile_t *g, Str_t *out)
{
    Str_t lines = STR_INIT;

    compute_check(g, g->check);
    g->check_ok = 1;
    member_lines(g, &lines);
    str_reset(out);
    str_addf(out, "%s\ncheck %s\n", s_header, g->check);
    if (g->label.len > 0U) {
        str_addf(out, "label %s\n", str_cstr(&g->label));
    }
    if (g->note.len > 0U) {
        str_addf(out, "note %s\n", str_cstr(&g->note));
    }
    str_addn(out, str_cstr(&lines), lines.len);
    str_free(&lines);
}

/* Il resto della riga se comincia con la parola (spazio compreso), o NULL. */
static const char *after(const char *line, const char *word)
{
    size_t n = strlen(word);

    return (strncmp(line, word, n) == 0) ? (line + n) : NULL;
}

/* Copia in out il campo fino allo spazio, se entra in size, e ritorna
 * l'inizio del campo dopo; NULL se non c'e' lo spazio o non entra. */
static const char *take(const char *p, char *out, size_t size)
{
    const char *sp = strchr(p, ' ');
    size_t n = (sp != NULL) ? (size_t)(sp - p) : 0U;

    if ((sp == NULL) || (n >= size)) {
        return NULL;
    }
    memcpy(out, p, n);
    out[n] = '\0';
    return sp + 1;
}

/* Una riga member (senza la parola). NULL se va bene, altrimenti il motivo. */
static const char *parse_member(GFile_t *g, const char *p)
{
    char id[PORC_ID_LEN + 1U];
    char birth[PORC_OID_MAX + 1U];
    char version[PORC_OID_MAX + 1U];
    char blob[PORC_OID_MAX + 1U];
    size_t i;

    p = take(p, id, sizeof id);
    p = (p != NULL) ? take(p, birth, sizeof birth) : NULL;
    p = (p != NULL) ? take(p, version, sizeof version) : NULL;
    p = (p != NULL) ? take(p, blob, sizeof blob) : NULL;
    if ((p == NULL) || !is_hex(id, PORC_ID_LEN) || !is_oid(version) ||
        !is_oid(blob) || (strlen(version) != strlen(blob)) ||
        (strlen(birth) != strlen(version)) || !is_oid(birth) ||
        ((g->n > 0U) && (strlen(version) != strlen(g->v[0].version)))) {
        return "malformed member";
    }
    if (!gfile_path_ok(p)) {
        return "path not allowed";
    }
    if (g->n >= GFILE_MEMBERS_MAX) {
        return "too many members";
    }
    if ((g->n > 0U) && (strcmp(g->v[g->n - 1U].id, id) >= 0)) {
        return "members not in order, or the same one twice";
    }
    for (i = 0U; i < g->n; i++) {
        /* anche solo per maiuscole: su Windows e' lo stesso file */
        if (path_eq_nocase(str_cstr(&g->v[i].path), p)) {
            return "two members with the same path";
        }
    }
    insert_at(g, g->n, id, birth, version, blob, p);
    return NULL;
}

int gfile_parse(const Str_t *text, GFile_t *g, Str_t *why)
{
    /* L'ordine delle righe e' fisso: ogni riga dice a che punto si e'. */
    enum { AT_HEADER = 0, AT_CHECK, AT_LABEL, AT_NOTE, AT_MEMBER } at = AT_HEADER;
    char want[PORC_OID_MAX + 1U];
    Str_t line = STR_INIT;
    const char *p = str_cstr(text);
    const char *end = p + text->len;
    const char *nl;
    const char *rest;
    const char *bad = NULL;
    unsigned long lineno = 0UL;

    gfile_free(g);
    str_reset(why);
    while ((p < end) && (bad == NULL)) {
        nl = memchr(p, '\n', (size_t)(end - p));
        str_reset(&line);
        str_addn(&line, p, (size_t)(((nl != NULL) ? nl : end) - p));
        p = (nl != NULL) ? (nl + 1) : end;
        lineno++;
        /* CRLF: nel working tree di chi ha core.autocrlf=true */
        if ((line.len > 0U) && (line.buf[line.len - 1U] == '\r')) {
            str_setlen(&line, line.len - 1U);
        }
        if (strlen(str_cstr(&line)) != line.len) {
            bad = "a NUL byte";
        } else if (at == AT_HEADER) {
            if (str_eq(&line, s_header)) {
                at = AT_CHECK;
            } else if (gfile_is_group(str_cstr(&line))) {
                bad = "format of a newer git shared";
            } else {
                bad = "not a group file";
            }
        } else if (at == AT_CHECK) {
            rest = after(str_cstr(&line), "check ");
            if ((rest != NULL) && is_oid(rest)) {
                (void)snprintf(g->check, sizeof g->check, "%s", rest);
                at = AT_LABEL;
            } else {
                bad = "check expected";
            }
        } else if ((at == AT_LABEL) &&
                   ((rest = after(str_cstr(&line), "label ")) != NULL)) {
            if ((rest[0] == '\0') || (strlen(rest) > GFILE_TEXT_MAX)) {
                bad = "malformed label";
            }
            str_add(&g->label, rest);
            at = AT_NOTE;
        } else if ((at <= AT_NOTE) &&
                   ((rest = after(str_cstr(&line), "note ")) != NULL)) {
            if ((rest[0] == '\0') || (strlen(rest) > GFILE_TEXT_MAX)) {
                bad = "malformed note";
            }
            str_add(&g->note, rest);
            at = AT_MEMBER;
        } else if ((rest = after(str_cstr(&line), "member ")) != NULL) {
            at = AT_MEMBER;
            bad = parse_member(g, rest);
        } else if (after(str_cstr(&line), "<<<<<<<") != NULL) {
            bad = "merge conflict";
        } else {
            bad = "unexpected line";
        }
    }
    if ((bad == NULL) && (g->n == 0U)) {
        bad = "no members";
        lineno++;
    }
    if (bad != NULL) {
        str_addf(why, "line %lu: %s", lineno, bad);
        gfile_free(g);
    } else {
        compute_check(g, want);
        g->check_ok = (strcmp(want, g->check) == 0);
    }
    str_free(&line);
    return bad == NULL;
}

int gfile_same_members(const GFile_t *a, const GFile_t *b)
{
    Str_t la = STR_INIT;
    Str_t lb = STR_INIT;
    int same;

    member_lines(a, &la);
    member_lines(b, &lb);
    same = str_eq(&la, str_cstr(&lb));
    str_free(&la);
    str_free(&lb);
    return same;
}

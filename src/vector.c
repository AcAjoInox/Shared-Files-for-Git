/*
 * vector.c - il vettore di una versione (D-142, REQ-F-038).
 */
#include "vector.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bounds.h"
#include "mem.h"
#include "fastpeer.h"
#include "proc.h"
#include "sha.h"
#include "sys.h"

/* Riga piu' lunga: nome (un oid), contatore e data di 10 cifre, due spazi
 * e il fine riga. La dimensione del blob si controlla prima di leggerlo. */
#define VEC_DIGITS   10U
#define VEC_LINE_MAX ((unsigned long)GS_OID_HEX_MAX + (2UL * VEC_DIGITS) + 3UL)
#define VEC_BLOB_MAX ((unsigned long)GS_AXIS_MAX * VEC_LINE_MAX)
#define VEC_NUM_MAX  0xFFFFFFFFUL /* contatore e data stanno in 32 bit */

/* Cartella delle memorie degli assi, dentro .git. */
#define VEC_DIR "shared-axis"

static Str_t s_git_dir = STR_INIT;

/* L'ultima versione creata da questo processo, finche' non entra nella
 * catena (vec_landed). */
static struct {
    int valid;
    char id[GS_ID_HEX_LEN + 1U];
    Oid_t axis;      /* len 0: l'asse nasce con la versione */
    unsigned long n;
    Oid_t version;   /* len 0 finche' vec_created non la dice */
} s_pending;

void vec_free(Vec_t *v)
{
    free(v->v);
    v->v = NULL;
    v->n = 0U;
    v->cap = 0U;
}

void vec_set_git_dir(const char *git_dir)
{
    str_reset(&s_git_dir);
    str_add(&s_git_dir, git_dir);
}

static VecAxis_t *vec_add(Vec_t *v, const Oid_t *axis, unsigned long n,
                          unsigned long at)
{
    if (v->n == v->cap) {
        v->cap = (v->cap == 0U) ? 8U : (2U * v->cap);
        v->v = xrealloc(v->v, v->cap * sizeof *v->v);
    }
    v->v[v->n].axis = *axis;
    v->v[v->n].n = n;
    v->v[v->n].at = at;
    v->n++;
    return &v->v[v->n - 1U];
}

static VecAxis_t *vec_find(const Vec_t *v, const Oid_t *axis)
{
    size_t i;

    for (i = 0U; i < v->n; i++) {
        if (oid_eq(&v->v[i].axis, axis)) {
            return &v->v[i];
        }
    }
    return NULL;
}

unsigned long vec_get(const Vec_t *v, const Oid_t *axis)
{
    const VecAxis_t *a = vec_find(v, axis);

    return (a != NULL) ? a->n : 0UL;
}

/*
 * Numero decimale in p[0..len): sole cifre, senza zeri in testa (lo zero
 * e' "0"), al piu' VEC_NUM_MAX. 1 se vale.
 */
static int parse_num(const char *p, size_t len, unsigned long *out)
{
    unsigned long v = 0UL;
    size_t i;

    if ((len == 0U) || (len > VEC_DIGITS) || ((len > 1U) && (p[0] == '0'))) {
        return 0;
    }
    for (i = 0U; i < len; i++) {
        const unsigned long d = (unsigned long)(p[i] - '0');

        if ((p[i] < '0') || (p[i] > '9') || (v > ((VEC_NUM_MAX - d) / 10UL))) {
            return 0;
        }
        v = (v * 10UL) + d;
    }
    *out = v;
    return 1;
}

/* Una riga "<asse> <contatore> <data>", senza il fine riga. 1 se vale. */
static int parse_line(const char *p, size_t len, const Oid_t *self, Vec_t *out,
                      int *magic)
{
    static const size_t magic_len = sizeof VEC_MAGIC - 1U;
    const char *s1 = memchr(p, ' ', len);
    const char *s2;
    size_t name_len;
    size_t rest;
    Oid_t axis;
    unsigned long n;
    unsigned long at;
    int is_magic;

    if (s1 == NULL) {
        return 0;
    }
    name_len = (size_t)(s1 - p);
    rest = len - name_len - 1U;
    s2 = memchr(s1 + 1, ' ', rest);
    if ((s2 == NULL) ||
        !parse_num(s1 + 1, (size_t)(s2 - (s1 + 1)), &n) ||
        !parse_num(s2 + 1, rest - (size_t)(s2 - s1), &at) || (n == 0UL)) {
        return 0;
    }
    is_magic = (name_len == magic_len) && (memcmp(p, VEC_MAGIC, magic_len) == 0);
    if (is_magic) {
        /* una sola volta, con il contatore 1, e serve la versione */
        if ((*magic != 0) || (n != 1UL) || (self == NULL) || (self->len == 0U)) {
            return 0;
        }
        *magic = 1;
        axis = *self;
    } else if (!oid_from_hex(&axis, p, name_len)) {
        return 0;
    } else {
        /* un oid in minuscole: una forma sola per ogni asse */
        size_t i;

        for (i = 0U; i < name_len; i++) {
            if ((p[i] >= 'A') && (p[i] <= 'F')) {
                return 0;
            }
        }
    }
    if ((out->n >= GS_AXIS_MAX) || (vec_find(out, &axis) != NULL)) {
        return 0;
    }
    (void)vec_add(out, &axis, n, at);
    return 1;
}

eGsErr_t vec_parse(const char *text, size_t len, const Oid_t *self, Vec_t *out)
{
    size_t pos = 0U;
    int magic = 0;
    int ok = (len > 0U) && (text[len - 1U] == '\n');

    out->n = 0U;
    while (ok && (pos < len)) {
        const char *eol = memchr(text + pos, '\n', len - pos);
        const size_t n = (size_t)(eol - (text + pos)); /* c'e': il testo finisce
                                                        * con un fine riga */

        ok = parse_line(text + pos, n, self, out, &magic);
        pos += n + 1U;
    }
    if (!ok) {
        out->n = 0U;
        return GS_ERR_FORMAT;
    }
    return GS_OK;
}

eGsErr_t vec_of(GitBatch_t *b, const Oid_t *v, Vec_t *out, int *has)
{
    char hex[OID_HEX_SIZE];
    Str_t name = STR_INIT;
    Str_t text = STR_INIT;
    Oid_t blob;
    eGitObj_t type;
    eGsErr_t err = GS_OK;

    out->n = 0U;
    if (has != NULL) {
        *has = 0;
    }
    oid_to_hex(v, hex);
    str_addf(&name, "%s:%s", hex, VEC_NAME);
    type = git_batch_query(b, str_cstr(&name), &blob);
    if (type == GIT_OBJ_MISSING) {
        /* nessuna voce */
    } else if ((type != GIT_OBJ_BLOB) || (b->size > VEC_BLOB_MAX)) {
        err = (type == GIT_OBJ_ERROR) ? GS_ERR_PROC : GS_ERR_FORMAT;
    } else if (git_batch_read(b, &blob, &text) != GIT_OBJ_BLOB) {
        err = GS_ERR_PROC;
    } else {
        err = vec_parse(str_cstr(&text), text.len, v, out);
        if ((err == GS_OK) && (has != NULL)) {
            *has = 1;
        }
    }
    str_free(&text);
    str_free(&name);
    return err;
}

void vec_join(Vec_t *dst, const Vec_t *src)
{
    size_t i;

    for (i = 0U; i < src->n; i++) {
        const VecAxis_t *s = &src->v[i];
        VecAxis_t *d = vec_find(dst, &s->axis);

        if (d == NULL) {
            (void)vec_add(dst, &s->axis, s->n, s->at);
        } else if ((s->n > d->n) || ((s->n == d->n) && (s->at > d->at))) {
            d->n = s->n;
            d->at = s->at;
        } else {
            /* dst e' gia' il massimo */
        }
    }
}

/* ---- memoria dell'asse -------------------------------------------------- */

static void mem_path(Str_t *file, const char *id)
{
    str_reset(file);
    str_addf(file, "%s/%s/%s", str_cstr(&s_git_dir), VEC_DIR, id);
}

/*
 * Memoria dell'asse di id: prima riga "<asse> <contatore>", poi il path
 * della cartella .git che l'ha scritta. 1 se c'e', vale ed e' di questa
 * cartella.
 */
static int mem_read(const char *id, Oid_t *axis, unsigned long *n)
{
    Str_t file = STR_INIT;
    Str_t text = STR_INIT;
    char buf[1024];
    const char *eol;
    const char *sp;
    size_t got;
    FILE *f;
    int ok = 0;

    if (s_git_dir.len == 0U) {
        return 0;
    }
    mem_path(&file, id);
    f = sys_fopen(str_cstr(&file), "rb");
    if (f != NULL) {
        while ((text.len <= ((size_t)GS_PATH_MAX + VEC_LINE_MAX)) &&
               ((got = fread(buf, 1U, sizeof buf, f)) > 0U)) {
            str_addn(&text, buf, got);
        }
        (void)fclose(f);
        eol = memchr(str_cstr(&text), '\n', text.len);
        sp = (eol != NULL) ? memchr(str_cstr(&text), ' ', (size_t)(eol - str_cstr(&text)))
                           : NULL;
        ok = (sp != NULL) && (text.len > 0U) && (text.buf[text.len - 1U] == '\n') &&
             oid_from_hex(axis, str_cstr(&text), (size_t)(sp - str_cstr(&text))) &&
             parse_num(sp + 1, (size_t)(eol - (sp + 1)), n) && (*n > 0UL);
        if (ok) {
            /* il resto, senza l'ultimo fine riga, e' il path */
            const size_t plen = text.len - (size_t)((eol + 1) - str_cstr(&text)) - 1U;

            ok = (plen == s_git_dir.len) &&
                 (memcmp(eol + 1, str_cstr(&s_git_dir), plen) == 0);
        }
    }
    str_free(&text);
    str_free(&file);
    return ok;
}

static void mem_write(const char *id, const Oid_t *axis, unsigned long n)
{
    char hex[OID_HEX_SIZE];
    uint8_t rnd[4];
    Str_t dir = STR_INIT;
    Str_t file = STR_INIT;
    Str_t tmp = STR_INIT;
    FILE *f;
    int put_rc;

    if ((s_git_dir.len == 0U) || (sys_random(rnd, sizeof rnd) != GS_OK)) {
        return;
    }
    str_addf(&dir, "%s/%s", str_cstr(&s_git_dir), VEC_DIR);
    (void)sys_mkdir(str_cstr(&dir));
    mem_path(&file, id);
    str_addf(&tmp, "%s.tmp-%02x%02x%02x%02x", str_cstr(&file), (unsigned)rnd[0],
             (unsigned)rnd[1], (unsigned)rnd[2], (unsigned)rnd[3]);
    f = sys_fopen(str_cstr(&tmp), "wb");
    if (f != NULL) {
        oid_to_hex(axis, hex);
        put_rc = fprintf(f, "%s %lu\n%s\n", hex, n, str_cstr(&s_git_dir));
        /* Se non riesce la memoria resta quella di prima: la prossima
         * versione fonda un asse nuovo, che e' sempre una scelta valida. */
        if ((fclose(f) != 0) || (put_rc < 0) ||
            (sys_rename(str_cstr(&tmp), str_cstr(&file)) != 0)) {
            (void)sys_remove(str_cstr(&tmp));
        }
    }
    str_free(&tmp);
    str_free(&file);
    str_free(&dir);
}

/* ---- versione nuova ----------------------------------------------------- */

static unsigned long now_secs(void)
{
    const time_t t = time(NULL);

    return ((t > (time_t)0) && ((unsigned long long)t <= VEC_NUM_MAX))
               ? (unsigned long)t : 0UL;
}

/* Testo della voce; mine e' l'asse di chi scrive, founding = 1 se nasce
 * con questa versione (VEC_MAGIC al posto del nome). */
static void vec_text(const Vec_t *v, const VecAxis_t *mine, int founding, Str_t *out)
{
    char hex[OID_HEX_SIZE];
    size_t i;

    str_reset(out);
    for (i = 0U; i < v->n; i++) {
        if ((founding != 0) && (&v->v[i] == mine)) {
            str_addf(out, "%s %lu %lu\n", VEC_MAGIC, v->v[i].n, v->v[i].at);
        } else {
            oid_to_hex(&v->v[i].axis, hex);
            str_addf(out, "%s %lu %lu\n", hex, v->v[i].n, v->v[i].at);
        }
    }
}

/*
 * Scrive il blob come oggetto sciolto, senza processi, se la cartella .git
 * ha la sua cartella objects e git non ne usa un'altra (come la ricezione
 * senza fetch). rawlen: lunghezza degli oid della repo. 1 se scritto.
 */
static int blob_write_direct(const Str_t *text, unsigned rawlen, Oid_t *blob)
{
    Str_t dir = STR_INIT;
    Str_t hdr = STR_INIT;
    Sha_t sha;
    char *env = sys_getenv("GIT_OBJECT_DIRECTORY");
    int ok = (env == NULL) && (s_git_dir.len > 0U) && !git_direct_off() &&
             ((rawlen == SHA1_LEN) || (rawlen == SHA256_LEN));

    free(env);
    if (ok) {
        str_addf(&dir, "%s/objects", str_cstr(&s_git_dir));
        ok = sys_is_dir(str_cstr(&dir));
    }
    if (ok) {
        str_addf(&hdr, "blob %lu", (unsigned long)text->len);
        sha_init(&sha, rawlen);
        sha_update(&sha, str_cstr(&hdr), hdr.len + 1U); /* con lo '\0' */
        sha_update(&sha, str_cstr(text), text->len);
        sha_final(&sha, blob->raw);
        blob->len = (uint8_t)rawlen;
        ok = fp_obj_write(str_cstr(&s_git_dir), "blob", blob, text);
    }
    str_free(&hdr);
    str_free(&dir);
    return ok;
}

static eGsErr_t blob_write(const Str_t *text, unsigned rawlen, Oid_t *blob)
{
    static const char *const args[] = { "hash-object", "-w", "--stdin", NULL };
    Str_t out = STR_INIT;
    Proc_t proc;
    int code = 0;
    eGsErr_t err;

    if (blob_write_direct(text, rawlen, blob)) {
        return GS_OK;
    }
    blob->len = 0U;
    err = git_start(&proc, args, PROC_STDIN_PIPE);
    if (err != GS_OK) {
        return err;
    }
    if (fwrite(str_cstr(text), 1U, text->len, proc.in) != text->len) {
        err = GS_ERR_GIT;
    }
    proc_close_in(&proc);
    if (proc_collect(&proc, &out, &code) != GS_OK) {
        err = GS_ERR_PROC;
    }
    str_trim_eol(&out);
    if ((err == GS_OK) && ((code != 0) || !oid_from_hex(blob, out.buf, out.len))) {
        err = GS_ERR_GIT;
    }
    str_free(&out);
    return err;
}

eGsErr_t vec_new(GitBatch_t *b, const char *id, const Oid_t *p1, const Oid_t *p2,
                 unsigned rawlen, Oid_t *blob)
{
    static const Oid_t none = { 0U, { 0U } };
    Vec_t v = VEC_INIT;
    Vec_t v2 = VEC_INIT;
    Str_t text = STR_INIT;
    VecAxis_t *mine = NULL;
    Oid_t axis;
    unsigned long last = 0UL;
    int founding = 0;
    int has = 0;
    eGsErr_t err = GS_OK;

    blob->len = 0U;
    s_pending.valid = 0;
    if ((p1 != NULL) && (p1->len > 0U)) {
        err = vec_of(b, p1, &v, &has);
        err = ((err == GS_OK) && (has == 0)) ? GS_ERR_FORMAT : err;
    }
    if ((err == GS_OK) && (p2 != NULL) && (p2->len > 0U)) {
        err = vec_of(b, p2, &v2, &has);
        err = ((err == GS_OK) && (has == 0)) ? GS_ERR_FORMAT : err;
        vec_join(&v, &v2);
    }
    if (err != GS_OK) {
        goto exit; /* la voce e' obbligatoria */
    }
    /* Il proprio asse continua solo se i genitori hanno tutte le versioni
     * che la repo ricorda di averci scritto: altrimenti qualcuna e' andata
     * persa, e la sua coordinata non si riusa. */
    if (mem_read(id, &axis, &last)) {
        mine = vec_find(&v, &axis);
        if ((mine == NULL) || (mine->n != last) || (last >= VEC_NUM_MAX)) {
            mine = NULL;
        }
    }
    if (mine != NULL) {
        mine->n++;
        mine->at = now_secs();
    } else if (v.n >= GS_AXIS_MAX) {
        err = GS_ERR_FORMAT; /* troppi assi: REQ-NF-011 */
        goto exit;
    } else {
        mine = vec_add(&v, &none, 1UL, now_secs());
        founding = 1;
    }
    vec_text(&v, mine, founding, &text);
    err = blob_write(&text, rawlen, blob);
    if ((err == GS_OK) && (strlen(id) <= GS_ID_HEX_LEN)) {
        s_pending.valid = 1;
        (void)strcpy(s_pending.id, id);
        s_pending.axis = mine->axis; /* len 0 se nasce ora */
        s_pending.n = mine->n;
        s_pending.version.len = 0U;
    }

exit:
    str_free(&text);
    vec_free(&v2);
    vec_free(&v);
    return err;
}

/* ---- controllo all'ingresso ---------------------------------------------- */

/* Versioni gia' verificate da questo processo. */
static OidList_t s_checked = OIDLIST_INIT;

/* Quante versioni la visita legge prima di chiedere a git quali sono
 * quelle nuove rispetto a t. */
#define VEC_WALK_NEAR 16U

/* 1 se got, il vettore della versione v, e' quello dei genitori (exp, gia'
 * unito) con un passo solo: un asse avanza di 1, o nasce con v. */
static int step_ok(const Vec_t *got, const Vec_t *exp, const Oid_t *v, size_t *axis)
{
    size_t i;
    size_t steps = 0U;

    *axis = exp->n; /* l'asse che avanza: quello nuovo, se non un altro */
    if ((got->n != exp->n) && (got->n != (exp->n + 1U))) {
        return 0;
    }
    for (i = 0U; i < exp->n; i++) {
        if (!oid_eq(&got->v[i].axis, &exp->v[i].axis)) {
            return 0;
        }
        if (got->v[i].n == exp->v[i].n) {
            if (got->v[i].at != exp->v[i].at) {
                return 0;
            }
        } else if ((got->v[i].n == (exp->v[i].n + 1UL)) && (got->n == exp->n)) {
            steps++;
            *axis = i;
        } else {
            return 0;
        }
    }
    if (got->n == exp->n) {
        return steps == 1U;
    }
    /* l'asse nato con v: in fondo, col suo nome, da 1 */
    return oid_eq(&got->v[exp->n].axis, v) && (got->v[exp->n].n == 1UL);
}

/* Genitore k-esimo (1 o 2) di v; len 0 se non c'e'. 0 se git non risponde. */
static int parent_of(GitBatch_t *b, const Oid_t *v, unsigned k, Oid_t *out)
{
    char hex[OID_HEX_SIZE];
    char name[OID_HEX_SIZE + 8U];
    eGitObj_t type;

    oid_to_hex(v, hex);
    (void)snprintf(name, sizeof name, "%s^%u", hex, k);
    type = git_batch_query(b, name, out);
    if (type != GIT_OBJ_COMMIT) {
        out->len = 0U;
    }
    return type != GIT_OBJ_ERROR;
}

/* Le versioni di c che t non contiene: un processo. 0 se non riesce o sono
 * troppe. */
static int new_versions(const Oid_t *t, const Oid_t *c, OidList_t *out)
{
    const char *args[] = { "rev-list", NULL, NULL, "--not", NULL, NULL };
    char hc[OID_HEX_SIZE];
    char ht[OID_HEX_SIZE];
    char max[32];
    Str_t txt = STR_INIT;
    const char *line;
    const char *nl;
    Oid_t v;
    int ok;

    oid_to_hex(c, hc);
    oid_to_hex(t, ht);
    (void)snprintf(max, sizeof max, "--max-count=%u", GS_SCAN_MAX + 1U);
    args[1] = max;
    args[2] = hc;
    args[4] = ht;
    ok = (git_run(args, 0U, &txt) == GS_OK);
    for (line = str_cstr(&txt); ok && (*line != '\0');
         line = (*nl == '\n') ? (nl + 1) : nl) {
        nl = strchr(line, '\n');
        nl = (nl != NULL) ? nl : (line + strlen(line));
        ok = oid_from_hex(&v, line, (size_t)(nl - line)) && (out->n < GS_SCAN_MAX);
        if (ok) {
            oidlist_add(out, &v);
        }
    }
    str_free(&txt);
    return ok;
}

void vec_trust(const Oid_t *v)
{
    if ((v->len > 0U) && !oidlist_has(&s_checked, v)) {
        oidlist_add(&s_checked, v);
    }
}

int vec_is_ancestor(GitBatch_t *b, const Oid_t *a, const Oid_t *c)
{
    Vec_t va = VEC_INIT;
    Vec_t vc = VEC_INIT;
    eVecRel_t rel;
    int has_a = 0;
    int has_c = 0;
    int res = -1;

    if (oidlist_has(&s_checked, a) && oidlist_has(&s_checked, c) &&
        (vec_of(b, a, &va, &has_a) == GS_OK) && (has_a != 0) &&
        (vec_of(b, c, &vc, &has_c) == GS_OK) && (has_c != 0)) {
        rel = vec_cmp(&va, &vc);
        res = ((rel == VEC_BEFORE) || (rel == VEC_EQUAL)) ? 1 : 0;
    }
    vec_free(&vc);
    vec_free(&va);
    return res;
}

eVecCheck_t vec_check(GitBatch_t *b, const Oid_t *t, const Oid_t *c, int known_new,
                      VecAxis_t *dup)
{
    const int with_t = (t != NULL) && (t->len > 0U);
    OidList_t stack = OIDLIST_INIT;
    OidList_t done = OIDLIST_INIT; /* verificate in questa visita */
    OidList_t news = OIDLIST_INIT; /* le sole da guardare, se chieste a git */
    Vec_t got = VEC_INIT;
    Vec_t exp = VEC_INIT;
    Vec_t exp2 = VEC_INIT;
    Vec_t vt = VEC_INIT; /* il vettore di t */
    Oid_t v;
    Oid_t p[2];
    unsigned k;
    size_t i;
    size_t ax = 0U;
    int limited = 0;
    int deferred = 0;
    int dupl = 0;   /* il no viene da una coordinata ripetuta */
    int has = 0;
    int ok = 1;

    if (dup != NULL) {
        dup->axis.len = 0U;
        dup->n = 0UL;
        dup->at = 0UL;
    }
    if (with_t) {
        ok = (vec_of(b, t, &vt, &has) == GS_OK) && (has != 0);
    }
    oidlist_add(&stack, c);
    while (ok && (stack.n > 0U)) {
        v = stack.v[--stack.n];
        if ((with_t && oid_eq(&v, t)) || oidlist_has(&s_checked, &v) ||
            oidlist_has(&done, &v) || ((limited != 0) && !oidlist_has(&news, &v))) {
            continue; /* gia' della catena, o gia' verificata */
        }
        if (done.n >= GS_SCAN_MAX) {
            ok = 0; /* storia troppo lunga (REQ-NF-011) */
            break;
        }
        /* lontano da t: quali versioni sono davvero nuove lo dice git */
        if (with_t && (limited == 0) && (done.n >= VEC_WALK_NEAR)) {
            ok = new_versions(t, c, &news);
            limited = 1;
            if (!ok || !oidlist_has(&news, &v)) {
                continue;
            }
        }
        ok = parent_of(b, &v, 1U, &p[0]) && parent_of(b, &v, 2U, &p[1]) &&
             (vec_of(b, &v, &got, &has) == GS_OK) && (has != 0);
        exp.n = 0U;
        for (k = 0U; ok && (k < 2U); k++) {
            if (p[k].len > 0U) {
                ok = (vec_of(b, &p[k], &exp2, &has) == GS_OK) && (has != 0);
                vec_join(&exp, &exp2);
            }
        }
        ok = ok && step_ok(&got, &exp, &v, &ax);
        /* La coordinata di v (asse, contatore) e' gia' in t: o v e' una
         * versione di t, e allora e' gia' verificata e la visita si ferma,
         * oppure e' un'altra versione con la stessa coordinata (una repo
         * copiata, un asse usurpato) e non entra. Lo dice git, una volta. */
        if (ok && with_t && (got.v[ax].n <= vec_get(&vt, &got.v[ax].axis))) {
            if (oid_eq(&v, c) && (limited == 0)) {
                /* c stessa: chi chiama sa gia' che non e' di t (un'altra
                 * versione con quella coordinata), oppure lo sapra' dal
                 * confronto che fa comunque: qui nessun processo, e c non
                 * diventa verificata */
                ok = (known_new == 0);
                dupl = !ok;
                deferred = 1;
            } else {
                if (limited == 0) {
                    ok = new_versions(t, c, &news);
                    limited = 1;
                }
                /* nuova, eppure con una coordinata che t ha gia' */
                dupl = ok && oidlist_has(&news, &v);
                ok = ok && !dupl;
            }
            if ((dupl != 0) && (dup != NULL)) {
                *dup = got.v[ax];
            }
            continue;
        }
        if (ok) {
            oidlist_add(&done, &v);
            for (k = 0U; k < 2U; k++) {
                if (p[k].len > 0U) {
                    oidlist_add(&stack, &p[k]);
                }
            }
        }
    }
    for (i = 0U; ok && (i < done.n); i++) {
        oidlist_add(&s_checked, &done.v[i]);
    }
    if (ok && (deferred == 0)) {
        vec_trust(c); /* nuova e verificata, o gia' una versione di t */
    }
    vec_free(&vt);
    vec_free(&exp2);
    vec_free(&exp);
    vec_free(&got);
    oidlist_free(&news);
    oidlist_free(&done);
    oidlist_free(&stack);
    return ok ? VEC_CHECK_OK : ((dupl != 0) ? VEC_CHECK_DUP : VEC_CHECK_BAD);
}

void vec_created(const Oid_t *version)
{
    if (s_pending.valid != 0) {
        s_pending.version = *version;
        if (s_pending.axis.len == 0U) {
            s_pending.axis = *version; /* l'asse prende il nome da lei */
        }
    }
}

void vec_landed(GitBatch_t *b, const char *id, const Oid_t *v)
{
    Vec_t got = VEC_INIT;
    Oid_t axis;
    unsigned long last = 0UL;
    unsigned long n;

    if ((s_pending.valid != 0) && (strcmp(s_pending.id, id) == 0) &&
        oid_eq(&s_pending.version, v)) {
        mem_write(id, &s_pending.axis, s_pending.n);
        s_pending.valid = 0;
        return;
    }
    /* Una versione propria che non e' l'ultima creata qui (ritrovata sul
     * remoto dopo un comando interrotto): la memoria avanza fin dove lei
     * dice. Senza memoria, l'asse e' suo solo se l'ha fondato lei. */
    if (vec_of(b, v, &got, NULL) == GS_OK) {
        if (mem_read(id, &axis, &last)) {
            n = vec_get(&got, &axis);
            if (n > last) {
                mem_write(id, &axis, n);
            }
        } else if (vec_get(&got, v) == 1UL) {
            mem_write(id, v, 1UL);
        } else {
            /* nessun asse proprio da ricordare */
        }
    }
    vec_free(&got);
}

/* ---- confronto tra due vettori (D-143, REQ-F-039) -----------------------
 * Solo sui vettori dati: niente git, niente processi, niente stato. */

/* 1 se ogni componente di a e' al piu' quella di b. */
static int vec_le(const Vec_t *a, const Vec_t *b)
{
    size_t i;
    int le = 1;

    for (i = 0U; (le != 0) && (i < a->n); i++) {
        if (a->v[i].n > vec_get(b, &a->v[i].axis)) {
            le = 0;
        }
    }
    return le;
}

eVecRel_t vec_cmp(const Vec_t *a, const Vec_t *b)
{
    int ab = vec_le(a, b);
    int ba = vec_le(b, a);
    eVecRel_t rel;

    if ((ab != 0) && (ba != 0)) {
        rel = VEC_EQUAL;
    } else if (ab != 0) {
        rel = VEC_BEFORE;
    } else if (ba != 0) {
        rel = VEC_AFTER;
    } else {
        rel = VEC_DIVERGED;
    }
    return rel;
}

void vec_meet(Vec_t *dst, const Vec_t *src)
{
    size_t i;
    size_t kept = 0U;

    for (i = 0U; i < dst->n; i++) {
        VecAxis_t d = dst->v[i];
        const VecAxis_t *s = vec_find(src, &d.axis);

        if (s != NULL) {
            if ((s->n < d.n) || ((s->n == d.n) && (s->at < d.at))) {
                d.n = s->n;
                d.at = s->at;
            }
            dst->v[kept] = d;
            kept++;
        }
    }
    dst->n = kept;
}

unsigned long vec_ahead(const Vec_t *a, const Vec_t *b, Vec_t *out)
{
    unsigned long sum = 0UL;
    size_t i;

    if (out != NULL) {
        out->n = 0U;
    }
    for (i = 0U; i < a->n; i++) {
        unsigned long have = vec_get(b, &a->v[i].axis);

        if (a->v[i].n > have) {
            unsigned long d = a->v[i].n - have;

            sum = (d > (ULONG_MAX - sum)) ? ULONG_MAX : (sum + d);
            if (out != NULL) {
                (void)vec_add(out, &a->v[i].axis, d, a->v[i].at);
            }
        }
    }
    return sum;
}

unsigned long vec_total(const Vec_t *v)
{
    unsigned long sum = 0UL;
    size_t i;

    for (i = 0U; i < v->n; i++) {
        sum = (v->v[i].n > (ULONG_MAX - sum)) ? ULONG_MAX : (sum + v->v[i].n);
    }
    return sum;
}

/*
 * signers.c - le firme delle versioni (D-133): vedi signers.h.
 */
#include "signers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "auth.h"
#include "bounds.h"
#include "heirs.h"
#include "mem.h"
#include "remote.h"
#include "sys.h"

/* Dimensione massima del blob: controllata prima di leggerlo. */
#define SIGNERS_BLOB_MAX \
    ((unsigned long)SIGNERS_MAX * ((unsigned long)GS_PATH_MAX + SIGNERS_KEY_MAX + 16UL))

#define ST_RATIFIED "ratified"
#define ST_PENDING  "pending"

/* ---- La voce ------------------------------------------------------------ */

void signers_free(Signers_t *s)
{
    size_t k;

    for (k = 0U; k < s->n; k++) {
        str_free(&s->v[k].url);
        str_free(&s->v[k].key);
    }
    free(s->v);
    s->v = NULL;
    s->n = 0U;
}

Signer_t *signers_find(const Signers_t *s, const char *key)
{
    size_t k;

    for (k = 0U; k < s->n; k++) {
        if (str_eq(&s->v[k].key, key)) {
            return &s->v[k];
        }
    }
    return NULL;
}

void signers_add(Signers_t *s, const char *url, int ratified, const char *key)
{
    Signer_t *x;

    s->v = xrealloc(s->v, (s->n + 1U) * sizeof *s->v);
    x = &s->v[s->n++];
    str_init(&x->url);
    str_init(&x->key);
    str_add(&x->url, url);
    str_add(&x->key, key);
    x->ratified = (ratified != 0) ? 1U : 0U;
}

void signers_drop(Signers_t *s, size_t k)
{
    if (k < s->n) {
        str_free(&s->v[k].url);
        str_free(&s->v[k].key);
        memmove(&s->v[k], &s->v[k + 1U], (s->n - k - 1U) * sizeof *s->v);
        s->n--;
    }
}

int signers_has_url(const Signers_t *s, const char *url)
{
    size_t k;

    for (k = 0U; (k < s->n) && (*url != '\0'); k++) {
        if ((s->v[k].url.len > 0U) && remote_same(str_cstr(&s->v[k].url), url)) {
            return 1;
        }
    }
    return 0;
}

static int key_type_char(char c)
{
    return ((c >= 'a') && (c <= 'z')) || ((c >= '0') && (c <= '9')) || (c == '-') ||
           (c == '@') || (c == '.');
}

static int key_b64_char(char c)
{
    return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z')) ||
           ((c >= '0') && (c <= '9')) || (c == '+') || (c == '/') || (c == '=');
}

int signers_key_norm(const char *text, Str_t *key)
{
    const char *t = text;
    const char *b;
    size_t nt = 0U;
    size_t nb = 0U;

    str_reset(key);
    while ((*t == ' ') || (*t == '\t')) {
        t++;
    }
    while (key_type_char(t[nt])) {
        nt++;
    }
    if ((nt == 0U) || (t[nt] != ' ') ||
        ((strncmp(t, "ssh-", 4U) != 0) && (strncmp(t, "ecdsa-", 6U) != 0) &&
         (strncmp(t, "sk-", 3U) != 0))) {
        return 0;
    }
    b = t + nt;
    while (*b == ' ') {
        b++;
    }
    while (key_b64_char(b[nb])) {
        nb++;
    }
    /* dopo la chiave: fine, o il commento */
    if ((nb < 16U) || ((nt + nb + 1U) > SIGNERS_KEY_MAX) ||
        ((b[nb] != '\0') && (b[nb] != ' ') && (b[nb] != '\t') && (b[nb] != '\r') &&
         (b[nb] != '\n'))) {
        return 0;
    }
    str_addn(key, t, nt);
    str_addch(key, ' ');
    str_addn(key, b, nb);
    return 1;
}

/* Prima riga di un file come chiave. */
static int key_from_file(const char *path, Str_t *key)
{
    char line[SIGNERS_KEY_MAX + 512U];
    FILE *f = sys_fopen(path, "rb");
    int ok = 0;

    if (f != NULL) {
        if (fgets(line, (int)sizeof line, f) != NULL) {
            ok = signers_key_norm(line, key);
        }
        (void)fclose(f);
    }
    return ok;
}

int signers_key_arg(const char *arg, Str_t *key)
{
    return signers_key_norm(arg, key) || key_from_file(arg, key);
}

const char *signers_own_key(void)
{
    static const char *const args[] = { "config", "--type=path", "--get",
                                        "user.signingKey", NULL };
    static Str_t own = STR_INIT;
    static int loaded = 0;
    Str_t value = STR_INIT;
    Str_t pub = STR_INIT;
    const char *v;

    if (loaded == 0) {
        loaded = 1;
        if ((git_run(args, PROC_STDERR_NULL, &value) == GS_OK) && (value.len > 0U)) {
            v = str_cstr(&value);
            if (strncmp(v, "key::", 5U) == 0) {
                v += 5;
            }
            if (!signers_key_norm(v, &own)) {
                /* un path: la chiave privata ha la pubblica accanto */
                str_addf(&pub, "%s.pub", v);
                if (!key_from_file(str_cstr(&pub), &own) && !key_from_file(v, &own)) {
                    str_reset(&own);
                }
            }
        }
        str_free(&pub);
        str_free(&value);
    }
    return (own.len > 0U) ? str_cstr(&own) : NULL;
}

void signers_key_short(const char *key, Str_t *out)
{
    const char *sp = strchr(key, ' ');
    size_t len = strlen(key);

    str_reset(out);
    if ((sp == NULL) || (len < 16U)) {
        str_add(out, key);
        return;
    }
    str_addn(out, key, (size_t)(sp - key));
    str_addf(out, " ...%s", key + len - 12U);
}

void signers_blob(GitBatch_t *b, const Oid_t *v, Oid_t *blob)
{
    char hex[OID_HEX_SIZE];
    Str_t name = STR_INIT;

    blob->len = 0U;
    if ((v != NULL) && (v->len > 0U)) {
        oid_to_hex(v, hex);
        str_addf(&name, "%s:signers", hex);
        if (git_batch_blob(b, str_cstr(&name), blob) == 0) {
            blob->len = 0U;
        }
    }
    str_free(&name);
}

eGsErr_t signers_read(GitBatch_t *b, const Oid_t *blob, Signers_t *s)
{
    Str_t text = STR_INIT;
    Str_t url = STR_INIT;
    Str_t key = STR_INIT;
    Str_t norm = STR_INIT;
    const char *line;
    const char *nl;
    const char *t1;
    const char *t2;
    size_t len;
    int ratified;
    eGsErr_t err;

    signers_free(s);
    if (blob->len == 0U) {
        return GS_OK;
    }
    err = auth_blob_text(b, blob, SIGNERS_BLOB_MAX, &text);
    for (line = str_cstr(&text); (err == GS_OK) && (line != NULL) && (*line != '\0');
         line = (nl != NULL) ? (nl + 1) : NULL) {
        nl = strchr(line, '\n');
        len = (nl != NULL) ? (size_t)(nl - line) : strlen(line);
        t1 = memchr(line, '\t', len);
        t2 = (t1 != NULL) ? memchr(t1 + 1, '\t', len - (size_t)(t1 + 1 - line)) : NULL;
        if ((t2 == NULL) || (s->n >= SIGNERS_MAX)) {
            err = GS_ERR_FORMAT;
            break;
        }
        str_reset(&url);
        str_addn(&url, line, (size_t)(t1 - line));
        str_reset(&key);
        str_addn(&key, t2 + 1, len - (size_t)(t2 + 1 - line));
        if (((size_t)(t2 - t1 - 1) == strlen(ST_RATIFIED)) &&
            (strncmp(t1 + 1, ST_RATIFIED, strlen(ST_RATIFIED)) == 0)) {
            ratified = 1;
        } else if (((size_t)(t2 - t1 - 1) == strlen(ST_PENDING)) &&
                   (strncmp(t1 + 1, ST_PENDING, strlen(ST_PENDING)) == 0)) {
            ratified = 0;
        } else {
            err = GS_ERR_FORMAT;
            break;
        }
        /* la chiave nella sola forma che scriviamo; nessuna due volte */
        if (((url.len > 0U) && !remote_url_ok(str_cstr(&url))) ||
            !signers_key_norm(str_cstr(&key), &norm) || !str_eq(&norm, str_cstr(&key)) ||
            (signers_find(s, str_cstr(&key)) != NULL)) {
            err = GS_ERR_FORMAT;
            break;
        }
        signers_add(s, str_cstr(&url), ratified, str_cstr(&key));
    }
    if ((err == GS_OK) && (s->n == 0U)) {
        err = GS_ERR_FORMAT; /* una voce vuota non si scrive mai */
    }
    if (err != GS_OK) {
        signers_free(s);
    }
    str_free(&norm);
    str_free(&key);
    str_free(&url);
    str_free(&text);
    return err;
}

eGsErr_t signers_write(const Signers_t *s, Oid_t *blob)
{
    static const char *const args[] = { "hash-object", "-w", "--stdin", NULL };
    Str_t out = STR_INIT;
    Proc_t proc;
    size_t k;
    int code = 0;
    eGsErr_t err;

    blob->len = 0U;
    if (s->n == 0U) {
        return GS_OK;
    }
    err = git_start(&proc, args, PROC_STDIN_PIPE);
    if (err != GS_OK) {
        return err;
    }
    for (k = 0U; k < s->n; k++) {
        if (fprintf(proc.in, "%s\t%s\t%s\n", str_cstr(&s->v[k].url),
                    (s->v[k].ratified != 0U) ? ST_RATIFIED : ST_PENDING,
                    str_cstr(&s->v[k].key)) < 0) {
            err = GS_ERR_GIT;
        }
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

/* ---- Verifica ----------------------------------------------------------- */

/* Una versione nuova con i suoi genitori (rev-list --parents). */
typedef struct {
    Oid_t c;
    Oid_t p1; /* len 0 se manca */
    Oid_t p2;
} Node_t;

/* Un passo della verifica: la versione x, il genitore g che la governa, e
 * le chiavi che possono averla firmata (una per riga). */
typedef struct {
    Oid_t x;
    Oid_t g;
    Str_t allowed;
    unsigned char done;
    unsigned char good;
} Step_t;

static int node_cmp(const void *a, const void *b)
{
    const Node_t *x = a;
    const Node_t *y = b;

    if (x->c.len != y->c.len) {
        return (x->c.len < y->c.len) ? -1 : 1;
    }
    return memcmp(x->c.raw, y->c.raw, x->c.len);
}

static const Node_t *node_find(const Node_t *v, size_t n, const Oid_t *c)
{
    Node_t key;

    key.c = *c;
    return (n > 0U) ? bsearch(&key, v, n, sizeof *v, node_cmp) : NULL;
}

/* Le versioni di tip che la storia di trusted non contiene. */
static eGsErr_t nodes_load(const Oid_t *tip, const Oid_t *trusted, Node_t **out,
                           size_t *n)
{
    const char *args[] = { "rev-list", "--parents", NULL, NULL, NULL, NULL };
    char ht[OID_HEX_SIZE];
    char hb[OID_HEX_SIZE + 1U];
    char max[32];
    Str_t list = STR_INIT;
    const char *line;
    const char *nl;
    const char *p;
    Node_t *v = NULL;
    Node_t x;
    size_t cap = 0U;
    size_t len;
    eGsErr_t err;

    *out = NULL;
    *n = 0U;
    (void)snprintf(max, sizeof max, "--max-count=%u", GS_SCAN_MAX);
    oid_to_hex(tip, ht);
    args[2] = max;
    args[3] = ht;
    if ((trusted != NULL) && (trusted->len > 0U)) {
        hb[0] = '^';
        oid_to_hex(trusted, hb + 1);
        args[4] = hb;
    }
    err = git_run(args, PROC_STDERR_NULL, &list);
    for (line = str_cstr(&list); (err == GS_OK) && (*line != '\0');
         line = (*nl == '\n') ? (nl + 1) : nl) {
        nl = strchr(line, '\n');
        nl = (nl != NULL) ? nl : (line + strlen(line));
        len = (size_t)(nl - line);
        p = memchr(line, ' ', len);
        x.p1.len = 0U;
        x.p2.len = 0U;
        if (!oid_from_hex(&x.c, line, (p != NULL) ? (size_t)(p - line) : len)) {
            err = GS_ERR_FORMAT;
            break;
        }
        if (p != NULL) {
            line = p + 1;
            len = (size_t)(nl - line);
            p = memchr(line, ' ', len);
            if (!oid_from_hex(&x.p1, line, (p != NULL) ? (size_t)(p - line) : len)) {
                err = GS_ERR_FORMAT;
                break;
            }
            if (p != NULL) {
                line = p + 1;
                len = (size_t)(nl - line);
                p = memchr(line, ' ', len);
                if (!oid_from_hex(&x.p2, line, (p != NULL) ? (size_t)(p - line) : len)) {
                    err = GS_ERR_FORMAT;
                    break;
                }
            }
        }
        if (*n == cap) {
            cap = (cap == 0U) ? 16U : (cap * 2U);
            v = xrealloc(v, cap * sizeof *v);
        }
        v[(*n)++] = x;
    }
    if (err == GS_OK) {
        if (*n > 0U) {
            qsort(v, *n, sizeof *v, node_cmp);
        }
        *out = v;
    } else {
        free(v);
        *n = 0U;
    }
    str_free(&list);
    return err;
}

/* Le chiavi ratified di s, una per riga; con authority != NULL solo quelle
 * il cui URL e' quell'autorita'. */
static void keys_ratified(const Signers_t *s, const char *authority, Str_t *out)
{
    size_t k;

    for (k = 0U; k < s->n; k++) {
        if ((s->v[k].ratified != 0U) &&
            ((authority == NULL) ||
             ((s->v[k].url.len > 0U) &&
              remote_same_strict(str_cstr(&s->v[k].url), authority)))) {
            str_addf(out, "%s\n", str_cstr(&s->v[k].key));
        }
    }
}

/* 1 se x e' l'iscrizione dell'erede url sopra g (D-114): un solo genitore,
 * stesso contenuto e stessa autorita', in "heirs" solo l'erede in piu'. */
static int enroll_shape(GitBatch_t *b, const Node_t *x, const Oid_t *g, const char *url)
{
    char hex[OID_HEX_SIZE];
    Str_t name = STR_INIT;
    Auth_t ax = AUTH_INIT;
    Auth_t ag = AUTH_INIT;
    AuthBlobs_t bx;
    AuthBlobs_t bg;
    Heirs_t hx = HEIRS_INIT;
    Heirs_t hg = HEIRS_INIT;
    Oid_t cx;
    Oid_t cg;
    int ok = 0;

    if ((x->p2.len > 0U) || !oid_eq(&x->p1, g)) {
        goto exit;
    }
    oid_to_hex(&x->c, hex);
    str_addf(&name, "%s:content", hex);
    if (!git_batch_blob(b, str_cstr(&name), &cx)) {
        goto exit;
    }
    oid_to_hex(g, hex);
    str_reset(&name);
    str_addf(&name, "%s:content", hex);
    if (!git_batch_blob(b, str_cstr(&name), &cg) || !oid_eq(&cx, &cg)) {
        goto exit;
    }
    if ((heirs_of(b, &x->c, &ax, &bx, &hx) != GS_OK) ||
        (heirs_of(b, g, &ag, &bg, &hg) != GS_OK) || !auth_blobs_eq(&bx, &bg)) {
        goto exit;
    }
    ok = (hx.n == (hg.n + 1U)) && heirs_find(&hx, url, NULL) &&
         !heirs_find(&hg, url, NULL) && !heirs_removed(b, &bg.heirs, &ag, &bx.heirs, &ax,
                                                       &name);

exit:
    heirs_free(&hg);
    heirs_free(&hx);
    auth_free(&ag);
    auth_free(&ax);
    str_free(&name);
    return ok;
}

/* Le chiavi che possono aver firmato x, governata da g (regola in
 * signers.h). sx, sg: le voci "signers" delle due. Nessuna: allowed vuoto. */
static void allowed_for(GitBatch_t *b, const Node_t *x, const Oid_t *g, const Oid_t *sx,
                        const Oid_t *sg, Str_t *allowed)
{
    Signers_t lg = SIGNERS_INIT;
    Signers_t lx = SIGNERS_INIT;
    Auth_t ag = AUTH_INIT;
    const Signer_t *o;
    const Signer_t *added = NULL;
    size_t k;
    size_t nadded = 0U;
    size_t changed = 0U; /* ratifiche e pending tolte */
    int admin = 0;

    str_reset(allowed);
    if (signers_read(b, sg, &lg) != GS_OK) {
        goto exit;
    }
    if (oid_eq(sx, sg)) {
        keys_ratified(&lg, NULL, allowed);
        goto exit;
    }
    if (signers_read(b, sx, &lx) != GS_OK) {
        goto exit;
    }
    for (k = 0U; k < lg.n; k++) {
        o = signers_find(&lx, str_cstr(&lg.v[k].key));
        if (o == NULL) {
            changed++;
            admin |= (lg.v[k].ratified != 0U);
        } else if (!str_eq(&o->url, str_cstr(&lg.v[k].url)) ||
                   ((lg.v[k].ratified != 0U) && (o->ratified == 0U))) {
            admin = 1;
        } else if (o->ratified != lg.v[k].ratified) {
            changed++;
        } else {
            /* la stessa riga */
        }
    }
    for (k = 0U; k < lx.n; k++) {
        if (signers_find(&lg, str_cstr(&lx.v[k].key)) == NULL) {
            added = &lx.v[k];
            nadded++;
        }
    }
    if ((nadded == 0U) && (admin == 0)) {
        keys_ratified(&lg, NULL, allowed);
    } else if ((nadded == 1U) && (admin == 0) && (changed == 0U) &&
               (added->ratified == 0U) && (added->url.len > 0U) &&
               enroll_shape(b, x, g, str_cstr(&added->url))) {
        str_addf(allowed, "%s\n", str_cstr(&added->key));
    } else if (auth_of(b, g, &ag, NULL) == GS_OK) {
        keys_ratified(&lg, auth_authority(&ag), allowed);
    } else {
        /* autorita' non valida: nessuna chiave */
    }

exit:
    auth_free(&ag);
    signers_free(&lx);
    signers_free(&lg);
}

/* Firma dei passi con lo stesso insieme di chiavi del passo `first`: un
 * git log con il file delle chiavi ammesse. */
static void steps_check(const char *git_dir, Step_t *st, size_t n, size_t first)
{
    /* Solo firme SSH: una firma OpenPGP o X.509 la giudicherebbe il
     * portachiavi di chi riceve, non la voce "signers"; i programmi che le
     * verificano qui non esistono, quindi non valgono mai. */
    const char *args[] = { "-c", NULL,
                           "-c", "gpg.program=git-shared-no-openpgp",
                           "-c", "gpg.openpgp.program=git-shared-no-openpgp",
                           "-c", "gpg.x509.program=git-shared-no-x509",
                           "log", "--no-walk=unsorted", "--format=%H %G?",
                           "--stdin", NULL };
    char hex[OID_HEX_SIZE];
    uint8_t rnd[4] = { 0U, 0U, 0U, 0U };
    Str_t file = STR_INIT;
    Str_t opt = STR_INIT;
    Str_t out = STR_INIT;
    const char *keys = str_cstr(&st[first].allowed);
    const char *line;
    const char *nl;
    Proc_t proc;
    Oid_t c;
    FILE *f;
    size_t k;
    int code = 0;
    int ok = 1;

    for (k = first; k < n; k++) {
        if ((st[k].done == 0U) && str_eq(&st[k].allowed, keys)) {
            st[k].done = 2U; /* di questo giro */
        }
    }
    if (*keys == '\0') {
        ok = 0; /* nessuna chiave puo' averla firmata */
    }
    (void)sys_random(rnd, sizeof rnd);
    str_addf(&file, "%s/shared-signers-%02x%02x%02x%02x.tmp", git_dir, rnd[0], rnd[1],
             rnd[2], rnd[3]);
    f = (ok != 0) ? sys_fopen(str_cstr(&file), "wb") : NULL;
    if (f == NULL) {
        ok = 0;
    } else {
        for (line = keys; *line != '\0'; line = nl + 1) {
            nl = strchr(line, '\n');
            if (fprintf(f, "git-shared namespaces=\"git\" %.*s\n", (int)(nl - line),
                        line) < 0) {
                ok = 0;
            }
        }
        if (fclose(f) != 0) {
            ok = 0;
        }
    }
    if (ok != 0) {
        str_addf(&opt, "gpg.ssh.allowedSignersFile=%s", str_cstr(&file));
        args[1] = str_cstr(&opt);
        if (git_start(&proc, args, PROC_STDIN_PIPE | PROC_STDERR_NULL) == GS_OK) {
            for (k = first; k < n; k++) {
                if (st[k].done == 2U) {
                    oid_to_hex(&st[k].x, hex);
                    (void)fprintf(proc.in, "%s\n", hex);
                }
            }
            proc_close_in(&proc);
            if ((proc_collect(&proc, &out, &code) != GS_OK) || (code != 0)) {
                str_reset(&out);
            }
        }
        for (line = str_cstr(&out); *line != '\0'; line = (*nl == '\n') ? (nl + 1) : nl) {
            nl = strchr(line, '\n');
            nl = (nl != NULL) ? nl : (line + strlen(line));
            /* "<oid> G": firma buona di una chiave del file */
            if (((size_t)(nl - line) > 2U) && (nl[-1] == 'G') && (nl[-2] == ' ') &&
                oid_from_hex(&c, line, (size_t)(nl - line) - 2U)) {
                for (k = first; k < n; k++) {
                    if ((st[k].done == 2U) && oid_eq(&st[k].x, &c)) {
                        st[k].good = 1U;
                    }
                }
            }
        }
    }
    if (f != NULL) {
        (void)sys_remove(str_cstr(&file));
    }
    for (k = first; k < n; k++) {
        if (st[k].done == 2U) {
            st[k].done = 1U;
        }
    }
    str_free(&out);
    str_free(&opt);
    str_free(&file);
}

/* 1 se x e' firmata da una delle chiavi di allowed: un processo. */
static int signed_now(const char *git_dir, const Oid_t *x, const Str_t *allowed)
{
    Step_t one;
    int good;

    one.x = *x;
    one.g.len = 0U;
    one.done = 0U;
    one.good = 0U;
    str_init(&one.allowed);
    str_addn(&one.allowed, str_cstr(allowed), allowed->len);
    steps_check(git_dir, &one, 1U, 0U);
    good = (one.good != 0U);
    str_free(&one.allowed);
    return good;
}

eGsErr_t signers_verify(GitBatch_t *b, const char *git_dir, const Oid_t *tip,
                        const Oid_t *trusted, const Oid_t *birth, int signed_base,
                        Oid_t *bad, Oid_t *good)
{
    Node_t *nodes = NULL;
    Step_t *st = NULL;
    const Node_t *nd;
    Str_t al1 = STR_INIT;
    Str_t al2 = STR_INIT;
    size_t n = 0U;
    size_t ns = 0U;
    size_t cap = 0U;
    size_t k;
    size_t guard;
    Oid_t below; /* la versione sotto quella che non vale */
    Oid_t x;
    Oid_t sx;
    Oid_t s1;
    Oid_t s2;
    Oid_t g;
    int now; /* 1: la firma di questo passo e' gia' stata verificata */
    eGsErr_t err;

    bad->len = 0U;
    below.len = 0U;
    if (good != NULL) {
        good->len = 0U;
    }
    signers_blob(b, tip, &sx);
    if (sx.len == 0U) {
        if (signed_base != 0) {
            *bad = *tip; /* mai un ritorno senza firme */
        }
        return GS_OK;
    }
    err = nodes_load(tip, trusted, &nodes, &n);
    if (err != GS_OK) {
        *bad = *tip;
        return err;
    }
    /* 1. La linea dei genitori che governano, da tip alla storia fidata o
     * alla nascita. */
    x = *tip;
    for (guard = 0U; guard <= n; guard++) {
        nd = node_find(nodes, n, &x);
        if (nd == NULL) {
            /* nella storia fidata; senza una storia fidata, o oltre il
             * limite della lettura, non si sa: non vale */
            if ((trusted == NULL) || (trusted->len == 0U) || (n >= GS_SCAN_MAX)) {
                *bad = x;
            }
            break;
        }
        signers_blob(b, &x, &sx);
        if (sx.len == 0U) {
            *bad = x;
            break;
        }
        signers_blob(b, &nd->p1, &s1);
        signers_blob(b, &nd->p2, &s2);
        now = 0;
        if ((s1.len > 0U) && (s2.len > 0U)) {
            /* Un'unione: governa il primo genitore la cui voce ammette la
             * firma. Di solito le due voci danno le stesse chiavi, e non
             * serve chiedere. */
            allowed_for(b, nd, &nd->p1, &sx, &s1, &al1);
            allowed_for(b, nd, &nd->p2, &sx, &s2, &al2);
            g = nd->p1;
            if (!str_eq(&al1, str_cstr(&al2))) {
                now = 1;
                if (signed_now(git_dir, &x, &al1)) {
                    /* il primo */
                } else if (signed_now(git_dir, &x, &al2)) {
                    g = nd->p2;
                    str_reset(&al1);
                    str_addn(&al1, str_cstr(&al2), al2.len);
                } else {
                    *bad = x;
                    break;
                }
            }
        } else if (s1.len > 0U) {
            g = nd->p1;
            allowed_for(b, nd, &g, &sx, &s1, &al1);
        } else if (s2.len > 0U) {
            g = nd->p2;
            allowed_for(b, nd, &g, &sx, &s2, &al1);
        } else {
            /* nessun genitore con la voce: e' una nascita, e deve essere
             * quella del file. Fidata per ID (D-130). */
            if ((birth != NULL) && (birth->len > 0U) && !oid_eq(&x, birth)) {
                *bad = x;
            }
            break;
        }
        if (ns == cap) {
            cap = (cap == 0U) ? 8U : (cap * 2U);
            st = xrealloc(st, cap * sizeof *st);
        }
        st[ns].x = x;
        st[ns].g = g;
        st[ns].done = (now != 0) ? 1U : 0U;
        st[ns].good = (now != 0) ? 1U : 0U;
        str_init(&st[ns].allowed);
        str_addn(&st[ns].allowed, str_cstr(&al1), al1.len);
        ns++;
        x = g;
    }
    if (guard > n) {
        *bad = *tip; /* non succede: un ciclo */
    }
    /* 2. Le firme: un processo per insieme di chiavi. Una versione che non
     * vale trovata al passo 1 e' piu' in basso di ogni firma: resta lei.
     * Altrimenti la piu' vecchia che non vale e' l'ultima dell'elenco, e
     * sotto c'e' il genitore che la governa. */
    for (k = 0U; k < ns; k++) {
        if (st[k].done == 0U) {
            steps_check(git_dir, st, ns, k);
        }
    }
    for (k = ns; (k > 0U) && (bad->len == 0U); k--) {
        if (st[k - 1U].good == 0U) {
            *bad = st[k - 1U].x;
            below = st[k - 1U].g;
        }
    }
    /* l'ultima valida serve solo se e' nuova: fuori dalla storia fidata */
    if ((good != NULL) && (below.len > 0U) && (node_find(nodes, n, &below) != NULL)) {
        *good = below;
    }
    for (k = 0U; k < ns; k++) {
        str_free(&st[k].allowed);
    }
    free(st);
    free(nodes);
    str_free(&al2);
    str_free(&al1);
    return GS_OK;
}

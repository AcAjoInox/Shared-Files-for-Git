/*
 * shared.c - la repo corrente e i suoi file shared.
 */
#include "shared.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfgtext.h"
#include "chain.h"
#include "mem.h"
#include "merge.h"
#include "msg.h"
#include "inbox.h"
#include "mutex.h"
#include "path.h"
#include "peers.h"
#include "remote.h"
#include "sha.h"
#include "sys.h"

/* Chiavi dell'attesa nel formato fino alla v0.9.0 (D-113): si leggono
 * ancora e si tolgono alla fine dell'attesa. */
#define PENDING_OLD_SOURCE 0x01U
#define PENDING_OLD_PATH   0x02U
#define PENDING_OLD_BRANCH 0x04U
#define PENDING_OLD_COMMIT 0x08U
#define PENDING_OLD_REMOTE 0x10U

static const struct {
    const char *field; /* come arriva da git, in minuscolo */
    unsigned bit;
} pending_old[] = {
    { "pendingsource", PENDING_OLD_SOURCE },
    { "pendingpath", PENDING_OLD_PATH },
    { "pendingbranch", PENDING_OLD_BRANCH },
    { "pendingcommit", PENDING_OLD_COMMIT },
    { "pendingremote", PENDING_OLD_REMOTE },
};

/* Chiave "shared.<sub>.<campo>\n<valore>" di `git config -z`. */
typedef struct {
    const char *sub;
    size_t sub_len;
    const char *field;
    const char *value;
} CfgKey_t;

/* ---- Voci ---------------------------------------------------------------- */

static void entry_free(SharedEntry_t *e)
{
    str_free(&e->name);
    str_free(&e->path);
    str_free(&e->old_paths);
    str_free(&e->branches);
    str_free(&e->peers);
    str_free(&e->pending_src);
    str_free(&e->pending_branch);
    str_free(&e->pending_path);
    str_free(&e->pending_commit);
    str_free(&e->seen_url);
    str_free(&e->auth_accepted);
    str_free(&e->auth_rejected);
}

void repo_close(Repo_t *r)
{
    size_t i;

    for (i = 0U; i < r->n; i++) {
        entry_free(&r->v[i]);
    }
    free(r->v);
    r->v = NULL;
    r->n = 0U;
    r->cap = 0U;
    str_free(&r->top);
    str_free(&r->prefix);
    str_free(&r->branch);
    str_free(&r->objfmt);
    str_free(&r->self_path);
    str_free(&r->hooks);
    str_free(&r->git_dir);
    str_free(&r->mutex_dir);
}

SharedEntry_t *repo_add(Repo_t *r)
{
    SharedEntry_t *e;

    if (r->n == r->cap) {
        r->cap = (r->cap == 0U) ? 8U : (r->cap * 2U);
        r->v = xrealloc(r->v, r->cap * sizeof *r->v);
    }
    e = &r->v[r->n];
    r->n++;
    memset(e, 0, sizeof *e); /* stringhe vuote, nessuna attesa */
    return e;
}

static SharedEntry_t *find_sub(Repo_t *r, const char *s, size_t len, int by_id)
{
    SharedEntry_t *found = NULL;
    const char *key;
    size_t i;

    for (i = 0U; (i < r->n) && (found == NULL); i++) {
        key = by_id ? r->v[i].id : str_cstr(&r->v[i].name);
        if ((strlen(key) == len) && (memcmp(key, s, len) == 0)) {
            found = &r->v[i];
        }
    }
    return found;
}

SharedEntry_t *repo_find_path(Repo_t *r, const char *path)
{
    SharedEntry_t *found = NULL;
    size_t i;

    for (i = 0U; (i < r->n) && (found == NULL); i++) {
        if (r->v[i].in_gitshared && str_eq(&r->v[i].path, path)) {
            found = &r->v[i];
        }
    }
#ifdef _WIN32
    if (found == NULL) {
        size_t hits = 0U;

        for (i = 0U; i < r->n; i++) {
            if (r->v[i].in_gitshared && path_eq_nocase(str_cstr(&r->v[i].path), path)) {
                found = &r->v[i];
                hits++;
            }
        }
        if (hits > 1U) {
            found = NULL; /* non si sa quale */
        }
    }
#endif
    return found;
}

SharedEntry_t *repo_find_name(Repo_t *r, const char *name)
{
    return find_sub(r, name, strlen(name), 0);
}

SharedEntry_t *repo_find_id(Repo_t *r, const char *id)
{
    return find_sub(r, id, strlen(id), 1);
}

int shared_is_active(const SharedEntry_t *e, const char *branch)
{
    return (branch[0] != '\0') && str_zhas(&e->branches, branch);
}

/* Le ref di refs/heads nel formato dato (--format=...), in un elenco
 * compatto. */
static eGsErr_t heads_list(const char *format, Str_t *out)
{
    const char *args[] = { "for-each-ref", format, "refs/heads", NULL };
    Str_t lines = STR_INIT;
    char *line;
    char *nl;
    eGsErr_t err = git_run(args, 0U, &lines);

    for (line = (err == GS_OK) ? lines.buf : NULL; (line != NULL) && (*line != '\0');
         line = (nl != NULL) ? (nl + 1) : NULL) {
        nl = strchr(line, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        str_addz(out, line);
    }
    str_free(&lines);
    return err;
}

eGsErr_t repo_branch_names(Str_t *out)
{
    return heads_list("--format=%(refname:short)", out);
}

/* Nome corto di una ref di refs/heads; la ref stessa se non lo e'. */
static const char *short_branch(const char *ref)
{
    static const char heads[] = "refs/heads/";

    return (strncmp(ref, heads, sizeof heads - 1U) == 0) ? (ref + (sizeof heads - 1U)) : ref;
}

int shared_branches_gone(BranchNames_t *bn, const SharedEntry_t *e, Str_t *list)
{
    const char *b;
    int gone = 1;

    if (!bn->loaded) {
        bn->loaded = 1U;
        if (repo_branch_names(&bn->names) != GS_OK) {
            str_reset(&bn->names);
            str_addz(&bn->names, ""); /* errore: nessun avviso */
        }
    }
    if ((bn->names.len == 1U) && (bn->names.buf[0] == '\0')) {
        return 0;
    }
    str_reset(list);
    for (b = str_znext(&e->branches, NULL); b != NULL; b = str_znext(&e->branches, b)) {
        if (str_zhas(&bn->names, b)) {
            gone = 0;
        }
        if (list->len > 0U) {
            str_add(list, ", ");
        }
        str_add(list, b);
    }
    return gone;
}

void branchnames_free(BranchNames_t *bn)
{
    str_free(&bn->names);
    bn->loaded = 0U;
}

/* 1 se s[0..len) sono cifre esadecimali minuscole. Si ferma alla prima che
 * non lo e', quindi anche al '\0' di una stringa piu' corta. */
static int is_hex(const char *s, size_t len)
{
    size_t i = 0U;

    while ((i < len) &&
           (((s[i] >= '0') && (s[i] <= '9')) || ((s[i] >= 'a') && (s[i] <= 'f')))) {
        i++;
    }
    return i == len;
}

static int id_is_valid(const char *s, size_t len)
{
    return (len == GS_ID_HEX_LEN) && is_hex(s, len);
}

/* Un oid: lunghezza 40 (SHA-1) o 64 (SHA-256). */
static int birth_is_valid(const char *s, size_t len)
{
    return ((len == (2U * GS_OID_RAW_SHA1)) || (len == GS_OID_HEX_MAX)) && is_hex(s, len);
}

eSharedArg_t shared_split_id(const char *s, char uuid[GS_ID_HEX_LEN + 1U],
                             const char **birth)
{
    eSharedArg_t k = SHARED_ARG_NOT_ID;
    const char *b;

    /* s[GS_ID_HEX_LEN] si legge solo se le prime GS_ID_HEX_LEN sono cifre
     * (is_hex). */
    if (id_is_valid(s, GS_ID_HEX_LEN)) {
        memcpy(uuid, s, GS_ID_HEX_LEN);
        uuid[GS_ID_HEX_LEN] = '\0';
        b = &s[GS_ID_HEX_LEN];
        if (*b == '\0') {
            k = SHARED_ARG_UUID;
        } else if (birth_is_valid(b, strlen(b))) {
            *birth = b;
            k = SHARED_ARG_SIGNED;
        } else {
            k = SHARED_ARG_BAD;
        }
    }
    return k;
}

void shared_base_parse(const char *value, char *base, char *pin)
{
    static const char word[] = " pinned ";
    const char *sep = strstr(value, word);
    const char *to = (sep != NULL) ? (sep + sizeof word - 1U) : "";
    size_t n = (sep != NULL) ? (size_t)(sep - value) : strlen(value);
    int ok;

    base[0] = '?';
    base[1] = '\0';
    pin[0] = '\0';
    ok = (sep == NULL)
             ? ((strcmp(value, "none") == 0) || birth_is_valid(value, n))
             : (birth_is_valid(value, n) && birth_is_valid(to, strlen(to)) &&
                (strlen(to) == n) && !shared_birth_is_zero(to));
    if (ok) {
        memcpy(base, value, n);
        base[n] = '\0';
        memcpy(pin, to, strlen(to) + 1U);
    }
}

int shared_birth_is_zero(const char *s)
{
    for (; *s != '\0'; s++) {
        if (*s != '0') {
            return 0;
        }
    }
    return 1;
}

void shared_null_birth(const Repo_t *r, char out[GS_OID_HEX_MAX + 1U])
{
    size_t n = str_eq(&r->objfmt, "sha256") ? GS_OID_HEX_MAX : (2U * GS_OID_RAW_SHA1);

    memset(out, '0', n);
    out[n] = '\0';
}

/* Path relativo (D-003): non vuoto, senza '/' o '\' iniziale ne' "C:", con
 * componenti che git accetta: niente "..", niente ".git" (C-31). */
static int path_is_valid(const Str_t *p)
{
    const unsigned char *c = (const unsigned char *)str_cstr(p);
    const char *s = str_cstr(p);

    if ((s[0] == '\0') || (s[0] == '/') || (s[0] == '\\') || (s[1] == ':') ||
        (p->len > GS_PATH_MAX) || shared_path_reserved(s) || !path_is_plain(s)) {
        return 0;
    }
    /* C-08: un carattere di controllo (un a capo) sfaserebbe domande e
     * risposte di cat-file --batch */
    for (; *c != 0U; c++) {
        if ((*c < 0x20U) || (*c == 0x7FU)) {
            return 0;
        }
    }
    return 1;
}

int shared_path_reserved(const char *path)
{
    return strcmp(path, ".gitshared") == 0;
}

eGsErr_t shared_new_id(char id[GS_ID_HEX_LEN + 1U])
{
    static const char digits[] = "0123456789abcdef";
    uint8_t raw[GS_ID_RAW_LEN];
    size_t i;
    eGsErr_t err = sys_random(raw, sizeof raw);

    if (err == GS_OK) {
        raw[6] = (uint8_t)((raw[6] & 0x0FU) | 0x40U); /* versione 4 */
        raw[8] = (uint8_t)((raw[8] & 0x3FU) | 0x80U); /* variante RFC 4122 */
        for (i = 0U; i < GS_ID_RAW_LEN; i++) {
            id[2U * i] = digits[raw[i] >> 4U];
            id[(2U * i) + 1U] = digits[raw[i] & 0x0FU];
        }
        id[GS_ID_HEX_LEN] = '\0';
    }
    return err;
}

/* ---- Lettura della configurazione --------------------------------------- */

/*
 * Divide "shared.<sub>.<campo>\n<valore>". Il sub puo' contenere punti:
 * il campo e' cio' che segue l'ultimo punto della chiave (§6.3).
 */
static int split_key(const char *rec, CfgKey_t *k)
{
    static const char prefix[] = "shared.";
    const size_t plen = sizeof prefix - 1U;
    const char *nl = strchr(rec, '\n');
    const char *end = (nl != NULL) ? nl : (rec + strlen(rec));
    const char *dot = NULL;
    const char *c;
    int ok = 0;

    if ((nl != NULL) && ((size_t)(end - rec) > plen) &&
        (strncmp(rec, prefix, plen) == 0)) {
        for (c = rec + plen; c < end; c++) {
            if (*c == '.') {
                dot = c;
            }
        }
        if ((dot != NULL) && (dot > (rec + plen))) {
            k->sub = rec + plen;
            k->sub_len = (size_t)(dot - k->sub);
            k->field = dot + 1;
            k->value = nl + 1;
            ok = 1;
        }
    }
    return ok;
}

/* 1 se il campo della chiave e' `name` (il campo termina con '\n'). */
static int field_is(const CfgKey_t *k, const char *name)
{
    size_t n = strlen(name);

    return (strncmp(k->field, name, n) == 0) && (k->field[n] == '\n');
}

/* Record di .gitshared: sezione per nome. */
static void parse_gitshared_rec(Repo_t *r, const char *rec, int with_branches)
{
    CfgKey_t k;
    SharedEntry_t *e;

    if (split_key(rec, &k) != 0) {
        e = find_sub(r, k.sub, k.sub_len, 0);
        if (e == NULL) {
            e = repo_add(r);
            str_addn(&e->name, k.sub, k.sub_len);
            e->in_gitshared = 1U;
        }
        if (field_is(&k, "id")) {
            if (id_is_valid(k.value, strlen(k.value))) {
                memcpy(e->id, k.value, GS_ID_HEX_LEN + 1U);
            } else {
                e->id[0] = '\0';
            }
        } else if (field_is(&k, "birth")) {
            /* D-130: zero = non ancora nota, come assente */
            e->birth[0] = '\0';
            e->birth_bad = 0U;
            if (!birth_is_valid(k.value, strlen(k.value))) {
                e->birth_bad = 1U;
            } else {
                memcpy(e->birth, k.value, strlen(k.value) + 1U);
            }
        } else if (field_is(&k, "path")) {
            str_reset(&e->path);
            str_add(&e->path, k.value);
        } else if (field_is(&k, "base")) {
            shared_base_parse(k.value, e->base, e->base_pin);
        } else if (field_is(&k, "oldpath")) {
            str_addz(&e->old_paths, k.value); /* D-101 */
        } else if (with_branches && field_is(&k, "branch")) {
            str_addz(&e->branches, k.value);
        } else {
            /* altri campi (url: fase 2) */
        }
    }
}

/* Copia in out la riga che inizia in p; ritorna l'inizio della successiva
 * (o la fine della stringa). */
static const char *pending_line(const char *p, Str_t *out)
{
    const char *nl = strchr(p, '\n');
    size_t n = (nl != NULL) ? (size_t)(nl - p) : strlen(p);

    str_reset(out);
    str_addn(out, p, n);
    return (nl != NULL) ? (nl + 1) : (p + n);
}

/*
 * Valore di shared.<id>.pending (D-113): "<op>\n<path>\n<branch>\n
 * <remote>\n<commit>\n<sorgente>", campi vuoti dove non servono; la
 * sorgente, path o URL, per ultima: e' il resto del valore. Senza '\n' e'
 * il formato fino alla v0.9.0, con solo l'operazione e i campi nelle
 * chiavi pendingXxx.
 */
static void parse_pending(SharedEntry_t *e, const char *value)
{
    static const char *const ops[] = { "", "set", "link", "unlink" };
    Str_t op = STR_INIT;
    Str_t remote = STR_INIT;
    const char *p = pending_line(value, &op);
    unsigned i;

    e->pending = SHARED_PENDING_NONE;
    for (i = 1U; i < (sizeof ops / sizeof ops[0]); i++) {
        if (str_eq(&op, ops[i])) {
            e->pending = i & 0x3U; /* bitfield di 2 bit (C-17) */
        }
    }
    if (strchr(value, '\n') != NULL) {
        e->pending_packed = 1U;
        p = pending_line(p, &e->pending_path);
        p = pending_line(p, &e->pending_branch);
        p = pending_line(p, &remote);
        p = pending_line(p, &e->pending_commit);
        str_reset(&e->pending_src);
        str_add(&e->pending_src, p);
        e->pending_remote = str_eq(&remote, "true") ? 1U : 0U;
    }
    str_free(&remote);
    str_free(&op);
}

int shared_pending_value(Str_t *v, const char *op, const char *path,
                         const char *branch, const char *src, int remote,
                         const char *commit)
{
    int ok = (strchr(path, '\n') == NULL) && (strchr(branch, '\n') == NULL);

    str_reset(v);
    if (ok) {
        str_addf(v, "%s\n%s\n%s\n%s\n%s\n%s", op, path, branch,
                 (src == NULL) ? "" : ((remote != 0) ? "true" : "false"),
                 (commit == NULL) ? "" : commit,
                 (src == NULL) ? "" : src);
    }
    return ok;
}

/* Chiave pendingXxx del formato fino alla v0.9.0: si ricorda che c'e',
 * per toglierla, ma il valore conta solo senza il formato nuovo, che
 * puo' arrivare prima o dopo. 1 se il campo era una di quelle chiavi. */
static int parse_pending_old(SharedEntry_t *e, const CfgKey_t *k)
{
    unsigned bit = 0U;
    Str_t *dst = NULL;
    size_t i;

    for (i = 0U; (bit == 0U) && (i < (sizeof pending_old / sizeof pending_old[0])); i++) {
        if (field_is(k, pending_old[i].field)) {
            bit = pending_old[i].bit;
        }
    }
    if (bit != 0U) {
        e->pending_legacy = (e->pending_legacy | bit) & 0x1FU; /* 5 bit */
        if (bit == PENDING_OLD_SOURCE) {
            dst = &e->pending_src;
        } else if (bit == PENDING_OLD_PATH) {
            dst = &e->pending_path;
        } else if (bit == PENDING_OLD_BRANCH) {
            dst = &e->pending_branch;
        } else if (bit == PENDING_OLD_COMMIT) {
            dst = &e->pending_commit;
        } else {
            /* PENDING_OLD_REMOTE: un flag, non una stringa */
        }
        if (e->pending_packed == 0U) {
            if (dst != NULL) {
                str_reset(dst);
                str_add(dst, k->value);
            } else {
                e->pending_remote = (strcmp(k->value, "true") == 0) ? 1U : 0U;
            }
        }
    }
    return bit != 0U;
}

/* Record di .git/config (scope locale): sezione per ID. I nomi delle
 * variabili arrivano in minuscolo da git ("pendingsource"). */
/* shared.<id>.unsigned (D-133): "<versione>" o "<versione> <ultima
 * valida>". Un valore malformato vale come nessuna. */
static void parse_unsigned(SharedEntry_t *e, const char *value)
{
    const char *sp = strchr(value, ' ');
    size_t n1 = (sp != NULL) ? (size_t)(sp - value) : strlen(value);

    e->unsigned_v[0] = '\0';
    e->unsigned_good[0] = '\0';
    if (!birth_is_valid(value, n1)) {
        return;
    }
    memcpy(e->unsigned_v, value, n1);
    e->unsigned_v[n1] = '\0';
    if ((sp != NULL) && birth_is_valid(sp + 1, strlen(sp + 1))) {
        memcpy(e->unsigned_good, sp + 1, strlen(sp + 1) + 1U);
    }
}

static void parse_local_rec(Repo_t *r, const char *rec)
{
    CfgKey_t k;
    SharedEntry_t *e;

    if ((split_key(rec, &k) != 0) && id_is_valid(k.sub, k.sub_len)) {
        e = find_sub(r, k.sub, k.sub_len, 1);
        if (e == NULL) {
            e = repo_add(r);
            memcpy(e->id, k.sub, GS_ID_HEX_LEN);
            e->id[GS_ID_HEX_LEN] = '\0';
        }
        e->in_config = 1U;
        if (field_is(&k, "pending")) {
            parse_pending(e, k.value);
        } else if (parse_pending_old(e, &k)) {
            /* gia' letto */
        } else if (field_is(&k, "branch")) {
            str_addz(&e->branches, k.value);
        } else if (field_is(&k, "peer")) {
            str_addz(&e->peers, k.value);
        } else if (field_is(&k, "authorityseen")) {
            /* D-112: un valore malformato vale come mai visto */
            (void)remote_seen_parse(k.value, &e->seen_url, &e->seen_at);
        } else if (field_is(&k, "authorityaccepted")) {
            str_addz(&e->auth_accepted, k.value); /* D-111 */
        } else if (field_is(&k, "authorityrejected")) {
            str_addz(&e->auth_rejected, k.value);
        } else if (field_is(&k, "birth")) {
            /* D-130: un valore malformato o zero vale come mai calcolata */
            if (birth_is_valid(k.value, strlen(k.value)) &&
                !shared_birth_is_zero(k.value)) {
                memcpy(e->birth_seen, k.value, strlen(k.value) + 1U);
            }
        } else if (field_is(&k, "toannounce")) {
            /* U-01: un valore malformato vale come nessuna */
            if (birth_is_valid(k.value, strlen(k.value))) {
                memcpy(e->to_announce, k.value, strlen(k.value) + 1U);
            }
        } else if (field_is(&k, "unsigned")) {
            /* D-133: un valore malformato vale come nessuna */
            parse_unsigned(e, k.value);
        } else {
            /* campi sconosciuti: ignorati */
        }
    }
}

/* Lettura in C di .gitshared (D-138): ogni chiave della sezione "shared"
 * diventa il record che darebbe "git config -z --get-regexp ^shared\.":
 * "shared.<sotto>.<chiave>\n<valore>", senza "\n<valore>" per una chiave
 * senza "=" (che parse_gitshared_rec scarta, come con git). */
typedef struct {
    Repo_t *r;
    int with_branches;
    Str_t rec;
} GsLoad_t;

static void gitshared_key_fn(void *ctx, const char *sect, const char *sub,
                             const char *key, const char *val)
{
    GsLoad_t *l = ctx;

    if (strcmp(sect, "shared") != 0) {
        return; /* altre sezioni (include, ...): git config -f non le segue */
    }
    str_reset(&l->rec);
    str_add(&l->rec, "shared.");
    if (sub != NULL) {
        str_add(&l->rec, sub);
        str_addch(&l->rec, '.');
    }
    str_add(&l->rec, key);
    if (val != NULL) {
        str_addch(&l->rec, '\n');
        str_add(&l->rec, val);
    }
    parse_gitshared_rec(l->r, str_cstr(&l->rec), l->with_branches);
}

/*
 * L'oid del blob che git farebbe del testo di .gitshared, in
 * r->gitshared_wt, senza processi (B-61): head_base lo confronta con
 * HEAD:.gitshared. Gli a capo CRLF diventano LF, come fa git con
 * core.autocrlf: per git config il testo e' lo stesso, e con le stesse
 * voci la scorciatoia e' giusta. Se il blob di HEAD ha CRLF non coincide:
 * si legge da HEAD, solo piu' lento. Formato degli oid ignoto: len 0.
 */
static void gitshared_blob_oid(Repo_t *r, const Str_t *text)
{
    Str_t lf = STR_INIT;
    Str_t hdr = STR_INIT;
    const Str_t *src = text;
    Sha_t sha;
    size_t i;
    unsigned rawlen = 0U;

    r->gitshared_wt.len = 0U;
    if (str_eq(&r->objfmt, "sha1")) {
        rawlen = SHA1_LEN;
    } else if (str_eq(&r->objfmt, "sha256")) {
        rawlen = SHA256_LEN;
    } else {
        return;
    }
    if ((text->len > 0U) && (memchr(text->buf, '\r', text->len) != NULL)) {
        for (i = 0U; i < text->len; i++) {
            if ((text->buf[i] != '\r') || ((i + 1U) == text->len) ||
                (text->buf[i + 1U] != '\n')) {
                str_addch(&lf, text->buf[i]);
            }
        }
        src = &lf;
    }
    str_addf(&hdr, "blob %lu", (unsigned long)src->len);
    sha_init(&sha, rawlen);
    sha_update(&sha, str_cstr(&hdr), hdr.len + 1U); /* con lo '\0' */
    sha_update(&sha, str_cstr(src), src->len);
    sha_final(&sha, r->gitshared_wt.raw);
    r->gitshared_wt.len = (uint8_t)rawlen;
    str_free(&hdr);
    str_free(&lf);
}

/*
 * Il file in C: 1 se letto (anche se non c'e': nessuna chiave, come git),
 * 0 se il parser rinuncia e serve git config. Il parser puo' rinunciare a
 * meta' file, dopo aver gia' passato delle chiavi: per non lasciare voci
 * che il ripiego aggiungerebbe di nuovo, la prima lettura va in una repo di
 * prova, e solo se tutto torna il testo si rilegge nella repo vera
 * (microsecondi, nessun processo). Letto, anche l'oid del blob.
 */
static int gitshared_read_c(Repo_t *r, const char *path, int with_branches)
{
    char buf[4096];
    FILE *f = sys_fopen(path, "rb");
    Str_t text = STR_INIT;
    GsLoad_t l;
    Repo_t tmp = REPO_INIT;
    size_t got;
    int ok;

    r->gitshared_wt.len = 0U;
    if (f == NULL) {
        return !sys_is_dir(path); /* assente: nessuna chiave, come git */
    }
    while ((got = fread(buf, 1U, sizeof buf, f)) > 0U) {
        str_addn(&text, buf, got);
    }
    ok = !ferror(f);
    (void)fclose(f);
    /* Un byte nullo non e' testo: lo giudica git config. */
    ok = ok && ((text.len == 0U) || (memchr(text.buf, '\0', text.len) == NULL));
    l.with_branches = with_branches;
    str_init(&l.rec);
    l.r = &tmp;
    ok = ok && cfg_text_parse(&text, gitshared_key_fn, &l);
    if (ok) {
        l.r = r;
        ok = cfg_text_parse(&text, gitshared_key_fn, &l);
    }
    if (ok) {
        gitshared_blob_oid(r, &text);
    }
    repo_close(&tmp);
    str_free(&l.rec);
    str_free(&text);
    return ok;
}

/* .gitshared con git config: un blob, o un file che il parser in C non
 * tratta con sicurezza. */
static eGsErr_t gitshared_read_git(Repo_t *r, const char *src, int is_blob,
                                   int with_branches)
{
    const char *args[] = { "config", "-z", is_blob ? "--blob" : "-f", src,
                           "--get-regexp", "^shared\\.", NULL };
    Str_t rec = STR_INIT;
    Proc_t p;
    int code = 0;
    eGsErr_t err = git_start(&p, args, is_blob ? PROC_STDERR_NULL : 0U);

    if (err == GS_OK) {
        while (proc_read(&p, '\0', &rec) != 0) {
            parse_gitshared_rec(r, str_cstr(&rec), with_branches);
        }
        err = proc_finish(&p, &code);
        /* 0 = trovato, 1 = nessuna chiave o file assente, altro = file non
         * valido (verificato con git 2.43). Un blob illeggibile vale vuoto. */
        if ((err == GS_OK) && (code > 1) && !is_blob) {
            err = GS_ERR_FORMAT;
        }
    }
    str_free(&rec);
    return err;
}

/* Quali voci di .gitshared sono valide: id, path e nascita ben formati. */
static void gitshared_check(Repo_t *r)
{
    SharedEntry_t *e;
    size_t i;

    for (i = 0U; i < r->n; i++) {
        e = &r->v[i];
        if (e->in_gitshared) {
            /* una nascita della lunghezza sbagliata per questa repo non vale
             * (D-033): l'algoritmo si conosce solo per la repo aperta */
            if ((e->birth[0] != '\0') && (r->objfmt.len > 0U) &&
                ((strlen(e->birth) == GS_OID_HEX_MAX) != str_eq(&r->objfmt, "sha256"))) {
                e->birth_bad = 1U;
            }
            e->valid = (e->id[0] != '\0') && path_is_valid(&e->path) && (e->birth_bad == 0U);
        }
    }
}

eGsErr_t repo_load_gitshared(Repo_t *r, const char *src, int is_blob,
                             int with_branches)
{
    eGsErr_t err = GS_OK;

    /* Il file del working tree si legge in C, senza processi (D-138); un
     * blob, o un file che il parser non tratta con sicurezza, con git
     * config come prima. */
    if (is_blob || !gitshared_read_c(r, src, with_branches)) {
        err = gitshared_read_git(r, src, is_blob, with_branches);
    }
    gitshared_check(r);
    return err;
}

/* Divide l'output di rev-parse (una riga per valore; il prefisso puo'
 * essere una riga vuota). Con hooks != NULL ci sono altre due righe, la
 * cartella degli hook e la cartella .git (git_dir). */
static eGsErr_t parse_locate(const Str_t *out, int code, Str_t *top,
                             Str_t *prefix, Str_t *objfmt, Str_t *hooks,
                             Str_t *git_dir)
{
    Str_t *const dst[] = { top, prefix, objfmt, hooks, git_dir };
    const size_t want = (hooks != NULL) ? 5U : 3U;
    const char *line[5];
    const char *nl;
    size_t n = 1U;
    size_t k;
    eGsErr_t err = GS_ERR_NOT_REPO; /* anche dentro .git: nessun worktree */

    line[0] = str_cstr(out);
    while ((n < want) && ((nl = strchr(line[n - 1U], '\n')) != NULL)) {
        line[n] = nl + 1;
        n++;
    }
    /* tutte le righe, e la prima (la radice) non vuota */
    if ((code == 0) && (n == want) && (line[1] > (line[0] + 1))) {
        for (k = 0U; k < want; k++) {
            if ((k + 1U) < want) {
                str_addn(dst[k], line[k], (size_t)(line[k + 1U] - line[k]) - 1U);
            } else {
                str_add(dst[k], line[k]);
            }
            if (k >= 2U) {
                str_trim_eol(dst[k]);
            }
        }
        err = GS_OK;
    }
    return err;
}

eGsErr_t repo_locate(const char *dir, Str_t *top, Str_t *prefix,
                     Str_t *objfmt)
{
    const char *args[] = { "-C", dir, "rev-parse", "--show-toplevel",
                           "--show-prefix", "--show-object-format", NULL };
    Str_t out = STR_INIT;
    int code = 0;
    eGsErr_t err = git_capture(args, PROC_STDERR_NULL, &out, &code);

    if (err == GS_OK) {
        err = parse_locate(&out, code, top, prefix, objfmt, NULL, NULL);
    }
    str_free(&out);
    return err;
}

/* Uscita di "git config -z --show-scope": record "scope\0chiave\nvalore\0".
 * Le sezioni per ID contano solo se locali. */
static void parse_config(Repo_t *r, const Str_t *out)
{
    const char *rec = str_cstr(out);
    const char *end = rec + out->len;
    const char *scope;

    while (rec < end) {
        scope = rec;
        rec += strlen(rec) + 1U;
        if (rec < end) {
            if (strncmp(rec, "shared.mutexdir\n", 16U) == 0) {
                /* D-147: vale a ogni livello (di solito globale: e' la
                 * stessa per tutte le repo); l'ultimo letto vince, come
                 * in git */
                str_reset(&r->mutex_dir);
                str_add(&r->mutex_dir, rec + 16U);
            } else if (strcmp(scope, "local") != 0) {
                /* chiavi fuori dal livello locale: ignorate */
            } else if (strncmp(rec, "shared.selfpath\n", 16U) == 0) {
                str_reset(&r->self_path);
                str_add(&r->self_path, rec + 16U);
            } else if ((strncmp(rec, "shared.peerupdate", 17U) == 0) &&
                       ((rec[17] == '\n') || (rec[17] == '\0'))) {
                /* D-115: senza valore e' vera */
                r->no_peer_update =
                    ((rec[17] == '\n') && cfg_text_is_false(rec + 18U)) ? 1U : 0U;
            } else {
                parse_local_rec(r, rec);
            }
            rec += strlen(rec) + 1U;
        }
    }
}

eGsErr_t repo_open(Repo_t *r)
{
    /* La cartella degli hook nello stesso processo: assoluta, perche'
     * relativa sarebbe rispetto alla cartella corrente (git >= 2.31). */
    static const char *const a_top[] = { "rev-parse", "--show-toplevel",
                                         "--show-prefix",
                                         "--show-object-format",
                                         "--path-format=absolute",
                                         "--git-path", "hooks",
                                         "--git-dir", NULL };
    static const char *const a_head[] = { "symbolic-ref", "-q", "HEAD", NULL };
    static const char *const a_cfg[] = { "config", "-z", "--show-scope",
                                         "--get-regexp", "^shared\\.", NULL };
    enum { P_TOP = 0, P_HEAD, P_CFG, P_N };
    static const char *const *const args[P_N] = { a_top, a_head, a_cfg };
    static const unsigned flags[P_N] = { PROC_STDERR_NULL, PROC_STDERR_NULL, 0U };
    Proc_t p[P_N];
    Str_t out = STR_INIT;
    Str_t file = STR_INIT;
    const char *branch;
    unsigned started = 0U; /* p[0..started) sono partiti */
    unsigned closed = 0U;  /* p[0..closed) sono gia' raccolti */
    int code = 0;
    eGsErr_t err = GS_OK;

    /* Tre processi indipendenti avviati insieme: su Windows l'avvio di un
     * processo e' il costo dominante (§6.1). */
    while ((err == GS_OK) && (started < (unsigned)P_N)) {
        err = git_start(&p[started], args[started], flags[started]);
        if (err == GS_OK) {
            started++;
        }
    }

    if (err == GS_OK) {
        closed = (unsigned)P_TOP + 1U;
        err = proc_collect(&p[P_TOP], &out, &code);
    }
    if (err == GS_OK) {
        err = parse_locate(&out, code, &r->top, &r->prefix, &r->objfmt,
                           &r->hooks, &r->git_dir);
    }
    if (err == GS_OK) {
        vec_set_git_dir(str_cstr(&r->git_dir)); /* memoria degli assi (D-142) */
    }
    /* .gitshared mentre gli altri due processi finiscono. */
    if (err == GS_OK) {
        str_addf(&file, "%s/.gitshared", str_cstr(&r->top));
        err = repo_load_gitshared(r, str_cstr(&file), 0, 0);
    }
    if (err == GS_OK) {
        closed = (unsigned)P_HEAD + 1U;
        err = proc_collect(&p[P_HEAD], &out, &code);
    }
    if (err == GS_OK) {
        str_trim_eol(&out);
        branch = short_branch(str_cstr(&out));
        if ((code == 0) && (branch != str_cstr(&out))) {
            str_add(&r->branch, branch); /* altrimenti HEAD staccata */
        }
        closed = (unsigned)P_CFG + 1U;
        err = proc_collect(&p[P_CFG], &out, &code);
    }
    if (err == GS_OK) {
        if (code > 1) {
            err = GS_ERR_FORMAT; /* config non valido: git ha gia' detto dove */
        } else {
            parse_config(r, &out);
        }
    }

    for (; closed < started; closed++) {
        (void)proc_finish(&p[closed], &code);
    }
    str_free(&file);
    str_free(&out);
    return err;
}

/* ---- Operazioni in attesa (REQ-F-023) ----------------------------------- */

/* "git config <a1> <a2> [<a3>]" (a3 puo' essere NULL). */
static eGsErr_t config_run(const char *a1, const char *a2, const char *a3)
{
    const char *args[] = { "config", a1, a2, a3, NULL };

    return git_run(args, 0U, NULL);
}

/* Chiave "shared.<id>.<field>". */
static void key_of(Str_t *key, const char *id, const char *field)
{
    str_reset(key);
    str_addf(key, "shared.%s.%s", id, field);
}

/* Branch del comando in attesa (D-077); se non registrato, il corrente. */
static const Str_t *pending_branch(const Repo_t *r, const SharedEntry_t *e)
{
    return (e->pending_branch.len > 0U) ? &e->pending_branch : &r->branch;
}

/* Branch attivi: copia del default (D-057); se manca, il branch del
 * comando (D-077). */
static eGsErr_t copy_branches(const Repo_t *r, SharedEntry_t *e,
                              const SharedEntry_t *committed)
{
    const char *unset_args[] = { "config", "--unset-all", NULL, NULL };
    const Str_t *list = &committed->branches;
    const Str_t *fallback = pending_branch(r, e);
    Str_t current = STR_INIT;
    Str_t key = STR_INIT;
    Str_t ignored = STR_INIT;
    const char *br;
    int code = 0;
    eGsErr_t err;

    if (list->len == 0U) {
        if (fallback->len > 0U) {
            str_addz(&current, str_cstr(fallback));
        } else {
            msg_warning(MSG_WARN_NO_BRANCH, str_cstr(&committed->name), e->id);
        }
        list = &current;
    }
    key_of(&key, e->id, "branch");
    unset_args[2] = str_cstr(&key);
    err = git_capture(unset_args, 0U, &ignored, &code); /* 5 = non c'era */
    str_reset(&e->branches);
    for (br = str_znext(list, NULL); (br != NULL) && (err == GS_OK);
         br = str_znext(list, br)) {
        err = config_run("--add", str_cstr(&key), br);
        str_addz(&e->branches, br);
    }
    str_free(&ignored);
    str_free(&key);
    str_free(&current);
    return err;
}

/*
 * Toglie shared.<id>.<field>: tutte le righe, o con value solo quelle con
 * quel valore esatto. Niente da togliere (codice 5) non e' un errore, cosi'
 * il completamento si puo' ripetere. --unset-all (C-09): con --unset il
 * codice 5 vuol dire sia "chiave assente" sia "piu' righe", e due righe non
 * si toglierebbero mai.
 */
static eGsErr_t config_unset(const char *id, const char *field, const char *value)
{
    const char *all[] = { "config", "--unset-all", NULL, NULL };
    const char *one[] = { "config", "--fixed-value", "--unset-all", NULL, value, NULL };
    Str_t key = STR_INIT;
    Str_t out = STR_INIT;
    int code = 0;
    eGsErr_t err;

    key_of(&key, id, field);
    all[2] = str_cstr(&key);
    one[3] = str_cstr(&key);
    err = git_capture((value != NULL) ? one : all, PROC_STDERR_NULL, &out, &code);
    if ((err == GS_OK) && (code != 0) && (code != 5)) {
        err = GS_ERR_GIT;
    }
    str_free(&out);
    str_free(&key);
    return err;
}

/* Chiave della decisione su un'autorita' (D-111). */
static const char *auth_field(int accepted)
{
    return (accepted != 0) ? "authorityAccepted" : "authorityRejected";
}

eGsErr_t repo_auth_add(SharedEntry_t *e, int accepted, const char *value)
{
    Str_t key = STR_INIT;
    eGsErr_t err;

    key_of(&key, e->id, auth_field(accepted));
    err = config_run("--add", str_cstr(&key), value);
    if (err == GS_OK) {
        str_addz((accepted != 0) ? &e->auth_accepted : &e->auth_rejected, value);
    }
    str_free(&key);
    return err;
}

eGsErr_t repo_auth_drop(const char *id, int accepted, const char *value)
{
    return config_unset(id, auth_field(accepted), value);
}

/* Aggiunge la ref all'elenco se c'e' (porta a un commit). */
static void ref_if_there(GitBatch_t *b, const char *ref, Str_t *refs)
{
    Oid_t oid;

    if (git_batch_query(b, ref, &oid) == GIT_OBJ_COMMIT) {
        str_addz(refs, ref);
    }
}

/* Toglie la ref temporanea del fetch di un link, se c'e'. */
static void drop_incoming(GitBatch_t *b, const char *id)
{
    Str_t ref = STR_INIT;
    Str_t del = STR_INIT;

    peers_incoming_ref(&ref, id, 0U);
    ref_if_there(b, str_cstr(&ref), &del);
    if (del.len > 0U) {
        (void)git_delete_refs(&del);
    }
    str_free(&del);
    str_free(&ref);
}

/* Fine dell'attesa: per ultima, cosi' un'interruzione si puo' ripetere. */
static eGsErr_t end_pending(SharedEntry_t *e)
{
    /* Una chiave sola (D-113). Le chiavi del formato fino alla v0.9.0,
     * se ci sono, dopo: senza "pending" sono ignorate (D-077). */
    eGsErr_t err = config_unset(e->id, "pending", NULL);
    size_t i;

    for (i = 0U; (err == GS_OK) && (i < (sizeof pending_old / sizeof pending_old[0])); i++) {
        if ((e->pending_legacy & pending_old[i].bit) != 0U) {
            err = config_unset(e->id, pending_old[i].field, NULL);
        }
    }
    if (err == GS_OK) {
        e->pending_packed = 0U;
        e->pending_legacy = 0U;
        e->pending_remote = 0U;
        e->pending = SHARED_PENDING_NONE;
        e->in_config = 1U;
        str_reset(&e->pending_src);
        str_reset(&e->pending_path);
        str_reset(&e->pending_branch);
        str_reset(&e->pending_commit);
    }
    return err;
}

static eGsErr_t complete_set(const Repo_t *r, SharedEntry_t *e,
                             const SharedEntry_t *committed, const Oid_t *blob,
                             GitBatch_t *b)
{
    Str_t ref = STR_INIT;
    Oid_t tip;
    eGsErr_t err = copy_branches(r, e, committed);

    if (err == GS_OK) {
        chain_ref(&ref, e->id);
        if (git_batch_query(b, str_cstr(&ref), &tip) != GIT_OBJ_COMMIT) {
            err = chain_create_first(b, e->id, blob, str_cstr(&committed->name));
            if (err != GS_OK) {
                msg_error(MSG_ERR_CHAIN, str_cstr(&committed->name));
            }
        }
    }
    if (err == GS_OK) {
        err = end_pending(e);
    }
    str_free(&ref);
    return err;
}

/* Catena di un link: la ref temporanea del fetch fatto al comando diventa
 * refs/shared/<id>. t = T. */
static eGsErr_t link_chain(const SharedEntry_t *e, const SharedEntry_t *committed,
                           GitBatch_t *b, Oid_t *t)
{
    PeerTally_t tally = { 0U, 0U, 0U };
    Str_t ref = STR_INIT;
    Str_t incoming = STR_INIT;
    Str_t src = STR_INIT;
    uint8_t ok = 0U;
    eGsErr_t err = GS_OK;

    chain_ref(&ref, e->id);
    peers_incoming_ref(&incoming, e->id, 0U);
    if (git_batch_query(b, str_cstr(&ref), t) != GIT_OBJ_COMMIT) {
        if (git_batch_query(b, str_cstr(&incoming), t) != GIT_OBJ_COMMIT) {
            /* ref temporanea persa: si rifa' il fetch dalla sorgente */
            str_addz(&src, str_cstr(&e->pending_src));
            peers_fetch(str_cstr(&committed->path), e->id, &src, &ok, &tally);
        }
        if (git_batch_query(b, str_cstr(&incoming), t) != GIT_OBJ_COMMIT) {
            msg_error(MSG_ERR_CHAIN, str_cstr(&committed->name));
            err = GS_ERR_GIT;
        } else {
            err = git_update_ref(str_cstr(&ref), t, NULL, "git shared: link");
        }
    }
    if (err == GS_OK) {
        drop_incoming(b, e->id);
    }
    str_free(&src);
    str_free(&incoming);
    str_free(&ref);
    return err;
}

/*
 * Link remoto (D-106): chi riceve dal creatore non e' un peer di nessuno e
 * il creatore non registra nulla. Le versioni arrivano dal creatore, con
 * pull (D-110). Se la catena viene dall'autorita' (D-111: l'ultimo sovrano,
 * o il creatore), la sua punta e' anche l'ultima versione vista; da una
 * copia no. Gli URL si confrontano in forma normale (D-112, P-04).
 */
static void link_remote_seen(const SharedEntry_t *e, GitBatch_t *b, const Oid_t *t)
{
    Str_t url = STR_INIT;
    Str_t ref = STR_INIT;
    int sovereign = 0;

    if ((auth_target(b, t, &url, &sovereign) == GS_OK) && (url.len > 0U) &&
        remote_same(str_cstr(&url), str_cstr(&e->pending_src))) {
        remote_seen_ref(&ref, e->id);
        if (git_set_ref(str_cstr(&ref), t, "git shared: link") == GS_OK) {
            (void)remote_seen_write(e->id, str_cstr(&url), NULL, NULL);
        }
    }
    str_free(&ref);
    str_free(&url);
}

/*
 * Membership di un link: i peer della sorgente piu' la sorgente, senza se'.
 * B-38: la sorgente per prima, poi i suoi peer finche' c'e' posto. Il gruppo
 * cresciuto tra il comando (che l'ha controllato) e il commit non lascia
 * un'attesa che non si chiude piu': i peer in piu' restano fuori, e lo si
 * dice.
 */
static eGsErr_t link_members(const Repo_t *r, SharedEntry_t *e,
                             const SharedEntry_t *committed)
{
    /* aggiunge senza duplicare, anche se ripetuto */
    const char *add[] = { "config", "--replace-all", "--fixed-value", NULL, NULL,
                          NULL, NULL };
    Str_t theirs = STR_INIT;
    Str_t all = STR_INIT;
    Str_t key = STR_INIT;
    const char *p;
    unsigned left = 0U; /* peer rimasti fuori per il limite */
    eGsErr_t err = GS_OK;

    if (peers_of(str_cstr(&e->pending_src), e->id, &theirs) != GS_OK) {
        msg_warning(MSG_WARN_PEER_UNREACHABLE, str_cstr(&committed->path),
                    str_cstr(&e->pending_src));
    }
    str_addz(&all, str_cstr(&e->pending_src));
    for (p = str_znext(&theirs, NULL); p != NULL; p = str_znext(&theirs, p)) {
        if (!str_zhas(&all, p)) {
            str_addz(&all, p);
        }
    }
    key_of(&key, e->id, "peer");
    add[3] = str_cstr(&key);
    for (p = str_znext(&all, NULL); (p != NULL) && (err == GS_OK);
         p = str_znext(&all, p)) {
        if (str_eq(&r->top, p) || str_zhas(&e->peers, p)) {
            /* se stessa, o c'e' gia' */
        } else if (str_zcount(&e->peers) >= GS_PEER_MAX) {
            left++;
        } else {
            add[4] = p;
            add[5] = p;
            err = git_run(add, 0U, NULL);
            str_addz(&e->peers, p);
        }
    }
    if ((err == GS_OK) && (left > 0U)) {
        msg_warning(MSG_WARN_PEERS_LEFT_OUT, str_cstr(&committed->path), left,
                    GS_PEER_MAX);
    }
    str_free(&key);
    str_free(&all);
    str_free(&theirs);
    return err;
}

/*
 * Versioni pubblicate tra il comando e il commit di un link (D-100): chi le
 * ha pubblicate non conosceva ancora questa repo e non l'ha avvisata. Per
 * ogni peer con una T diversa, un avviso a se stessi a nome suo: le riceve
 * il primo comando che ricava lo stato (receive.h). Niente fetch qui, che
 * puo' girare dentro un hook (come D-099).
 */
static void link_notices(const Repo_t *r, const SharedEntry_t *e, const Oid_t *t)
{
    const size_t n = str_zcount(&e->peers);
    Oid_t *tips;
    const char *p;
    size_t k;

    if (n > 0U) {
        tips = xmalloc(n * sizeof *tips);
        peers_tips(e->id, &e->peers, tips);
        for (k = 0U, p = str_znext(&e->peers, NULL); p != NULL;
             k++, p = str_znext(&e->peers, p)) {
            if ((tips[k].len > 0U) && !oid_eq(&tips[k], t)) {
                (void)inbox_add(str_cstr(&r->top), e->id, &tips[k], p);
            }
        }
        free(tips);
    }
}

/*
 * Completa un link (REQ-F-002, D-059): catena dalla ref temporanea del
 * fetch fatto al comando, membership (peer della sorgente + la sorgente),
 * annuncio ai peer. Per un link remoto (D-106) solo la catena.
 */
static eGsErr_t complete_link(const Repo_t *r, SharedEntry_t *e,
                              const SharedEntry_t *committed, GitBatch_t *b)
{
    PeerTally_t tally = { 0U, 0U, 0U };
    Oid_t t;
    eGsErr_t err = copy_branches(r, e, committed);

    if (err == GS_OK) {
        err = link_chain(e, committed, b, &t);
    }
    if ((err == GS_OK) && (e->pending_remote != 0U)) {
        link_remote_seen(e, b, &t);
    } else if (err == GS_OK) {
        err = link_members(r, e, committed);
        if (err == GS_OK) {
            /* Annuncio: ogni peer aggiunge questa repo ai propri
             * (REQ-F-002). Un peer irraggiungibile non blocca (REQ-F-008,
             * B-07). */
            peers_announce(str_cstr(&e->path), e->id, &e->peers, str_cstr(&r->top),
                           &tally);
            link_notices(r, e, &t);
        }
    } else {
        /* errore: l'attesa resta */
    }
    if (err == GS_OK) {
        err = end_pending(e);
    }
    return err;
}

/*
 * Il branch del comando in attesa: *on_branch = ci si e' sopra, *exists =
 * c'e' ancora (tutti e due 1 senza branch registrato). La sua ref, se
 * esiste, va in revs, che arriva vuoto.
 */
static void pending_where(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                          Str_t *revs, int *on_branch, int *exists)
{
    Str_t name = STR_INIT;

    *on_branch = 1;
    *exists = 1;
    if (e->pending_branch.len > 0U) {
        str_addf(&name, "refs/heads/%s", str_cstr(&e->pending_branch));
        *on_branch = str_eq(&r->branch, str_cstr(&e->pending_branch));
        ref_if_there(b, str_cstr(&name), revs);
        *exists = (revs->len > 0U);
    }
    str_free(&name);
}

/* Nome da mostrare per un'attesa: path, altrimenti ID. */
static const char *pending_label(const SharedEntry_t *e)
{
    return (e->pending_path.len > 0U) ? str_cstr(&e->pending_path) : e->id;
}

/* Attesa non committata e sparita dal working tree: annullata. */
static eGsErr_t discard_pending(SharedEntry_t *e, GitBatch_t *b)
{
    Str_t section = STR_INIT;
    eGsErr_t err;

    str_addf(&section, "shared.%s", e->id);
    err = config_run("--remove-section", str_cstr(&section), NULL);
    if (err == GS_OK) {
        if (e->pending == SHARED_PENDING_LINK) {
            drop_incoming(b, e->id);
        }
        msg_warning(MSG_WARN_DISCARDED, pending_label(e));
        e->in_config = 0U;
        e->pending = SHARED_PENDING_NONE;
    }
    str_free(&section);
    return err;
}

/*
 * Prima di scartare un'attesa (D-079): cerca l'ID nel .gitshared
 * committato di ogni branch locale. Il commit di conferma puo' essere su
 * un branch diverso da quello del comando (git switch -c, poi commit).
 * Quasi tutti i branch hanno lo stesso .gitshared: si legge una volta
 * sola ogni blob distinto. Se lo trova, `declared` contiene quel
 * .gitshared e `rev` il nome della ref.
 */
static eGsErr_t find_on_branches(const char *id, GitBatch_t *b,
                                 Repo_t *declared, Str_t *rev,
                                 const SharedEntry_t **committed)
{
    OidList_t seen = OIDLIST_INIT;
    Str_t refs = STR_INIT;
    Str_t name = STR_INIT;
    const char *ref;
    Oid_t blob;
    eGsErr_t err = heads_list("--format=%(refname)", &refs);

    *committed = NULL;
    for (ref = str_znext(&refs, NULL);
         (ref != NULL) && (*committed == NULL) && (err == GS_OK);
         ref = str_znext(&refs, ref)) {
        str_reset(&name);
        str_addf(&name, "%s:.gitshared", ref);
        if (git_batch_blob(b, str_cstr(&name), &blob) &&
            !oidlist_has(&seen, &blob)) {
            oidlist_add(&seen, &blob);
            repo_close(declared);
            err = repo_load_gitshared(declared, str_cstr(&name), 1, 1);
            if (err == GS_OK) {
                *committed = repo_find_id(declared, id);
            }
            if (*committed != NULL) {
                str_reset(rev);
                str_add(rev, ref);
            }
        }
    }
    str_free(&name);
    str_free(&refs);
    oidlist_free(&seen);
    return err;
}

eGsErr_t repo_declaring_branch(const char *id, GitBatch_t *b, Str_t *branch,
                               Str_t *path, int *found)
{
    Repo_t declared = REPO_INIT;
    Str_t rev = STR_INIT;
    const SharedEntry_t *committed = NULL;
    eGsErr_t err = find_on_branches(id, b, &declared, &rev, &committed);

    *found = (err == GS_OK) && (committed != NULL);
    if (*found) {
        str_reset(branch);
        str_add(branch, short_branch(str_cstr(&rev)));
        if (path != NULL) {
            str_reset(path);
            str_add(path, str_cstr(&committed->path));
        }
    }
    repo_close(&declared);
    str_free(&rev);
    return err;
}

/* ---- unlink (REQ-F-003, D-081) ------------------------------------------ */

eGsErr_t repo_rev_path(GitBatch_t *b, const char *rev, const char *id,
                       Str_t *path, int *declared)
{
    Repo_t d = REPO_INIT;
    Str_t name = STR_INIT;
    const SharedEntry_t *e = NULL;
    Oid_t oid;
    eGsErr_t err = GS_OK;

    *declared = 0;
    str_addf(&name, "%s:.gitshared", rev);
    if (git_batch_blob(b, str_cstr(&name), &oid)) {
        err = repo_load_gitshared(&d, str_cstr(&name), 1, 0);
        e = (err == GS_OK) ? repo_find_id(&d, id) : NULL;
        *declared = (e != NULL);
    }
    if ((e != NULL) && (path != NULL)) {
        str_reset(path);
        str_add(path, str_cstr(&e->path));
    }
    repo_close(&d);
    str_free(&name);
    return err;
}

eGsErr_t repo_rev_declares(GitBatch_t *b, const char *rev, const char *id,
                           int *declared)
{
    return repo_rev_path(b, rev, id, NULL, declared);
}

eGsErr_t repo_forget(const Repo_t *r, SharedEntry_t *e, GitBatch_t *b)
{
    PeerTally_t tally = { 0U, 0U, 0U };
    Str_t refs = STR_INIT;
    Str_t name = STR_INIT;
    size_t k;
    size_t n = str_zcount(&e->peers) + 1U;
    eGsErr_t err;

    /* 1. I peer dimenticano questa repo (B-07: irraggiungibile = avviso). */
    peers_forget(pending_label(e), e->id, &e->peers, str_cstr(&r->top), &tally);

    /* 2. Catena e ref di lavoro. */
    chain_ref(&name, e->id);
    ref_if_there(b, str_cstr(&name), &refs);
    merge_ref(&name, e->id);
    ref_if_there(b, str_cstr(&name), &refs);
    for (k = 0U; k < n; k++) {
        peers_incoming_ref(&name, e->id, (unsigned)k);
        ref_if_there(b, str_cstr(&name), &refs);
    }
    remote_seen_ref(&name, e->id); /* D-110, D-112 */
    ref_if_there(b, str_cstr(&name), &refs);
    str_reset(&name);
    str_addf(&name, "refs/shared-creator/%s", e->id); /* fino a v0.8.0 */
    ref_if_there(b, str_cstr(&name), &refs);
    err = git_delete_refs(&refs);
    inbox_remove(str_cstr(&r->top), e->id); /* avvisi: suggerimenti */
    mutex_forget(str_cstr(&r->top), e->id); /* vista del mutex (D-147) */

    /* 3. Per ultima la sezione locale, attesa compresa: se ci si ferma
     * prima, il comando successivo ripete tutto. */
    if (err == GS_OK) {
        str_reset(&name);
        str_addf(&name, "shared.%s", e->id);
        err = config_run("--remove-section", str_cstr(&name), NULL);
    }
    if (err == GS_OK) {
        e->in_config = 0U;
        e->pending = SHARED_PENDING_NONE;
        str_reset(&e->peers);
        str_reset(&e->branches);
        str_reset(&e->pending_path);
        str_reset(&e->pending_branch);
        str_reset(&e->pending_commit);
    }
    str_free(&name);
    str_free(&refs);
    return err;
}

eGsErr_t repo_set_self(Repo_t *r, const char *path)
{
    const char *args[] = { "config", "shared.selfPath", path, NULL };
    eGsErr_t err = git_run(args, 0U, NULL);

    if (err == GS_OK) {
        str_reset(&r->self_path);
        str_add(&r->self_path, path);
    }
    return err;
}

void repo_check_self(Repo_t *r)
{
    Str_t dotgit = STR_INIT;
    size_t i;
    int linked = 0;

    for (i = 0U; (i < r->n) && !linked; i++) {
        linked = r->v[i].in_config;
    }
    str_addf(&dotgit, "%s/.git", str_cstr(&r->top));
    if (!linked || !sys_is_dir(str_cstr(&dotgit))) {
        /* nessun file collegato, o worktree secondario */
    } else if (r->self_path.len == 0U) {
        (void)repo_set_self(r, str_cstr(&r->top));
    } else if (!str_eq(&r->top, str_cstr(&r->self_path))) {
        msg_warning(MSG_WARN_MOVED, str_cstr(&r->self_path));
    } else {
        /* al suo posto */
    }
    str_free(&dotgit);
}

/* 1 se a e' antenato di b (o uguale). */
static int is_ancestor(const char *a, const char *b)
{
    const char *args[] = { "merge-base", "--is-ancestor", a, b, NULL };
    Str_t out = STR_INIT;
    int code = 1;

    if (git_capture(args, PROC_STDERR_NULL, &out, &code) != GS_OK) {
        code = 1;
    }
    str_free(&out);
    return code == 0;
}

/*
 * Commit di conferma di un unlink tra le revisioni date (elenco compatto):
 * una revisione che discende dal commit del comando e il cui .gitshared
 * non dichiara piu' l'ID. Un branch nato prima del comando non discende da
 * quel commit; il commit del comando dichiara l'ID. Ogni punta e ogni
 * .gitshared distinti si guardano una volta sola.
 */
static eGsErr_t unlink_confirmed(const SharedEntry_t *e, GitBatch_t *b,
                                 const Str_t *revs, int *found)
{
    OidList_t tips = OIDLIST_INIT;
    OidList_t with = OIDLIST_INIT;    /* .gitshared che dichiarano l'ID */
    OidList_t without = OIDLIST_INIT; /* .gitshared che non lo dichiarano */
    Str_t name = STR_INIT;
    const char *rev;
    Oid_t tip;
    Oid_t blob;
    int declared = 0;
    eGsErr_t err = GS_OK;

    *found = 0;
    for (rev = str_znext(revs, NULL); (rev != NULL) && (*found == 0) && (err == GS_OK);
         rev = str_znext(revs, rev)) {
        if ((git_batch_query(b, rev, &tip) != GIT_OBJ_COMMIT) ||
            oidlist_has(&tips, &tip)) {
            continue;
        }
        oidlist_add(&tips, &tip);
        str_reset(&name);
        str_addf(&name, "%s:.gitshared", rev);
        if (!git_batch_blob(b, str_cstr(&name), &blob)) {
            declared = 0; /* .gitshared tolto del tutto */
        } else if (oidlist_has(&with, &blob)) {
            declared = 1;
        } else if (oidlist_has(&without, &blob)) {
            declared = 0;
        } else {
            err = repo_rev_declares(b, rev, e->id, &declared);
            oidlist_add(declared ? &with : &without, &blob);
        }
        if ((err == GS_OK) && (declared == 0) &&
            is_ancestor(str_cstr(&e->pending_commit), rev)) {
            *found = 1;
        }
    }
    oidlist_free(&without);
    oidlist_free(&with);
    oidlist_free(&tips);
    str_free(&name);
    return err;
}

/*
 * Un'attesa di unlink (D-081): completa, scarta o lascia com'e'.
 * Prima il branch del comando e HEAD; tutti i branch solo se si sta per
 * scartare o il branch del comando non c'e' piu' (come D-079).
 */
static eGsErr_t settle_unlink(Repo_t *r, SharedEntry_t *e, GitBatch_t *b,
                              int may_discard)
{
    Str_t revs = STR_INIT;
    int on_branch;
    int exists;
    int found = 0;
    eGsErr_t err;

    pending_where(r, e, b, &revs, &on_branch, &exists);
    str_addz(&revs, "HEAD");
    err = unlink_confirmed(e, b, &revs, &found);
    if ((err == GS_OK) && (found == 0) &&
        ((on_branch && e->in_gitshared) || !exists)) {
        str_reset(&revs);
        err = heads_list("--format=%(refname)", &revs);
        if (err == GS_OK) {
            err = unlink_confirmed(e, b, &revs, &found);
        }
    }

    if ((err == GS_OK) && (found != 0)) {
        err = repo_forget(r, e, b);
    } else if ((err == GS_OK) && may_discard && on_branch && e->in_gitshared) {
        /* la sezione e' tornata (git restore): unlink annullato */
        msg_warning(MSG_WARN_DISCARDED, pending_label(e));
        err = end_pending(e);
    } else if ((err == GS_OK) && !exists) {
        msg_warning(MSG_WARN_PENDING_NO_BRANCH, pending_label(e),
                    str_cstr(&e->pending_branch), e->id);
    } else {
        /* ancora in attesa di commit */
    }
    str_free(&revs);
    return err;
}

/*
 * L'ultimo .gitshared committato che si e' letto. Le attese aperte insieme
 * (group link: una per file) guardano quasi sempre lo stesso: rileggerlo
 * per ognuna, a ogni comando, costa il quadrato dei file.
 */
typedef struct {
    Repo_t repo;
    Oid_t blob; /* di chi e' repo; len 0 = niente ancora */
} Committed_t;

/* L'ID nel .gitshared di rev, in *found, o NULL se non lo dichiara. */
static eGsErr_t find_committed(Committed_t *c, GitBatch_t *b, const char *rev,
                               const char *id, const SharedEntry_t **found)
{
    Str_t name = STR_INIT;
    Oid_t blob;
    eGsErr_t err = GS_OK;

    *found = NULL;
    str_addf(&name, "%s:.gitshared", rev);
    if (git_batch_blob(b, str_cstr(&name), &blob)) {
        if ((c->blob.len == 0U) || !oid_eq(&c->blob, &blob)) {
            repo_close(&c->repo);
            c->blob.len = 0U;
            err = repo_load_gitshared(&c->repo, str_cstr(&name), 1, 1);
            if (err == GS_OK) {
                c->blob = blob;
            }
        }
        if (err == GS_OK) {
            *found = repo_find_id(&c->repo, id);
        }
    }
    str_free(&name);
    return err;
}

/* Un'attesa (set o link): completa, scarta o lascia com'e' (D-077). */
static eGsErr_t settle_pending(Repo_t *r, SharedEntry_t *e, GitBatch_t *b,
                               Committed_t *seen, int may_discard)
{
    Repo_t declared = REPO_INIT; /* .gitshared di un altro branch (2b) */
    Str_t revs = STR_INIT;       /* dove cercare, elenco compatto */
    Str_t other = STR_INIT;      /* branch trovato dalla ricerca estesa */
    Str_t name = STR_INIT;
    const SharedEntry_t *committed = NULL;
    const char *rev = NULL;
    Oid_t oid;
    int on_branch;
    int exists;
    eGsErr_t err = GS_OK;

    /* 1. Dove cercare il commit di conferma: prima il branch del comando,
     * poi HEAD (l'utente puo' aver portato .gitshared in staging su un
     * altro branch e committato li'). Senza branch registrato, solo HEAD. */
    pending_where(r, e, b, &revs, &on_branch, &exists);
    if ((e->pending_branch.len == 0U) || !on_branch || !exists) {
        str_addz(&revs, "HEAD"); /* sul branch del comando HEAD e' gia' li' */
    }

    /* 2. Sezione committata. Un branch ancora senza commit (set prima del
     * primo commit) non ha .gitshared: si aspetta. */
    rev = str_znext(&revs, NULL);
    while ((rev != NULL) && (committed == NULL) && (err == GS_OK)) {
        err = find_committed(seen, b, rev, e->id, &committed);
        if (committed == NULL) {
            rev = str_znext(&revs, rev);
        }
    }

    /* 2b. Si sta per scartare (sul branch del comando, sezione sparita
     * dal working tree): prima si guarda se un altro branch la dichiara
     * (D-079, reportIdea B-39). */
    if ((committed == NULL) && (err == GS_OK) && on_branch && !e->in_gitshared) {
        err = find_on_branches(e->id, b, &declared, &other, &committed);
        rev = str_cstr(&other);
    }

    /* 3. Completamento, da qualunque branch. */
    if (committed != NULL) {
        str_reset(&name);
        str_addf(&name, "%s:%s", rev, str_cstr(&committed->path));
        if (git_batch_blob(b, str_cstr(&name), &oid) == 0) {
            /* .gitshared committato ma il file no: si aspetta */
            msg_warning(MSG_WARN_NOT_IN_HEAD, str_cstr(&committed->path));
        } else if (e->pending == SHARED_PENDING_SET) {
            err = complete_set(r, e, committed, &oid, b);
        } else {
            err = complete_link(r, e, committed, b);
        }
    } else if ((err == GS_OK) && may_discard && on_branch && !e->in_gitshared) {
        /* 4. Sul branch del comando la sezione non c'e' piu' ne' nel
         * commit ne' nel working tree: annullata (git restore). */
        err = discard_pending(e, b);
    } else if ((err == GS_OK) && !exists && !on_branch) {
        /* branch cancellato o rinominato: decide l'utente */
        msg_warning(MSG_WARN_PENDING_NO_BRANCH, pending_label(e),
                    str_cstr(&e->pending_branch), e->id);
    } else {
        /* ancora in attesa di commit, o su un altro branch: resta */
    }

    repo_close(&declared);
    str_free(&name);
    str_free(&other);
    str_free(&revs);
    return err;
}

int repo_has_pending(const Repo_t *r)
{
    size_t i;
    int found = 0;

    for (i = 0U; (i < r->n) && !found; i++) {
        found = (r->v[i].pending != SHARED_PENDING_NONE);
    }
    return found;
}

eGsErr_t repo_complete_pending(Repo_t *r, GitBatch_t *b, int may_discard)
{
    Committed_t seen = { REPO_INIT, { 0U, { 0U } } };
    size_t i;
    eGsErr_t err = GS_OK;

    for (i = 0U; (i < r->n) && (err == GS_OK); i++) {
        if ((r->v[i].pending == SHARED_PENDING_SET) ||
            (r->v[i].pending == SHARED_PENDING_LINK)) {
            err = settle_pending(r, &r->v[i], b, &seen, may_discard);
        } else if (r->v[i].pending == SHARED_PENDING_UNLINK) {
            err = settle_unlink(r, &r->v[i], b, may_discard);
        } else {
            /* nessuna attesa */
        }
    }
    repo_close(&seen.repo);
    return err;
}

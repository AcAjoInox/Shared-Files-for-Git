/*
 * fastpeer.c - update --peers senza processi per i casi semplici (D-116).
 * Il modello e i limiti sono in fastpeer.h.
 */
#include "fastpeer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfgtext.h"
#include "cmd_common.h"
#include "events.h"
#include "mem.h"
#include "msg.h"
#include "peers.h"
#include "sha.h"
#include "sys.h"
#include "vector.h"

/* Nomi delle voci dell'autorita', nell'ordine di FpNode_t.auth. */
static const char *const auth_names[FP_AUTH_N] = { "creator", "sovereigns",
                                                   "heirs", "signers" };

/* ---- peer e catene ---------------------------------------------------- */

/* n elementi azzerati; uno in piu', cosi' n puo' essere 0. */
static void *zalloc(size_t n, size_t size)
{
    void *p = xmalloc((n + 1U) * size);

    memset(p, 0, (n + 1U) * size);
    return p;
}

void fp_peer_init(FpPeer_t *pp, const char *root)
{
    memset(pp, 0, sizeof *pp); /* stringhe vuote, FPP_FAST */
    str_add(&pp->root, root);
    str_addf(&pp->git_dir, "%s/.git", root);
}

void fp_peer_free(FpPeer_t *pp)
{
    size_t i;

    for (i = 0U; i < pp->n; i++) {
        str_free(&pp->f[i].path);
        str_free(&pp->f[i].name);
    }
    free(pp->f);
    pp->f = NULL;
    pp->n = 0U;
    str_free(&pp->root);
    str_free(&pp->git_dir);
    str_free(&pp->ids);
    str_free(&pp->out);
    str_free(&pp->src);
}

void fp_peer_add(FpPeer_t *pp, size_t chain, const char *id)
{
    FpFile_t *f;

    if (pp->n == pp->cap) {
        pp->cap = (pp->cap == 0U) ? 4U : (2U * pp->cap);
        pp->f = xrealloc(pp->f, pp->cap * sizeof *pp->f);
    }
    f = &pp->f[pp->n++];
    memset(f, 0, sizeof *f); /* stringhe vuote, FP_FALLBACK */
    f->chain = chain;
    if (pp->ids.len > 0U) {
        str_addch(&pp->ids, ',');
    }
    str_add(&pp->ids, id);
}

void fp_chain_free(FpChain_t *c)
{
    free(c->v);
    c->v = NULL;
    c->n = 0U;
    c->cap = 0U;
}

static size_t count_kind(const FpPeer_t *pp, eFpKind_t kind)
{
    size_t i;
    size_t n = 0U;

    for (i = 0U; i < pp->n; i++) {
        if (pp->f[i].kind == kind) {
            n++;
        }
    }
    return n;
}

static void set_kind(FpPeer_t *pp, eFpKind_t from, eFpKind_t to)
{
    size_t i;

    for (i = 0U; i < pp->n; i++) {
        if (pp->f[i].kind == from) {
            pp->f[i].kind = (unsigned char)to;
        }
    }
}

/* Il peer va al figlio di D-115: nessun file nel percorso veloce. */
static void to_fallback(FpPeer_t *pp)
{
    size_t i;

    pp->kind = FPP_FALLBACK;
    for (i = 0U; i < pp->n; i++) {
        pp->f[i].kind = FP_FALLBACK;
    }
}

static void out_line(FpPeer_t *pp, eMsgId_t id, const char *arg)
{
    str_addf(&pp->out, msg(id), arg);
    str_addch(&pp->out, '\n');
}

/* ---- file -------------------------------------------------------------- */

/* Il file dir/name, tutto in out. 0 se non si legge (anche se non c'e'). */
static int read_in(const Str_t *dir, const char *name, Str_t *out)
{
    Str_t path = STR_INIT;
    int ok;

    str_addf(&path, "%s/%s", str_cstr(dir), name);
    ok = peers_file_read(str_cstr(&path), out);
    str_free(&path);
    return ok;
}

static int file_exists(const char *path)
{
    FILE *f = sys_fopen(path, "rb");

    if (f != NULL) {
        (void)fclose(f);
    }
    return (f != NULL) || sys_is_dir(path);
}

/* ---- lettore degli oggetti --------------------------------------------- */

void fp_reader_open(GitBatch_t *rd, FpPeer_t *peers, size_t n)
{
    Str_t dirs = STR_INIT;
    Str_t dir = STR_INIT;
    size_t i;

    (void)git_batch_open(rd);
    for (i = 0U; i < n; i++) {
        str_reset(&dir);
        str_addf(&dir, "%s/objects", str_cstr(&peers[i].git_dir));
        if (sys_is_dir(str_cstr(&dir)) && git_alternate_ok(str_cstr(&dir))) {
            str_addz(&dirs, str_cstr(&dir));
        } else {
            to_fallback(&peers[i]); /* i suoi oggetti il lettore non li vede */
        }
    }
    git_batch_alternates(rd, &dirs);
    str_free(&dir);
    str_free(&dirs);
}

/* ---- commit e tree ----------------------------------------------------- */

/* tree e genitori di un commit (al piu' 2). 0 se non torna. */
int fp_parse_commit(const Str_t *c, size_t hexlen, Oid_t *tree,
                    Oid_t parents[2], unsigned *np)
{
    const char *p = str_cstr(c);
    const char *end = p + c->len;
    const char *nl;
    int ok = 1;

    tree->len = 0U;
    *np = 0U;
    while ((p < end) && (*p != '\n') && ok) {
        nl = memchr(p, '\n', (size_t)(end - p));
        if (nl == NULL) {
            ok = 0;
        } else if (strncmp(p, "tree ", 5U) == 0) {
            ok = ((size_t)(nl - (p + 5)) == hexlen) && oid_from_hex(tree, p + 5, hexlen);
        } else if (strncmp(p, "parent ", 7U) == 0) {
            ok = (*np < 2U) && ((size_t)(nl - (p + 7)) == hexlen) &&
                 oid_from_hex(&parents[*np], p + 7, hexlen);
            (*np)++;
        } else {
            /* author, committer, ...: non servono */
        }
        p = (nl != NULL) ? (nl + 1) : end;
    }
    return ok && (tree->len > 0U);
}

/*
 * Voce successiva di un tree, da *pos: modo, nome (termina con '\0' nel
 * contenuto) e oid. 0 a fine tree, -1 se il tree non torna.
 */
int fp_tree_next(const Str_t *t, size_t *pos, size_t rawlen,
                 const char **mode, const char **name, Oid_t *oid)
{
    const char *p = str_cstr(t) + *pos;
    const char *end = str_cstr(t) + t->len;
    const char *sp;
    const char *nul;
    int rc = -1;

    if (p >= end) {
        rc = 0;
    } else {
        sp = memchr(p, ' ', (size_t)(end - p));
        nul = (sp != NULL) ? memchr(sp, '\0', (size_t)(end - sp)) : NULL;
        if ((nul != NULL) && ((size_t)(end - (nul + 1)) >= rawlen)) {
            *mode = p;
            *name = sp + 1;
            oid->len = (uint8_t)rawlen;
            memcpy(oid->raw, nul + 1, rawlen);
            *pos = (size_t)((nul + 1 + rawlen) - str_cstr(t));
            rc = 1;
        }
    }
    return rc;
}

static int mode_is(const char *mode, const char *want)
{
    const size_t n = strlen(want);

    return (strncmp(mode, want, n) == 0) && (mode[n] == ' ');
}

/* Voce di nome name[0..len) del tree, letto in t: 1 con modo (dentro t) e
 * oid, 0 se non c'e'. */
static int tree_entry(GitBatch_t *rd, const Oid_t *tree, const char *name,
                      size_t len, Str_t *t, const char **mode, Oid_t *oid)
{
    const char *n;
    size_t pos = 0U;
    int found = 0;

    if (git_batch_read(rd, tree, t) == GIT_OBJ_TREE) {
        while (!found && (fp_tree_next(t, &pos, tree->len, mode, &n, oid) == 1)) {
            found = (strncmp(n, name, len) == 0) && (n[len] == '\0');
        }
    }
    return found;
}

/* Blob del file al path dato, nel tree. 0 se non c'e' o non e' un file
 * (link simbolico, submodule, cartella al posto del file). */
static int tree_lookup(GitBatch_t *rd, const Oid_t *tree, const char *path,
                       Oid_t *blob)
{
    Str_t t = STR_INIT;
    const char *p = path;
    const char *mode;
    Oid_t cur = *tree;
    Oid_t next = *tree;
    size_t len;
    int last;
    int ok;

    do {
        len = strcspn(p, "/");
        last = (p[len] == '\0');
        ok = tree_entry(rd, &cur, p, len, &t, &mode, &next) &&
             (last ? (mode_is(mode, "100644") || mode_is(mode, "100755"))
                   : mode_is(mode, "40000"));
        cur = next;
        if (!last) {
            p += len + 1U;
        }
    } while (ok && !last);
    *blob = cur;
    str_free(&t);
    return ok;
}

/* ---- catena ------------------------------------------------------------ */

/* Voce dell'autorita' uguale, anche se manca da entrambe le parti
 * (oid_eq da' falso su due oid vuoti; come in auth.c). */
static int entry_eq(const Oid_t *a, const Oid_t *b)
{
    return ((a->len == 0U) && (b->len == 0U)) || oid_eq(a, b);
}

static size_t chain_find(const FpChain_t *c, const Oid_t *oid)
{
    size_t i = 0U;

    while ((i < c->n) && !oid_eq(&c->v[i].commit, oid)) {
        i++;
    }
    return i;
}

static size_t chain_add(FpChain_t *c, const Oid_t *oid)
{
    FpNode_t *v;

    if (c->n == c->cap) {
        c->cap = (c->cap == 0U) ? 16U : (2U * c->cap);
        c->v = xrealloc(c->v, c->cap * sizeof *c->v);
    }
    v = &c->v[c->n];
    memset(v, 0, sizeof *v);
    v->commit = *oid;
    return c->n++;
}

/* Tree di una versione: solo voci blob 100644 note, "content" e "vector"
 * obbligatorie.
 * Con una voce sconosciuta la catena la legge il figlio. */
static int read_version_tree(GitBatch_t *rd, FpNode_t *v, Str_t *t)
{
    const char *mode;
    const char *name;
    Oid_t oid;
    Oid_t *slot;
    size_t pos = 0U;
    size_t k;
    int r;
    int ok = (git_batch_read(rd, &v->tree, t) == GIT_OBJ_TREE);

    while (ok && ((r = fp_tree_next(t, &pos, v->tree.len, &mode, &name, &oid)) != 0)) {
        slot = ((r > 0) && (strcmp(name, "content") == 0)) ? &v->content : NULL;
        if ((r > 0) && (strcmp(name, VEC_NAME) == 0)) {
            slot = &v->vector;
        }
        for (k = 0U; (r > 0) && (k < FP_AUTH_N); k++) {
            if (strcmp(name, auth_names[k]) == 0) {
                slot = &v->auth[k];
            }
        }
        ok = (slot != NULL) && mode_is(mode, "100644");
        if (ok) {
            *slot = oid;
        }
    }
    return ok && (v->content.len > 0U) && (v->vector.len > 0U); /* D-142 */
}

void fp_chain_load(GitBatch_t *rd, FpChain_t *c)
{
    Str_t obj = STR_INIT;
    Oid_t parents[2];
    unsigned np;
    unsigned k;
    size_t i;
    size_t j;
    int ok = (c->t.len > 0U);

    c->ok = 0;
    c->n = 0U;
    if (ok) {
        (void)chain_add(c, &c->t);
    }
    /* in ampiezza da T: v[0] = T, i genitori dopo */
    for (i = 0U; ok && (i < c->n); i++) {
        ok = (git_batch_read(rd, &c->v[i].commit, &obj) == GIT_OBJ_COMMIT) &&
             fp_parse_commit(&obj, 2U * c->t.len, &c->v[i].tree, parents, &np) &&
             read_version_tree(rd, &c->v[i], &obj);
        for (k = 0U; ok && (k < np); k++) {
            j = chain_find(c, &parents[k]);
            if (j == c->n) {
                ok = (c->n < FP_CHAIN_MAX);
                if (ok) {
                    j = chain_add(c, &parents[k]);
                }
            }
            c->v[i].parent[k] = j;
        }
        c->v[i].np = (unsigned char)np;
    }
    c->ok = ok;
    str_free(&obj);
}

/* mark = 1 per le versioni raggiungibili da v[from] (compresa). */
static void chain_mark(FpChain_t *c, size_t from)
{
    size_t *stack = zalloc(c->n, sizeof *stack);
    size_t top = 0U;
    size_t i;
    size_t p;
    unsigned k;

    for (i = 0U; i < c->n; i++) {
        c->v[i].mark = 0U;
    }
    stack[top++] = from;
    c->v[from].mark = 1U;
    while (top > 0U) {
        i = stack[--top];
        for (k = 0U; k < c->v[i].np; k++) {
            p = c->v[i].parent[k];
            if (c->v[p].mark == 0U) {
                c->v[p].mark = 1U;
                stack[top++] = p;
            }
        }
    }
    free(stack);
}

/* 1 se tra v[ip] e T l'autorita' non cambia (D-111, D-114): le versioni
 * che v[ip] non raggiunge hanno le sue stesse voci. */
static int same_authority(FpChain_t *c, size_t ip)
{
    size_t i;
    size_t k;
    int same = 1;

    chain_mark(c, ip);
    for (i = 0U; same && (i < c->n); i++) {
        for (k = 0U; same && (c->v[i].mark == 0U) && (k < FP_AUTH_N); k++) {
            same = entry_eq(&c->v[i].auth[k], &c->v[ip].auth[k]);
        }
    }
    return same;
}

/* ---- stato del peer: .git/config, HEAD, .gitshared ---------------------- */

/* Un file del peer nella sua .git/config: sezione [shared "<id>"]. */
typedef struct {
    int linked;     /* la sezione c'e' */
    int pending;    /* in attesa (D-113) */
    Str_t branches; /* branch attivi, elenco compatto */
} FileCfg_t;

/* .git/config del peer: solo cio' che serve, e i motivi di ripiego. */
typedef struct {
    const FpPeer_t *pp;
    const FpChain_t *chains;
    FileCfg_t *fc; /* per file */
    Str_t objfmt;
    int bad;       /* una configurazione che qui non si tratta */
    int off;       /* shared.peerUpdate = false */
} PeerCfg_t;

static void peer_cfg_fn(void *ctx, const char *sect, const char *sub,
                        const char *key, const char *val)
{
    PeerCfg_t *c = ctx;
    size_t i;

    if ((strcmp(sect, "include") == 0) || (strcmp(sect, "includeif") == 0)) {
        c->bad = 1; /* la config continua altrove */
    } else if ((strcmp(sect, "extensions") == 0) && (sub == NULL)) {
        if (strcmp(key, "objectformat") == 0) {
            str_reset(&c->objfmt);
            str_add(&c->objfmt, (val != NULL) ? val : "");
        } else if (((strcmp(key, "refstorage") == 0) &&
                    ((val == NULL) || (strcmp(val, "files") != 0))) ||
                   ((strcmp(key, "worktreeconfig") == 0) && !cfg_text_is_false(val))) {
            c->bad = 1;
        } else {
            /* altre estensioni: non toccano ref, oggetti e config */
        }
    } else if ((strcmp(sect, "core") == 0) && (sub == NULL)) {
        if (((strcmp(key, "logallrefupdates") == 0) && (val != NULL) &&
             (strcmp(val, "always") == 0)) ||
            ((strcmp(key, "bare") == 0) && !cfg_text_is_false(val))) {
            c->bad = 1; /* reflog anche di refs/shared, o repo senza file */
        }
    } else if ((strcmp(sect, "shared") == 0) && (sub == NULL)) {
        if (strcmp(key, "peerupdate") == 0) {
            c->off = cfg_text_is_false(val);
        }
    } else if (strcmp(sect, "shared") == 0) {
        for (i = 0U; i < c->pp->n; i++) {
            if (strcmp(sub, c->chains[c->pp->f[i].chain].id) == 0) {
                c->fc[i].linked = 1;
                if (strcmp(key, "pending") == 0) {
                    c->fc[i].pending = 1;
                } else if ((strcmp(key, "branch") == 0) && (val != NULL)) {
                    str_addz(&c->fc[i].branches, val);
                } else {
                    /* peer, authority*, ...: non servono */
                }
            }
        }
    } else {
        /* altre sezioni */
    }
}

/* 1 se la config del peer si e' letta e non ha motivi di ripiego (le ref
 * in reftable compreso). */
static int read_config(const FpPeer_t *pp, PeerCfg_t *cfg)
{
    Str_t text = STR_INIT;
    Str_t path = STR_INIT;
    int ok;

    str_addf(&path, "%s/reftable", str_cstr(&pp->git_dir));
    ok = !sys_is_dir(str_cstr(&path)) && read_in(&pp->git_dir, "config", &text) &&
         cfg_text_parse(&text, peer_cfg_fn, cfg) && (cfg->bad == 0);
    str_free(&path);
    str_free(&text);
    return ok;
}

/* HEAD del peer: il branch (nome corto) e il tree del suo commit. 0 con
 * HEAD staccata o un'operazione di git a meta': lo dice il figlio. */
static int read_head(GitBatch_t *rd, const FpPeer_t *pp, size_t hexlen,
                     Str_t *branch, Oid_t *tree)
{
    Str_t text = STR_INIT;
    Str_t commit = STR_INIT;
    Oid_t head;
    Oid_t parents[2];
    unsigned np;
    int ok = read_in(&pp->git_dir, "HEAD", &text);

    str_trim_eol(&text);
    ok = ok && (strncmp(str_cstr(&text), "ref: refs/heads/", 16U) == 0) &&
         !cmd_git_dir_busy(str_cstr(&pp->git_dir)) &&
         (peers_ref_read(str_cstr(&pp->git_dir), text.buf + 5, &head) == 1) &&
         ((2U * (size_t)head.len) == hexlen) &&
         (git_batch_read(rd, &head, &commit) == GIT_OBJ_COMMIT) &&
         fp_parse_commit(&commit, hexlen, tree, parents, &np);
    if (ok) {
        str_add(branch, text.buf + 16);
    }
    str_free(&commit);
    str_free(&text);
    return ok;
}

/* Una sezione [shared "<nome>"] del .gitshared del peer. */
typedef struct {
    Str_t name;
    Str_t id;
    Str_t path;
} Sect_t;

typedef struct {
    Sect_t *v;
    size_t n;
    size_t cap;
} Sects_t;

static void peer_shared_fn(void *ctx, const char *sect, const char *sub,
                           const char *key, const char *val)
{
    Sects_t *s = ctx;
    Str_t *dst = NULL;
    size_t i = 0U;

    if ((strcmp(sect, "shared") != 0) || (sub == NULL) || (val == NULL)) {
        return;
    }
    while ((i < s->n) && !str_eq(&s->v[i].name, sub)) {
        i++;
    }
    if (i == s->n) {
        if (s->n == s->cap) {
            s->cap = (s->cap == 0U) ? 8U : (2U * s->cap);
            s->v = xrealloc(s->v, s->cap * sizeof *s->v);
        }
        memset(&s->v[i], 0, sizeof s->v[i]);
        str_add(&s->v[i].name, sub);
        s->n++;
    }
    if (strcmp(key, "id") == 0) {
        dst = &s->v[i].id;
    } else if (strcmp(key, "path") == 0) {
        dst = &s->v[i].path;
    } else {
        /* branch (default), oldpath, base: non servono qui */
    }
    if (dst != NULL) {
        str_reset(dst);
        str_add(dst, val);
    }
}

static void sects_free(Sects_t *s)
{
    size_t i;

    for (i = 0U; i < s->n; i++) {
        str_free(&s->v[i].name);
        str_free(&s->v[i].id);
        str_free(&s->v[i].path);
    }
    free(s->v);
}

/* .gitshared del working tree del peer, come lo legge lo stato. */
static int read_gitshared(const FpPeer_t *pp, Sects_t *s)
{
    Str_t text = STR_INIT;
    const int ok = read_in(&pp->root, ".gitshared", &text) &&
                   cfg_text_parse(&text, peer_shared_fn, s);

    str_free(&text);
    return ok;
}

/* La sezione con l'ID dato; NULL se non c'e' o sono due. */
static const Sect_t *sect_by_id(const Sects_t *s, const char *id)
{
    const Sect_t *hit = NULL;
    size_t i;
    unsigned found = 0U;

    for (i = 0U; i < s->n; i++) {
        if (str_eq(&s->v[i].id, id)) {
            hit = &s->v[i];
            found++;
        }
    }
    return (found == 1U) ? hit : NULL;
}

/* Path relativo, con '/', senza elementi vuoti, "." o "..". */
static int path_ok(const char *p)
{
    size_t len;
    int more;
    int ok = (strpbrk(p, "\\:") == NULL);

    do {
        len = strcspn(p, "/");
        more = (p[len] == '/');
        ok = ok && (len > 0U) &&
             !((len <= 2U) && (p[0] == '.') && (p[len - 1U] == '.'));
        p += len + (more ? 1U : 0U);
    } while (ok && more);
    return ok;
}

/* ---- classificazione --------------------------------------------------- */

/* Path e nome della sezione del file nel peer. 0 se li' non e' collegato,
 * e' in attesa o e' sospeso nel branch. */
static int file_linked(FpFile_t *f, const char *id, const FileCfg_t *fc,
                       const Sects_t *sh, const char *branch)
{
    const Sect_t *s = sect_by_id(sh, id);
    const int ok = (s != NULL) && path_ok(str_cstr(&s->path)) && (fc->linked != 0) &&
                   (fc->pending == 0) && str_zhas(&fc->branches, branch);

    if (ok) {
        str_reset(&f->path);
        str_add(&f->path, str_cstr(&s->path));
        str_reset(&f->name);
        str_add(&f->name, str_cstr(&s->name));
    }
    return ok;
}

/* Esito di un file, con lo stato del peer gia' letto. */
static eFpKind_t classify_file(GitBatch_t *rd, const FpPeer_t *pp, FpFile_t *f,
                               FpChain_t *c, const Oid_t *head_tree)
{
    const char *gd = str_cstr(&pp->git_dir);
    Str_t ref = STR_INIT;
    Oid_t tmp;
    size_t ip = c->n;
    eFpKind_t kind = FP_FALLBACK;

    /* con refs/shared-merge c'e' un'unione in corso: la decide chi ci
     * lavora */
    str_addf(&ref, "refs/shared-merge/%s", c->id);
    if (c->ok && (peers_ref_read(gd, str_cstr(&ref), &tmp) == 0)) {
        str_reset(&ref);
        str_addf(&ref, "refs/shared/%s", c->id);
        if ((peers_ref_read(gd, str_cstr(&ref), &f->tp) == 1) &&
            tree_lookup(rd, head_tree, str_cstr(&f->path), &f->head)) {
            ip = chain_find(c, &f->tp);
        }
    }
    /* ip == c->n: il peer ha una versione che qui manca */
    if ((ip < c->n) && same_authority(c, ip)) {
        if (oid_eq(&f->head, &c->v[0].content)) {
            kind = (ip == 0U) ? FP_ALIGNED : FP_REF_ONLY;
        } else if (oid_eq(&f->head, &c->v[ip].content)) {
            /* Il file e' l'ultima versione del peer: e' "da applicare".
             * Uguale a un'altra versione della catena (es. a una piu'
             * vecchia della T del peer) puo' essere un revert committato,
             * "da pubblicare" o "divergente" (B-43): senza la storia del
             * peer non si distingue da una versione ricevuta e non
             * applicata, quindi decide il figlio, che la legge (B-54). */
            kind = FP_APPLY;
        } else {
            /* modificato e committato, o un'altra versione: il figlio */
        }
    }
    str_free(&ref);
    return kind;
}

void fp_classify(GitBatch_t *rd, FpPeer_t *pp, FpChain_t *chains,
                 const char *objfmt)
{
    PeerCfg_t cfg;
    Sects_t sh;
    Str_t branch = STR_INIT;
    Oid_t tree;
    FpChain_t *c;
    size_t hexlen = 0U;
    size_t i;
    int fast;

    if (pp->kind != FPP_FAST) {
        return;
    }
    memset(&cfg, 0, sizeof cfg);
    memset(&sh, 0, sizeof sh);
    cfg.pp = pp;
    cfg.chains = chains;
    cfg.fc = zalloc(pp->n, sizeof *cfg.fc);
    for (i = 0U; i < pp->n; i++) {
        if (chains[pp->f[i].chain].t.len > 0U) {
            hexlen = 2U * (size_t)chains[pp->f[i].chain].t.len;
        }
    }

    fast = (hexlen > 0U) && read_config(pp, &cfg);
    if (fast && (cfg.off != 0)) {
        pp->kind = FPP_OFF; /* come il figlio: prima di tutto il resto */
        out_line(pp, MSG_UPD_PEER_OFF, "");
    } else {
        fast = fast &&
               (strcmp((cfg.objfmt.len > 0U) ? str_cstr(&cfg.objfmt) : "sha1", objfmt) == 0) &&
               read_head(rd, pp, hexlen, &branch, &tree) && read_gitshared(pp, &sh);
        for (i = 0U; fast && (i < pp->n); i++) {
            c = &chains[pp->f[i].chain];
            fast = file_linked(&pp->f[i], c->id, &cfg.fc[i], &sh, str_cstr(&branch));
            if (fast) {
                pp->f[i].kind = (unsigned char)classify_file(rd, pp, &pp->f[i], c, &tree);
                fast = (pp->f[i].kind != FP_FALLBACK);
            }
        }
        if (!fast) {
            to_fallback(pp);
        }
    }

    for (i = 0U; i < pp->n; i++) {
        str_free(&cfg.fc[i].branches);
    }
    free(cfg.fc);
    str_free(&cfg.objfmt);
    sects_free(&sh);
    str_free(&branch);
}

/* ---- scrittura nel peer ------------------------------------------------ */

/* zlib con blocchi non compressi (RFC 1950/1951): git li legge come ogni
 * oggetto sciolto, e non serve una libreria. */
static int zlib_stored(FILE *f, const Str_t *data)
{
    const unsigned char *p = (const unsigned char *)str_cstr(data);
    size_t left = data->len;
    size_t n;
    size_t i;
    unsigned long a = 1UL;
    unsigned long b = 0UL;
    unsigned char hdr[5];
    unsigned char tail[4];
    int ok = (fputc(0x78, f) != EOF) && (fputc(0x01, f) != EOF);

    do {
        n = (left > 65535U) ? 65535U : left;
        hdr[0] = (unsigned char)((left == n) ? 1U : 0U); /* ultimo blocco */
        hdr[1] = (unsigned char)(n & 0xFFU);
        hdr[2] = (unsigned char)((n >> 8U) & 0xFFU);
        hdr[3] = (unsigned char)(~n & 0xFFU);
        hdr[4] = (unsigned char)((~n >> 8U) & 0xFFU);
        ok = ok && (fwrite(hdr, 1U, sizeof hdr, f) == sizeof hdr) &&
             ((n == 0U) || (fwrite(p, 1U, n, f) == n));
        for (i = 0U; i < n; i++) {
            a = (a + p[i]) % 65521UL;
            b = (b + a) % 65521UL;
        }
        p += n;
        left -= n;
    } while (ok && (left > 0U));
    tail[0] = (unsigned char)((b >> 8U) & 0xFFU);
    tail[1] = (unsigned char)(b & 0xFFU);
    tail[2] = (unsigned char)((a >> 8U) & 0xFFU);
    tail[3] = (unsigned char)(a & 0xFFU);
    return ok && (fwrite(tail, 1U, sizeof tail, f) == sizeof tail);
}

/* Oggetto sciolto nella repo di git_dir: se c'e' gia' non si riscrive. */
int fp_obj_write(const char *git_dir, const char *type, const Oid_t *oid,
                 const Str_t *content)
{
    char hex[OID_HEX_SIZE];
    uint8_t rnd[6];
    Str_t dir = STR_INIT;
    Str_t path = STR_INIT;
    Str_t tmp = STR_INIT;
    Str_t data = STR_INIT;
    FILE *f = NULL;
    size_t i;
    int ok;

    oid_to_hex(oid, hex);
    str_addf(&dir, "%s/objects/%.2s", git_dir, hex);
    str_addf(&path, "%s/%s", str_cstr(&dir), hex + 2);
    ok = file_exists(str_cstr(&path));
    if (!ok && (sys_mkdir(str_cstr(&dir)) == 0) && (sys_random(rnd, sizeof rnd) == GS_OK)) {
        str_addf(&tmp, "%s/tmp_obj_", str_cstr(&dir));
        for (i = 0U; i < sizeof rnd; i++) {
            str_addf(&tmp, "%02x", (unsigned)rnd[i]);
        }
        f = sys_fopen_excl(str_cstr(&tmp));
    }
    if (f != NULL) {
        str_addf(&data, "%s %lu", type, (unsigned long)content->len);
        str_addch(&data, '\0');
        str_addn(&data, str_cstr(content), content->len);
        ok = zlib_stored(f, &data);
        ok = (fclose(f) == 0) && ok;
        if (ok && (sys_rename(str_cstr(&tmp), str_cstr(&path)) != 0)) {
            ok = file_exists(str_cstr(&path)); /* scritto nel frattempo da altri */
        }
        if (!ok || file_exists(str_cstr(&tmp))) {
            (void)sys_remove(str_cstr(&tmp));
        }
    }
    str_free(&data);
    str_free(&tmp);
    str_free(&path);
    str_free(&dir);
    return ok;
}

/* Copia nel peer un oggetto letto dal lettore, del tipo atteso; una voce
 * che manca (oid vuoto) non e' un errore. */
static int obj_copy(GitBatch_t *rd, const FpPeer_t *pp, const Oid_t *oid,
                    eGitObj_t want, Str_t *buf)
{
    static const char *const names[] = { "", "blob", "tree", "commit" };

    return (oid->len == 0U) ||
           ((git_batch_read(rd, oid, buf) == want) &&
            fp_obj_write(str_cstr(&pp->git_dir), names[want], oid, buf));
}

/* Le versioni che il peer non ha (non raggiungibili dalla sua T). */
static int copy_versions(GitBatch_t *rd, const FpPeer_t *pp, FpChain_t *c,
                         const Oid_t *tp)
{
    Str_t buf = STR_INIT;
    const FpNode_t *v;
    const size_t ip = chain_find(c, tp);
    size_t i;
    size_t k;
    int ok = (ip < c->n);

    if (ok) {
        chain_mark(c, ip);
    }
    /* dalle piu' vecchie: genitori prima dei figli, blob e tree prima del
     * commit */
    for (i = c->n; ok && (i > 0U); i--) {
        v = &c->v[i - 1U];
        if (v->mark == 0U) {
            ok = obj_copy(rd, pp, &v->content, GIT_OBJ_BLOB, &buf);
            for (k = 0U; ok && (k < FP_AUTH_N); k++) {
                ok = obj_copy(rd, pp, &v->auth[k], GIT_OBJ_BLOB, &buf);
            }
            ok = ok && obj_copy(rd, pp, &v->vector, GIT_OBJ_BLOB, &buf) &&
                 obj_copy(rd, pp, &v->tree, GIT_OBJ_TREE, &buf) &&
                 obj_copy(rd, pp, &v->commit, GIT_OBJ_COMMIT, &buf);
        }
    }
    str_free(&buf);
    return ok;
}

/* refs/shared/<id> da old a new, con il lock di git: sotto lock la ref
 * deve essere ancora old, altrimenti nulla cambia. */
static int ref_write(const FpPeer_t *pp, const char *id, const Oid_t *old,
                     const Oid_t *new_oid)
{
    const char *gd = str_cstr(&pp->git_dir);
    char hex[OID_HEX_SIZE];
    Str_t dir = STR_INIT;
    Str_t ref = STR_INIT;
    Str_t path = STR_INIT;
    Str_t lock = STR_INIT;
    Oid_t cur;
    FILE *f = NULL;
    int ok = 0;

    str_addf(&dir, "%s/refs/shared", gd);
    str_addf(&ref, "refs/shared/%s", id);
    str_addf(&path, "%s/%s", gd, str_cstr(&ref));
    str_addf(&lock, "%s.lock", str_cstr(&path));
    if (sys_mkdir(str_cstr(&dir)) == 0) {
        f = sys_fopen_excl(str_cstr(&lock)); /* NULL: la aggiorna un altro */
    }
    if (f != NULL) {
        oid_to_hex(new_oid, hex);
        ok = (peers_ref_read(gd, str_cstr(&ref), &cur) == 1) && oid_eq(&cur, old) &&
             (fprintf(f, "%s\n", hex) > 0);
        ok = (fclose(f) == 0) && ok;
        ok = ok && (sys_rename(str_cstr(&lock), str_cstr(&path)) == 0);
        if (!ok) {
            (void)sys_remove(str_cstr(&lock));
        }
    }
    str_free(&lock);
    str_free(&path);
    str_free(&ref);
    str_free(&dir);
    return ok;
}

/* Toglie l'avviso di T: il peer ce l'ha (D-099). */
static void drop_notice(const FpPeer_t *pp, const char *id, const Oid_t *t)
{
    char hex[OID_HEX_SIZE];
    Str_t path = STR_INIT;

    oid_to_hex(t, hex);
    str_addf(&path, "%s/shared/inbox/%s/%s", str_cstr(&pp->git_dir), id, hex);
    (void)sys_remove(str_cstr(&path));
    str_free(&path);
}

/* Oggetti e ref dei file che il padre porta a T, se il peer non l'ha
 * ancora. */
static void write_chains(GitBatch_t *rd, FpPeer_t *pp, FpChain_t *chains)
{
    FpFile_t *f;
    FpChain_t *c;
    size_t i;

    for (i = 0U; i < pp->n; i++) {
        f = &pp->f[i];
        c = &chains[f->chain];
        if (((f->kind != FP_REF_ONLY) && (f->kind != FP_APPLY) && (f->kind != FP_LOCAL)) ||
            oid_eq(&f->tp, &c->t)) {
            continue;
        }
        if (copy_versions(rd, pp, c, &f->tp) && ref_write(pp, c->id, &f->tp, &c->t)) {
            drop_notice(pp, c->id, &c->t);
            f->tp = c->t;
        } else {
            f->kind = FP_FAILED;
            out_line(pp, MSG_UPD_PEER_WRITE_FAILED, str_cstr(&f->path));
            pp->rc = 1;
        }
    }
}

/* ---- tree sintetico ---------------------------------------------------- */

/* Un file del tree sintetico. */
typedef struct {
    const char *path;
    const Oid_t *blob;
} TreeItem_t;

/*
 * Scrive nel peer il tree dei file items[0..n) (modo 100644) e delle loro
 * cartelle; di ogni path conta la parte da off in poi, quella prima e' la
 * cartella di questo livello. out = il suo oid, calcolato come git: hash di
 * "tree <dimensione>\0<contenuto>".
 *
 * I file sono ordinati per path: e' l'ordine dei nomi in un tree di git
 * (una cartella vale come "<nome>/"), e i file di una cartella sono vicini.
 */
static int build_tree(const FpPeer_t *pp, const TreeItem_t *items, size_t n,
                      size_t off, unsigned rawlen, Oid_t *out)
{
    Str_t content = STR_INIT;
    Str_t hdr = STR_INIT;
    Oid_t child;
    Sha_t sha;
    const char *name;
    size_t len;
    size_t i = 0U;
    size_t j;
    int ok = 1;

    while (ok && (i < n)) {
        name = items[i].path + off;
        len = strcspn(name, "/");
        j = i + 1U;
        if (name[len] == '/') {
            while ((j < n) && (strncmp(items[j].path + off, name, len + 1U) == 0)) {
                j++;
            }
            ok = build_tree(pp, &items[i], j - i, off + len + 1U, rawlen, &child);
            str_add(&content, "40000 ");
        } else {
            child = *items[i].blob;
            str_add(&content, "100644 ");
        }
        str_addn(&content, name, len);
        str_addch(&content, '\0');
        str_addn(&content, (const char *)child.raw, rawlen);
        i = j;
    }
    if (ok) {
        str_addf(&hdr, "tree %lu", (unsigned long)content.len);
        sha_init(&sha, rawlen);
        sha_update(&sha, str_cstr(&hdr), hdr.len + 1U); /* con il '\0' */
        sha_update(&sha, str_cstr(&content), content.len);
        sha_final(&sha, out->raw);
        out->len = (uint8_t)rawlen;
        ok = fp_obj_write(str_cstr(&pp->git_dir), "tree", out, &content);
    }
    str_free(&hdr);
    str_free(&content);
    return ok;
}

/* Il tree sintetico del peer con i file da applicare: "--source=<oid>". 0
 * se un path c'e' due volte o e' sia file sia cartella, o un oggetto non si
 * scrive. */
static int synthetic_tree(FpPeer_t *pp, const FpChain_t *chains)
{
    TreeItem_t *items = zalloc(pp->n, sizeof *items);
    TreeItem_t it;
    char hex[OID_HEX_SIZE];
    Oid_t tree;
    size_t n = 0U;
    size_t len;
    size_t i;
    size_t j;
    int ok;

    /* ordinati per path, per inserzione: sono pochi */
    for (i = 0U; i < pp->n; i++) {
        if (pp->f[i].kind == FP_APPLY) {
            it.path = str_cstr(&pp->f[i].path);
            it.blob = &chains[pp->f[i].chain].v[0].content;
            for (j = n++; (j > 0U) && (strcmp(items[j - 1U].path, it.path) > 0); j--) {
                items[j] = items[j - 1U];
            }
            items[j] = it;
        }
    }
    ok = (n > 0U);
    for (i = 0U; ok && (i < n); i++) {
        len = strlen(items[i].path);
        for (j = i + 1U; ok && (j < n); j++) {
            ok = (strncmp(items[j].path, items[i].path, len) != 0) ||
                 ((items[j].path[len] != '\0') && (items[j].path[len] != '/'));
        }
    }
    ok = ok && build_tree(pp, items, n, 0U, items[0].blob->len, &tree);
    if (ok) {
        oid_to_hex(&tree, hex);
        str_reset(&pp->src);
        str_addf(&pp->src, "--source=%s", hex);
    }
    free(items);
    return ok;
}

/* ---- fasi -------------------------------------------------------------- */

/* Avvia "git -C <root> <args...> -- <path dei file da applicare> [extra]";
 * args termina con NULL. */
static void phase_start(FpPeer_t *pp, const char *const args[], const char *extra)
{
    const char **argv;
    size_t nargs = 0U;
    size_t a = 0U;
    size_t i;

    while (args[nargs] != NULL) {
        nargs++;
    }
    argv = xmalloc((nargs + pp->n + 5U) * sizeof *argv);
    argv[a++] = "-C";
    argv[a++] = str_cstr(&pp->root);
    for (i = 0U; i < nargs; i++) {
        argv[a++] = args[i];
    }
    argv[a++] = "--";
    for (i = 0U; i < pp->n; i++) {
        if (pp->f[i].kind == FP_APPLY) {
            argv[a++] = str_cstr(&pp->f[i].path);
        }
    }
    if (extra != NULL) {
        argv[a++] = extra;
    }
    argv[a] = NULL;
    pp->started = (git_start(&pp->p, argv, PROC_CLEAN_ENV | PROC_STDERR_OUT) == GS_OK);
    free((void *)argv);
}

/* Raccoglie la fase: 1 se il comando e' partito ed e' riuscito; out = la
 * sua uscita. */
static int phase_finish(FpPeer_t *pp, Str_t *out)
{
    int code = -1;

    str_reset(out);
    if (pp->started && (proc_collect(&pp->p, out, &code) != GS_OK)) {
        code = -1;
    }
    pp->started = 0;
    return code == 0;
}

/* I file da applicare di un peer diventano FP_FAILED, con il messaggio e
 * l'uscita di git. */
static void fail_files(FpPeer_t *pp, eMsgId_t id, const Str_t *gitout)
{
    size_t i;

    for (i = 0U; i < pp->n; i++) {
        if (pp->f[i].kind == FP_APPLY) {
            pp->f[i].kind = FP_FAILED;
            out_line(pp, id, str_cstr(&pp->f[i].path));
        }
    }
    if ((gitout != NULL) && (gitout->len > 0U)) {
        str_add(&pp->out, str_cstr(gitout));
        if (gitout->buf[gitout->len - 1U] != '\n') {
            str_addch(&pp->out, '\n');
        }
    }
    pp->rc = 1;
}

/* Raccoglie la fase di un peer con file da applicare: 1 se e' riuscita,
 * altrimenti i file falliscono con il messaggio id. */
static int phase_check(FpPeer_t *pp, eMsgId_t id, Str_t *gitout)
{
    int ok = 0;

    if (count_kind(pp, FP_APPLY) > 0U) {
        ok = phase_finish(pp, gitout);
        if (!ok) {
            fail_files(pp, id, gitout);
        }
    }
    return ok;
}

void fp_status_start(FpPeer_t *peers, size_t n)
{
    static const char *const args[] = { "--no-optional-locks", "--literal-pathspecs",
                                        "status", "--porcelain=v2", "-z",
                                        "--untracked-files=no",
                                        "--ignore-submodules=all", NULL };
    size_t k;

    for (k = 0U; k < n; k++) {
        if ((peers[k].kind == FPP_FAST) && (count_kind(&peers[k], FP_APPLY) > 0U)) {
            phase_start(&peers[k], args, ".gitshared");
        }
    }
}

/* Path di un record di "status --porcelain=v2 -z": dopo 8 campi nei record
 * "1", 9 nei "2", 10 negli "u", 1 in "?" e "!"; "" per le intestazioni. */
static const char *status_path(const char *rec)
{
    static const char types[] = "12u?!";
    static const unsigned char skip[] = { 8U, 9U, 10U, 1U, 1U };
    const char *type = (rec[0] != '\0') ? strchr(types, rec[0]) : NULL;
    const char *p = (type != NULL) ? rec : NULL;
    unsigned fields = (type != NULL) ? skip[type - types] : 0U;

    for (; (fields > 0U) && (p != NULL); fields--) {
        p = strchr(p, ' ');
        if (p != NULL) {
            p++;
        }
    }
    return (p != NULL) ? p : "";
}

void fp_status_finish(FpPeer_t *peers, size_t n)
{
    Str_t out = STR_INIT;
    FpPeer_t *pp;
    const char *rec;
    const char *end;
    const char *path;
    size_t k;
    size_t i;
    int orig; /* il record e' il path di prima di una rinomina */

    for (k = 0U; k < n; k++) {
        pp = &peers[k];
        if ((pp->kind != FPP_FAST) || (count_kind(pp, FP_APPLY) == 0U)) {
            continue;
        }
        if (!phase_finish(pp, &out)) {
            to_fallback(pp);
        }
        end = str_cstr(&out) + out.len;
        orig = 0;
        for (rec = str_cstr(&out); (rec < end) && (pp->kind == FPP_FAST);
             rec += strlen(rec) + 1U) {
            path = orig ? rec : status_path(rec);
            orig = !orig && (rec[0] == '2');
            if (strcmp(path, ".gitshared") == 0) {
                to_fallback(pp); /* lo stato lo ricava il figlio */
            }
            for (i = 0U; (i < pp->n) && (pp->kind == FPP_FAST); i++) {
                if ((pp->f[i].kind == FP_APPLY) && str_eq(&pp->f[i].path, path)) {
                    pp->f[i].kind = FP_LOCAL;
                }
            }
        }
    }
    str_free(&out);
}

/* git restore dal tree sintetico: file e index insieme, con i filtri e i
 * fine riga del peer (un processo invece di update-index + checkout-index). */
static void restore_start(FpPeer_t *pp, const FpChain_t *chains)
{
    const char *args[] = { "--literal-pathspecs", "-c", NULL, "restore", NULL,
                           "--staged", "--worktree", NULL };
    Str_t hooks = STR_INIT;

    if (!synthetic_tree(pp, chains)) {
        fail_files(pp, MSG_UPD_PEER_WRITE_FAILED, NULL);
    } else {
        /* restore lancerebbe post-checkout (anche il blocco di git shared:
         * sh e un git-shared in piu' per peer); checkout-index, che faceva
         * lo stesso lavoro, non lancia hook. Una cartella degli hook che non
         * esiste: nessun hook. */
        str_addf(&hooks, "core.hooksPath=%s/shared/no-hooks", str_cstr(&pp->git_dir));
        args[2] = str_cstr(&hooks);
        args[4] = str_cstr(&pp->src);
        phase_start(pp, args, NULL);
    }
    str_free(&hooks);
}

/* Commit dei soli file applicati (D-075) e di .gitshared con la loro base
 * (D-137), la T appena scritta, con gli hook del peer. La base si scrive
 * in C, senza processi. */
static void commit_start(FpPeer_t *pp, const FpChain_t *chains, const char *message)
{
    /* core.safecrlf=false: .gitshared in LF nel commit del peer (D-140) */
    const char *args[] = { "--literal-pathspecs", "-c", "maintenance.auto=false",
                           "-c", "core.safecrlf=false", "commit", "-q", "-m",
                           NULL, "--only", NULL };
    char hex[OID_HEX_SIZE];
    Str_t text = STR_INIT;
    const char *one = NULL; /* il file applicato, se e' uno solo */
    size_t i;

    for (i = 0U; i < pp->n; i++) {
        if (pp->f[i].kind == FP_APPLY) {
            oid_to_hex(&chains[pp->f[i].chain].t, hex);
            if ((pp->f[i].name.len == 0U) ||
                (cmd_gitshared_set_top(str_cstr(&pp->root), str_cstr(&pp->f[i].name),
                                       "base", hex) != GS_OK)) {
                fail_files(pp, MSG_UPD_PEER_WRITE_FAILED, NULL);
            }
        }
    }
    if (count_kind(pp, FP_APPLY) > 0U) {
        for (i = 0U; i < pp->n; i++) {
            if (pp->f[i].kind == FP_APPLY) {
                one = str_cstr(&pp->f[i].path);
            }
        }
        if (message != NULL) {
            str_add(&text, message);
        } else {
            str_addf(&text, msg(MSG_UPD_COMMIT_MSG),
                     (count_kind(pp, FP_APPLY) == 1U) ? one : msg(MSG_WORD_SHARED_FILES));
        }
        args[8] = str_cstr(&text);
        phase_start(pp, args, ".gitshared");
    }
    str_free(&text);
}

/* B-62: il commit nel peer e' fallito (un suo hook). La base scritta da
 * commit_start e' solo nel working tree del suo .gitshared: va in staging
 * con i file, che restore ha gia' messo li', cosi' chi rinuncia
 * ripristinando i file in staging non lascia la base avanzata (B-59). Il
 * .gitshared del peer non aveva altre modifiche (fp_status_finish). */
static void stage_gitshared(const FpPeer_t *pp)
{
    const char *args[] = { "-C", NULL, "-c", "core.safecrlf=false",
                           "update-index", "--add", "--", ".gitshared", NULL };

    args[1] = str_cstr(&pp->root);
    (void)git_run(args, PROC_CLEAN_ENV, NULL);
}

/* Le righe per l'utente, nell'ordine dei file; per un file applicato
 * l'evento nel registro del peer (D-149). */
static void report(FpPeer_t *pp, const FpChain_t *chains)
{
    char hex[OID_HEX_SIZE];
    const FpChain_t *c;
    size_t i;

    for (i = 0U; i < pp->n; i++) {
        if ((pp->f[i].kind == FP_ALIGNED) || (pp->f[i].kind == FP_REF_ONLY)) {
            out_line(pp, MSG_UPD_UP_TO_DATE, str_cstr(&pp->f[i].path));
        } else if (pp->f[i].kind == FP_DONE) {
            out_line(pp, MSG_UPD_COMMITTED, str_cstr(&pp->f[i].path));
            c = &chains[pp->f[i].chain];
            oid_to_hex(&c->t, hex);
            events_add(str_cstr(&pp->root), "update", c->id, "%s ff", hex);
        } else if (pp->f[i].kind == FP_LOCAL) {
            out_line(pp, MSG_UPD_PEER_LOCAL, str_cstr(&pp->f[i].path));
            pp->rc = 1;
        } else {
            /* FP_FAILED: la riga c'e' gia' */
        }
    }
}

void fp_apply(GitBatch_t *rd, FpPeer_t *peers, size_t n, FpChain_t *chains,
              const char *message)
{
    Str_t gitout = STR_INIT;
    size_t applied;
    size_t k;

    /* Ogni fase per tutti i peer veloci: i processi di una fase partono
     * insieme e si raccolgono dopo. Oggetti, ref e tree sono del padre. */
    for (k = 0U; k < n; k++) {
        if (peers[k].kind == FPP_FAST) {
            write_chains(rd, &peers[k], chains);
            if (count_kind(&peers[k], FP_APPLY) > 0U) {
                restore_start(&peers[k], chains);
            }
        }
    }
    for (k = 0U; k < n; k++) {
        if ((peers[k].kind == FPP_FAST) &&
            phase_check(&peers[k], MSG_UPD_PEER_WRITE_FAILED, &gitout)) {
            commit_start(&peers[k], chains, message);
        }
    }
    for (k = 0U; k < n; k++) {
        if (peers[k].kind == FPP_FAST) {
            applied = count_kind(&peers[k], FP_APPLY);
            if (phase_check(&peers[k], MSG_UPD_PEER_COMMIT_FAILED, &gitout)) {
                set_kind(&peers[k], FP_APPLY, FP_DONE);
            } else if (applied > 0U) {
                stage_gitshared(&peers[k]);
            } else {
                /* niente applicato: niente da mettere in staging */
            }
            report(&peers[k], chains);
        }
    }
    str_free(&gitout);
}

/*
 * chain.c - la catena delle versioni.
 */
#include "chain.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bounds.h"
#include "mem.h"
#include "merge.h"
#include "msg.h"
#include "signers.h"

/* L'avviso della chiave che manca, una volta per comando. */
static int warned_no_key = 0;

int chain_is_ancestor(GitBatch_t *b, const Oid_t *a, const Oid_t *c)
{
    int res;

    if (oid_eq(a, c)) {
        return 1;
    }
    res = git_direct_off() ? -1 : vec_is_ancestor(b, a, c);
    return (res >= 0) ? res : merge_is_ancestor(a, c);
}

void chain_ref(Str_t *ref, const char *id)
{
    str_reset(ref);
    str_addf(ref, "refs/shared/%s", id);
}

eGsErr_t chain_commit(GitBatch_t *b, const char *id, const Oid_t *blob,
                      const Oid_t *parent, const Oid_t *parent2,
                      const AuthBlobs_t *auth, const char *name, Oid_t *out)
{
    return chain_commit_from(b, id, blob, parent, parent2, auth, name, NULL, out);
}

eGsErr_t chain_commit_from(GitBatch_t *b, const char *id, const Oid_t *blob,
                           const Oid_t *parent, const Oid_t *parent2,
                           const AuthBlobs_t *auth, const char *name,
                           const Oid_t *from, Oid_t *out)
{
    static const char *const a_mktree[] = { "mktree", NULL };
    const char *a_commit[12];
    size_t na = 0U;
    int sign;
    char hex[OID_HEX_SIZE];
    char parent_hex[OID_HEX_SIZE];
    char parent2_hex[OID_HEX_SIZE];
    Str_t tree = STR_INIT;
    Str_t commit = STR_INIT;
    Str_t msg = STR_INIT;
    Proc_t p;
    Oid_t vector;
    int code = 0;
    eGsErr_t err;

    /* 0. Il vettore (D-142): dai genitori e dall'asse di questa repo. */
    vector.len = 0U;
    if (id != NULL) {
        err = vec_new(b, id, parent, parent2, blob->len, &vector);
        if (err != GS_OK) {
            goto exit;
        }
    }

    /* 1. Tree con la voce "content", "vector" e, in remoto, "creator"
     * (D-103), "sovereigns" (D-111) e "heirs" (D-114). mktree legge lo
     * stdin e ordina le voci. */
    oid_to_hex(blob, hex);
    err = git_start(&p, a_mktree, PROC_STDIN_PIPE);
    if (err != GS_OK) {
        goto exit;
    }
    if (fprintf(p.in, "100644 blob %s\tcontent\n", hex) < 0) {
        err = GS_ERR_GIT;
    }
    if (vector.len > 0U) {
        oid_to_hex(&vector, hex);
        if (fprintf(p.in, "100644 blob %s\t%s\n", hex, VEC_NAME) < 0) {
            err = GS_ERR_GIT;
        }
    }
    if ((auth != NULL) && (auth->creator.len > 0U)) {
        oid_to_hex(&auth->creator, hex);
        if (fprintf(p.in, "100644 blob %s\tcreator\n", hex) < 0) {
            err = GS_ERR_GIT;
        }
    }
    if ((auth != NULL) && (auth->sovereigns.len > 0U)) {
        oid_to_hex(&auth->sovereigns, hex);
        if (fprintf(p.in, "100644 blob %s\tsovereigns\n", hex) < 0) {
            err = GS_ERR_GIT;
        }
    }
    if ((auth != NULL) && (auth->heirs.len > 0U)) {
        oid_to_hex(&auth->heirs, hex);
        if (fprintf(p.in, "100644 blob %s\theirs\n", hex) < 0) {
            err = GS_ERR_GIT;
        }
    }
    if ((auth != NULL) && (auth->signers.len > 0U)) {
        oid_to_hex(&auth->signers, hex);
        if (fprintf(p.in, "100644 blob %s\tsigners\n", hex) < 0) {
            err = GS_ERR_GIT;
        }
    }
    proc_close_in(&p);
    if (proc_collect(&p, &tree, &code) != GS_OK) {
        err = GS_ERR_PROC;
    }
    str_trim_eol(&tree);
    if ((err != GS_OK) || (code != 0) || (tree.len == 0U)) {
        err = (err != GS_OK) ? err : GS_ERR_GIT;
        goto exit;
    }

    /* 2. Il commit. Con from, il commit di origine come trailer (D-137):
     * la versione e' nata dal contenuto di quel commit. */
    str_addf(&msg, "shared: %s", name);
    if ((from != NULL) && (from->len > 0U)) {
        oid_to_hex(from, hex);
        str_addf(&msg, "\n\nFrom: %s", hex);
    }
    /* Un file firmato (D-133): la versione e' un commit firmato in
     * formato SSH con la chiave dell'utente. Senza una chiave la versione
     * nasce lo stesso, non firmata: vale qui, ma chi la riceve dal remoto
     * la rifiuta. */
    sign = (auth != NULL) && (auth->signers.len > 0U);
    if ((sign != 0) && (signers_own_key() == NULL)) {
        if (warned_no_key == 0) {
            msg_warning(MSG_WARN_SIGN_NO_KEY, name);
            warned_no_key = 1;
        }
        sign = 0;
    }
    if (sign != 0) {
        a_commit[na++] = "-c";
        a_commit[na++] = "gpg.format=ssh";
    }
    a_commit[na++] = "commit-tree";
    a_commit[na++] = str_cstr(&tree);
    if (sign != 0) {
        a_commit[na++] = "-S";
    }
    a_commit[na++] = "-m";
    a_commit[na++] = str_cstr(&msg);
    if (parent != NULL) {
        oid_to_hex(parent, parent_hex);
        a_commit[na++] = "-p";
        a_commit[na++] = parent_hex;
        if (parent2 != NULL) {
            oid_to_hex(parent2, parent2_hex);
            a_commit[na++] = "-p";
            a_commit[na++] = parent2_hex;
        }
    }
    a_commit[na] = NULL;
    err = git_run(a_commit, 0U, &commit);
    if ((err == GS_OK) && !oid_from_hex(out, commit.buf, commit.len)) {
        err = GS_ERR_FORMAT;
    }
    if ((err == GS_OK) && (id != NULL)) {
        vec_created(out);
    }
    if ((err != GS_OK) && (sign != 0)) {
        msg_error(MSG_ERR_SIGN_FAILED, name);
    }

exit:
    str_free(&msg);
    str_free(&commit);
    str_free(&tree);
    return err;
}

eGsErr_t chain_create_first(GitBatch_t *b, const char *id, const Oid_t *blob,
                            const char *name)
{
    Str_t ref = STR_INIT;
    Oid_t commit;
    eGsErr_t err = chain_commit(b, id, blob, NULL, NULL, NULL, name, &commit);

    if (err == GS_OK) {
        chain_ref(&ref, id);
        err = git_update_ref(str_cstr(&ref), &commit, NULL,
                             "git shared: first version");
    }
    if (err == GS_OK) {
        vec_landed(b, id, &commit);
    }
    str_free(&ref);
    return err;
}

/* Voce della pila della visita in profondita' di chain_blobs. */
typedef struct {
    Oid_t commit;
    Oid_t blob;   /* valido se done */
    Oid_t p1;     /* genitori, se done (len 0 se mancano) */
    Oid_t p2;
    int done;     /* genitori gia' messi in pila: alla prossima uscita e'
                   * finita */
} ChainFrame_t;

typedef struct {
    ChainFrame_t *v;
    size_t n;
    size_t cap;
} ChainStack_t;

static void stack_push(ChainStack_t *s, const Oid_t *commit,
                       const Oid_t *blob, int done)
{
    if (s->n == s->cap) {
        s->cap = (s->cap == 0U) ? 16U : (s->cap * 2U);
        s->v = xrealloc(s->v, s->cap * sizeof *s->v);
    }
    s->v[s->n].commit = *commit;
    s->v[s->n].blob = (blob != NULL) ? *blob : *commit;
    s->v[s->n].p1.len = 0U;
    s->v[s->n].p2.len = 0U;
    s->v[s->n].done = done;
    s->n++;
}

/* Mette in pila il genitore n-esimo di hex, se c'e' e non e' gia' visitato;
 * in *out il genitore (len 0 se non c'e'). */
static eGsErr_t push_parent(GitBatch_t *b, ChainStack_t *s, const char *hex,
                            unsigned n, const OidList_t *seen, Oid_t *out)
{
    Str_t name = STR_INIT;
    Oid_t parent;
    eGitObj_t type;
    eGsErr_t err = GS_OK;

    out->len = 0U;
    str_addf(&name, "%s^%u", hex, n);
    type = git_batch_query(b, str_cstr(&name), &parent);
    if (type == GIT_OBJ_ERROR) {
        err = GS_ERR_PROC;
    } else if (type == GIT_OBJ_COMMIT) {
        *out = parent;
        if (!oidlist_has(seen, &parent)) {
            stack_push(s, &parent, NULL, 0);
        }
    } else {
        /* nessun genitore n-esimo */
    }
    str_free(&name);
    return err;
}

/*
 * Visita in profondita' del grafo delle versioni (reportIdea B-46): ogni
 * versione esce dopo tutti i suoi genitori (post-ordine), quindi l'ordine
 * rovesciato mette ogni versione prima dei suoi genitori. Si mette in pila
 * prima il primo genitore, poi il secondo: il ramo del secondo genitore si
 * visita e finisce per primo, e la linea dei primi genitori resta in testa,
 * contigua, come nella lettura per primo genitore. Una versione ha al piu'
 * due genitori (chain_commit).
 */
eGsErr_t chain_blobs(GitBatch_t *b, const char *id, OidList_t *out)
{
    Str_t ref = STR_INIT;
    eGsErr_t err;

    chain_ref(&ref, id);
    err = chain_blobs_ref(b, str_cstr(&ref), out);
    str_free(&ref);
    return err;
}

eGsErr_t chain_blobs_ref(GitBatch_t *b, const char *ref, OidList_t *out)
{
    return chain_versions_ref(b, ref, out, NULL);
}

eGsErr_t chain_versions_ref(GitBatch_t *b, const char *ref, OidList_t *out,
                            OidList_t *commits)
{
    return chain_graph_ref(b, ref, out, commits, NULL, NULL);
}

eGsErr_t chain_graph_ref(GitBatch_t *b, const char *ref, OidList_t *out,
                         OidList_t *commits, OidList_t *par1, OidList_t *par2)
{
    char hex[OID_HEX_SIZE];
    ChainStack_t stack = { NULL, 0U, 0U };
    OidList_t seen = OIDLIST_INIT; /* versioni gia' espanse */
    OidList_t post = OIDLIST_INIT; /* blob in post-ordine: dalla piu' vecchia */
    OidList_t postc = OIDLIST_INIT; /* i loro commit, nello stesso ordine */
    OidList_t post1 = OIDLIST_INIT; /* i loro genitori (len 0 se mancano) */
    OidList_t post2 = OIDLIST_INIT;
    ChainFrame_t f;
    Str_t name = STR_INIT;
    Oid_t commit;
    Oid_t blob;
    Oid_t p1;
    Oid_t p2;
    eGitObj_t type;
    size_t j;
    size_t d;
    eGsErr_t err = GS_OK;

    out->n = 0U;
    if (commits != NULL) {
        commits->n = 0U;
    }
    if (par1 != NULL) {
        par1->n = 0U;
    }
    if (par2 != NULL) {
        par2->n = 0U;
    }
    type = git_batch_query(b, ref, &commit);
    if (type == GIT_OBJ_COMMIT) {
        stack_push(&stack, &commit, NULL, 0);
    } else if (type == GIT_OBJ_ERROR) {
        err = GS_ERR_PROC;
    } else {
        /* catena assente: lista vuota */
    }

    while ((err == GS_OK) && (stack.n > 0U)) {
        stack.n--;
        f = stack.v[stack.n];
        if (f.done != 0) {
            oidlist_add(&post, &f.blob);
            oidlist_add(&postc, &f.commit);
            oidlist_add(&post1, &f.p1);
            oidlist_add(&post2, &f.p2);
        } else if (!oidlist_has(&seen, &f.commit)) {
            oidlist_add(&seen, &f.commit);
            oid_to_hex(&f.commit, hex);
            str_reset(&name);
            str_addf(&name, "%s:content", hex);
            if (git_batch_blob(b, str_cstr(&name), &blob) == 0) {
                err = GS_ERR_FORMAT; /* versione senza "content" */
            } else {
                d = stack.n;
                stack_push(&stack, &f.commit, &blob, 1);
                err = push_parent(b, &stack, hex, 1U, &seen, &p1);
                if (err == GS_OK) {
                    err = push_parent(b, &stack, hex, 2U, &seen, &p2);
                }
                stack.v[d].p1 = p1;
                stack.v[d].p2 = (err == GS_OK) ? p2 : stack.v[d].p2;
            }
        } else {
            /* gia' raggiunta da un altro figlio */
        }
    }

    if (err == GS_OK) {
        for (j = post.n; j > 0U; j--) {
            oidlist_add(out, &post.v[j - 1U]);
            if (commits != NULL) {
                oidlist_add(commits, &postc.v[j - 1U]);
            }
            if (par1 != NULL) {
                oidlist_add(par1, &post1.v[j - 1U]);
            }
            if (par2 != NULL) {
                oidlist_add(par2, &post2.v[j - 1U]);
            }
        }
    }
    free(stack.v);
    oidlist_free(&seen);
    oidlist_free(&post);
    oidlist_free(&postc);
    oidlist_free(&post1);
    oidlist_free(&post2);
    str_free(&name);
    return err;
}

/* ---- Nascita (D-130) ------------------------------------------------------ */

int chain_has_creator(GitBatch_t *b, const Oid_t *v)
{
    char hex[OID_HEX_SIZE];
    char name[OID_HEX_SIZE + 16U];
    Oid_t blob;

    oid_to_hex(v, hex);
    (void)snprintf(name, sizeof name, "%s:creator", hex);
    return git_batch_query(b, name, &blob) == GIT_OBJ_BLOB;
}

/*
 * Versioni d'ingresso della storia di tip: rev-list --parents da' ogni
 * versione con i suoi genitori, che compaiono anch'essi nell'elenco (la
 * storia e' intera). Per ognuna si chiede una volta se ha "creator".
 */
static eGsErr_t entries(GitBatch_t *b, const Oid_t *tip, OidList_t *out)
{
    const char *args[] = { "rev-list", "--parents", NULL, NULL, NULL };
    char hex[OID_HEX_SIZE];
    char max[32];
    OidList_t all = OIDLIST_INIT;  /* versioni, nell'ordine di rev-list */
    OidList_t with = OIDLIST_INIT; /* quelle con "creator" */
    Str_t out_txt = STR_INIT;
    const char *line;
    const char *nl;
    const char *sp;
    const char *w;
    Oid_t v;
    Oid_t p;
    size_t lines = 0U;
    int entry;
    eGsErr_t err;

    out->n = 0U;
    (void)snprintf(max, sizeof max, "--max-count=%u", GS_SCAN_MAX + 1U);
    oid_to_hex(tip, hex);
    args[2] = max;
    args[3] = hex;
    err = git_run(args, 0U, &out_txt);
    /* prima passata: le versioni e quali hanno "creator" */
    for (line = str_cstr(&out_txt); (err == GS_OK) && (*line != '\0');
         line = (*nl == '\n') ? (nl + 1) : nl) {
        nl = strchr(line, '\n');
        nl = (nl != NULL) ? nl : (line + strlen(line));
        sp = memchr(line, ' ', (size_t)(nl - line));
        if (++lines > GS_SCAN_MAX) {
            err = GS_ERR_FORMAT; /* storia troppo lunga (B-SA5) */
        } else if (!oid_from_hex(&v, line, (size_t)(((sp != NULL) ? sp : nl) - line))) {
            err = GS_ERR_GIT;
        } else {
            oidlist_add(&all, &v);
            if (chain_has_creator(b, &v)) {
                oidlist_add(&with, &v);
            }
        }
    }
    /* seconda: con "creator" e nessun genitore che ce l'ha */
    for (line = str_cstr(&out_txt); (err == GS_OK) && (*line != '\0');
         line = (*nl == '\n') ? (nl + 1) : nl) {
        nl = strchr(line, '\n');
        nl = (nl != NULL) ? nl : (line + strlen(line));
        sp = memchr(line, ' ', (size_t)(nl - line));
        if (!oid_from_hex(&v, line, (size_t)(((sp != NULL) ? sp : nl) - line)) ||
            !oidlist_has(&with, &v)) {
            continue;
        }
        entry = 1;
        for (w = sp; (w != NULL) && (w < nl) && (entry != 0);) {
            w++; /* dopo lo spazio */
            sp = memchr(w, ' ', (size_t)(nl - w));
            if (oid_from_hex(&p, w, (size_t)(((sp != NULL) ? sp : nl) - w)) &&
                oidlist_has(&with, &p)) {
                entry = 0;
            }
            w = sp;
        }
        if (entry != 0) {
            oidlist_add(out, &v);
        }
    }
    oidlist_free(&all);
    oidlist_free(&with);
    str_free(&out_txt);
    return err;
}

eGsErr_t chain_birth(GitBatch_t *b, const Oid_t *tip, Oid_t *birth)
{
    OidList_t in = OIDLIST_INIT;
    eGsErr_t err = entries(b, tip, &in);

    birth->len = 0U;
    if ((err == GS_OK) && (in.n > 1U)) {
        err = GS_ERR_FORMAT; /* due nascite: non e' una famiglia sola */
    } else if ((err == GS_OK) && (in.n == 1U)) {
        *birth = in.v[0];
    } else {
        /* nessuna: solo locale */
    }
    oidlist_free(&in);
    return err;
}

int chain_family_range(GitBatch_t *b, const Oid_t *base, const Oid_t *tip)
{
    const char *args[] = { "rev-list", "--parents", NULL, NULL, NULL };
    char hb[OID_HEX_SIZE];
    char ht[OID_HEX_SIZE];
    char max[32];
    Str_t range = STR_INIT;
    Str_t out = STR_INIT;
    const char *line;
    const char *nl;
    const char *sp;
    const char *w;
    Oid_t v;
    Oid_t p;
    size_t lines = 0U;
    int parent_ok;
    int ok = 1;

    oid_to_hex(base, hb);
    oid_to_hex(tip, ht);
    str_addf(&range, "%s..%s", hb, ht);
    (void)snprintf(max, sizeof max, "--max-count=%u", GS_SCAN_MAX + 1U);
    args[2] = max;
    args[3] = str_cstr(&range);
    if (git_run(args, 0U, &out) != GS_OK) {
        ok = 0;
    }
    for (line = str_cstr(&out); ok && (*line != '\0');
         line = (*nl == '\n') ? (nl + 1) : nl) {
        nl = strchr(line, '\n');
        nl = (nl != NULL) ? nl : (line + strlen(line));
        sp = memchr(line, ' ', (size_t)(nl - line));
        ok = (++lines <= GS_SCAN_MAX) &&
             oid_from_hex(&v, line, (size_t)(((sp != NULL) ? sp : nl) - line)) &&
             chain_has_creator(b, &v);
        parent_ok = 0;
        for (w = sp; ok && (w != NULL) && (w < nl) && (parent_ok == 0);) {
            w++;
            sp = memchr(w, ' ', (size_t)(nl - w));
            parent_ok = oid_from_hex(&p, w, (size_t)(((sp != NULL) ? sp : nl) - w)) &&
                        chain_has_creator(b, &p);
            w = sp;
        }
        ok = ok && (parent_ok != 0); /* senza: una nascita nuova */
    }
    str_free(&out);
    str_free(&range);
    return ok;
}

int chain_family(GitBatch_t *b, const Oid_t *tip, const Oid_t *birth)
{
    Oid_t found;

    return (birth->len > 0U) && (chain_birth(b, tip, &found) == GS_OK) &&
           (found.len > 0U) && oid_eq(&found, birth);
}

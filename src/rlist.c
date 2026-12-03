/*
 * rlist.c - le catene di una repo remota (D-131): vedi rlist.h.
 */
#include <stdlib.h>
#include <string.h>

#include "auth.h"
#include "chain.h"
#include "heirs.h"
#include "mem.h"
#include "peers.h"
#include "remote.h"
#include "rlist.h"

#define INCOMING_PREFIX "refs/shared-incoming/"

void rlist_version_name(GitBatch_t *b, const Oid_t *v, const char *fallback,
                        Str_t *name)
{
    static const char prefix[] = "shared: ";
    Str_t out = STR_INIT;
    Str_t raw = STR_INIT;
    const char *subj;
    const char *end;

    str_reset(name);
    if (git_batch_read(b, v, &out) == GIT_OBJ_COMMIT) {
        subj = strstr(str_cstr(&out), "\n\n");
        if ((subj != NULL) &&
            (strncmp(subj + 2, prefix, sizeof prefix - 1U) == 0)) {
            subj += 2U + (sizeof prefix - 1U);
            end = strchr(subj, '\n');
            str_addn(&raw, subj, (end != NULL) ? (size_t)(end - subj) : strlen(subj));
            /* scritto da altri: niente controlli per il terminale (S-07) */
            str_add_printable(name, str_cstr(&raw));
        }
    }
    if (name->len == 0U) {
        str_add(name, fallback);
    }
    str_free(&raw);
    str_free(&out);
}

static RlistChain_t *rlist_add(Rlist_t *l)
{
    RlistChain_t *c;

    if (l->n == l->cap) {
        l->cap = (l->cap == 0U) ? 8U : (2U * l->cap);
        l->v = xrealloc(l->v, l->cap * sizeof *l->v);
    }
    c = &l->v[l->n];
    l->n++;
    (void)memset(c, 0, sizeof *c); /* Str_t vuote, oid assenti */
    c->why = RLIST_INVALID;
    return c;
}

/*
 * Legge l'ultima versione della catena in c->ref e decide se si puo'
 * collegare. Ogni voce e' scritta da altri: una che non si legge rende la
 * catena non valida, non ferma l'elenco.
 */
static void examine(GitBatch_t *b, const char *url, RlistChain_t *c)
{
    Auth_t a = AUTH_INIT;
    AuthBlobs_t ab;
    Heirs_t h = HEIRS_INIT;
    Str_t spec = STR_INIT;
    const char *birth = NULL;
    Oid_t blob;

    c->why = RLIST_INVALID;
    if (shared_split_id(str_cstr(&c->rest), c->id, &birth) != SHARED_ARG_UUID) {
        c->id[0] = '\0';
        goto exit;
    }
    if (git_batch_query(b, str_cstr(&c->ref), &c->tip) != GIT_OBJ_COMMIT) {
        goto exit;
    }
    str_addf(&spec, "%s:content", str_cstr(&c->ref));
    if (!git_batch_blob(b, str_cstr(&spec), &blob)) {
        goto exit; /* AB-01 */
    }
    if (auth_of(b, &c->tip, &a, &ab) != GS_OK) {
        goto exit; /* creator o sovereigns malformati (D-107) */
    }
    rlist_version_name(b, &c->tip, c->id, &c->name);
    if (a.creator.len == 0U) {
        c->why = RLIST_NO_CREATOR;
        goto exit;
    }
    if (heirs_read(b, &ab.heirs, &a, &h) != GS_OK) {
        goto exit;
    }
    if ((chain_birth(b, &c->tip, &c->birth) != GS_OK) || (c->birth.len == 0U)) {
        goto exit; /* piu' versioni d'ingresso: non e' una famiglia sola */
    }
    str_add(&c->creator, str_cstr(&a.creator));
    str_add(&c->authority, auth_authority(&a));
    c->sovereign = !remote_same_strict(str_cstr(&c->creator), str_cstr(&c->authority));
    c->here = remote_same_strict(str_cstr(&c->authority), url);
    c->why = RLIST_OK;

exit:
    str_free(&spec);
    heirs_free(&h);
    auth_free(&a);
}

eGsErr_t rlist_fetch(GitBatch_t *b, const char *url, Rlist_t *l)
{
    static const char *const args[] = { "for-each-ref",
                                        "--format=%(refname)",
                                        "refs/shared-incoming", NULL };
    Str_t pattern = STR_INIT;
    Str_t lines = STR_INIT;
    RlistChain_t *c;
    const char *suffix;
    char *line;
    char *nl;
    size_t slen;
    size_t len;
    size_t k;
    eGsErr_t err;

    /* "refs/shared-incoming/" "*" "/t<8 cifre>": la ref temporanea di ogni
     * catena e' quella di peers_tmp_ref per il suo nome. */
    peers_tmp_ref(&pattern, "*");
    suffix = strchr(str_cstr(&pattern), '*') + 1;
    slen = strlen(suffix);
    err = remote_fetch(url, "*", str_cstr(&pattern));
    /* Anche dopo un fetch fallito: qualche ref puo' essere arrivata. */
    if (git_run(args, 0U, &lines) != GS_OK) {
        err = GS_ERR_GIT;
        str_reset(&lines);
    }
    for (line = lines.buf; (line != NULL) && (*line != '\0');
         line = (nl != NULL) ? (nl + 1) : NULL) {
        nl = strchr(line, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        len = strlen(line);
        if ((len > ((sizeof INCOMING_PREFIX - 1U) + slen)) &&
            (strncmp(line, INCOMING_PREFIX, sizeof INCOMING_PREFIX - 1U) == 0) &&
            (strcmp(line + (len - slen), suffix) == 0)) {
            c = rlist_add(l);
            str_add(&c->ref, line);
            str_addn(&c->rest, line + (sizeof INCOMING_PREFIX - 1U),
                     len - (sizeof INCOMING_PREFIX - 1U) - slen);
        }
    }
    if (err != GS_OK) {
        rlist_drop(l);
    } else {
        for (k = 0U; k < l->n; k++) {
            examine(b, url, &l->v[k]);
        }
    }
    str_free(&lines);
    str_free(&pattern);
    return err;
}

void rlist_drop(Rlist_t *l)
{
    Str_t refs = STR_INIT;
    size_t k;

    for (k = 0U; k < l->n; k++) {
        str_addz(&refs, str_cstr(&l->v[k].ref));
        str_free(&l->v[k].ref);
        str_free(&l->v[k].rest);
        str_free(&l->v[k].name);
        str_free(&l->v[k].creator);
        str_free(&l->v[k].authority);
    }
    if (refs.len > 0U) {
        (void)git_delete_refs(&refs);
    }
    free(l->v);
    l->v = NULL;
    l->n = 0U;
    l->cap = 0U;
    str_free(&refs);
}

void rlist_signed_id(const RlistChain_t *c, Str_t *out)
{
    char hex[OID_HEX_SIZE];

    oid_to_hex(&c->birth, hex);
    str_reset(out);
    str_addf(out, "%s%s", c->id, hex);
}

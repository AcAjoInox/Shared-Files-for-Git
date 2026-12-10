/*
 * cmd_signers.c - "git shared signers ..." (D-133, signers.h).
 *
 *   git shared signers [--] <path>
 *       le chiavi del file: stato, URL di chi la possiede ("-" se
 *       nessuno), chiave. Una riga per chiave, campi separati da TAB.
 *   git shared signers add [--owner <url>] <chiave> <path>
 *       ammette una chiave, gia' ratified. Solo con una chiave
 *       dell'autorita' in carica. --owner: la repo di chi la possiede (per
 *       una seconda chiave dell'autorita', il suo URL); senza, un editore
 *       che pubblica sull'autorita' e non ha un posto nella linea.
 *   git shared signers ratify <chiave | url> <path>
 *       ratifica la chiave pending di un erede: lo fa un signer
 *       qualunque. E' la risposta "si'" alla domanda di push e publish,
 *       per chi non ha un terminale.
 *   git shared signers remove <chiave | url> <path>
 *       toglie una chiave: la revoca. Una chiave pending la toglie un
 *       signer qualunque (e' la risposta "no"); una ratified solo una
 *       chiave dell'autorita' in carica. L'erede con quell'URL esce dalla
 *       linea di successione. L'ultima chiave dell'autorita' non si toglie.
 *
 * <chiave>: una chiave pubblica SSH scritta per esteso (un argomento solo,
 * tra virgolette) o il path di un file .pub.
 *
 * Ogni cambio e' una versione firmata con lo stesso contenuto di T, che
 * entra nella catena locale e va ai peer locali; in remoto la porta
 * "git shared push". Nessuna rete.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chain.h"
#include "cmd.h"
#include "cmd_common.h"
#include "heirs.h"
#include "mem.h"
#include "receive.h"
#include "remote.h"
#include "signers.h"

typedef enum { OP_LIST = 0, OP_ADD, OP_RATIFY, OP_REMOVE } eOp_t;

/* La riga indicata da arg: una chiave (per esteso o in un file .pub) o
 * l'URL di chi la possiede. s->n se non c'e'. */
static size_t find_line(const Signers_t *s, const char *arg)
{
    Str_t key = STR_INIT;
    size_t k = s->n;
    size_t i;

    if (signers_key_arg(arg, &key)) {
        for (i = 0U; (i < s->n) && (k == s->n); i++) {
            if (str_eq(&s->v[i].key, str_cstr(&key))) {
                k = i;
            }
        }
    } else {
        for (i = 0U; (i < s->n) && (k == s->n); i++) {
            if ((s->v[i].url.len > 0U) && remote_same(str_cstr(&s->v[i].url), arg)) {
                k = i;
            }
        }
    }
    str_free(&key);
    return k;
}

/* Quante chiavi ratified ha l'autorita'. */
static size_t authority_keys(const Signers_t *s, const char *authority)
{
    size_t k;
    size_t n = 0U;

    for (k = 0U; k < s->n; k++) {
        if ((s->v[k].ratified != 0U) && (s->v[k].url.len > 0U) &&
            remote_same_strict(str_cstr(&s->v[k].url), authority)) {
            n++;
        }
    }
    return n;
}

static void list(const Signers_t *s)
{
    size_t k;

    for (k = 0U; k < s->n; k++) {
        printf("%s\t%s\t%s\n", (s->v[k].ratified != 0U) ? "ratified" : "pending",
               (s->v[k].url.len > 0U) ? str_cstr(&s->v[k].url) : "-",
               str_cstr(&s->v[k].key));
    }
}

int cmd_signers(int argc, char **argv)
{
    CmdOpts_t o;
    Repo_t repo = REPO_INIT;
    GitBatch_t batch;
    unsigned char *sel = NULL;
    Auth_t a = AUTH_INIT;
    Heirs_t h = HEIRS_INIT;
    Signers_t s = SIGNERS_INIT;
    AuthBlobs_t ab;
    Str_t ref = STR_INIT;
    Str_t key = STR_INIT;
    const SharedEntry_t *e = NULL;
    const Signer_t *me;
    const char *own_key;
    const char *owner = "";
    const char *what = NULL;
    const char *path;
    const char *label;
    const char *authority;
    char hex[OID_HEX_SIZE];
    char **pos;
    Oid_t t;
    Oid_t blob;
    Oid_t v;
    size_t i;
    size_t k;
    eOp_t op = OP_LIST;
    int npos;
    int first;
    int by_authority;
    int opened = 0;
    int rc = GS_EXIT_USAGE;

    first = cmd_parse(argc, argv, 0U, MSG_USAGE_SIGNERS, &o);
    if (first < 0) {
        goto exit;
    }
    pos = argv + first;
    npos = argc - first;
    if ((o.dashdash == 0U) && (npos >= 3)) {
        if (strcmp(pos[0], "add") == 0) {
            op = OP_ADD;
        } else if (strcmp(pos[0], "ratify") == 0) {
            op = OP_RATIFY;
        } else if (strcmp(pos[0], "remove") == 0) {
            op = OP_REMOVE;
        } else {
            /* non e' un'azione */
        }
    }
    if (op != OP_LIST) {
        pos++;
        npos--;
        if ((op == OP_ADD) && (npos == 4) && (strcmp(pos[0], "--owner") == 0)) {
            owner = pos[1];
            pos += 2;
            npos -= 2;
        }
        if (npos != 2) {
            msg_error((npos > 2) ? MSG_ERR_TOO_MANY_ARGS : MSG_ERR_MISSING_PATH);
            fputs(msg(MSG_USAGE_SIGNERS), stderr);
            goto exit;
        }
        what = pos[0];
        path = pos[1];
    } else if (npos != 1) {
        msg_error((npos > 1) ? MSG_ERR_TOO_MANY_ARGS : MSG_ERR_MISSING_PATH);
        fputs(msg(MSG_USAGE_SIGNERS), stderr);
        goto exit;
    } else {
        path = pos[0];
    }
    rc = cmd_open(&repo, &batch);
    if (rc != GS_EXIT_OK) {
        goto exit;
    }
    opened = 1;
    rc = GS_EXIT_ERROR;
    sel = xmalloc((repo.n > 0U) ? repo.n : 1U);
    if (!cmd_select(&repo, path, sel)) {
        goto exit;
    }
    for (i = 0U; i < repo.n; i++) {
        if (sel[i] != 0U) {
            e = &repo.v[i];
        }
    }
    if (e == NULL) {
        goto exit; /* non succede: cmd_select l'ha trovato */
    }
    label = str_cstr(&e->path);
    chain_ref(&ref, e->id);
    if (((git_batch_query(&batch, str_cstr(&ref), &t) != GIT_OBJ_COMMIT) &&
         (receive_restore_chain(e, &batch, &t) != GS_OK)) ||
        (heirs_of(&batch, &t, &a, &ab, &h) != GS_OK)) {
        msg_error(MSG_ERR_CHAIN, str_cstr(&e->name));
        goto exit;
    }
    if (ab.signers.len == 0U) {
        if (op == OP_LIST) {
            printf(msg(MSG_SIGNERS_NONE), label);
            putchar('\n');
            rc = GS_EXIT_OK;
        } else {
            msg_error(MSG_ERR_NOT_SIGNED, label);
        }
        goto exit;
    }
    if (signers_read(&batch, &ab.signers, &s) != GS_OK) {
        msg_error(MSG_ERR_CHAIN, str_cstr(&e->name));
        goto exit;
    }
    if (op == OP_LIST) {
        list(&s);
        rc = GS_EXIT_OK;
        goto exit;
    }

    /* Chi cambia le chiavi e' un signer; per ammettere o revocare, una
     * chiave dell'autorita' in carica. */
    authority = auth_authority(&a);
    own_key = signers_own_key();
    if (own_key == NULL) {
        msg_error(MSG_ERR_SIGN_NO_KEY, label);
        goto exit;
    }
    me = signers_find(&s, own_key);
    if ((me == NULL) || (me->ratified == 0U)) {
        msg_error(MSG_ERR_NOT_SIGNER, label);
        goto exit;
    }
    by_authority = (me->url.len > 0U) && remote_same_strict(str_cstr(&me->url), authority);
    if (op == OP_ADD) {
        if (!signers_key_arg(what, &key)) {
            msg_error(MSG_ERR_SIGNERS_BAD_KEY, what);
            goto exit;
        }
        if ((*owner != '\0') && !remote_url_ok(owner)) {
            msg_error(MSG_ERR_SIGNERS_BAD_OWNER, owner);
            goto exit;
        }
        if (!by_authority) {
            msg_error(MSG_ERR_SIGNERS_NOT_AUTHORITY, label);
            goto exit;
        }
        if ((signers_find(&s, str_cstr(&key)) != NULL) || (s.n >= SIGNERS_MAX)) {
            msg_error(MSG_ERR_SIGNERS_EXISTS, label);
            goto exit;
        }
        signers_add(&s, owner, 1, str_cstr(&key));
    } else {
        k = find_line(&s, what);
        if (k == s.n) {
            msg_error(MSG_ERR_SIGNERS_UNKNOWN, label, what);
            goto exit;
        }
        if (op == OP_RATIFY) {
            if (s.v[k].ratified != 0U) {
                printf(msg(MSG_SIGNERS_RATIFIED_ALREADY), label);
                putchar('\n');
                rc = GS_EXIT_OK;
                goto exit;
            }
            s.v[k].ratified = 1U;
        } else {
            if ((s.v[k].ratified != 0U) && !by_authority) {
                msg_error(MSG_ERR_SIGNERS_NOT_AUTHORITY, label);
                goto exit;
            }
            if ((s.v[k].ratified != 0U) && (s.v[k].url.len > 0U) &&
                remote_same_strict(str_cstr(&s.v[k].url), authority) &&
                (authority_keys(&s, authority) <= 1U)) {
                msg_error(MSG_ERR_SIGNERS_LAST, label);
                goto exit;
            }
            /* un erede senza chiave terrebbe occupato un posto */
            if (s.v[k].url.len > 0U) {
                (void)heirs_drop(&h, str_cstr(&s.v[k].url));
            }
            signers_drop(&s, k);
        }
    }

    oid_to_hex(&t, hex);
    str_reset(&ref);
    str_addf(&ref, "%s:content", hex);
    if (!git_batch_blob(&batch, str_cstr(&ref), &blob) ||
        (signers_write(&s, &ab.signers) != GS_OK) ||
        (heirs_write(&h, &ab.heirs) != GS_OK) ||
        (chain_commit(&batch, e->id, &blob, &t, NULL, &ab, str_cstr(&e->name), &v) !=
         GS_OK)) {
        msg_error(MSG_ERR_PUBLISH, label);
        goto exit;
    }
    chain_ref(&ref, e->id);
    if (git_update_ref(str_cstr(&ref), &v, &t, "git shared: signers") != GS_OK) {
        msg_error(MSG_ERR_CHAIN, str_cstr(&e->name));
        goto exit;
    }
    vec_landed(&batch, e->id, &v);
    printf(msg(MSG_SIGNERS_CHANGED), label);
    putchar('\n');
    rc = cmd_publish_entry(&repo, e, &batch, NULL, &v); /* i peer locali */

exit:
    free(sel);
    if (opened != 0) {
        git_batch_close(&batch);
        repo_close(&repo);
    }
    str_free(&key);
    str_free(&ref);
    signers_free(&s);
    heirs_free(&h);
    auth_free(&a);
    return rc;
}

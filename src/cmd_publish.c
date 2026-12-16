/*
 * cmd_publish.c - "git shared publish [<path>]"
 * (REQ-F-004, REQ-F-005, REQ-F-006, REQ-F-008).
 *
 * Per ogni file shared (o quello indicato), prima si riceve (D-099), poi:
 *   da pubblicare -> nuova versione con genitore T (la base e' T, D-065),
 *                    poi avviso ai peer;
 *   allineato     -> avviso di T ai soli peer che non hanno T ne' il suo
 *                    avviso (es. peer prima irraggiungibili); se ce l'hanno
 *                    tutti, "gia' pubblicata" e niente altro;
 *   altri stati   -> niente: si dice cosa fare.
 * Una versione ricevuta che non discende da T va prima unita (update).
 * Ai peer con .git file si fa il push, che non forza mai (D-040).
 *
 * Sempre locale (D-110): un file con creatore va al creatore con "git
 * shared push" (cmd_push.c); publish lo ricorda se il creatore, all'ultima
 * volta che lo si e' visto, non aveva T.
 */
#include <stdio.h>
#include <stdlib.h>

#include "cmd.h"
#include "cmd_common.h"
#include "events.h"
#include "mem.h"
#include "receive.h"
#include "state.h"

int cmd_publish(int argc, char **argv)
{
    CmdOpts_t o;
    Repo_t repo = REPO_INIT;
    GitBatch_t batch;
    const SharedEntry_t *e;
    const char *label;
    unsigned char *sel = NULL;
    eState_t st;
    StateInfo_t si;
    BranchNames_t names = BRANCHNAMES_INIT;
    Received_t rv = RECEIVED_INIT;
    Oid_t tip;
    char hex[OID_HEX_SIZE];
    size_t i;
    int first;
    int opened = 0;
    int pub;
    int rc = GS_EXIT_USAGE;

    first = cmd_parse(argc, argv, 0U, MSG_USAGE_PUBLISH, &o);
    if (first < 0) {
        goto exit;
    }
    if ((argc - first) > 1) {
        msg_error(MSG_ERR_TOO_MANY_ARGS);
        fputs(msg(MSG_USAGE_PUBLISH), stderr);
        goto exit;
    }
    rc = cmd_open(&repo, &batch);
    if (rc != GS_EXIT_OK) {
        goto exit;
    }
    opened = 1;
    sel = xmalloc((repo.n > 0U) ? repo.n : 1U);
    if (!cmd_select(&repo, (first < argc) ? argv[first] : NULL, sel)) {
        rc = GS_EXIT_ERROR;
        goto exit;
    }

    for (i = 0U; i < repo.n; i++) {
        e = &repo.v[i];
        if (sel[i] == 0U) {
            continue;
        }
        label = str_cstr(&e->path);
        /* Prima si riceve (D-099): una versione nuova di un peer o
         * l'ultima vista del creatore cambia lo stato. Una catena assente
         * la segnala lo stato. */
        (void)receive_entry(&repo, e, &batch, 0, &rv);
        if (state_derive(&repo, e, &batch, &st, &si) != GS_OK) {
            msg_fatal(MSG_ERR_PROC, "git");
            rc = GS_EXIT_FATAL;
            goto exit;
        }
        if (state_is_derived(st) && !shared_is_active(e, str_cstr(&repo.branch))) {
            cmd_warn_suspended(e, &names); /* atto esplicito: si fa */
        }
        if ((st == STATE_TO_PUBLISH) && (si.base_written[0] != '\0') &&
            !state_base_with_file(&repo, e, si.base_written)) {
            /* D-137, controllo 2: la base scritta e' entrata in un commit
             * che non ha toccato il file (spostata a mano, un conflitto
             * risolto male): pubblicare annullerebbe le versioni dei peer. */
            msg_error(MSG_ERR_BASE_NEVER, label);
            rc = GS_EXIT_ERROR;
        } else if (((st == STATE_TO_PUBLISH) || (st == STATE_ALIGNED)) &&
                   (rv.heads.n > 0U)) {
            /* La versione di un peer non discende da T: prima si unisce,
             * come quando il push veniva rifiutato (REQ-F-011). */
            msg_error(MSG_PUB_TO_MERGE, label);
            rc = GS_EXIT_ERROR;
        } else if ((st == STATE_TO_PUBLISH) || (st == STATE_ALIGNED)) {
            tip = si.tip;
            pub = cmd_publish_entry(&repo, e, &batch,
                                    (st == STATE_TO_PUBLISH) ? &si : NULL, &tip);
            /* U-01: il segno scritto dalla ricezione qui sopra, che la
             * voce letta prima non ha */
            if ((pub == GS_EXIT_OK) && (rv.to_announce != 0) &&
                (e->to_announce[0] == '\0')) {
                receive_announced(e);
            }
            /* La versione e' nata anche se poi un peer non e' stato
             * avvisato: tip e' cambiata. */
            if ((st == STATE_TO_PUBLISH) && !oid_eq(&tip, &si.tip)) {
                oid_to_hex(&tip, hex);
                events_add(str_cstr(&repo.top), "publish", e->id, "%s", hex);
            }
            if (pub != GS_EXIT_OK) {
                rc = GS_EXIT_ERROR;
            } else if (cmd_ratify_pending(&repo, e, &batch, &tip) != GS_EXIT_OK) {
                /* D-133: le chiavi degli eredi in attesa, se chi pubblica
                 * e' un signer; l'errore e' gia' detto */
                rc = GS_EXIT_ERROR;
            } else if ((rv.authority.len > 0U) && !oid_eq(&rv.auth_tip, &tip)) {
                /* In remoto la versione non va da sola (D-110). */
                printf(msg(MSG_PUB_NOT_ON_CREATOR), label, auth_role(rv.sovereign));
                putchar('\n');
            } else {
                /* pubblicato */
            }
        } else if (st == STATE_TO_APPLY) {
            msg_error(MSG_PUB_TO_APPLY, label);
            rc = GS_EXIT_ERROR;
        } else if (st == STATE_TO_COMMIT) {
            msg_error(MSG_UPD_TO_COMMIT, label);
            rc = GS_EXIT_ERROR;
        } else if (st == STATE_MERGING) {
            msg_error(MSG_PUB_MERGING, label);
            rc = GS_EXIT_ERROR;
        } else if (st == STATE_DIVERGED) {
            msg_error(MSG_PUB_DIVERGED, label);
            rc = GS_EXIT_ERROR;
        } else {
            if (cmd_skip_entry(label, st, (first < argc)) != GS_EXIT_OK) {
                rc = GS_EXIT_ERROR;
            }
        }
    }

exit:
    free(sel);
    if (opened != 0) {
        git_batch_close(&batch);
        repo_close(&repo);
    }
    branchnames_free(&names);
    received_free(&rv);
    return rc;
}

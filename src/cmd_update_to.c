/*
 * cmd_update_to.c - "git shared update --to <versione> [<path>]" e
 * "git shared update --to -" (D-159).
 *
 * Porta un file a una sua versione, anche precedente all'ultima: scrive il
 * file nell'index e nel working tree, e la base in .gitshared. La catena
 * non cambia: agli altri non arriva niente.
 *
 * Con "-" legge da stdin righe "<versione> <path>" (o l'id al posto del
 * path) e le applica tutte o nessuna: prima controlla ogni file, poi
 * scrive, poi un commit solo. "Tutte o nessuna" vale per i controlli e per
 * il commit: un'interruzione durante la scrittura lascia il working tree a
 * meta', e si rimedia rilanciando.
 *
 * Il segno (D-160). Se la versione non e' l'ultima la base si scrive
 *     base = <versione> pinned <ultima>
 * Senza, nella repo che ha pubblicato le versioni successive il file
 * tornato indietro sembrerebbe una modifica da pubblicare (la regola 3 di
 * state_base riporta la base alla propria ultima versione), e publish le
 * annullerebbe a tutti. Il segno sparisce con il primo comando che riscrive
 * la base, per esempio update.
 *
 * Rifiuta, salvo -f, le modifiche locali e quelle committate e non
 * pubblicate; un'unione in corso la rifiuta sempre.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chain.h"
#include "cmd.h"
#include "cmd_common.h"
#include "events.h"
#include "mem.h"
#include "proc.h"
#include "receive.h"
#include "state.h"

/* Un file da portare a una versione. */
typedef struct {
    const SharedEntry_t *e;
    Oid_t v;            /* la versione */
    Oid_t tip;          /* l'ultima */
    Oid_t blob;         /* il contenuto di v */
    unsigned write : 1U;   /* index o working tree da scrivere */
    unsigned already : 1U; /* HEAD e' gia' a quella versione */
    unsigned lost : 1U;    /* -f butta delle modifiche locali */
} ToItem_t;

/* Una riga stampata con il file e un valore. */
static void say(eMsgId_t id, const char *label, const char *value)
{
    printf(msg(id), label, value);
    putchar('\n');
}

/* 1 se il file in HEAD e' gia' la versione che sta qui: stesso contenuto, e
 * HEAD non e' una modifica (un revert committato lo e'). */
static int head_is_there(const Repo_t *r, GitBatch_t *b, const ToItem_t *it,
                         const Oid_t *h)
{
    Oid_t base;
    int changed = 0;

    return oid_eq(&it->blob, h) &&
           (cmd_branch_base(r, it->e, b, &base, &changed) == GS_OK) &&
           (base.len > 0U) && (changed == 0);
}

/*
 * Controlla un file e trova la versione; non scrive niente (a parte la
 * ricezione, che fa avanzare solo la catena, come in publish). 0 con
 * l'errore stampato; *rc = GS_EXIT_FATAL se git non risponde. changed_paths:
 * i path con il working tree diverso dall'index, o NULL per chiederlo qui.
 */
static int check(const Repo_t *r, GitBatch_t *b, const CmdOpts_t *o,
                 const char *version, const Str_t *changed_paths,
                 BranchNames_t *names, ToItem_t *it, int *rc)
{
    const SharedEntry_t *e = it->e;
    const char *label = e->in_gitshared ? str_cstr(&e->path) : e->id;
    Received_t rv = RECEIVED_INIT;
    Str_t name = STR_INIT;
    char hex[OID_HEX_SIZE];
    StateInfo_t si;
    eState_t st;
    Oid_t base;
    Oid_t i;
    int changed = 0;
    int ok = 0;

    it->write = 0U;
    it->already = 0U;
    it->lost = 0U;
    if (e->pending != SHARED_PENDING_NONE) {
        msg_error(MSG_ERR_PENDING_OP, label);
        goto exit;
    }
    if (receive_entry(r, e, b, (int)o->scan, &rv) != GS_OK) {
        msg_error(MSG_ERR_CHAIN, str_cstr(&e->name));
        goto exit;
    }
    if (state_derive(r, e, b, &st, &si) != GS_OK) {
        msg_fatal(MSG_ERR_PROC, "git");
        *rc = GS_EXIT_FATAL;
        goto exit;
    }
    if (st == STATE_MERGING) {
        msg_error(MSG_ERR_CONFLICT_OPEN, label, label);
        goto exit;
    }
    if (!state_is_derived(st)) {
        (void)cmd_skip_entry(label, st, 1);
        goto exit;
    }
    it->tip = si.tip;

    /* La versione: una parola o un nome, poi l'appartenenza alla catena. */
    base.len = 0U;
    if ((strcmp(version, "base") == 0) &&
        (cmd_branch_base(r, e, b, &base, &changed) != GS_OK)) {
        base.len = 0U;
    }
    if (!cmd_version_named(b, label, version, &si.tip, &rv.auth_tip, &base, &it->v)) {
        goto exit;
    }
    oid_to_hex(&it->v, hex);
    str_addf(&name, "%s:content", hex);
    if ((chain_is_ancestor(b, &it->v, &si.tip) != 1) ||
        (git_batch_blob(b, str_cstr(&name), &it->blob) == 0)) {
        msg_error(MSG_ERR_COMPARE_NOT_VERSION, version, label);
        goto exit;
    }

    it->already = head_is_there(r, b, it, &si.h) ? 1U : 0U;
    if (cmd_local_changes(r, e, b,
                          (changed_paths != NULL) ? str_zhas(changed_paths, label)
                                                  : cmd_worktree_differs(r, label))) {
        if (o->force == 0U) {
            msg_error(MSG_ERR_LOCAL_CHANGES, label);
            goto exit;
        }
        it->lost = 1U;
    }
    /* Una modifica committata e non pubblicata sta solo nella storia di
     * questa repo. Se il contenuto e' gia' quello chiesto (un revert fatto
     * con git) non si perde niente: basta la base. */
    if (((st == STATE_TO_PUBLISH) || (st == STATE_DIVERGED)) && (o->force == 0U) &&
        !oid_eq(&it->blob, &si.h)) {
        msg_error(MSG_ERR_TO_UNPUBLISHED, label);
        goto exit;
    }
    str_reset(&name);
    str_addf(&name, ":%s", label);
    if ((it->lost != 0U) || (git_batch_blob(b, str_cstr(&name), &i) == 0) ||
        !oid_eq(&i, &it->blob)) {
        it->write = 1U;
    }
    if (!shared_is_active(e, str_cstr(&r->branch))) {
        cmd_warn_suspended(e, names); /* atto esplicito: si fa */
    }
    ok = 1;

exit:
    str_free(&name);
    received_free(&rv);
    return ok;
}

/* Scrive i file nell'index, tutti con una scrittura sola, e nel working
 * tree: due processi, non due per file. Modo 100644, come cmd_write_file. */
static eGsErr_t write_files(const Repo_t *r, const ToItem_t *v, size_t n)
{
    const char *const a_index[] = { "-C", str_cstr(&r->top), "update-index", "--add",
                                    "-z", "--index-info", NULL };
    const char *const a_out[] = { "-C", str_cstr(&r->top), "checkout-index", "-f",
                                  "-z", "--stdin", NULL };
    char hex[OID_HEX_SIZE];
    Proc_t p;
    size_t i;
    int step;
    int code;
    int any = 0;
    eGsErr_t err = GS_OK;

    for (i = 0U; i < n; i++) {
        any = any || (v[i].write != 0U);
    }
    for (step = 0; any && (step < 2) && (err == GS_OK); step++) {
        code = 0;
        err = git_start(&p, (step == 0) ? a_index : a_out, PROC_STDIN_PIPE);
        if (err != GS_OK) {
            break;
        }
        for (i = 0U; i < n; i++) {
            if (v[i].write != 0U) {
                if (step == 0) {
                    oid_to_hex(&v[i].blob, hex);
                    (void)fprintf(p.in, "100644 %s\t", hex);
                }
                (void)fputs(str_cstr(&v[i].e->path), p.in);
                (void)fputc('\0', p.in);
            }
        }
        proc_close_in(&p);
        err = proc_finish(&p, &code);
        if ((err == GS_OK) && (code != 0)) {
            err = GS_ERR_GIT;
        }
    }
    return err;
}

/* La base di un file in .gitshared. */
static eGsErr_t write_base(const Repo_t *r, GitBatch_t *b, const ToItem_t *it)
{
    char hex[OID_HEX_SIZE];
    char last[OID_HEX_SIZE];
    Str_t value = STR_INIT;
    eGsErr_t err;

    if (it->already != 0U) {
        err = cmd_base_restore(r, it->e, b); /* quella di HEAD va bene */
    } else {
        oid_to_hex(&it->v, hex);
        str_add(&value, hex);
        if (!oid_eq(&it->v, &it->tip)) {
            oid_to_hex(&it->tip, last);
            str_addf(&value, " pinned %s", last);
        }
        err = cmd_gitshared_set(r, str_cstr(&it->e->name), "base", str_cstr(&value));
    }
    str_free(&value);
    return err;
}

/* Scrive, committa con -c e dice com'e' andata. Ritorna il codice d'uscita. */
static int apply_all(const Repo_t *r, GitBatch_t *b, const CmdOpts_t *o,
                     const ToItem_t *v, size_t n)
{
    Str_t paths = STR_INIT;   /* da committare, con .gitshared */
    Str_t applied = STR_INIT; /* i soli file */
    Str_t text = STR_INIT;
    char name[OID_HEX_SIZE];
    char hex[OID_HEX_SIZE];
    const char *label;
    size_t i;
    int committed = 0;
    int rc = GS_EXIT_OK;

    if (write_files(r, v, n) != GS_OK) {
        for (i = 0U; i < n; i++) {
            if (v[i].write != 0U) {
                msg_error(MSG_ERR_WRITE_FILE, str_cstr(&v[i].e->path));
            }
        }
        rc = GS_EXIT_ERROR;
        goto exit;
    }
    for (i = 0U; i < n; i++) {
        label = str_cstr(&v[i].e->path);
        if (write_base(r, b, &v[i]) != GS_OK) {
            msg_error(MSG_ERR_WRITE_GITSHARED);
            rc = GS_EXIT_ERROR;
            goto exit;
        }
        if (v[i].lost != 0U) {
            printf(msg(MSG_UPD_DISCARDED), label);
            putchar('\n');
        }
        if (v[i].already == 0U) {
            str_addz(&applied, label);
            str_addz(&paths, label);
            oid_to_hex(&v[i].v, hex);
            events_add(str_cstr(&r->top), "update", v[i].e->id, "%s to", hex);
        }
    }
    str_addz(&paths, ".gitshared");
    if ((o->commit != 0U) && (applied.len > 0U)) {
        if (o->message != NULL) {
            str_add(&text, o->message);
        } else if (str_zcount(&applied) > 1U) {
            str_addf(&text, msg(MSG_UPD_COMMIT_MSG), msg(MSG_WORD_SHARED_FILES));
        } else {
            for (i = 0U; i < n; i++) {
                if (v[i].already == 0U) {
                    cmd_short_name(b, &v[i].v, name);
                }
            }
            str_addf(&text, msg(MSG_TO_COMMIT_MSG), applied.buf, name);
        }
        if (cmd_commit(r, str_cstr(&text), &paths) == GS_OK) {
            committed = 1;
        } else {
            cmd_commit_failed(r, &applied, 1);
            rc = GS_EXIT_ERROR;
        }
    } else if (cmd_stage(r, ".gitshared") != GS_OK) {
        msg_error(MSG_ERR_WRITE_GITSHARED);
        rc = GS_EXIT_ERROR;
    } else {
        /* in staging con i file */
    }
    for (i = 0U; i < n; i++) {
        label = str_cstr(&v[i].e->path);
        cmd_short_name(b, &v[i].v, name);
        say((v[i].already != 0U) ? MSG_TO_ALREADY
            : (committed != 0)   ? MSG_TO_COMMITTED
                                 : MSG_TO_APPLIED,
            label, name);
        if ((v[i].already == 0U) && !oid_eq(&v[i].v, &v[i].tip)) {
            cmd_short_name(b, &v[i].tip, name);
            say(MSG_TO_LATEST, label, name);
        }
    }

exit:
    str_free(&text);
    str_free(&applied);
    str_free(&paths);
    return rc;
}

/* Una riga di stdin senza fine riga. 0 se non ce ne sono altre. */
static int read_line(Str_t *line)
{
    int c = getc(stdin);
    const int any = (c != EOF);

    str_reset(line);
    while ((c != EOF) && (c != '\n')) {
        str_addch(line, (char)c);
        c = getc(stdin);
    }
    str_trim_eol(line);
    return any;
}

int cmd_update_to(Repo_t *r, GitBatch_t *b, const CmdOpts_t *o, const char *path)
{
    const int many = (strcmp(o->to, "-") == 0);
    BranchNames_t names = BRANCHNAMES_INIT;
    Str_t line = STR_INIT;
    Str_t changed = STR_INIT; /* working tree diverso dall'index */
    ToItem_t *v = xmalloc(((r->n > 0U) ? r->n : 1U) * sizeof *v);
    const SharedEntry_t *e;
    char *sp;
    size_t n = 0U;
    size_t i;
    int twice;
    int rc = GS_EXIT_OK;

    if (!many) {
        e = cmd_pick_file(r, path, "update --to <version>");
        if (e == NULL) {
            rc = GS_EXIT_ERROR;
        } else {
            v[0].e = e;
            if (check(r, b, o, o->to, NULL, &names, &v[0], &rc)) {
                n = 1U;
            } else if (rc == GS_EXIT_OK) {
                rc = GS_EXIT_ERROR;
            } else {
                /* errore fatale */
            }
        }
    }
    if (many && (cmd_worktree_changed(r, &changed) != GS_OK)) {
        msg_fatal(MSG_ERR_PROC, "git diff");
        rc = GS_EXIT_FATAL;
    }
    /* Tutti i controlli prima di scrivere, e tutti gli errori insieme. */
    while (many && (rc != GS_EXIT_FATAL) && read_line(&line)) {
        if (line.len == 0U) {
            continue;
        }
        sp = strchr(line.buf, ' ');
        if ((sp == NULL) || (sp == line.buf) || (sp[1] == '\0')) {
            msg_error(MSG_ERR_TO_LINE, str_cstr(&line));
            rc = GS_EXIT_ERROR;
            continue;
        }
        *sp = '\0';
        e = cmd_pick_file(r, sp + 1, "update --to <version>");
        twice = 0;
        for (i = 0U; i < n; i++) {
            twice = twice || (v[i].e == e);
        }
        if (e == NULL) {
            rc = GS_EXIT_ERROR; /* gia' detto */
        } else if (twice != 0) {
            msg_error(MSG_ERR_TO_TWICE, sp + 1);
            rc = GS_EXIT_ERROR;
        } else {
            /* un file rifiutato resta in elenco: la riga dopo con lo stesso
             * file e' un doppione; n non supera r->n */
            v[n].e = e;
            if (!check(r, b, o, line.buf, &changed, &names, &v[n], &rc) &&
                (rc == GS_EXIT_OK)) {
                rc = GS_EXIT_ERROR;
            }
            n++;
        }
    }
    if ((rc == GS_EXIT_OK) && (n > 0U)) {
        rc = apply_all(r, b, o, v, n);
    } else if (many && (rc == GS_EXIT_ERROR)) {
        msg_error(MSG_ERR_TO_NONE);
    } else {
        /* errore gia' detto, o nessuna riga */
    }
    branchnames_free(&names);
    str_free(&changed);
    str_free(&line);
    free(v);
    return rc;
}

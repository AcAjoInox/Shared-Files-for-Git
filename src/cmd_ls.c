/*
 * cmd_ls.c - "git shared ls [--porcelain] [-z] [--] <url>" (D-131).
 *
 * L'elenco dei file shared di una repo remota, per chi vuole sapere che
 * cosa puo' collegare: nome, ID firmato, creatore e autorita' di ogni
 * catena. Un comando di rete (un fetch, rlist.h); nella repo non resta
 * nulla. Fuori da una repo e' un errore, come link: il fetch ha bisogno di
 * una repo in cui arrivare.
 *
 * Le copie (catene la cui autorita' non e' l'URL letto) si mostrano
 * segnate: "link <url> <nome>" le rifiuta, con l'ID firmato si collegano.
 * La nascita mostrata e' quella che la catena dichiara: ls non la verifica
 * contro niente, lo fa link. Le catene che non si possono collegare si
 * saltano, con una riga in fondo che le conta.
 *
 * --porcelain (regole di D-119: parole chiave fisse, al piu' un campo
 * libero per riga, l'ultimo; -z = righe chiuse da NUL):
 *
 *   # porcelain 1
 *   # url <url>
 *   chain <uuid> <nascita> <authority|copy> <nome>
 *   creator <uuid> <url>
 *   authority <uuid> <url>
 *   skipped <no-creator|invalid> <nome della ref dopo refs/shared/>
 */
#include <stdio.h>
#include <string.h>

#include "cmd.h"
#include "cmd_common.h"
#include "remote.h"
#include "rlist.h"

static void print_porcelain(const Rlist_t *l, const char *url, int eol)
{
    char hex[OID_HEX_SIZE];
    const RlistChain_t *c;
    size_t k;

    printf("# porcelain 1%c", eol);
    printf("# url %s%c", url, eol);
    for (k = 0U; k < l->n; k++) {
        c = &l->v[k];
        if (c->why != RLIST_OK) {
            cmd_porc(eol, "skipped",
                     (c->why == RLIST_NO_CREATOR) ? "no-creator" : "invalid", "%s",
                     str_cstr(&c->rest));
            continue;
        }
        oid_to_hex(&c->birth, hex);
        cmd_porc(eol, "chain", c->id, "%s %s %s", hex, c->here ? "authority" : "copy",
                 str_cstr(&c->name));
        cmd_porc(eol, "creator", c->id, "%s", str_cstr(&c->creator));
        cmd_porc(eol, "authority", c->id, "%s", str_cstr(&c->authority));
    }
}

static void print_human(const Rlist_t *l, const char *url)
{
    Str_t sid = STR_INIT;
    const RlistChain_t *c;
    size_t width = 0U;
    size_t k;
    unsigned shown = 0U;
    unsigned skipped = 0U;

    for (k = 0U; k < l->n; k++) {
        if ((l->v[k].why == RLIST_OK) && (l->v[k].name.len > width)) {
            width = l->v[k].name.len;
        }
    }
    for (k = 0U; k < l->n; k++) {
        c = &l->v[k];
        if (c->why != RLIST_OK) {
            skipped++;
            continue;
        }
        shown++;
        rlist_signed_id(c, &sid);
        printf("%-*s  %s  ", (int)width, str_cstr(&c->name), str_cstr(&sid));
        if (c->here && !c->sovereign) {
            printf(msg(MSG_LS_CREATOR), str_cstr(&c->creator));
        } else if (c->here) {
            printf(msg(MSG_LS_SOVEREIGN), str_cstr(&c->creator),
                   str_cstr(&c->authority));
        } else if (!c->sovereign) {
            printf(msg(MSG_LS_COPY), str_cstr(&c->creator));
        } else {
            printf(msg(MSG_LS_COPY_SOVEREIGN), str_cstr(&c->creator),
                   str_cstr(&c->authority));
        }
        putchar('\n');
    }
    if (shown == 0U) {
        printf(msg(MSG_LS_NONE), url);
        putchar('\n');
    }
    if (skipped > 0U) {
        printf(msg(MSG_LS_SKIPPED), skipped);
        putchar('\n');
    }
    str_free(&sid);
}

int cmd_ls(int argc, char **argv)
{
    Repo_t repo = REPO_INIT;
    GitBatch_t batch;
    Rlist_t list = RLIST_INIT;
    Str_t cwd = STR_INIT;
    Str_t url = STR_INIT;
    const char *arg = NULL;
    int porcelain = 0;
    int eol = '\n';
    int end_opts = 0;
    int opened = 0;
    int rc = GS_EXIT_USAGE;
    int i;

    for (i = 1; i < argc; i++) {
        if ((end_opts == 0) && (strcmp(argv[i], "--") == 0)) {
            end_opts = 1;
        } else if ((end_opts == 0) && ((strcmp(argv[i], "--porcelain") == 0) ||
                                       (strcmp(argv[i], "--porcelain=1") == 0))) {
            porcelain = 1;
        } else if ((end_opts == 0) && (strcmp(argv[i], "-z") == 0)) {
            porcelain = 1;
            eol = '\0';
        } else if ((end_opts == 0) && (argv[i][0] == '-') && (argv[i][1] != '\0')) {
            msg_error(MSG_ERR_UNKNOWN_OPT, argv[i]);
            fputs(msg(MSG_USAGE_LS), stderr);
            goto exit;
        } else if (arg == NULL) {
            arg = argv[i];
        } else {
            msg_error(MSG_ERR_TOO_MANY_ARGS);
            fputs(msg(MSG_USAGE_LS), stderr);
            goto exit;
        }
    }
    if (arg == NULL) {
        fputs(msg(MSG_USAGE_LS), stderr);
        goto exit;
    }
    rc = cmd_open(&repo, &batch);
    if (rc != GS_EXIT_OK) {
        goto exit;
    }
    opened = 1;
    rc = GS_EXIT_ERROR;

    /* L'argomento come in link e crown: il nome di un remote, un URL, un
     * path relativo alla cartella corrente. */
    str_addf(&cwd, "%s/%s", str_cstr(&repo.top), str_cstr(&repo.prefix));
    if (remote_arg_url(str_cstr(&repo.top), str_cstr(&cwd), arg, &url) != GS_OK) {
        msg_error(MSG_ERR_CROWN_BAD_URL, arg);
        goto exit;
    }
    if (rlist_fetch(&batch, str_cstr(&url), &list) != GS_OK) {
        msg_error(MSG_ERR_LS_FETCH, str_cstr(&url));
        goto exit;
    }
    if (porcelain != 0) {
        print_porcelain(&list, str_cstr(&url), eol);
    } else {
        print_human(&list, str_cstr(&url));
    }
    rc = GS_EXIT_OK;

exit:
    rlist_drop(&list);
    if (opened != 0) {
        git_batch_close(&batch);
        repo_close(&repo);
    }
    str_free(&url);
    str_free(&cwd);
    return rc;
}

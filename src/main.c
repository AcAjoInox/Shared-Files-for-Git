/*
 * main.c - punto d'ingresso di git shared (D-067).
 *
 * git lancia questo eseguibile per "git shared <args>" (§6.1). Qui si
 * gestiscono le opzioni comuni e si passa il controllo al sottocomando.
 *
 * Strati sopra il core (D-124): un sottocomando che non c'e' qui si cerca
 * come eseguibile git-shared-<nome> nel PATH, come fa git con git-<nome>
 * ("git shared maps" -> git-shared-maps). Il core non li conosce.
 *
 * Un sottocomando che non c'e' ne' qui ne' nel PATH: errore come quello di
 * git, con i comandi piu' simili (utils/suggest.h).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmd.h"
#include "err.h"
#include "mem.h"
#include "msg.h"
#include "proc.h"
#include "str.h"
#include "suggest.h"
#include "sys.h"

/* Lunghezza massima del nome di uno strato (git-shared-<nome>). */
#define EXT_NAME_MAX 64U

typedef int (*cmd_fn_t)(int argc, char **argv);

typedef struct {
    const char *name;
    cmd_fn_t fn;
    eMsgId_t usage;
    int hidden; /* 1: interno, mai suggerito */
} CmdDef_t;

static const CmdDef_t commands[] = {
    { "branch", cmd_branch, MSG_USAGE_BRANCH, 0 },
    { "compare", cmd_compare, MSG_USAGE_COMPARE, 0 },
    { "crown", cmd_crown, MSG_USAGE_CROWN, 0 },
    { "help", cmd_help, MSG_USAGE_HELP, 0 },
    /* interno: lo chiamano gli hook */
    { "hook", cmd_hook, MSG_USAGE_HOOK, 1 },
    { "lang", cmd_lang, MSG_USAGE_LANG, 0 },
    { "link", cmd_link, MSG_USAGE_LINK, 0 },
    { "lock", cmd_lock, MSG_USAGE_LOCK, 0 },
    { "log", cmd_log, MSG_USAGE_LOG, 0 },
    { "ls", cmd_ls, MSG_USAGE_LS, 0 },
    { "mv", cmd_mv, MSG_USAGE_MV, 0 },
    { "prune", cmd_prune, MSG_USAGE_PRUNE, 0 },
    { "publish", cmd_publish, MSG_USAGE_PUBLISH, 0 },
    { "pull", cmd_pull, MSG_USAGE_PULL, 0 },
    { "push", cmd_push, MSG_USAGE_PUSH, 0 },
    { "relocate", cmd_relocate, MSG_USAGE_RELOCATE, 0 },
    { "set", cmd_set, MSG_USAGE_SET, 0 },
    { "signers", cmd_signers, MSG_USAGE_SIGNERS, 0 },
    { "status", cmd_status, MSG_USAGE_STATUS, 0 },
    { "unlink", cmd_unlink, MSG_USAGE_UNLINK, 0 },
    { "unlock", cmd_unlock, MSG_USAGE_UNLOCK, 0 },
    { "update", cmd_update, MSG_USAGE_UPDATE, 0 },
    { "verify", cmd_verify, MSG_USAGE_VERIFY, 0 },
    { "wait", cmd_wait, MSG_USAGE_WAIT, 0 },
};

#define N_COMMANDS (sizeof commands / sizeof commands[0])

static const CmdDef_t *find_command(const char *name)
{
    const CmdDef_t *found = NULL;
    size_t i;

    for (i = 0U; (i < N_COMMANDS) && (found == NULL); i++) {
        if (strcmp(name, commands[i].name) == 0) {
            found = &commands[i];
        }
    }
    return found;
}

/*
 * Sottocomando sconosciuto, come git per "git <typo>":
 *
 *   shared: 'stauts' is not a git command. See 'git shared -h'.
 *
 *   The most similar command is
 *           status
 */
static void unknown_command(const char *name)
{
    const char *names[N_COMMANDS];
    size_t idx[N_COMMANDS];
    size_t n = 0U;
    size_t nsim;
    size_t i;

    for (i = 0U; i < N_COMMANDS; i++) {
        if (!commands[i].hidden) {
            names[n] = commands[i].name;
            n++;
        }
    }
    fputs("shared: ", stderr);
    (void)fprintf(stderr, msg(MSG_ERR_UNKNOWN_CMD), name);
    fputc('\n', stderr);
    nsim = suggest_pick(name, names, n, idx, N_COMMANDS);
    if (nsim > 0U) {
        fputs(msg((nsim == 1U) ? MSG_SIMILAR_CMD : MSG_SIMILAR_CMDS),
              stderr);
        for (i = 0U; i < nsim; i++) {
            (void)fprintf(stderr, "\t%s\n", names[idx[i]]);
        }
    }
}

/* 1 se name puo' essere uno strato: minuscole, cifre e '-', non in
 * testa. Niente separatori ne' punti: si cerca solo nel PATH. */
static int ext_name_ok(const char *name)
{
    size_t i;
    int ok = (name[0] >= 'a') && (name[0] <= 'z');

    for (i = 0U; ok && (name[i] != '\0'); i++) {
        ok = (i < EXT_NAME_MAX) &&
             (((name[i] >= 'a') && (name[i] <= 'z')) ||
              ((name[i] >= '0') && (name[i] <= '9')) || (name[i] == '-'));
    }
    return ok;
}

/*
 * D-124: lancia git-shared-<argv[1]> dal PATH con gli argomenti che
 * seguono, con stdin, stdout e stderr di questo processo, e ne restituisce
 * il codice di uscita. -1 se non c'e'. Su POSIX ritorna solo in questo
 * caso: lo strato prende il posto di questo processo (proc_hand_over).
 */
static int run_extension(int argc, char **argv)
{
    const char **args;
    Str_t exe = STR_INIT;
    int code = -1;
    int i;

    if (!ext_name_ok(argv[1])) {
        return -1;
    }
    str_addf(&exe, "git-shared-%s", argv[1]);
    args = (const char **)xmalloc((size_t)argc * sizeof *args);
    args[0] = str_cstr(&exe);
    for (i = 2; i < argc; i++) {
        args[i - 1] = argv[i];
    }
    args[argc - 1] = NULL;
    (void)fflush(stdout);
    if (proc_hand_over(args, &code) != GS_OK) {
        code = -1;
    }
    free(args);
    str_free(&exe);
    return code;
}

int main(int argc, char **argv)
{
    static char help_name[] = "help";
    static char *help_argv[] = { help_name, NULL, NULL };
    const CmdDef_t *cmd;
    int rc = GS_EXIT_USAGE;

    sys_init(&argc, &argv);

    if ((argc < 2) || (strcmp(argv[1], "-h") == 0)) {
        fputs(msg(MSG_USAGE_MAIN), stdout);
        goto exit;
    }
    /* "--help" arriva qui solo se l'eseguibile e' lanciato direttamente:
     * "git shared --help" e' intercettato da git (§6.1, REQ-F-019). */
    if (strcmp(argv[1], "--help") == 0) {
        rc = cmd_help(1, help_argv);
        goto exit;
    }
    cmd = find_command(argv[1]);
    if (cmd == NULL) {
        rc = run_extension(argc, argv);
        if (rc >= 0) {
            goto exit; /* uno strato: il suo codice di uscita */
        }
        rc = GS_EXIT_USAGE;
        unknown_command(argv[1]);
        goto exit;
    }
    /* "git shared <command> --help": git lo passa a noi, solo
     * "git shared --help" lo intercetta (D-087). */
    if ((argc > 2) && (strcmp(argv[2], "--help") == 0)) {
        help_argv[1] = argv[1];
        rc = cmd_help(2, help_argv);
        goto exit;
    }
    if ((argc > 2) && (strcmp(argv[2], "-h") == 0)) {
        fputs(msg(cmd->usage), stdout);
        goto exit;
    }
    rc = cmd->fn(argc - 1, argv + 1);

exit:
    if (fflush(stdout) != 0) {
        rc = GS_EXIT_FATAL; /* es. stdout chiuso o disco pieno */
    }
    return rc;
}

/*
 * group.c - git-shared-group, i gruppi di file shared ("git shared group",
 * con il dispatch di D-124).
 *
 * Un gruppo e' un insieme di file shared; una sua versione e' la
 * combinazione esatta delle versioni di quei file che qualcuno ha
 * dichiarato buona. Sta in un file di testo (gfile.h) che e' a sua volta
 * un file shared (D-150): avvisi, ricezione, unioni, remoto e firme sono
 * quelli del core, e qui non c'e' un secondo protocollo.
 *
 * Un eseguibile a parte, sopra il core, che il core non conosce (D-158):
 * legge lo stato da "git-shared status --porcelain" e agisce solo con i
 * comandi di git shared (gcore.h). Niente da src/.
 */
#include <stdio.h>
#include <string.h>

#include "err.h"
#include "gcmd.h"
#include "gcore.h"
#include "help_text.h"
#include "proc.h"
#include "sys.h"

static const char usage_text[] =
    "usage: git shared group create [-c | -m <message>] <group> <file>...\n"
    "   or: git shared group publish [--label <name>] [--note <text>]\n"
    "                                [-c | -m <message>] [<group>]\n"
    "   or: git shared group add|rm [--label <name>] [--note <text>]\n"
    "                               [-c | -m <message>] <group> <file>...\n"
    "   or: git shared group link [-f] [-c | -m <message>] <source-group>\n"
    "                             [<folder>]\n"
    "   or: git shared group link [-f] [-c | -m <message>] <url> <group>\n"
    "                             [<folder>]\n"
    "   or: git shared group update [-f] [-c | -m <message>] [<group>]\n"
    "   or: git shared group status [--porcelain] [-z] [<group>]\n";

/* Dopo un errore d'uso: la sintassi e dove trovare il resto. */
static const char usage_more[] =
    "\nSee 'git shared group -h' for what each command and option does.\n";

/* -h: la sintassi, poi i comandi e le opzioni. */
static const char usage_long[] =
    "\n"
    "A group is a set of shared files that go together. A version of the\n"
    "group is the exact combination of versions of its files that somebody\n"
    "declared good. It is kept in a text file, <group> (for example\n"
    "can.group), which is a shared file too.\n"
    "\n"
    "    create   make a group of <file>..., at the versions in the last commit\n"
    "    publish  declare the versions in the last commit as a new version\n"
    "    add, rm  publish a new version of the group with <file>... added or\n"
    "             removed\n"
    "    link     link the group of another repository, or of a remote, with\n"
    "             all its files, in <folder>: all of them or none\n"
    "    update   take the files to the versions of the latest version of the\n"
    "             group, also back to an older one: all of them or none\n"
    "    status   compare the files with the version the group declares\n"
    "\n"
    "    -c, --commit    commit right away (without -c or -m: left staged)\n"
    "    -m <message>    commit right away with <message>\n"
    "    -f, --force     update: also over changes not committed or not\n"
    "                    published; link: also over files that are there\n"
    "    --label <name>  a name for the version, for example v1.2\n"
    "    --note <text>   why it is good, for example \"HIL test ok\"\n"
    "    --porcelain     stable output for scripts, one line per fact\n"
    "    -z              like --porcelain, each line ending with NUL\n";

typedef int (*gcmd_fn_t)(GCore_t *c, const GOpts_t *o, char *const *args, size_t n);

/* Opzioni ammesse. */
#define OPT_COMMIT 0x1U
#define OPT_TEXTS  0x2U /* --label, --note */
#define OPT_PORC   0x4U
#define OPT_FORCE  0x8U

typedef struct {
    const char *name;
    gcmd_fn_t fn;
    unsigned opts;
    size_t min; /* argomenti */
    size_t max;
} GCmdDef_t;

static const GCmdDef_t commands[] = {
    { "create", gcmd_create, OPT_COMMIT, 2U, (size_t)-1 },
    { "publish", gcmd_publish, OPT_COMMIT | OPT_TEXTS, 0U, 1U },
    { "add", gcmd_add, OPT_COMMIT | OPT_TEXTS, 2U, (size_t)-1 },
    { "rm", gcmd_rm, OPT_COMMIT | OPT_TEXTS, 2U, (size_t)-1 },
    { "link", gcmd_link, OPT_COMMIT | OPT_FORCE, 1U, 3U },
    { "update", gcmd_update, OPT_COMMIT | OPT_FORCE, 0U, 1U },
    { "status", gcmd_status, OPT_PORC, 0U, 1U },
};

#define N_COMMANDS (sizeof commands / sizeof commands[0])

/* La pagina di aiuto nella lingua di shared.lang (D-088). */
static void print_help(void)
{
    static const char *const args[] = { "git", "config", "--get", "shared.lang",
                                        NULL };
    Str_t out = STR_INIT;
    const HelpPage_t *page = NULL;
    const char *lang = "en";
    size_t i;
    int code = 0;

    if ((proc_capture(args, PROC_STDERR_NULL, &out, &code) == GS_OK) && (code == 0)) {
        str_trim_eol(&out);
        if (str_eq(&out, "it")) {
            lang = "it";
        }
    }
    for (i = 0U; i < help_page_count; i++) {
        if ((page == NULL) || (strcmp(help_pages[i].lang, lang) == 0)) {
            page = &help_pages[i];
        }
    }
    for (i = 0U; (page != NULL) && (page->parts[i] != NULL); i++) {
        fputs(page->parts[i], stdout);
    }
    str_free(&out);
}

/*
 * Opzioni fino al primo argomento che non lo e', o dopo "--". Ritorna
 * l'indice del primo argomento, -1 con l'errore stampato.
 */
static int parse_opts(int argc, char **argv, unsigned allowed, GOpts_t *o)
{
    const char **value;
    int i = 2;
    int end = 0;

    while ((i < argc) && (end == 0) && (argv[i][0] == '-') && (argv[i][1] != '\0')) {
        value = NULL;
        if (strcmp(argv[i], "--") == 0) {
            end = 1;
        } else if (((allowed & OPT_COMMIT) != 0U) &&
                   ((strcmp(argv[i], "-c") == 0) || (strcmp(argv[i], "--commit") == 0))) {
            o->commit = 1;
        } else if (((allowed & OPT_COMMIT) != 0U) && (strcmp(argv[i], "-m") == 0)) {
            o->commit = 1;
            value = &o->message;
        } else if (((allowed & OPT_FORCE) != 0U) &&
                   ((strcmp(argv[i], "-f") == 0) || (strcmp(argv[i], "--force") == 0))) {
            o->force = 1;
        } else if (((allowed & OPT_TEXTS) != 0U) && (strcmp(argv[i], "--label") == 0)) {
            value = &o->label;
        } else if (((allowed & OPT_TEXTS) != 0U) && (strcmp(argv[i], "--note") == 0)) {
            value = &o->note;
        } else if (((allowed & OPT_PORC) != 0U) &&
                   ((strcmp(argv[i], "--porcelain") == 0) ||
                    (strcmp(argv[i], "--porcelain=1") == 0))) {
            o->porcelain = 1;
        } else if (((allowed & OPT_PORC) != 0U) && (strcmp(argv[i], "-z") == 0)) {
            o->porcelain = 1;
            o->eol = '\0';
        } else {
            gcore_error("unknown option: '%s'", argv[i]);
            return -1;
        }
        if (value != NULL) {
            if ((i + 1) >= argc) {
                gcore_error("option '%s' requires a value", argv[i]);
                return -1;
            }
            i++;
            *value = argv[i];
        }
        i++;
    }
    return i;
}

static void usage_error(void)
{
    (void)fputs(usage_text, stderr);
    (void)fputs(usage_more, stderr);
}

int main(int argc, char **argv)
{
    GOpts_t o = { NULL, NULL, NULL, 0, 0, 0, '\n' };
    GCore_t c = GCORE_INIT;
    const GCmdDef_t *cmd = NULL;
    size_t k;
    size_t n;
    int first;
    int rc = GS_EXIT_USAGE;

    sys_init(&argc, &argv);
    if (argc < 2) {
        usage_error();
        goto exit;
    }
    if ((strcmp(argv[1], "-h") == 0) ||
        ((argc > 2) && (strcmp(argv[2], "-h") == 0))) {
        fputs(usage_text, stdout);
        fputs(usage_long, stdout);
        rc = GS_EXIT_OK;
        goto exit;
    }
    if ((strcmp(argv[1], "--help") == 0) ||
        ((argc > 2) && (strcmp(argv[2], "--help") == 0))) {
        print_help();
        rc = GS_EXIT_OK;
        goto exit;
    }
    for (k = 0U; k < N_COMMANDS; k++) {
        if (strcmp(argv[1], commands[k].name) == 0) {
            cmd = &commands[k];
        }
    }
    /* Un file del gruppo al posto del comando: quasi sempre manca il
     * comando ("git shared group can.group a.h"). */
    if ((cmd == NULL) && gfile_named(argv[1])) {
        gcore_error("'%s' is not a command: the command comes first, as in "
                    "'git shared group create %s <file>...'", argv[1], argv[1]);
        usage_error();
        goto exit;
    }
    if (cmd == NULL) {
        gcore_error("unknown command: '%s'", argv[1]);
        usage_error();
        goto exit;
    }
    first = parse_opts(argc, argv, cmd->opts, &o);
    if (first < 0) {
        usage_error();
        goto exit;
    }
    n = (size_t)(argc - first);
    if ((n < cmd->min) || (n > cmd->max)) {
        gcore_error("%s", (n < cmd->min) ? "missing arguments" : "too many arguments");
        usage_error();
        goto exit;
    }
    rc = gcore_open(&c);
    if (rc == GS_EXIT_OK) {
        rc = cmd->fn(&c, &o, argv + first, n);
    }

exit:
    gcore_free(&c);
    if (fflush(stdout) != 0) {
        rc = GS_EXIT_FATAL;
    }
    return rc;
}

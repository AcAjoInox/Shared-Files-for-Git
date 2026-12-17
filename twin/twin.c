/*
 * twin.c - git-shared-twin, quanto si somigliano un file C e un file
 * Python ("git shared twin", con il dispatch di D-124).
 *
 * Due file in linguaggi diversi non hanno un byte in comune, ma possono
 * fare la stessa cosa. Il confronto esegue le funzioni di entrambi sugli
 * stessi ingressi, quindi servono comunque Python e gcc: il motore e'
 * scritto in Python (engine.py) e questo programma gli fa da guscio.
 * Controlla le opzioni, da' l'aiuto, trova Python e gcc, cede il posto.
 *
 * Il motore e' incorporato nell'eseguibile (tools/embed.c -page) e non
 * passa da un file a nome fisso, che un altro utente potrebbe preparare
 * prima: Python lo chiede a questo stesso programma con --engine e lo
 * legge da una pipe. Python parte con -I, cosi' un json.py nella cartella
 * corrente non prende il posto di quello vero.
 *
 * Un eseguibile a parte, sopra il core, che il core non conosce. Della
 * repo usa solo la cartella .git, per ricordare l'ultimo confronto dei due
 * file (engine.py, Cache); fuori da una repo non ricorda. Niente da src/.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "err.h"
#include "help_text.h"
#include "mem.h"
#include "proc.h"
#include "str.h"
#include "sys.h"

/* Il motore, in parti, terminato da NULL (build/twin/engine.c). */
extern const char *const twin_engine[];

/* sys.monitoring, con cui il motore segue le righe percorse. */
#define PY_MAJOR 3U
#define PY_MINOR 12U

static const char usage_text[] =
    "usage: git shared twin [-v | --porcelain [-z]] [--deep] [<option>...]\n"
    "                       <file.c> <file.py>\n"
    "\n"
    "Tell how much a C file and a Python file behave alike: run the functions\n"
    "they have in common on the same inputs and compare the outputs.\n"
    "It RUNS THE CODE OF BOTH FILES: use it only on code you trust.\n"
    "\n"
    "    -v, --verbose     an example of each difference, and the details\n"
    "    --porcelain       stable output for scripts, one line per fact\n"
    "    -z                like --porcelain, each line ending with NUL\n"
    "    --deep            a longer search, minutes instead of seconds\n"
    "    --domain <file>   the inputs each function is meant for\n"
    "    --draft-domain <file>  write a first version of that file\n"
    "    --pair <c>=<python>    functions with different names\n"
    "    --arg <function>.<parameter>=<value>\n"
    "                      a value for a parameter only one side has\n"
    "    -D <macro>[=<value>], -I <folder>, --with <file.c>\n"
    "                      what the C file needs to compile\n"
    "    --seed <n>        other random inputs (default: 11)\n"
    "    --no-cache        do not use what was learned the last time\n"
    "    --python <program>     the Python to use (3.12 or later)\n";

/* Il programma passato a "python -c": legge il motore da noi (argv[1]). */
static const char boot[] =
    "import subprocess,sys;"
    "s=subprocess.run([sys.argv[1],'--engine'],stdout=subprocess.PIPE,"
    "check=True).stdout.decode('utf-8');"
    "del sys.argv[1];"
    "exec(compile(s,'git-shared-twin','exec'),{'__name__':'__main__','SOURCE':s})";

/* Come il motore riceve un'opzione. */
typedef struct {
    const char *name;
    const char *engine; /* il nome per il motore */
    int has_value;
} OptDef_t;

static const OptDef_t options[] = {
    { "-v", "-v", 0 },
    { "--verbose", "-v", 0 },
    { "--porcelain", "--porcelain", 0 },
    { "--porcelain=1", "--porcelain", 0 },
    { "-z", "-z", 0 },
    { "--deep", "--deep", 0 },
    { "--timing", "--timing", 0 }, /* per chi lavora su engine.py */
    { "--domain", "--domain", 1 },
    { "--draft-domain", "--draft-domain", 1 },
    { "--pair", "--pair", 1 },
    { "--arg", "--arg", 1 },
    { "--with", "--with", 1 },
    { "--seed", "--seed", 1 },
    { "-D", "-D", 1 },
    { "-I", "-I", 1 },
};

#define N_OPTIONS (sizeof options / sizeof options[0])

static void twin_error(const char *fmt, ...) GS_PRINTF(1, 2);

static void twin_error(const char *fmt, ...)
{
    va_list ap;

    (void)fflush(stdout);
    (void)fputs("error: ", stderr);
    va_start(ap, fmt);
    (void)vfprintf(stderr, fmt, ap);
    va_end(ap);
    (void)fputc('\n', stderr);
}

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

static void print_engine(void)
{
    size_t i;

    for (i = 0U; twin_engine[i] != NULL; i++) {
        fputs(twin_engine[i], stdout);
    }
}

/* 1 se il nome finisce con ext. */
static int has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name);
    size_t e = strlen(ext);

    return (n > e) && (strcmp(name + n - e, ext) == 0);
}

/* 1 se s e' un numero intero senza segno di al piu' 9 cifre. */
static int is_number(const char *s)
{
    size_t n = strspn(s, "0123456789");

    return (n > 0U) && (n < 10U) && (s[n] == '\0');
}

/* 1 se il file si legge; se no l'errore. */
static int check_file(const char *path)
{
    FILE *f = sys_is_dir(path) ? NULL : sys_fopen(path, "rb");

    if (f == NULL) {
        twin_error("cannot read '%s'", path);
        return 0;
    }
    (void)fclose(f);
    return 1;
}

/*
 * La versione di Python di args (programma e suoi argomenti, al piu' due):
 * 1 se va bene, 0 se e' un'altra o se non parte. Su Windows "python" puo'
 * essere il segnaposto che apre lo Store: parte, ma non risponde.
 */
static int python_ok(const char *prog, const char *arg)
{
    const char *args[6];
    Str_t out = STR_INIT;
    unsigned major = 0U;
    unsigned minor = 0U;
    size_t n = 0U;
    int code = 0;
    int ok = 0;

    args[n++] = prog;
    if (arg != NULL) {
        args[n++] = arg;
    }
    args[n++] = "-I";
    args[n++] = "-c";
    args[n++] = "import sys;print('%d.%d'%sys.version_info[:2])";
    args[n] = NULL;
    if (sys_in_path(prog) &&
        (proc_capture(args, PROC_STDERR_NULL, &out, &code) == GS_OK) &&
        (code == 0) && (sscanf(str_cstr(&out), "%u.%u", &major, &minor) == 2)) {
        ok = (major == PY_MAJOR) && (minor >= PY_MINOR);
    }
    str_free(&out);
    return ok;
}

/* Il primo Python che va bene, in *prog e *arg. 0 se non c'e'. */
static int find_python(const char **prog, const char **arg)
{
#ifdef _WIN32
    static const char *const cand[][2] = {
        { "python", NULL }, { "py", "-3" }, { "python3", NULL }
    };
#else
    static const char *const cand[][2] = { { "python3", NULL }, { "python", NULL } };
#endif
    size_t i;

    for (i = 0U; i < (sizeof cand / sizeof cand[0]); i++) {
        if (python_ok(cand[i][0], cand[i][1])) {
            *prog = cand[i][0];
            *arg = cand[i][1];
            return 1;
        }
    }
    return 0;
}

/*
 * La cartella della cache, in .git (quella comune, se e' un worktree):
 * vuota fuori da una repo.
 */
static void cache_dir(Str_t *out)
{
    static const char *const args[] = { "git", "rev-parse", "--git-common-dir", NULL };
    Str_t dir = STR_INIT;
    int code = 0;

    str_reset(out);
    if ((proc_capture(args, PROC_STDERR_NULL, &dir, &code) == GS_OK) && (code == 0)) {
        str_trim_eol(&dir);
        if ((dir.len > 0U) && (sys_abs_path(str_cstr(&dir), out) == GS_OK)) {
            str_add(out, "/shared-twin");
        }
    }
    str_free(&dir);
}

/*
 * Opzioni e file da argv in out (che ha posto per tutti). Le opzioni
 * possono stare anche dopo i file. Ritorna quanti, 0 con l'errore stampato.
 */
static size_t parse_args(int argc, char **argv, const char **out,
                         const char **python, int *no_cache)
{
    const char *c_file = NULL;
    const char *py_file = NULL;
    const OptDef_t *opt;
    size_t n = 0U;
    size_t k;
    int i;
    int end = 0;

    for (i = 1; i < argc; i++) {
        if ((end != 0) || (argv[i][0] != '-') || (argv[i][1] == '\0')) {
            if ((c_file == NULL) && has_ext(argv[i], ".c")) {
                c_file = argv[i];
            } else if ((py_file == NULL) && has_ext(argv[i], ".py")) {
                py_file = argv[i];
            } else {
                twin_error("expected one .c file and one .py file, not '%s'", argv[i]);
                return 0U;
            }
            continue;
        }
        if (strcmp(argv[i], "--") == 0) {
            end = 1;
            continue;
        }
        if (strcmp(argv[i], "--no-cache") == 0) {
            *no_cache = 1;
            continue;
        }
        opt = NULL;
        for (k = 0U; k < N_OPTIONS; k++) {
            if (strcmp(argv[i], options[k].name) == 0) {
                opt = &options[k];
            }
        }
        if ((opt == NULL) && (strcmp(argv[i], "--python") != 0)) {
            /* -DNOME e -Icartella attaccati, come gcc */
            if (((argv[i][1] == 'D') || (argv[i][1] == 'I')) && (argv[i][2] != '\0')) {
                out[n++] = (argv[i][1] == 'D') ? "-D" : "-I";
                out[n++] = argv[i] + 2;
                continue;
            }
            twin_error("unknown option: '%s'", argv[i]);
            return 0U;
        }
        if ((opt != NULL) && (opt->has_value == 0)) {
            out[n++] = opt->engine;
            continue;
        }
        if ((i + 1) >= argc) {
            twin_error("option '%s' requires a value", argv[i]);
            return 0U;
        }
        i++;
        if (opt == NULL) {
            *python = argv[i];
            continue;
        }
        if ((strcmp(opt->name, "--seed") == 0) && !is_number(argv[i])) {
            twin_error("--seed: '%s' is not a number", argv[i]);
            return 0U;
        }
        if (((strcmp(opt->name, "--pair") == 0) || (strcmp(opt->name, "--arg") == 0)) &&
            (strchr(argv[i], '=') == NULL)) {
            twin_error("%s: '=' is missing in '%s'", opt->name, argv[i]);
            return 0U;
        }
        out[n++] = opt->engine;
        out[n++] = argv[i];
    }
    if ((c_file == NULL) || (py_file == NULL)) {
        twin_error("expected one .c file and one .py file");
        return 0U;
    }
    out[n++] = c_file;
    out[n++] = py_file;
    return n;
}

/* Il confronto: trova quello che serve e cede il posto al motore. */
static int run_engine(const char *const *opts, size_t n, const char *python,
                      int no_cache, const char *argv0)
{
    const char **args = xmalloc((n + 10U) * sizeof *args);
    Str_t self = STR_INIT;
    Str_t cache = STR_INIT;
    const char *prog = python;
    const char *arg = NULL;
    size_t k = 0U;
    size_t i;
    int rc = GS_EXIT_FATAL;

    if (!check_file(opts[n - 2U]) || !check_file(opts[n - 1U])) {
        goto exit;
    }
    if (python != NULL) {
        if (!python_ok(python, NULL)) {
            twin_error("'%s' is not Python %u.%u or later", python, PY_MAJOR, PY_MINOR);
            goto exit;
        }
    } else if (!find_python(&prog, &arg)) {
        twin_error("Python %u.%u or later not found: install it, or tell where it is "
                   "with --python <program>", PY_MAJOR, PY_MINOR);
        goto exit;
    }
    if (!sys_in_path("gcc") || !sys_in_path("gcov")) {
        twin_error("gcc and gcov not found in PATH: they are needed to run the C file");
        goto exit;
    }
    if (sys_self_exe(&self) != GS_OK) {
        str_reset(&self);
        str_add(&self, argv0);
    }
    args[k++] = prog;
    if (arg != NULL) {
        args[k++] = arg;
    }
    args[k++] = "-I";
    args[k++] = "-c";
    args[k++] = boot;
    args[k++] = str_cstr(&self);
    if (no_cache == 0) {
        cache_dir(&cache);
        if (cache.len > 0U) {
            args[k++] = "--cache-dir";
            args[k++] = str_cstr(&cache);
        }
    }
    for (i = 0U; i < n; i++) {
        args[k++] = opts[i];
    }
    args[k] = NULL;
    (void)fflush(stdout);
    if (proc_hand_over(args, &rc) != GS_OK) {
        twin_error("cannot run '%s'", prog);
        rc = GS_EXIT_FATAL;
    }

exit:
    str_free(&cache);
    str_free(&self);
    free(args);
    return rc;
}

int main(int argc, char **argv)
{
    const char **opts = NULL;
    const char *python = NULL;
    size_t n;
    int no_cache = 0;
    int rc = GS_EXIT_OK;

    sys_init(&argc, &argv);
    if (argc < 2) {
        fputs(usage_text, stderr);
        rc = GS_EXIT_USAGE;
    } else if (strcmp(argv[1], "-h") == 0) {
        fputs(usage_text, stdout);
    } else if (strcmp(argv[1], "--help") == 0) {
        print_help();
    } else if ((argc == 2) && (strcmp(argv[1], "--engine") == 0)) {
        print_engine();
    } else {
        /* al piu' due voci per argomento (-DNOME), piu' i due file */
        opts = xmalloc(((size_t)argc * 2U + 2U) * sizeof *opts);
        n = parse_args(argc, argv, opts, &python, &no_cache);
        if (n == 0U) {
            fputs(usage_text, stderr);
            rc = GS_EXIT_USAGE;
        } else {
            rc = run_engine(opts, n, python, no_cache, argv[0]);
        }
        free(opts);
    }
    if (fflush(stdout) != 0) {
        rc = GS_EXIT_FATAL;
    }
    return rc;
}

/*
 * gcore.c - il dialogo con git shared e con git (gcore.h).
 */
#include "gcore.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "err.h"
#include "group.h" /* maps/: map_core_exe */
#include "mem.h"
#include "path.h"
#include "proc.h"
#include "sys.h"

/* Quanto si legge di un file per riconoscere un file del gruppo. */
#define PEEK_LEN 64U
/* Oltre questa misura un file non e' un file del gruppo. */
#define READ_MAX (64UL * 1024UL * 1024UL)

void gcore_error(const char *fmt, ...)
{
    va_list ap;

    (void)fflush(stdout);
    (void)fputs("error: ", stderr);
    va_start(ap, fmt);
    (void)vfprintf(stderr, fmt, ap);
    va_end(ap);
    (void)fputc('\n', stderr);
}

/* Un processo, la sua uscita in out: 1 se e' partito ed e' uscito con 0. */
static int capture(const char *const argv[], unsigned flags, Str_t *out)
{
    int code = -1;

    return (proc_capture(argv, flags, out, &code) == GS_OK) && (code == 0);
}

int gcore_status(GCore_t *c, int peers)
{
    const char *args[] = { str_cstr(&c->exe), "status", "--porcelain", "-z",
                           (peers != 0) ? "--peers" : NULL, NULL };
    Str_t out = STR_INIT;
    int code = -1;
    int rc = GS_EXIT_OK;

    porc_free(&c->porc);
    c->dirty_read = 0;
    if (proc_capture(args, 0U, &out, &code) != GS_OK) {
        gcore_error("cannot run 'git shared status'");
        rc = GS_EXIT_FATAL;
    } else if (!porc_parse(str_cstr(&out), out.len, &c->porc)) {
        /* status ha gia' detto perche' (fuori da una repo, ...) */
        if (code == 0) {
            gcore_error("cannot read the output of 'git shared status'");
        }
        rc = (code >= GS_EXIT_FATAL) ? code : GS_EXIT_FATAL;
    } else {
        /* letto */
    }
    str_free(&out);
    return rc;
}

int gcore_open(GCore_t *c)
{
    static const char *const a_prefix[] = { "git", "rev-parse", "--show-prefix",
                                            NULL };
    int rc;

    map_core_exe(&c->exe);
    rc = gcore_status(c, 0);
    if (rc != GS_EXIT_OK) {
        goto exit;
    }
    rc = GS_EXIT_FATAL;
    str_reset(&c->prefix);
    if (!capture(a_prefix, 0U, &c->prefix)) {
        gcore_error("cannot run 'git rev-parse'");
        goto exit;
    }
    str_trim_eol(&c->prefix);
    if (sys_chdir(str_cstr(&c->porc.top)) != 0) {
        gcore_error("cannot enter '%s'", str_cstr(&c->porc.top));
        goto exit;
    }
    rc = GS_EXIT_OK;

exit:
    return rc;
}

void gcore_free(GCore_t *c)
{
    str_free(&c->exe);
    str_free(&c->prefix);
    str_free(&c->dirty);
    porc_free(&c->porc);
}

/* Uguali come path: su Windows anche con maiuscole diverse. */
int gcore_path_same(const char *a, const char *b)
{
#ifdef _WIN32
    return path_eq_nocase(a, b);
#else
    return strcmp(a, b) == 0;
#endif
}

int gcore_path(const GCore_t *c, const char *user, Str_t *out)
{
    Str_t full = STR_INIT;
    Str_t head = STR_INIT;
    size_t n = c->porc.top.len;
    int ok = 0;

    if (!path_is_absolute(user)) {
        ok = path_join_norm(str_cstr(&c->prefix), user, out);
    } else if ((sys_abs_path(user, &full) == GS_OK) && (full.len > n) &&
               (full.buf[n] == '/')) {
        str_addn(&head, full.buf, n);
        ok = gcore_path_same(str_cstr(&head), str_cstr(&c->porc.top)) &&
             path_join_norm("", full.buf + n, out);
    } else {
        /* fuori dalla repo */
    }
    str_free(&full);
    str_free(&head);
    return ok;
}

void gcore_user_path(const GCore_t *c, const char *path, Str_t *out)
{
    const char *pre = str_cstr(&c->prefix); /* "" o "a/b/" */
    size_t common = 0U;
    size_t i;

    str_reset(out);
    for (i = 0U; (pre[i] != '\0') && (pre[i] == path[i]); i++) {
        if (pre[i] == '/') {
            common = i + 1U;
        }
    }
    for (i = common; pre[i] != '\0'; i++) {
        if (pre[i] == '/') {
            str_add(out, "../");
        }
    }
    str_add(out, path + common);
}

const PorcFile_t *gcore_file(const GCore_t *c, const char *path)
{
    return gcore_file_in(&c->porc, path);
}

const PorcFile_t *gcore_file_in(const PorcRepo_t *r, const char *path)
{
    const PorcFile_t *f = NULL;
    size_t i;

    for (i = 0U; (i < r->n) && (f == NULL); i++) {
        if (!r->files[i].invalid && str_eq(&r->files[i].path, path)) {
            f = &r->files[i];
        }
    }
    for (i = 0U; (i < r->n) && (f == NULL); i++) {
        if (!r->files[i].invalid && gcore_path_same(str_cstr(&r->files[i].path), path)) {
            f = &r->files[i];
        }
    }
    return f;
}

int gcore_dirty(GCore_t *c, const char *path)
{
    /* Un processo solo per tutti i path: senza elencarli, che con un gruppo
     * grande non entrerebbero in una riga di comando di Windows. Le opzioni
     * che la configurazione dell'utente puo' cambiare sono fissate qui. */
    static const char *const args[] = { "git", "-c", "diff.autoRefreshIndex=true",
                                        "diff", "--name-only", "-z", "--no-renames",
                                        "--no-ext-diff", "--no-relative", "HEAD",
                                        "--", NULL };

    if (c->dirty_read == 0) {
        c->dirty_read = 1;
        str_reset(&c->dirty);
        if (!capture(args, 0U, &c->dirty)) {
            str_reset(&c->dirty);
        }
    }
    return str_zhas(&c->dirty, path);
}

/* git-shared davanti agli argomenti; da liberare con free. */
static const char **core_argv(const GCore_t *c, const char *const args[])
{
    const char **argv;
    size_t n = 0U;
    size_t i;

    while (args[n] != NULL) {
        n++;
    }
    argv = xmalloc((n + 2U) * sizeof *argv);
    argv[0] = str_cstr(&c->exe);
    for (i = 0U; i <= n; i++) {
        argv[i + 1U] = args[i];
    }
    return argv;
}

int gcore_run(const GCore_t *c, const char *const args[], int print)
{
    const char **argv = core_argv(c, args);
    Str_t out = STR_INIT;
    int code = GS_EXIT_FATAL;

    (void)fflush(stdout);
    if (proc_capture(argv, 0U, &out, &code) != GS_OK) {
        gcore_error("cannot run 'git shared %s'", args[0]);
        code = GS_EXIT_FATAL;
    }
    if (print != 0) {
        (void)fwrite(str_cstr(&out), 1U, out.len, stdout);
    }
    free(argv);
    str_free(&out);
    return code;
}

int gcore_capture(const GCore_t *c, const char *const args[], Str_t *out)
{
    const char **argv = core_argv(c, args);
    int code = GS_EXIT_FATAL;

    (void)fflush(stdout);
    str_reset(out);
    if (proc_capture(argv, 0U, out, &code) != GS_OK) {
        gcore_error("cannot run 'git shared %s'", args[0]);
        code = GS_EXIT_FATAL;
    }
    free(argv);
    return code;
}

int gcore_run_in(const GCore_t *c, const char *const args[], const Str_t *in)
{
    const char **argv = core_argv(c, args);
    Str_t out = STR_INIT;
    Proc_t p;
    int code = GS_EXIT_FATAL;

    (void)fflush(stdout);
    /* Il comando legge tutto lo stdin prima di scrivere: nessun blocco. */
    if (proc_start(&p, argv, PROC_STDIN_PIPE) == GS_OK) {
        (void)fwrite(str_cstr(in), 1U, in->len, p.in);
        proc_close_in(&p);
        if (proc_collect(&p, &out, &code) != GS_OK) {
            code = GS_EXIT_FATAL;
        }
    } else {
        gcore_error("cannot run 'git shared %s'", args[0]);
    }
    free(argv);
    str_free(&out);
    return code;
}

int gcore_blob(const char *rev, Str_t *out)
{
    const char *args[] = { "git", "cat-file", "blob", rev, NULL };

    str_reset(out);
    return capture(args, PROC_STDERR_NULL, out);
}

int gcore_read(const char *path, Str_t *out)
{
    char buf[4096];
    FILE *f = sys_fopen(path, "rb");
    size_t got;
    int ok = 0;

    str_reset(out);
    if (f != NULL) {
        ok = 1;
        while (ok && ((got = fread(buf, 1U, sizeof buf, f)) > 0U)) {
            str_addn(out, buf, got);
            ok = (out->len <= READ_MAX);
        }
        ok = ok && (ferror(f) == 0);
        (void)fclose(f);
    }
    return ok;
}

int gcore_write(const char *path, const Str_t *text)
{
    /* Il file e' scritto in LF: niente avvisi di core.safecrlf (D-140). */
    const char *args[] = { "git", "-c", "core.safecrlf=false", "update-index",
                           "--add", "--", path, NULL };
    Str_t out = STR_INIT;
    FILE *f = sys_fopen(path, "wb");
    int ok = 0;

    if (f != NULL) {
        ok = (fwrite(str_cstr(text), 1U, text->len, f) == text->len);
        ok = (fclose(f) == 0) && ok;
    }
    if (!ok) {
        gcore_error("cannot write '%s'", path);
    } else if (!capture(args, 0U, &out)) {
        gcore_error("cannot stage '%s'", path);
        ok = 0;
    } else {
        /* scritto e in staging */
    }
    str_free(&out);
    return ok;
}

int gcore_git_paths(const char *const args[], const Str_t *paths)
{
    /* I path dallo stdin: un gruppo grande non entra in una riga di comando
     * di Windows. Letterali: un nome con '*' non e' un glob. */
    const char *argv[16] = { "git", "-c", "core.safecrlf=false",
                             "--literal-pathspecs" };
    Str_t out = STR_INIT;
    Proc_t p;
    size_t a = 4U;
    size_t i;
    int code = -1;
    int ok = 0;

    for (i = 0U; (args[i] != NULL) && (a < 13U); i++) {
        argv[a++] = args[i];
    }
    argv[a++] = "--pathspec-from-file=-";
    argv[a++] = "--pathspec-file-nul";
    argv[a] = NULL;
    (void)fflush(stdout);
    /* git legge tutto lo stdin prima di scrivere: nessun blocco. */
    if (proc_start(&p, argv, PROC_STDIN_PIPE) == GS_OK) {
        (void)fwrite(str_cstr(paths), 1U, paths->len, p.in);
        proc_close_in(&p);
        ok = (proc_collect(&p, &out, &code) == GS_OK) && (code == 0);
    }
    (void)fwrite(str_cstr(&out), 1U, out.len, stdout);
    str_free(&out);
    return ok;
}

int gcore_commit(const char *message, const Str_t *paths)
{
    /* --only: cio' che l'utente ha in staging non entra (D-007). */
    const char *args[] = { "commit", "-q", "-m", message, "--only", NULL };

    return gcore_git_paths(args, paths);
}

/* git-shared compare -z -- <path> <a> <b>: l'uscita in out, 0 se fallisce
 * (la versione qui non c'e'). */
static int compare(const GCore_t *c, const char *path, const char *a,
                   const char *b, Str_t *out)
{
    const char *args[] = { str_cstr(&c->exe), "compare", "-z", "--", path, a, b,
                           NULL };

    str_reset(out);
    return capture(args, PROC_STDERR_NULL, out);
}

/* Il primo record che comincia con word: quello che segue, o NULL. */
static const char *record(const Str_t *out, const char *word)
{
    const char *p;
    const char *found = NULL;
    size_t n = strlen(word);

    for (p = str_znext(out, NULL); (p != NULL) && (found == NULL);
         p = str_znext(out, p)) {
        if (strncmp(p, word, n) == 0) {
            found = p + n;
        }
    }
    return found;
}

/* La versione della riga "version <oid> ..." che comincia in v (dopo la
 * parola; NULL = non c'e'), "" se non si legge. */
static void take_version(const char *v, char out[PORC_OID_MAX + 1U])
{
    size_t n = (v != NULL) ? strcspn(v, " ") : 0U;

    out[0] = '\0';
    if ((n > 0U) && (n <= PORC_OID_MAX)) {
        memcpy(out, v, n);
        out[n] = '\0';
    }
}

eGRel_t gcore_relation(const GCore_t *c, const char *path, const char *declared,
                       char from[PORC_OID_MAX + 1U])
{
    Str_t out = STR_INIT;
    const char *r = NULL;
    const char *p;
    const char *last = NULL;
    eGRel_t rel = GREL_UNKNOWN;

    if (from != NULL) {
        from[0] = '\0';
    }
    if (compare(c, path, declared, "base", &out)) {
        r = record(&out, "relation - ");
        /* due righe version, nell'ordine degli argomenti: la seconda */
        for (p = str_znext(&out, NULL); (p != NULL) && (from != NULL);
             p = str_znext(&out, p)) {
            if (strncmp(p, "version ", 8U) == 0) {
                last = p + 8U;
            }
        }
        if (from != NULL) {
            take_version(last, from);
        }
    }
    if (r == NULL) {
        rel = GREL_UNKNOWN;
    } else if (strcmp(r, "same") == 0) {
        rel = GREL_SAME;
    } else if (strcmp(r, "second-contains") == 0) {
        rel = GREL_AHEAD;
    } else if (strcmp(r, "first-contains") == 0) {
        rel = GREL_BEHIND;
    } else {
        rel = GREL_DIVERGED; /* diverged, forked */
    }
    str_free(&out);
    return rel;
}

int gcore_base(const GCore_t *c, const char *path, char out[PORC_OID_MAX + 1U])
{
    Str_t text = STR_INIT;
    const char *v = NULL;

    if (compare(c, path, "base", "latest", &text)) {
        v = record(&text, "version ");
    }
    take_version(v, out);
    str_free(&text);
    return out[0] != '\0';
}

size_t gcore_next_group(const GCore_t *c, size_t from)
{
    char buf[PEEK_LEN + 1U];
    const PorcFile_t *f;
    FILE *in;
    size_t i;
    size_t got;
    size_t found = c->porc.n;

    for (i = from; (i < c->porc.n) && (found == c->porc.n); i++) {
        f = &c->porc.files[i];
        in = (!f->invalid && gfile_named(str_cstr(&f->path)))
                 ? sys_fopen(str_cstr(&f->path), "rb")
                 : NULL; /* D-165: gli altri non si aprono */
        if (in != NULL) {
            got = fread(buf, 1U, PEEK_LEN, in);
            buf[got] = '\0';
            (void)fclose(in);
            if (gfile_is_group(buf)) {
                found = i;
            }
        }
    }
    return found;
}

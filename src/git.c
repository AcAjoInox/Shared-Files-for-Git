/*
 * git.c - accesso a git tramite i suoi comandi.
 */
#include "git.h"

#include <stdlib.h>
#include <string.h>

#include "mem.h"
#include "sys.h"

#if defined(_WIN32)
#define GIT_EXE "git.exe"
#else
#define GIT_EXE "git"
#endif

/* ---- Oid ---------------------------------------------------------------- */

static int hex_digit(char c)
{
    int v = -1;

    if ((c >= '0') && (c <= '9')) {
        v = c - '0';
    } else if ((c >= 'a') && (c <= 'f')) {
        v = (c - 'a') + 10;
    } else if ((c >= 'A') && (c <= 'F')) {
        v = (c - 'A') + 10;
    } else {
        /* non esadecimale */
    }
    return v;
}

int oid_from_hex(Oid_t *oid, const char *hex, size_t len)
{
    size_t i;
    int hi;
    int lo;
    int ok = (len == (2U * GS_OID_RAW_SHA1)) || (len == GS_OID_HEX_MAX);

    for (i = 0U; ok && (i < (len / 2U)); i++) {
        hi = hex_digit(hex[2U * i]);
        lo = hex_digit(hex[(2U * i) + 1U]);
        ok = (hi >= 0) && (lo >= 0);
        if (ok) {
            oid->raw[i] = (uint8_t)((unsigned)hi << 4U | (unsigned)lo);
        }
    }
    oid->len = ok ? (uint8_t)(len / 2U) : 0U;
    return ok;
}

void oid_to_hex(const Oid_t *oid, char hex[OID_HEX_SIZE])
{
    static const char digits[] = "0123456789abcdef";
    size_t i;

    for (i = 0U; i < oid->len; i++) {
        hex[2U * i] = digits[oid->raw[i] >> 4U];
        hex[(2U * i) + 1U] = digits[oid->raw[i] & 0x0FU];
    }
    hex[2U * (size_t)oid->len] = '\0';
}

int oid_eq(const Oid_t *a, const Oid_t *b)
{
    return (a->len != 0U) && (a->len == b->len) &&
           (memcmp(a->raw, b->raw, a->len) == 0);
}

void oidlist_add(OidList_t *l, const Oid_t *oid)
{
    if (l->n == l->cap) {
        l->cap = (l->cap == 0U) ? 16U : (l->cap * 2U);
        l->v = xrealloc(l->v, l->cap * sizeof *l->v);
    }
    l->v[l->n] = *oid;
    l->n++;
}

int oidlist_has(const OidList_t *l, const Oid_t *oid)
{
    size_t i;
    int found = 0;

    for (i = 0U; (i < l->n) && (found == 0); i++) {
        found = oid_eq(&l->v[i], oid);
    }
    return found;
}

void oidlist_free(OidList_t *l)
{
    free(l->v);
    l->v = NULL;
    l->n = 0U;
    l->cap = 0U;
}

/* ---- Processi git ------------------------------------------------------ */

/* Programma git da lanciare (vedi git.h). Calcolato una sola volta. */
static const char *git_program(void)
{
    static char *program = NULL;
    char *exec_path;
    Str_t s = STR_INIT;
    FILE *f;

    if (program == NULL) {
        /* In UTF-8 come ogni path del programma: su Windows getenv la
         * darebbe nella code page ANSI, e con git sotto C:\Users\Jose'
         * non partirebbe nessun comando (reportIdea C-05, D-097). */
        exec_path = sys_getenv("GIT_EXEC_PATH");
        if (exec_path != NULL) {
            str_addf(&s, "%s/%s", exec_path, GIT_EXE);
            free(exec_path);
            f = sys_fopen(str_cstr(&s), "rb");
            if (f != NULL) {
                (void)fclose(f);
                program = xstrdup(str_cstr(&s));
            }
        }
        if (program == NULL) {
            program = xstrdup("git");
        }
        str_free(&s);
    }
    return program;
}

/* argv per proc_*: git_program() seguito da args. Da liberare con free. */
static const char **make_argv(const char *const args[])
{
    size_t n = 0U;
    size_t i;
    const char **argv;

    while (args[n] != NULL) {
        n++;
    }
    argv = xmalloc((n + 2U) * sizeof *argv);
    argv[0] = git_program();
    for (i = 0U; i < n; i++) {
        argv[i + 1U] = args[i];
    }
    argv[n + 1U] = NULL;
    return argv;
}

eGsErr_t git_start(Proc_t *p, const char *const args[], unsigned flags)
{
    const char **argv = make_argv(args);
    eGsErr_t err = proc_start(p, argv, flags);

    free((void *)argv);
    return err;
}

eGsErr_t git_capture(const char *const args[], unsigned flags, Str_t *out,
                     int *exit_code)
{
    const char **argv = make_argv(args);
    eGsErr_t err = proc_capture(argv, flags, out, exit_code);

    free((void *)argv);
    return err;
}

eGsErr_t git_run(const char *const args[], unsigned flags, Str_t *out)
{
    Str_t tmp = STR_INIT;
    Str_t *dst = (out != NULL) ? out : &tmp;
    int code = 0;
    eGsErr_t err = git_capture(args, flags, dst, &code);

    if ((err == GS_OK) && (code != 0)) {
        err = GS_ERR_GIT;
    }
    str_trim_eol(dst);
    str_free(&tmp);
    return err;
}

eGsErr_t git_update_ref(const char *ref, const Oid_t *new_oid,
                        const Oid_t *old_oid, const char *reason)
{
    const char *args[] = { "update-ref", "-m", reason, ref, NULL, NULL, NULL };
    char new_hex[OID_HEX_SIZE];
    char old_hex[OID_HEX_SIZE];

    oid_to_hex(new_oid, new_hex);
    args[4] = new_hex;
    if (old_oid != NULL) {
        oid_to_hex(old_oid, old_hex);
        args[5] = old_hex;
    } else {
        args[5] = ""; /* valore vecchio vuoto: la ref non deve esistere */
    }
    return git_run(args, 0U, NULL);
}

eGsErr_t git_set_ref(const char *ref, const Oid_t *new_oid, const char *reason)
{
    const char *args[] = { "update-ref", "-m", reason, ref, NULL, NULL };
    char new_hex[OID_HEX_SIZE];

    oid_to_hex(new_oid, new_hex);
    args[4] = new_hex;
    return git_run(args, 0U, NULL);
}

eGsErr_t git_delete_refs(const Str_t *refs)
{
    static const char *const args[] = { "update-ref", "--stdin", NULL };
    const char *r;
    Str_t out = STR_INIT;
    Proc_t p;
    int code = 0;
    eGsErr_t err = GS_OK;

    if (refs->len > 0U) {
        err = git_start(&p, args, PROC_STDIN_PIPE);
        if (err == GS_OK) {
            for (r = str_znext(refs, NULL); r != NULL; r = str_znext(refs, r)) {
                (void)fprintf(p.in, "delete %s\n", r);
            }
            proc_close_in(&p);
            err = proc_collect(&p, &out, &code);
            if ((err == GS_OK) && (code != 0)) {
                err = GS_ERR_GIT;
            }
        }
    }
    str_free(&out);
    return err;
}

/* ---- Interrogazioni in serie ------------------------------------------- */

/*
 * Il cat-file parte alla prima domanda, non all'apertura: i comandi che non
 * ne fanno (status senza file shared, gli hook dove nessun file e' attivo,
 * gli errori) non pagano il processo. Aprirlo piu' tardi lo rende solo piu'
 * recente: chi cambia l'index lo riapre comunque (refresh).
 */
eGsErr_t git_batch_open(GitBatch_t *b)
{
    str_init(&b->line);
    b->size = 0UL;
    b->started = 0;
    b->rd_started = 0;
    str_init(&b->alt);
    b->up_started = 0;
    str_init(&b->up_reason);
    return GS_OK;
}

/* Avvia il cat-file se non e' ancora partito. 0 se non parte. */
static int batch_start(GitBatch_t *b)
{
    static const char *const args[] = {
        "cat-file", "--batch-check=%(objecttype) %(objectname) %(objectsize)",
        NULL
    };

    if ((b->started == 0) && (git_start(&b->p, args, PROC_STDIN_PIPE) == GS_OK)) {
        b->started = 1;
    }
    return b->started;
}

eGitObj_t git_batch_query(GitBatch_t *b, const char *name, Oid_t *oid)
{
    static const struct {
        const char *name;
        eGitObj_t type;
    } types[] = {
        { "blob", GIT_OBJ_BLOB },
        { "tree", GIT_OBJ_TREE },
        { "commit", GIT_OBJ_COMMIT },
    };
    const char *line;
    const char *sp;
    const char *sz;
    size_t type_len;
    size_t i;
    eGitObj_t type = GIT_OBJ_ERROR;

    oid->len = 0U;
    b->size = 0UL;
    /* cat-file svuota il proprio output a ogni risposta: domanda, fflush,
     * risposta, senza rischio di blocco (proc.h). */
    if (!batch_start(b) ||
        (fputs(name, b->p.in) < 0) || (fputc('\n', b->p.in) == EOF) ||
        (fflush(b->p.in) != 0) || (proc_read(&b->p, '\n', &b->line) == 0)) {
        goto exit;
    }
    /* Risposta: "<tipo> <oid> <dimensione>", oppure "<nome> missing" (o
     * "ambiguous"). Il nome puo' contenere spazi, oid e dimensione no:
     * conta cio' che segue il primo spazio, che deve essere un oid valido,
     * uno spazio e sole cifre. */
    type = GIT_OBJ_MISSING;
    line = str_cstr(&b->line);
    sp = strchr(line, ' ');
    sz = (sp != NULL) ? strchr(sp + 1, ' ') : NULL;
    if ((sz != NULL) && (sz[1] != '\0') &&
        (strspn(sz + 1, "0123456789") == strlen(sz + 1)) &&
        oid_from_hex(oid, sp + 1, (size_t)(sz - (sp + 1)))) {
        b->size = strtoul(sz + 1, NULL, 10);
        type = GIT_OBJ_OTHER;
        type_len = (size_t)(sp - line);
        for (i = 0U; i < (sizeof types / sizeof types[0]); i++) {
            if ((strlen(types[i].name) == type_len) &&
                (strncmp(line, types[i].name, type_len) == 0)) {
                type = types[i].type;
            }
        }
    }

exit:
    return type;
}

int git_batch_blob(GitBatch_t *b, const char *name, Oid_t *oid)
{
    return git_batch_query(b, name, oid) == GIT_OBJ_BLOB;
}

static void reader_stop(GitBatch_t *b)
{
    int code = 0;

    if (b->rd_started != 0) {
        (void)proc_finish(&b->rd, &code);
        b->rd_started = 0;
    }
}

static void updater_stop(GitBatch_t *b)
{
    int code = 0;

    if (b->up_started != 0) {
        (void)proc_finish(&b->up, &code);
        b->up_started = 0;
    }
}

void git_batch_close(GitBatch_t *b)
{
    int code = 0;

    if (b->started != 0) {
        (void)proc_finish(&b->p, &code);
        b->started = 0;
    }
    reader_stop(b);
    updater_stop(b);
    str_free(&b->alt);
    str_free(&b->up_reason);
    str_free(&b->line);
}

/* ---- Lettore dei contenuti --------------------------------------------- */

int git_direct_off(void)
{
    static int off = -1; /* -1 = non ancora letto */
    char *v;

    if (off < 0) {
        v = sys_getenv("GIT_SHARED_TEST_NO_DIRECT");
        off = ((v != NULL) && (v[0] != '\0')) ? 1 : 0;
        free(v);
    }
    return off;
}

#ifdef _WIN32
#define ALT_SEP ';'
#else
#define ALT_SEP ':'
#endif

int git_alternate_ok(const char *dir)
{
    return (dir[0] != '\0') && (dir[0] != '"') && (strchr(dir, ALT_SEP) == NULL);
}

void git_batch_alternates(GitBatch_t *b, const Str_t *dirs)
{
    Str_t alt = STR_INIT;
    const char *d;

    for (d = str_znext(dirs, NULL); d != NULL; d = str_znext(dirs, d)) {
        /* un path con il separatore andrebbe tra virgolette: resta fuori,
         * e i suoi oggetti mancano al lettore */
        if (!git_alternate_ok(d)) {
            continue;
        }
        if (alt.len > 0U) {
            str_addch(&alt, ALT_SEP);
        }
        str_add(&alt, d);
    }
    if (!str_eq(&b->alt, str_cstr(&alt))) {
        reader_stop(b);
        str_reset(&b->alt);
        str_add(&b->alt, str_cstr(&alt));
    }
    str_free(&alt);
}

/* Avvia il lettore se non e' ancora partito. 0 se non parte. */
static int reader_start(GitBatch_t *b)
{
    static const char *const args[] = { "cat-file", "--batch", NULL };
    static const char var[] = "GIT_ALTERNATE_OBJECT_DIRECTORIES";
    char *before;

    if (b->rd_started == 0) {
        if (b->alt.len == 0U) {
            b->rd_started = (git_start(&b->rd, args, PROC_STDIN_PIPE) == GS_OK);
        } else {
            /* solo per questo processo: poi torna quella di prima */
            before = sys_getenv(var);
            if (sys_setenv(var, str_cstr(&b->alt)) == 0) {
                b->rd_started = (git_start(&b->rd, args, PROC_STDIN_PIPE) == GS_OK);
            }
            if (before != NULL) {
                (void)sys_setenv(var, before);
                free(before);
            } else {
                sys_unsetenv(var);
            }
        }
    }
    return b->rd_started;
}

eGitObj_t git_batch_read(GitBatch_t *b, const Oid_t *oid, Str_t *content)
{
    char hex[OID_HEX_SIZE];
    char buf[8192];
    const char *sp;
    const char *type;
    unsigned long left;
    size_t want;
    size_t got;
    eGitObj_t kind = GIT_OBJ_ERROR;

    str_reset(content);
    if ((oid->len == 0U) || !reader_start(b)) {
        goto exit;
    }
    oid_to_hex(oid, hex);
    if ((fprintf(b->rd.in, "%s\n", hex) < 0) || (fflush(b->rd.in) != 0) ||
        (proc_read(&b->rd, '\n', &b->line) == 0)) {
        goto fail;
    }
    /* "<oid> <tipo> <dimensione>" oppure "<oid> missing" */
    sp = strchr(str_cstr(&b->line), ' ');
    if (sp == NULL) {
        goto fail;
    }
    type = sp + 1;
    if (strcmp(type, "missing") == 0) {
        kind = GIT_OBJ_MISSING;
        goto exit;
    }
    sp = strchr(type, ' ');
    if ((sp == NULL) || (sp[1] == '\0') ||
        (strspn(sp + 1, "0123456789") != strlen(sp + 1))) {
        goto fail;
    }
    if (strncmp(type, "blob ", 5U) == 0) {
        kind = GIT_OBJ_BLOB;
    } else if (strncmp(type, "tree ", 5U) == 0) {
        kind = GIT_OBJ_TREE;
    } else if (strncmp(type, "commit ", 7U) == 0) {
        kind = GIT_OBJ_COMMIT;
    } else {
        kind = GIT_OBJ_OTHER;
    }
    for (left = strtoul(sp + 1, NULL, 10); left > 0UL; left -= (unsigned long)got) {
        want = (left < sizeof buf) ? (size_t)left : sizeof buf;
        got = fread(buf, 1U, want, b->rd.out);
        if (got == 0U) {
            goto fail;
        }
        str_addn(content, buf, got);
    }
    if (getc(b->rd.out) != '\n') {
        goto fail;
    }
    goto exit;

fail:
    /* il lettore si chiude: la prossima lettura ne avvia un altro */
    kind = GIT_OBJ_ERROR;
    str_reset(content);
    reader_stop(b);
exit:
    return kind;
}

/* ---- Sessione delle ref ------------------------------------------------ */

/* Una riga alla sessione e la risposta attesa. 0 se non torna. */
static int updater_say(GitBatch_t *b, const char *cmd, const char *reply)
{
    return (fputs(cmd, b->up.in) >= 0) && (fflush(b->up.in) == 0) &&
           (proc_read(&b->up, '\n', &b->line) != 0) &&
           (strcmp(str_cstr(&b->line), reply) == 0);
}

eGsErr_t git_batch_update_ref(GitBatch_t *b, const char *ref,
                              const Oid_t *new_oid, const Oid_t *old_oid,
                              const char *reason)
{
    const char *args[] = { "update-ref", "-m", reason, "--stdin", NULL };
    char new_hex[OID_HEX_SIZE];
    char old_hex[OID_HEX_SIZE];
    Str_t cmd = STR_INIT;
    eGsErr_t err = GS_ERR_GIT;

    /* Senza valore vecchio, o con un nome che in una riga non sta: come
     * prima. */
    if (git_direct_off() || (old_oid == NULL) || (strpbrk(ref, " \t\r\n\"\\") != NULL)) {
        return git_update_ref(ref, new_oid, old_oid, reason);
    }
    if (b->up_started == 0) {
        str_reset(&b->up_reason);
        str_add(&b->up_reason, reason);
        b->up_started = (git_start(&b->up, args, PROC_STDIN_PIPE) == GS_OK);
    }
    if ((b->up_started == 0) || !str_eq(&b->up_reason, reason)) {
        return git_update_ref(ref, new_oid, old_oid, reason);
    }
    oid_to_hex(new_oid, new_hex);
    oid_to_hex(old_oid, old_hex);
    str_addf(&cmd, "update %s %s %s\n", ref, new_hex, old_hex);
    /* update non risponde; se non riesce git termina con il suo errore
     * (su stderr, come git update-ref) e "commit: ok" non arriva. */
    if (updater_say(b, "start\n", "start: ok") &&
        (fputs(str_cstr(&cmd), b->up.in) >= 0) &&
        updater_say(b, "commit\n", "commit: ok")) {
        err = GS_OK;
    } else {
        updater_stop(b); /* la prossima volta riparte */
    }
    str_free(&cmd);
    return err;
}

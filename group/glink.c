/*
 * glink.c - collegare piu' file insieme, tutti o nessuno (glink.h).
 */
#include "glink.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "err.h"
#include "mem.h"
#include "proc.h"
#include "sys.h"

#define GITSHARED ".gitshared"

/* ---- la sorgente ---- */

/* Un processo nella cartella dir, poi di nuovo nella radice della repo. 1
 * se e' uscito con 0. */
static int capture_in(const GCore_t *c, const char *dir, const char *const argv[],
                      Str_t *out)
{
    int code = -1;
    int ok = 0;

    str_reset(out);
    if (sys_chdir(dir) == 0) {
        ok = (proc_capture(argv, PROC_CLEAN_ENV | PROC_STDERR_NULL, out, &code) ==
              GS_OK) && (code == 0);
        if (sys_chdir(str_cstr(&c->porc.top)) != 0) {
            gcore_error("cannot enter '%s'", str_cstr(&c->porc.top));
            ok = 0;
        }
    }
    return ok;
}

int gsource_open(const GCore_t *c, const char *dir, GSource_t *s)
{
    static const char *const a_prefix[] = { "git", "rev-parse", "--show-prefix",
                                            NULL };
    /* --no-receive: guardare una repo non la cambia, come in maps */
    const char *a_status[] = { str_cstr(&c->exe), "status", "--porcelain", "-z",
                               "--no-receive", NULL };
    Str_t out = STR_INIT;
    int ok;

    ok = capture_in(c, dir, a_prefix, &s->prefix);
    str_trim_eol(&s->prefix);
    ok = ok && capture_in(c, dir, a_status, &out) &&
         porc_parse(str_cstr(&out), out.len, &s->porc);
    str_free(&out);
    return ok;
}

void gsource_free(GSource_t *s)
{
    porc_free(&s->porc);
    str_free(&s->prefix);
}

int gsource_version(const GCore_t *c, const GSource_t *s, const char *version,
                    Str_t *out)
{
    const char *args[] = { "git", "cat-file", "blob", NULL, NULL };
    Str_t rev = STR_INIT;
    int ok;

    str_addf(&rev, "%s:content", version);
    args[3] = str_cstr(&rev);
    ok = capture_in(c, str_cstr(&s->porc.top), args, out);
    str_free(&rev);
    return ok;
}

/* ---- l'elenco ---- */

int glink_linked(const PorcFile_t *f)
{
    return (f != NULL) && !f->invalid && (f->path.len > 0U) &&
           !str_eq(&f->state, "unlinked") && !str_eq(&f->state, "absent") &&
           !str_eq(&f->state, "inconsistent");
}

void glink_free(GLinks_t *l)
{
    size_t i;

    for (i = 0U; i < l->n; i++) {
        str_free(&l->v[i].src);
        str_free(&l->v[i].dest);
        str_free(&l->v[i].was);
    }
    free(l->v);
    l->v = NULL;
    l->n = 0U;
    str_free(&l->gs_was);
}

/* Quanto di path e' una cartella che esiste: 0 se solo la radice. */
static size_t dir_there(const char *path)
{
    Str_t dir = STR_INIT;
    const char *slash;
    size_t n = 0U;

    str_add(&dir, path);
    while ((n == 0U) && ((slash = strrchr(str_cstr(&dir), '/')) != NULL)) {
        str_setlen(&dir, (size_t)(slash - str_cstr(&dir)));
        if (sys_is_dir(str_cstr(&dir))) {
            n = dir.len;
        }
    }
    str_free(&dir);
    return n;
}

/* 1 se il file in HEAD ha quel contenuto e qui non e' cambiato. */
static int same_in_head(GCore_t *c, const char *path, const char *blob)
{
    const char *args[] = { "git", "rev-parse", "-q", "--verify", NULL, NULL };
    Str_t rev = STR_INIT;
    Str_t out = STR_INIT;
    int code = -1;
    int same;

    str_addf(&rev, "HEAD:%s", path);
    args[4] = str_cstr(&rev);
    same = (proc_capture(args, PROC_STDERR_NULL, &out, &code) == GS_OK) && (code == 0);
    str_trim_eol(&out);
    same = same && str_eq(&out, blob) && !gcore_dirty(c, path);
    str_free(&out);
    str_free(&rev);
    return same;
}

/* Un file nuovo per questa repo: la destinazione e il nome sono liberi? Le
 * altre condizioni le controlla link. 0 con l'errore stampato. */
static int check_new(GCore_t *c, GLink_t *k, const PorcFile_t *f, const char *blob,
                     int force)
{
    const char *dest = str_cstr(&k->dest);
    const PorcFile_t *other = gcore_file(c, dest);
    size_t i;
    int ok = 1;

    if (other != NULL) {
        gcore_error("%s: already shared here, with another ID", dest);
        return 0;
    }
    for (i = 0U; i < c->porc.n; i++) {
        if (str_eq(&c->porc.files[i].name, str_cstr(&f->name)) &&
            !str_eq(&c->porc.files[i].state, "absent")) {
            gcore_error("%s: the name '%s' is already used in .gitshared by %s", dest,
                        str_cstr(&f->name), str_cstr(&c->porc.files[i].path));
            return 0;
        }
    }
    if (sys_is_dir(dest)) {
        gcore_error("%s: is a folder", dest);
        ok = 0;
    } else if (!gcore_read(dest, &k->was)) {
        k->dir = dir_there(dest);
    } else if (same_in_head(c, dest, blob)) {
        k->keep = 1;
    } else if (force != 0) {
        k->existed = 1;
    } else {
        gcore_error("%s: already exists, and is not the version of the group: use "
                    "-f to overwrite it, or link it first with 'git shared link'",
                    dest);
        ok = 0;
    }
    return ok;
}

int glink_add(GCore_t *c, GLinks_t *l, const GSource_t *s, const PorcFile_t *f,
              const char *version, const char *blob, const char *dest, int force)
{
    const PorcFile_t *here = porc_find(&c->porc, f->id);
    GLink_t *v;
    GLink_t *k;
    int ok = 1;

    v = xmalloc((l->n + 1U) * sizeof *v);
    if (l->n > 0U) {
        memcpy(v, l->v, l->n * sizeof *v);
    }
    free(l->v);
    l->v = v;
    k = &l->v[l->n];
    l->n++;
    memset(k, 0, sizeof *k);
    str_init(&k->src);
    str_init(&k->dest);
    str_init(&k->was);
    (void)strcpy(k->id, f->id);
    (void)strcpy(k->version, version);
    str_addf(&k->src, "%s/%s", str_cstr(&s->porc.top), str_cstr(&f->path));
    if (here == NULL) {
        str_add(&k->dest, dest);
        ok = check_new(c, k, f, blob, force);
    } else if (str_eq(&here->state, "unlinked") && !here->invalid) {
        str_add(&k->dest, str_cstr(&here->path)); /* vale il path dichiarato */
        k->relink = 1;
    } else {
        gcore_error("%s: %s here: 'git shared status' says why", dest,
                    str_cstr(&here->state));
        ok = 0;
    }
    return ok;
}

const GLink_t *glink_find(const GLinks_t *l, const char *id)
{
    const GLink_t *k = NULL;
    size_t i;

    for (i = 0U; (i < l->n) && (k == NULL); i++) {
        if (strcmp(l->v[i].id, id) == 0) {
            k = &l->v[i];
        }
    }
    return k;
}

void glink_paths(const GLinks_t *l, Str_t *paths)
{
    size_t i;
    int any = 0;

    for (i = 0U; i < l->n; i++) {
        if (l->v[i].relink == 0) {
            str_addz(paths, str_cstr(&l->v[i].dest));
            any = 1;
        }
    }
    if (any != 0) {
        str_addz(paths, GITSHARED);
    }
}

/* ---- collegare ---- */

static int link_one(const GCore_t *c, const GLink_t *k)
{
    const char *args[8];
    size_t a = 0U;

    args[a++] = "link";
    if ((k->relink == 0) && (k->keep == 0)) {
        args[a++] = "--to";
        args[a++] = k->version;
        if (k->existed != 0) {
            args[a++] = "-f";
        }
    }
    args[a++] = "--";
    args[a++] = str_cstr(&k->src);
    args[a++] = str_cstr(&k->dest);
    args[a] = NULL;
    return gcore_run(c, args, 0) == GS_EXIT_OK;
}

int glink_run(GCore_t *c, GLinks_t *l)
{
    Str_t head = STR_INIT;
    size_t i;
    int pass;
    int ok = 1;

    if (l->n == 0U) {
        return 1;
    }
    /* Per annullare si rimette .gitshared com'era, e un link fatto a mano
     * che aspetta il commit finirebbe nel nostro: deve essere pulito. */
    l->gs_there = gcore_read(GITSHARED, &l->gs_was);
    if (gcore_dirty(c, GITSHARED) ||
        ((l->gs_there != 0) && !gcore_blob("HEAD:" GITSHARED, &head))) {
        gcore_error(".gitshared has changes not committed: commit or discard them "
                    "first");
        str_free(&head);
        return 0;
    }
    str_free(&head);
    /* I ri-agganci per ultimi: valgono subito e non c'e' niente da
     * annullare, quindi si fanno solo se il resto e' riuscito. */
    for (pass = 0; pass < 2; pass++) {
        for (i = 0U; ok && (i < l->n); i++) {
            if (l->v[i].relink == pass) {
                l->v[i].done = 1; /* anche a meta': si annulla */
                ok = link_one(c, &l->v[i]);
            }
        }
    }
    if (!ok) {
        glink_undo(c, l);
    }
    return ok;
}

/* Toglie le cartelle vuote sopra path, tranne quelle che c'erano (keep). */
static void drop_dirs(const char *path, size_t keep)
{
    Str_t dir = STR_INIT;
    const char *slash;
    int ok = 1;

    str_add(&dir, path);
    while (ok && ((slash = strrchr(str_cstr(&dir), '/')) != NULL)) {
        str_setlen(&dir, (size_t)(slash - str_cstr(&dir)));
        ok = (dir.len > keep) && (sys_rmdir(str_cstr(&dir)) == 0);
    }
    str_free(&dir);
}

/* Rimette il contenuto di un file. */
static void put_back(const char *path, const Str_t *text)
{
    FILE *f = sys_fopen(path, "wb");
    int ok = 0;

    if (f != NULL) {
        ok = (fwrite(str_cstr(text), 1U, text->len, f) == text->len);
        ok = (fclose(f) == 0) && ok;
    }
    if (!ok) {
        gcore_error("cannot write '%s'", path);
    }
}

void glink_undo(const GCore_t *c, GLinks_t *l)
{
    static const char *const reset[] = { "reset", "-q", NULL };
    /* scarta le attese dei link spariti da .gitshared (REQ-F-023); con
     * --no-receive non lo farebbe */
    const char *status[] = { str_cstr(&c->exe), "status", "--porcelain", NULL };
    Str_t paths = STR_INIT;
    Str_t out = STR_INIT;
    GLink_t *k;
    size_t i;
    int code = 0;

    for (i = 0U; i < l->n; i++) {
        k = &l->v[i];
        if ((k->done == 0) || (k->relink != 0)) {
            continue;
        }
        k->done = 0;
        str_addz(&paths, str_cstr(&k->dest));
        if (k->existed != 0) {
            put_back(str_cstr(&k->dest), &k->was);
        } else if (k->keep == 0) {
            (void)sys_remove(str_cstr(&k->dest));
            drop_dirs(str_cstr(&k->dest), k->dir);
        } else {
            /* non era stato toccato */
        }
    }
    if (paths.len > 0U) {
        if (l->gs_there != 0) {
            put_back(GITSHARED, &l->gs_was);
        } else {
            (void)sys_remove(GITSHARED);
        }
        str_addz(&paths, GITSHARED);
        if (!gcore_git_paths(reset, &paths)) {
            gcore_error("cannot restore the index: 'git status' shows what is left");
        }
        (void)proc_capture(status, PROC_STDERR_NULL, &out, &code);
    }
    str_free(&out);
    str_free(&paths);
}

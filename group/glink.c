/*
 * glink.c - collegare piu' file insieme, tutti o nessuno (glink.h).
 */
#include "glink.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "err.h"
#include "mem.h"
#include "path.h"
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

/* ---- un remoto ---- */

void gremote_url(const GCore_t *c, const char *user, Str_t *out)
{
    Str_t dir = STR_INIT;

    str_reset(out);
    if (!path_is_absolute(user)) {
        str_addf(&dir, "%s%s", str_cstr(&c->prefix), user);
    }
    if ((dir.len == 0U) || !sys_is_dir(str_cstr(&dir)) ||
        (sys_abs_path(str_cstr(&dir), out) != GS_OK)) {
        str_reset(out);
        str_add(out, user);
    }
    str_free(&dir);
}

/* Il primo campo di p in out, fino allo spazio; il resto, o NULL. */
static const char *field(const char *p, char *out, size_t size)
{
    const char *sp = strchr(p, ' ');
    size_t n = (sp != NULL) ? (size_t)(sp - p) : strlen(p);

    if ((n == 0U) || (n >= size)) {
        return NULL;
    }
    memcpy(out, p, n);
    out[n] = '\0';
    return (sp != NULL) ? (sp + 1) : (p + n);
}

int gremote_open(const GCore_t *c, const char *url, GRemote_t *r)
{
    const char *args[] = { "ls", "--porcelain", "-z", "--", url, NULL };
    Str_t out = STR_INIT;
    const char *p;
    const char *rest;
    char kind[16];
    char sid[PORC_ID_LEN + 1U];
    GChain_t *ch;
    size_t i;
    int ok;

    str_add(&r->url, url);
    ok = (gcore_capture(c, args, &out) == GS_EXIT_OK) &&
         (strncmp(str_cstr(&out), "# porcelain 1", 13U) == 0);
    for (p = str_znext(&out, NULL); ok && (p != NULL); p = str_znext(&out, p)) {
        if (strncmp(p, "chain ", 6U) == 0) {
            r->v = xrealloc(r->v, (r->n + 1U) * sizeof *r->v);
            ch = &r->v[r->n];
            memset(ch, 0, sizeof *ch);
            str_init(&ch->name);
            str_init(&ch->authority);
            r->n++;
            rest = field(p + 6, ch->id, sizeof ch->id);
            rest = (rest != NULL) ? field(rest, ch->birth, sizeof ch->birth) : NULL;
            rest = (rest != NULL) ? field(rest, kind, sizeof kind) : NULL;
            if (rest != NULL) {
                ch->copy = (strcmp(kind, "authority") != 0);
                str_add(&ch->name, rest);
            } else {
                r->n--; /* riga che non si legge: come se non ci fosse */
                str_free(&ch->name);
                str_free(&ch->authority);
            }
        } else if (strncmp(p, "authority ", 10U) == 0) {
            rest = field(p + 10, sid, sizeof sid);
            for (i = 0U; (rest != NULL) && (i < r->n); i++) {
                if (strcmp(r->v[i].id, sid) == 0) {
                    str_reset(&r->v[i].authority);
                    str_add(&r->v[i].authority, rest);
                }
            }
        } else {
            /* righe che qui non servono, o sconosciute */
        }
    }
    if (!ok && (out.len > 0U)) {
        gcore_error("cannot read the output of 'git shared ls'");
    }
    str_free(&out);
    return ok;
}

void gremote_free(GRemote_t *r)
{
    size_t i;

    for (i = 0U; i < r->n; i++) {
        str_free(&r->v[i].name);
        str_free(&r->v[i].authority);
    }
    free(r->v);
    r->v = NULL;
    r->n = 0U;
    str_free(&r->url);
}

const GChain_t *gremote_find(const GRemote_t *r, const char *id)
{
    const GChain_t *ch = NULL;
    size_t i;

    for (i = 0U; (i < r->n) && (ch == NULL); i++) {
        if (strcmp(r->v[i].id, id) == 0) {
            ch = &r->v[i];
        }
    }
    return ch;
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
        str_free(&l->v[i].sid);
        str_free(&l->v[i].dest);
        str_free(&l->v[i].was);
    }
    free(l->v);
    l->v = NULL;
    l->n = 0U;
    str_free(&l->gs_was);
    str_free(&l->gs_index);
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
static int check_new(GCore_t *c, GLink_t *k, const char *name, const char *blob,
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
        if (str_eq(&c->porc.files[i].name, name) &&
            !str_eq(&c->porc.files[i].state, "absent")) {
            gcore_error("%s: the name '%s' is already used in .gitshared by %s", dest,
                        name, str_cstr(&c->porc.files[i].path));
            return 0;
        }
    }
    if (sys_is_dir(dest)) {
        gcore_error("%s: is a folder", dest);
        ok = 0;
    } else if (!gcore_read(dest, &k->was)) {
        k->dir = dir_there(dest);
    } else if ((blob != NULL) && same_in_head(c, dest, blob)) {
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

/* Un posto nuovo in fondo all'elenco. */
static GLink_t *new_link(GLinks_t *l, const char *id, const char *version)
{
    GLink_t *k;

    l->v = xrealloc(l->v, (l->n + 1U) * sizeof *l->v);
    k = &l->v[l->n];
    l->n++;
    memset(k, 0, sizeof *k);
    str_init(&k->src);
    str_init(&k->sid);
    str_init(&k->dest);
    str_init(&k->was);
    (void)strcpy(k->id, id);
    (void)strcpy(k->version, (version != NULL) ? version : "");
    return k;
}

/* Quello che hanno in comune le due forme: k ha gia' id e src. */
static int add_common(GCore_t *c, GLink_t *k, const char *name, const char *blob,
                      const char *dest, int force)
{
    const PorcFile_t *here = porc_find(&c->porc, k->id);
    int ok = 1;

    if (here == NULL) {
        str_add(&k->dest, dest);
        ok = check_new(c, k, name, blob, force);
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

int glink_add(GCore_t *c, GLinks_t *l, const GSource_t *s, const PorcFile_t *f,
              const char *version, const char *blob, const char *dest, int force)
{
    GLink_t *k = new_link(l, f->id, version);

    str_addf(&k->src, "%s/%s", str_cstr(&s->porc.top), str_cstr(&f->path));
    return add_common(c, k, str_cstr(&f->name), blob, dest, force);
}

int glink_add_remote(GCore_t *c, GLinks_t *l, const GRemote_t *r, const GChain_t *ch,
                     const char *version, const char *blob, const char *dest,
                     int force)
{
    GLink_t *k = new_link(l, ch->id, version);

    str_add(&k->src, str_cstr(&r->url));
    str_addf(&k->sid, "%s%s", ch->id, ch->birth);
    return add_common(c, k, str_cstr(&ch->name), blob, dest, force);
}

int glink_add_member(GCore_t *c, GLinks_t *l, const GRemote_t *r, const GMember_t *m,
                     const char *dest, int force)
{
    const GChain_t *ch = gremote_find(r, m->id);
    int ok = 0;

    if (!gfile_birth_known(m)) {
        gcore_error("%s: the group declares it from before it was sent to a remote: "
                    "where the group is declared, 'git shared push' the file, then "
                    "'git shared group publish' and push the group again", dest);
    } else if ((ch == NULL) || (strcmp(ch->birth, m->birth) != 0)) {
        gcore_error("%s: member of the group, not at %s: send it there from the "
                    "repository that has it, with 'git shared push'", dest,
                    str_cstr(&r->url));
    } else if (ch->copy != 0) {
        gcore_error("%s: at %s it is a copy, its authority is %s: link it from there "
                    "first, with 'git shared link %s %s%s %s'", dest, str_cstr(&r->url),
                    str_cstr(&ch->authority), str_cstr(&ch->authority), ch->id, ch->birth,
                    dest);
    } else {
        ok = glink_add_remote(c, l, r, ch, m->version, m->blob, dest, force);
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
    const char *args[10];
    size_t a = 0U;

    args[a++] = "link";
    if ((k->relink == 0) && (k->keep == 0) && (k->version[0] != '\0')) {
        args[a++] = "--to";
        args[a++] = k->version;
    }
    if (k->existed != 0) {
        args[a++] = "-f";
    }
    args[a++] = "--";
    args[a++] = str_cstr(&k->src);
    if (k->sid.len > 0U) {
        args[a++] = str_cstr(&k->sid);
    }
    args[a++] = str_cstr(&k->dest);
    args[a] = NULL;
    return gcore_run(c, args, 0) == GS_EXIT_OK;
}

int glink_run(GCore_t *c, GLinks_t *l)
{
    static const char *const index_oid[] = { "git", "rev-parse", "-q", "--verify",
                                             ":" GITSHARED, NULL };
    size_t i;
    int pass;
    int code = 0;
    int ok = 1;

    if (l->n == 0U) {
        return 1;
    }
    /* Per annullare: .gitshared com'e' adesso, sul disco e nell'index. */
    l->gs_there = gcore_read(GITSHARED, &l->gs_was);
    if ((proc_capture(index_oid, PROC_STDERR_NULL, &l->gs_index, &code) != GS_OK) ||
        (code != 0)) {
        str_reset(&l->gs_index);
    }
    str_trim_eol(&l->gs_index);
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

/* .gitshared nell'index come prima di glink_run. 1 se riuscito. */
static int index_back(const GLinks_t *l)
{
    const char *put[] = { "git", "update-index", "--add", "--cacheinfo", NULL, NULL };
    static const char *const drop[] = { "git", "update-index", "--force-remove", "--",
                                        GITSHARED, NULL };
    Str_t info = STR_INIT;
    Str_t out = STR_INIT;
    int code = -1;
    int ok;

    if (l->gs_index.len > 0U) {
        str_addf(&info, "100644,%s," GITSHARED, str_cstr(&l->gs_index));
        put[4] = str_cstr(&info);
        ok = (proc_capture(put, 0U, &out, &code) == GS_OK) && (code == 0);
    } else {
        ok = (proc_capture(drop, 0U, &out, &code) == GS_OK) && (code == 0);
    }
    str_free(&info);
    str_free(&out);
    return ok;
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
        if (!gcore_git_paths(reset, &paths) || !index_back(l)) {
            gcore_error("cannot restore the index: 'git status' shows what is left");
        }
        (void)proc_capture(status, PROC_STDERR_NULL, &out, &code);
    }
    str_free(&out);
    str_free(&paths);
}

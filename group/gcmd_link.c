/*
 * gcmd_link.c - "git shared group link" (D-162).
 *
 * Collega il file del gruppo di un'altra repo e tutti i suoi membri, ognuno
 * alla versione che l'ultima versione del gruppo dichiara: tutti o nessuno,
 * con un commit solo. I path qui sono quelli del file del gruppo, dalla
 * cartella in cui lo si mette; nella sorgente un membro si cerca per ID,
 * perche' li' puo' stare altrove.
 *
 * Quello che qui e' gia' collegato non si tocca: a portarlo alla versione
 * del gruppo e' "group update". In un clone, dove .gitshared dichiara gia'
 * i file, li riaggancia.
 */
#include <stdio.h>
#include <string.h>

#include "err.h"
#include "gcmd.h"
#include "glink.h"
#include "path.h"
#include "sys.h"

#define SHORT 7

/*
 * Il file del gruppo nella repo sorgente, indicato dal suo path sul disco.
 * NULL con l'errore stampato.
 */
static const PorcFile_t *open_source(const GCore_t *c, const char *user,
                                     GSource_t *s)
{
    const PorcFile_t *f = NULL;
    const char *name;
    Str_t full = STR_INIT;
    Str_t dir = STR_INIT;
    Str_t rel = STR_INIT;

    if (!path_is_absolute(user)) {
        str_add(&full, str_cstr(&c->prefix)); /* "" o "a/b/" */
    }
    str_add(&full, user);
    path_split(str_cstr(&full), &dir, &name);
    if ((name[0] == '\0') || !sys_is_dir(str_cstr(&dir)) ||
        !gsource_open(c, str_cstr(&dir), s)) {
        gcore_error("'%s' is not a group file of another repository on this "
                    "machine", user);
    } else if (gcore_path_same(str_cstr(&s->porc.top), str_cstr(&c->porc.top))) {
        gcore_error("'%s' is in this repository: give the group file of the "
                    "repository that has it", user);
    } else {
        if (path_join_norm(str_cstr(&s->prefix), name, &rel)) {
            f = gcore_file_in(&s->porc, str_cstr(&rel));
        }
        if (!glink_linked(f) || (f->tip[0] == '\0')) {
            gcore_error("'%s' is not a shared file there, or is not committed yet",
                        user);
            f = NULL;
        }
    }
    str_free(&rel);
    str_free(&dir);
    str_free(&full);
    return f;
}

/* La dichiarazione dell'ultima versione del gruppo nella sorgente. 0 con
 * l'errore stampato. */
static int read_group(const GCore_t *c, const GSource_t *s, const PorcFile_t *f,
                      const char *user, GFile_t *g)
{
    Str_t text = STR_INIT;
    Str_t why = STR_INIT;
    int ok = 0;

    if (!gsource_version(c, s, f->tip, &text)) {
        gcore_error("%s: cannot read the version of the group", user);
    } else if (!gfile_is_group(str_cstr(&text))) {
        gcore_error("'%s' is a shared file, but not a group: link it with 'git "
                    "shared link'", user);
    } else if (!gfile_parse(&text, g, &why)) {
        gcore_error("%s: not a valid group file: %s", user, str_cstr(&why));
    } else if (g->check_ok == 0) {
        gcore_error("%s: merged or changed by hand, nobody declared these "
                    "versions: declare them there with 'git shared group publish'",
                    user);
    } else {
        ok = 1;
    }
    str_free(&why);
    str_free(&text);
    return ok;
}

/*
 * La cartella in cui va il file del gruppo, "" o con la '/' finale: quella
 * data, quella in cui e' gia' collegato (here), o la stessa della sorgente.
 * 0 con l'errore stampato.
 */
static int pick_folder(const GCore_t *c, const PorcFile_t *here, const PorcFile_t *f,
                       const char *user, Str_t *folder)
{
    const char *path = str_cstr((here != NULL) ? &here->path : &f->path);
    const char *slash = strrchr(path, '/');
    Str_t full = STR_INIT;
    Str_t given = STR_INIT;
    int ok = 1;

    str_addn(folder, path, (slash != NULL) ? (size_t)(slash - path) + 1U : 0U);
    if (user != NULL) {
        /* con un nome finto in fondo anche la radice e' un path */
        str_addf(&full, "%s/x", user);
        ok = gcore_path(c, str_cstr(&full), &given);
        if (!ok) {
            gcore_error("'%s' is outside this repository", user);
        } else {
            str_setlen(&given, given.len - 1U);
            if ((here != NULL) && !gcore_path_same(str_cstr(&given), str_cstr(folder))) {
                gcore_error("%s: the group is already linked here, in this folder",
                            path);
                ok = 0;
            }
            if (here == NULL) {
                str_reset(folder);
                str_add(folder, str_cstr(&given));
            }
        }
    }
    str_free(&given);
    str_free(&full);
    return ok;
}

/* Com'e' andata, membro per membro. Ritorna quanti, tra quelli che c'erano,
 * hanno un altro contenuto: li sistema "group update". */
static size_t print_members(const GCore_t *c, const GFile_t *g, const GLinks_t *l)
{
    const PorcFile_t *f;
    const GMember_t *m;
    const GLink_t *k;
    const char *how;
    size_t others = 0U;
    size_t i;

    for (i = 0U; i < g->n; i++) {
        m = &g->v[i];
        k = glink_find(l, m->id);
        f = porc_find(&c->porc, m->id);
        how = (k == NULL) ? "already linked" : "linked again";
        if ((k != NULL) && (k->relink == 0)) {
            printf("    %s: %.*s\n", str_cstr(&k->dest), SHORT, m->version);
        } else if (f == NULL) {
            /* non succede: lo status di prima, o di adesso, lo aveva */
        } else if (strcmp(f->head, m->blob) == 0) {
            printf("    %s: %.*s, %s\n", str_cstr(&f->path), SHORT, m->version, how);
        } else {
            printf("    %s: %s, not at version %.*s of the group\n",
                   str_cstr(&f->path), how, SHORT, m->version);
            others++;
        }
    }
    return others;
}

int gcmd_link(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    GSource_t s = GSOURCE_INIT;
    GFile_t g = GFILE_INIT;
    GLinks_t l = GLINKS_INIT;
    Str_t folder = STR_INIT;
    Str_t dest = STR_INIT;
    Str_t label = STR_INIT;
    Str_t msg = STR_INIT;
    Str_t paths = STR_INIT;
    Str_t cmd = STR_INIT;
    const PorcFile_t *group; /* nella sorgente */
    const PorcFile_t *here;  /* qui, o NULL */
    const PorcFile_t *f;
    const GMember_t *m;
    const char *slash;
    const char *how;
    size_t others;
    size_t i;
    int bad = 0;
    int rc = GS_EXIT_ERROR;

    group = open_source(c, args[0], &s);
    if ((group == NULL) || !read_group(c, &s, group, args[0], &g)) {
        goto exit;
    }
    here = porc_find(&c->porc, group->id);
    if (!pick_folder(c, here, group, (n > 1U) ? args[1] : NULL, &folder)) {
        goto exit;
    }

    /* 1. Che cosa collegare: prima i membri, poi il file del gruppo. Tutti
     * gli errori insieme. */
    for (i = 0U; i < g.n; i++) {
        m = &g.v[i];
        if (glink_linked(porc_find(&c->porc, m->id))) {
            continue;
        }
        f = porc_find(&s.porc, m->id);
        str_reset(&dest);
        str_addf(&dest, "%s%s", str_cstr(&folder), str_cstr(&m->path));
        if (!glink_linked(f)) {
            gcore_error("%s: member of the group, but not linked in '%s': link it "
                        "there first, or start from a repository that has it",
                        str_cstr(&m->path), str_cstr(&s.porc.top));
            bad = 1;
        } else if (!glink_add(c, &l, &s, f, m->version, m->blob, str_cstr(&dest),
                              o->force)) {
            bad = 1;
        } else {
            /* in elenco */
        }
    }
    str_reset(&dest);
    if (here != NULL) {
        str_add(&dest, str_cstr(&here->path));
    } else {
        slash = strrchr(str_cstr(&group->path), '/');
        str_addf(&dest, "%s%s", str_cstr(&folder),
                 (slash != NULL) ? (slash + 1) : str_cstr(&group->path));
    }
    if (!glink_linked(here) && !glink_add(c, &l, &s, group, group->tip,
                                          group->tip_blob, str_cstr(&dest), o->force)) {
        bad = 1;
    }
    if ((bad != 0) || !glink_run(c, &l)) {
        gcore_error("no file was linked");
        goto exit;
    }

    /* 2. Il commit: niente se erano gia' tutti in .gitshared. */
    if (g.label.len > 0U) {
        str_addch(&label, ' ');
        str_add_printable(&label, str_cstr(&g.label));
    }
    glink_paths(&l, &paths);
    if ((o->commit != 0) && (paths.len > 0U)) {
        str_addf(&msg, "Link the group %s%s%s", str_cstr(&dest),
                 (label.len > 0U) ? ":" : "", str_cstr(&label));
        if (!gcore_commit((o->message != NULL) ? o->message : str_cstr(&msg), &paths)) {
            gcore_error("commit failed: the files and .gitshared are staged, commit "
                        "them by hand");
            goto exit;
        }
    }

    /* 3. Com'e' andata. */
    if (l.n == 0U) {
        how = "already linked";
    } else if (paths.len == 0U) {
        how = "linked";
    } else if (o->commit != 0) {
        how = "linked, committed";
    } else {
        how = "linked. Commit to confirm";
    }
    printf("%s: group of %u file%s%s, %s:\n", str_cstr(&dest), (unsigned)g.n,
           (g.n == 1U) ? "" : "s", str_cstr(&label), how);
    for (i = 0U; (i < l.n) && (l.v[i].relink == 0); i++) {
        /* solo un file riagganciato va riletto: prima non aveva una catena */
    }
    if ((i < l.n) && (gcore_status(c, 0) != GS_EXIT_OK)) {
        goto exit;
    }
    others = print_members(c, &g, &l);
    if (others > 0U) {
        gcore_user_path(c, str_cstr(&dest), &cmd);
        printf("%s'git shared group update %s' takes every file to the version of "
               "the group\n", ((paths.len > 0U) && (o->commit == 0))
                                  ? "After the commit, " : "", str_cstr(&cmd));
    }
    rc = GS_EXIT_OK;

exit:
    glink_free(&l);
    gfile_free(&g);
    gsource_free(&s);
    str_free(&cmd);
    str_free(&paths);
    str_free(&msg);
    str_free(&label);
    str_free(&dest);
    str_free(&folder);
    return rc;
}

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

/*
 * Il commit e il resoconto, comuni alle due forme. lg: il file del gruppo
 * (vuoto se c'era gia'), lm: i membri. dest: il file del gruppo qui.
 */
static int finish(GCore_t *c, const GOpts_t *o, const GFile_t *g, const GLinks_t *lg,
                  const GLinks_t *lm, const char *dest)
{
    Str_t label = STR_INIT;
    Str_t msg = STR_INIT;
    Str_t paths = STR_INIT;
    Str_t cmd = STR_INIT;
    const char *how;
    size_t others;
    size_t i;
    int relinked = 0;
    int rc = GS_EXIT_ERROR;

    /* 1. Il commit: niente se erano gia' tutti in .gitshared. */
    if (g->label.len > 0U) {
        str_addch(&label, ' ');
        str_add_printable(&label, str_cstr(&g->label));
    }
    glink_paths(lg, &paths);
    glink_paths(lm, &paths); /* .gitshared due volte non fa niente */
    if ((o->commit != 0) && (paths.len > 0U)) {
        str_addf(&msg, "Link the group %s%s%s", dest, (label.len > 0U) ? ":" : "",
                 str_cstr(&label));
        if (!gcore_commit((o->message != NULL) ? o->message : str_cstr(&msg), &paths)) {
            gcore_error("commit failed: the files and .gitshared are staged, commit "
                        "them by hand");
            goto exit;
        }
    }

    /* 2. Com'e' andata. Solo un file riagganciato va riletto: prima non
     * aveva una catena. */
    for (i = 0U; i < lm->n; i++) {
        relinked = relinked || (lm->v[i].relink != 0);
    }
    if ((relinked != 0) && (gcore_status(c, 0) != GS_EXIT_OK)) {
        goto exit;
    }
    if ((lg->n + lm->n) == 0U) {
        how = "already linked";
    } else if (paths.len == 0U) {
        how = "linked";
    } else if (o->commit != 0) {
        how = "linked, committed";
    } else {
        how = "linked. Commit to confirm";
    }
    printf("%s: group of %u file%s%s, %s:\n", dest, (unsigned)g->n,
           (g->n == 1U) ? "" : "s", str_cstr(&label), how);
    others = print_members(c, g, lm);
    if (others > 0U) {
        gcore_user_path(c, dest, &cmd);
        printf("%s'git shared group update %s' takes every file to the version of "
               "the group\n", ((paths.len > 0U) && (o->commit == 0))
                                  ? "After the commit, " : "", str_cstr(&cmd));
    }
    rc = GS_EXIT_OK;

exit:
    str_free(&cmd);
    str_free(&paths);
    str_free(&msg);
    str_free(&label);
    return rc;
}

/* Dalla repo che ha il gruppo, sulla stessa macchina (D-162). */
static int link_local(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    GSource_t s = GSOURCE_INIT;
    GFile_t g = GFILE_INIT;
    GLinks_t lg = GLINKS_INIT; /* il file del gruppo */
    GLinks_t l = GLINKS_INIT;  /* i membri */
    Str_t folder = STR_INIT;
    Str_t dest = STR_INIT;
    const PorcFile_t *group; /* nella sorgente */
    const PorcFile_t *here;  /* qui, o NULL */
    const PorcFile_t *f;
    const GMember_t *m;
    const char *slash;
    size_t i;
    int bad = 0;
    int rc = GS_EXIT_ERROR;

    if (n > 2U) {
        gcore_error("too many arguments: <source-group> [<folder>]");
        rc = GS_EXIT_USAGE;
        goto exit;
    }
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
    rc = finish(c, o, &g, &lg, &l, str_cstr(&dest));

exit:
    glink_free(&l);
    glink_free(&lg);
    gfile_free(&g);
    gsource_free(&s);
    str_free(&dest);
    str_free(&folder);
    return rc;
}

/*
 * Il file del gruppo nel remoto: per nome, tra quelli di cui r e' l'autorita',
 * o per ID firmato. Il nome finisce in .group (D-165), anche quello del file
 * trovato per ID. NULL con l'errore stampato.
 */
static const GChain_t *find_group(const GRemote_t *r, const char *want)
{
    const GChain_t *hit = NULL;
    const GChain_t *copy = NULL;
    const GChain_t *ch;
    Str_t sid = STR_INIT;
    size_t nhit = 0U;
    size_t i;

    for (i = 0U; i < r->n; i++) {
        ch = &r->v[i];
        str_reset(&sid);
        str_addf(&sid, "%s%s", ch->id, ch->birth);
        if (str_eq(&sid, want)) {
            hit = ch; /* per ID firmato vale anche una copia, come in link */
            nhit = 1U;
            break;
        }
        if (gfile_named(want) && str_eq(&ch->name, want)) {
            if (ch->copy != 0) {
                copy = ch;
            } else {
                hit = ch;
                nhit++;
            }
        }
    }
    str_free(&sid);
    if ((hit == NULL) && (copy == NULL) && !gfile_named(want)) {
        gcore_error("'%s' is not a group file: give the name of the group file at "
                    "%s, which ends in .group, or its signed ID", want,
                    str_cstr(&r->url));
    } else if ((nhit == 1U) && !gfile_named(str_cstr(&hit->name))) {
        gcore_error("'%s' at %s is '%s', not a group file: link it with 'git "
                    "shared link'", want, str_cstr(&r->url), str_cstr(&hit->name));
        hit = NULL;
    } else if (nhit > 1U) {
        gcore_error("more than one shared file named '%s' at %s: give its signed ID "
                    "('git shared ls %s' lists them)", want, str_cstr(&r->url),
                    str_cstr(&r->url));
        hit = NULL;
    } else if ((hit == NULL) && (copy != NULL)) {
        gcore_error("at %s, '%s' is a copy: its authority is %s: link the group from "
                    "there", str_cstr(&r->url), want, str_cstr(&copy->authority));
    } else if (hit == NULL) {
        gcore_error("no shared file '%s' at %s: 'git shared ls %s' lists them", want,
                    str_cstr(&r->url), str_cstr(&r->url));
    } else {
        /* trovato */
    }
    return hit;
}

/*
 * Da un remoto (D-164): prima il file del gruppo, che dice i membri e le
 * loro nascite; poi i membri, tutti dallo stesso remoto, ognuno con il suo
 * ID firmato. Se un membro non si puo' collegare si toglie anche il file del
 * gruppo.
 */
static int link_remote(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    GRemote_t r = GREMOTE_INIT;
    GFile_t g = GFILE_INIT;
    GLinks_t lg = GLINKS_INIT;
    GLinks_t lm = GLINKS_INIT;
    Str_t url = STR_INIT;
    Str_t folder = STR_INIT;
    Str_t dest = STR_INIT;
    Str_t text = STR_INIT;
    Str_t rev = STR_INIT;
    Str_t why = STR_INIT;
    Str_t full = STR_INIT;
    const GChain_t *ch;
    const PorcFile_t *here;
    const GMember_t *m;
    const char *slash;
    size_t i;
    int members;
    int bad = 0;
    int rc = GS_EXIT_ERROR;

    if (n < 2U) {
        gcore_error("'%s' is not a group file, whose name ends in .group; from a "
                    "remote: <url> <group> [<folder>], where <group> is the name "
                    "of the group file there, or its signed ID", args[0]);
        rc = GS_EXIT_USAGE;
        goto exit;
    }
    gremote_url(c, args[0], &url);
    if (!gremote_open(c, str_cstr(&url), &r) || ((ch = find_group(&r, args[1])) == NULL)) {
        goto exit;
    }
    here = porc_find(&c->porc, ch->id);
    if (glink_linked(here)) {
        gcore_user_path(c, str_cstr(&here->path), &full);
        gcore_error("%s: the group is already linked here: 'git shared pull %s' "
                    "receives its new versions, and 'git shared group update %s' "
                    "links the files it is missing", str_cstr(&here->path),
                    str_cstr(&full), str_cstr(&full));
        goto exit;
    }

    /* 1. Il file del gruppo: dove era dichiarato (un clone), o nella
     * cartella data, o nella radice come fa link. */
    if (here != NULL) {
        str_add(&dest, str_cstr(&here->path));
    } else if (n > 2U) {
        str_addf(&full, "%s/%s", args[2], str_cstr(&ch->name));
        if (!gcore_path(c, str_cstr(&full), &dest)) {
            gcore_error("'%s' is outside this repository", args[2]);
            goto exit;
        }
    } else {
        str_add(&dest, str_cstr(&ch->name));
    }
    slash = strrchr(str_cstr(&dest), '/');
    str_addn(&folder, str_cstr(&dest),
             (slash != NULL) ? (size_t)(slash - str_cstr(&dest)) + 1U : 0U);
    if (!glink_add_remote(c, &lg, &r, ch, NULL, NULL, str_cstr(&dest), o->force) ||
        !glink_run(c, &lg)) {
        gcore_error("no file was linked");
        goto exit;
    }

    /* 2. Che cosa dichiara: l'ultima versione, appena scritta; in un clone
     * il file resta com'e', e si legge la sua ultima versione. */
    if (lg.v[0].relink != 0) {
        if (gcore_status(c, 0) != GS_EXIT_OK) {
            glink_undo(c, &lg);
            goto exit;
        }
        here = porc_find(&c->porc, ch->id);
        str_addf(&rev, "%s:content", (here != NULL) ? here->tip : "");
        bad = !gcore_blob(str_cstr(&rev), &text);
    } else {
        bad = !gcore_read(str_cstr(&dest), &text);
    }
    if ((bad != 0) || !gfile_is_group(str_cstr(&text))) {
        gcore_error("'%s' at %s is a shared file, but not a group: link it with 'git "
                    "shared link'", args[1], str_cstr(&url));
        bad = 1;
    } else if (!gfile_parse(&text, &g, &why)) {
        gcore_error("%s: not a valid group file: %s", str_cstr(&dest), str_cstr(&why));
        bad = 1;
    } else if (g.check_ok == 0) {
        gcore_error("%s: merged or changed by hand, nobody declared these versions",
                    str_cstr(&dest));
        bad = 1;
    } else {
        bad = 0;
    }

    /* 3. I membri, tutti dallo stesso remoto. Tutti gli errori insieme. */
    members = (bad == 0);
    for (i = 0U; members && (i < g.n); i++) {
        m = &g.v[i];
        if (glink_linked(porc_find(&c->porc, m->id))) {
            continue;
        }
        str_reset(&full);
        str_addf(&full, "%s%s", str_cstr(&folder), str_cstr(&m->path));
        if (!glink_add_member(c, &lm, &r, m, str_cstr(&full), o->force)) {
            bad = 1; /* si va avanti, per dire anche gli altri */
        }
    }
    if ((bad != 0) || !glink_run(c, &lm)) {
        glink_undo(c, &lg);
        gcore_error("no file was linked");
        goto exit;
    }
    rc = finish(c, o, &g, &lg, &lm, str_cstr(&dest));

exit:
    glink_free(&lm);
    glink_free(&lg);
    gfile_free(&g);
    gremote_free(&r);
    str_free(&full);
    str_free(&why);
    str_free(&rev);
    str_free(&text);
    str_free(&dest);
    str_free(&folder);
    str_free(&url);
    return rc;
}

/*
 * La forma locale comincia con il path di un file del gruppo in un'altra
 * repo, che finisce in .group (D-165); altrimenti il primo argomento e' un
 * URL, una cartella o il nome di un remote: la forma remota.
 */
int gcmd_link(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    return gfile_named(args[0]) ? link_local(c, o, args, n)
                                : link_remote(c, o, args, n);
}

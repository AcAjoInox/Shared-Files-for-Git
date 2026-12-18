/*
 * gcmd_update.c - "git shared group update" (D-155).
 *
 * Porta il file del gruppo alla sua ultima versione e ogni membro
 * esattamente alla versione che quella dichiara, anche indietro: tutti o
 * nessuno, con un commit solo.
 *
 * Non scrive niente di suo: prepara l'elenco "<versione> <id>" e lo passa a
 * "git-shared update --to -" (D-159), che controlla ogni file prima di
 * scrivere il primo e rifiuta le modifiche non committate o non
 * pubblicate. Qui si decide solo che cosa chiedere, e si rifiuta cio' che
 * il core non puo' sapere: una dichiarazione non valida, due versioni del
 * gruppo in parallelo.
 *
 * Un membro che qui non e' collegato (la nuova versione del gruppo ne ha
 * uno in piu') si collega da solo, da una repo del file del gruppo che lo
 * ha (D-162), o dal remoto da cui arriva il file del gruppo (D-164): prima
 * i collegamenti, che si possono annullare, poi il resto, poi il commit.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "err.h"
#include "gcmd.h"
#include "glink.h"
#include "mem.h"

#define SHORT 7

/* Un membro da portare alla versione dichiarata. */
typedef struct {
    const GMember_t *m;
    const PorcFile_t *f;
    char from[PORC_OID_MAX + 1U]; /* la versione di adesso, "" se non si sa */
    int moves;                    /* il contenuto in HEAD e' un altro */
    int back;                     /* torna a una versione precedente */
    int unknown;                  /* la versione dichiarata qui non c'e' */
} GMove_t;

static int state_is(const PorcFile_t *f, const char *st)
{
    return str_eq(&f->state, st);
}

/* 1 se dal file del gruppo si puo' partire; altrimenti l'errore. */
static int group_ready(const GCore_t *c, const PorcFile_t *f)
{
    const char *path = str_cstr(&f->path);
    Str_t cmd = STR_INIT;
    int ok = 0;

    gcore_user_path(c, path, &cmd);
    if (state_is(f, "merging")) {
        gcore_error("%s: two versions of the group in parallel: 'git shared group "
                    "status %s' says how to choose", path, str_cstr(&cmd));
    } else if (state_is(f, "diverged") || (f->to_merge.len > 0U)) {
        gcore_error("%s: another version of the group was published in parallel: "
                    "run 'git shared update %s' first", path, str_cstr(&cmd));
    } else if (state_is(f, "pending")) {
        gcore_error("%s: created or linked but not committed yet: commit it first",
                    path);
    } else if (state_is(f, "aligned") || state_is(f, "to-apply") ||
               state_is(f, "to-commit") || state_is(f, "to-publish")) {
        ok = 1;
    } else {
        gcore_error("%s: %s: 'git shared status' says why", path,
                    str_cstr(&f->state));
    }
    str_free(&cmd);
    return ok;
}

/* Il file del gruppo in una versione ("<rev>:<path>" o "<commit>:content"),
 * solo se e' una dichiarazione valida; altrimenti l'errore. */
static int read_declared(const char *path, const char *rev, GFile_t *g)
{
    Str_t text = STR_INIT;
    Str_t why = STR_INIT;
    int ok = 0;

    if (!gcore_blob(rev, &text)) {
        gcore_error("%s: cannot read the version of the group", path);
    } else if (!gfile_parse(&text, g, &why)) {
        gcore_error("%s: not a valid group file: %s", path, str_cstr(&why));
    } else if (g->check_ok == 0) {
        gcore_error("%s: merged or changed by hand, nobody declared these "
                    "versions: declare them with 'git shared group publish'", path);
    } else {
        ok = 1;
    }
    str_free(&why);
    str_free(&text);
    return ok;
}

/*
 * I membri da passare al core, in mv (g->n posti). Quello che in HEAD ha
 * gia' il contenuto dichiarato e niente di sospeso si salta. old: il gruppo
 * in HEAD. l: i membri appena collegati; quelli nuovi sono gia' alla loro
 * versione, quelli riagganciati no.
 */
static void plan(GCore_t *c, const GFile_t *old, const GFile_t *g, const GLinks_t *l,
                 GMove_t *mv, size_t *n)
{
    const PorcFile_t *f;
    const GMember_t *m;
    const GMember_t *was;
    const GLink_t *k;
    eGRel_t rel;
    size_t i;
    int same;

    *n = 0U;
    for (i = 0U; i < g->n; i++) {
        m = &g->v[i];
        f = porc_find(&c->porc, m->id);
        k = glink_find(l, m->id);
        if ((f == NULL) || ((k != NULL) && (k->relink == 0))) {
            continue;
        }
        same = (strcmp(f->head, m->blob) == 0);
        if (same && (state_is(f, "aligned") || state_is(f, "to-apply")) &&
            !gcore_dirty(c, str_cstr(&f->path))) {
            continue;
        }
        memset(&mv[*n], 0, sizeof mv[*n]);
        mv[*n].m = m;
        mv[*n].f = f;
        mv[*n].moves = !same;
        was = gfile_find(old, m->id);
        if (same) {
            /* nessuna versione da confrontare */
        } else if ((strcmp(m->version, f->tip) == 0) && (was != NULL) &&
                   (strcmp(was->blob, f->head) == 0)) {
            /* il caso comune, senza processi: dalla versione che diceva il
             * gruppo all'ultima */
            (void)strcpy(mv[*n].from, was->version);
        } else {
            rel = gcore_relation(c, str_cstr(&f->path), m->version, mv[*n].from);
            mv[*n].back = (rel == GREL_AHEAD);
            mv[*n].unknown = (rel == GREL_UNKNOWN);
        }
        (*n)++;
    }
}

/*
 * Il commit dei membri nuovi insieme agli altri file portati alla versione
 * del gruppo. 0 con l'errore stampato: restano in staging.
 */
static int commit_all(const GLinks_t *l, const GMove_t *mv, size_t n,
                      const char *group, const char *message)
{
    Str_t paths = STR_INIT;
    size_t i;
    int ok;

    glink_paths(l, &paths); /* con .gitshared */
    str_addz(&paths, group);
    for (i = 0U; i < n; i++) {
        str_addz(&paths, str_cstr(&mv[i].f->path));
    }
    ok = gcore_commit(message, &paths);
    if (!ok) {
        gcore_error("commit failed: the files and .gitshared are staged, commit them "
                    "by hand");
    }
    str_free(&paths);
    return ok;
}

/*
 * I membri non collegati qui, in elenco: ognuno dalla prima repo che ha il
 * file del gruppo e anche lui. Le repo si leggono solo finche' ne manca
 * uno. Ritorna 0 con tutti gli errori se uno non si puo' collegare.
 * Rilegge lo stato con i peer: i PorcFile_t di prima non valgono piu'.
 */
static int find_missing(GCore_t *c, const char *group_id, const GFile_t *g,
                        int force, GLinks_t *l)
{
    const PorcFile_t *group;
    const PorcFile_t *f;
    const GMember_t *m;
    const char *peer;
    const char *slash;
    GSource_t s = GSOURCE_INIT;
    GRemote_t r = GREMOTE_INIT;
    Str_t dest = STR_INIT;
    const char *url;
    int reported = 0;
    size_t missing = 0U;
    size_t i;
    int ok = 1;

    for (i = 0U; i < g->n; i++) {
        missing += glink_linked(porc_find(&c->porc, g->v[i].id)) ? 0U : 1U;
    }
    if (missing == 0U) {
        return 1;
    }
    if (gcore_status(c, 1) != GS_EXIT_OK) {
        return 0;
    }
    group = porc_find(&c->porc, group_id);
    if (group == NULL) {
        return 0; /* non succede: c'era un attimo fa */
    }
    slash = strrchr(str_cstr(&group->path), '/');
    for (peer = str_znext(&group->peer_path, NULL);
         ok && (missing > 0U) && (peer != NULL);
         peer = str_znext(&group->peer_path, peer)) {
        if (gsource_open(c, peer, &s)) {
            for (i = 0U; i < g->n; i++) {
                m = &g->v[i];
                f = porc_find(&s.porc, m->id);
                if (!glink_linked(f) || (glink_find(l, m->id) != NULL) ||
                    glink_linked(porc_find(&c->porc, m->id))) {
                    continue;
                }
                str_reset(&dest);
                if (slash != NULL) {
                    str_addn(&dest, str_cstr(&group->path),
                             (size_t)(slash - str_cstr(&group->path)) + 1U);
                }
                str_add(&dest, str_cstr(&m->path));
                missing--;
                if (!glink_add(c, l, &s, f, m->version, m->blob, str_cstr(&dest),
                               force)) {
                    ok = 0;
                }
            }
        }
        gsource_free(&s);
    }
    /* Il resto dal remoto del file del gruppo, se arriva da li'. */
    url = (group->authority.len > 0U) ? str_cstr(&group->authority)
                                      : str_cstr(&group->creator);
    if (ok && (missing > 0U) && (url[0] != '\0') && gremote_open(c, url, &r)) {
        for (i = 0U; i < g->n; i++) {
            m = &g->v[i];
            if (glink_linked(porc_find(&c->porc, m->id)) ||
                (glink_find(l, m->id) != NULL)) {
                continue;
            }
            str_reset(&dest);
            if (slash != NULL) {
                str_addn(&dest, str_cstr(&group->path),
                         (size_t)(slash - str_cstr(&group->path)) + 1U);
            }
            str_add(&dest, str_cstr(&m->path));
            if (glink_add_member(c, l, &r, m, str_cstr(&dest), force)) {
                missing--;
            } else {
                ok = 0;
            }
        }
        reported = 1; /* i membri che mancano li ha gia' detti glink_add_member */
    }
    gremote_free(&r);
    for (i = 0U; ok && !reported && (missing > 0U) && (i < g->n); i++) {
        m = &g->v[i];
        if (!glink_linked(porc_find(&c->porc, m->id)) &&
            (glink_find(l, m->id) == NULL)) {
            gcore_error("%s: member of the group, not linked in this repository, "
                        "nor in another one on this machine that has the group: "
                        "link it with 'git shared link' first", str_cstr(&m->path));
        }
    }
    str_free(&dest);
    return ok && (missing == 0U);
}

/* Che cosa e' cambiato, membro per membro; old: il gruppo in HEAD prima. */
static void print_moves(const GCore_t *c, const GFile_t *old, const GFile_t *g,
                        const GLinks_t *l, const GMove_t *mv, size_t n)
{
    const PorcFile_t *f;
    size_t i;

    for (i = 0U; i < n; i++) {
        if (mv[i].moves == 0) {
            printf("    %s: %.*s\n", str_cstr(&mv[i].f->path), SHORT, mv[i].m->version);
        } else {
            printf("    %s: %.*s -> %.*s%s\n", str_cstr(&mv[i].f->path), SHORT,
                   (mv[i].from[0] != '\0') ? mv[i].from : "?", SHORT, mv[i].m->version,
                   (mv[i].back != 0) ? ", back to an older version" : "");
        }
    }
    for (i = 0U; i < l->n; i++) {
        printf("    %s: %.*s, %s\n", str_cstr(&l->v[i].dest), SHORT, l->v[i].version,
               (l->v[i].relink != 0) ? "linked again" : "new in the group, linked");
    }
    for (i = 0U; i < old->n; i++) {
        f = porc_find(&c->porc, old->v[i].id);
        if ((f != NULL) && (gfile_find(g, old->v[i].id) == NULL)) {
            printf("    %s: no longer in the group, left as it is\n",
                   str_cstr(&f->path));
        }
    }
}

int gcmd_update(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    const char *run[8];
    const PorcFile_t *group;
    const char *path;
    const char *message;
    char tip[PORC_OID_MAX + 1U];        /* l'ultima versione del gruppo */
    char group_id[PORC_ID_LEN + 1U];
    GLinks_t l = GLINKS_INIT; /* i membri nuovi */
    Str_t kept = STR_INIT;    /* path, che resta valido se si rilegge lo stato */
    GFile_t g = GFILE_INIT;   /* la versione a cui si va */
    GFile_t old = GFILE_INIT; /* quella in HEAD */
    GMove_t *mv = NULL;
    Str_t rev = STR_INIT;
    Str_t text = STR_INIT;
    Str_t why = STR_INIT;
    Str_t list = STR_INIT;
    Str_t label = STR_INIT;
    Str_t msg = STR_INIT;
    size_t nmv = 0U;
    size_t a = 0U;
    size_t i;
    int latest; /* il file del gruppo va (o e' gia') all'ultima versione */
    int group_moves;
    int group_listed;
    int unknown = 0;
    int relinked = 0;
    int linked = 0; /* membri nuovi: il commit lo si fa qui */
    int changes;
    int rc = GS_EXIT_ERROR;

    group = gcmd_pick_group(c, args, n);
    if ((group == NULL) || !group_ready(c, group)) {
        goto exit;
    }
    str_add(&kept, str_cstr(&group->path));
    path = str_cstr(&kept);
    (void)strcpy(tip, group->tip);
    (void)strcpy(group_id, group->id);

    /* 1. La dichiarazione. Una fatta qui e non ancora pubblicata vale: il
     * file del gruppo resta com'e' in HEAD. */
    latest = !state_is(group, "to-publish") ||
             (strcmp(group->head, group->tip_blob) == 0);
    if (!latest && gcore_dirty(c, path)) {
        gcore_error("%s: changes not committed: commit or discard them", path);
        goto exit;
    }
    if (latest) {
        str_addf(&rev, "%s:content", group->tip);
    } else {
        str_addf(&rev, "HEAD:%s", path);
    }
    if (!read_declared(path, str_cstr(&rev), &g)) {
        goto exit;
    }
    str_reset(&rev);
    str_addf(&rev, "HEAD:%s", path);
    if (gcore_blob(str_cstr(&rev), &text)) {
        (void)gfile_parse(&text, &old, &why); /* non valido: senza confronto */
    }
    group_moves = latest && (strcmp(group->head, group->tip_blob) != 0);

    group_listed = group_moves || (latest && gcore_dirty(c, path));

    /* 2. I membri nuovi del gruppo. Da qui group non vale piu'. */
    if (!find_missing(c, group_id, &g, o->force, &l) || !glink_run(c, &l)) {
        gcore_error("no file was changed");
        goto exit;
    }
    for (i = 0U; i < l.n; i++) {
        relinked = relinked || (l.v[i].relink != 0);
        linked = linked || (l.v[i].relink == 0);
    }
    if ((relinked != 0) && (gcore_status(c, 0) != GS_EXIT_OK)) {
        glink_undo(c, &l);
        goto exit;
    }

    /* 3. Che cosa chiedere al core. */
    mv = xmalloc((g.n + 1U) * sizeof *mv);
    plan(c, &old, &g, &l, mv, &nmv);
    changes = group_moves || (l.n > 0U);
    for (i = 0U; i < nmv; i++) {
        str_addf(&list, "%s %s\n", mv[i].m->version, mv[i].m->id);
        unknown = unknown || (mv[i].unknown != 0);
        /* to-publish con il contenuto dichiarato: un revert fatto con git,
         * a cui il core mette il segno (D-160) */
        changes = changes || (mv[i].moves != 0) ||
                  (state_is(mv[i].f, "to-publish") &&
                   (strcmp(mv[i].f->head, mv[i].f->tip_blob) != 0));
    }
    if (group_listed) {
        str_addf(&list, "%s %s\n", tip, group_id);
    }

    /* 4. Tutti o nessuno: lo fa il core, e gli errori li dice lui. */
    if (g.label.len > 0U) {
        str_add_printable(&label, str_cstr(&g.label));
    }
    str_addf(&msg, "Update the group %s%s%s", path, (label.len > 0U) ? ": " : "",
             str_cstr(&label));
    message = (o->message != NULL) ? o->message : str_cstr(&msg);
    if (list.len > 0U) {
        run[a++] = "update";
        run[a++] = "--to";
        run[a++] = "-";
        if (o->force != 0) {
            run[a++] = "-f";
        }
        if (unknown != 0) {
            run[a++] = "--scan"; /* un avviso perso: si chiede a tutti */
        }
        if ((o->commit != 0) && (linked == 0)) {
            run[a++] = "-m";
            run[a++] = message;
        }
        run[a] = NULL;
        rc = gcore_run_in(c, run, &list);
        if (rc != GS_EXIT_OK) {
            glink_undo(c, &l);
            for (i = 0U; i < nmv; i++) {
                if ((mv[i].unknown != 0) &&
                    (gcore_relation(c, str_cstr(&mv[i].f->path), mv[i].m->version,
                                    NULL) == GREL_UNKNOWN)) {
                    gcore_error("%s: version %.*s, declared by the group, has not "
                                "been received: publish it from the repository "
                                "that has it (with a remote, 'git shared push' "
                                "there and 'git shared pull' here)",
                                str_cstr(&mv[i].f->path), SHORT, mv[i].m->version);
                }
            }
            goto exit;
        }
    }
    if ((o->commit != 0) && (linked != 0) && !commit_all(&l, mv, nmv, path, message)) {
        rc = GS_EXIT_ERROR;
        goto exit;
    }

    /* 5. Com'e' andata. */
    if (changes == 0) {
        printf("%s: every file is at the version of the group%s%s\n", path,
               (label.len > 0U) ? " " : "", str_cstr(&label));
    } else {
        printf((o->commit != 0)
                   ? "%s: the files are at the version of the group%s%s, committed:\n"
                   : "%s: the files are at the version of the group%s%s. Commit to "
                     "confirm:\n",
               path, (label.len > 0U) ? " " : "", str_cstr(&label));
        print_moves(c, &old, &g, &l, mv, nmv);
    }
    rc = GS_EXIT_OK;

exit:
    free(mv);
    glink_free(&l);
    str_free(&kept);
    gfile_free(&g);
    gfile_free(&old);
    str_free(&msg);
    str_free(&label);
    str_free(&list);
    str_free(&why);
    str_free(&text);
    str_free(&rev);
    return rc;
}

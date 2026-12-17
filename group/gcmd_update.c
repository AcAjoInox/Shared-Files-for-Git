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
 * il core non puo' sapere: una dichiarazione non valida, un membro che qui
 * non e' collegato, due versioni del gruppo in parallelo.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "err.h"
#include "gcmd.h"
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
 * in HEAD. Ritorna 0 se un membro qui non e' collegato, con tutti gli
 * errori.
 */
static int plan(GCore_t *c, const GFile_t *old, const GFile_t *g, GMove_t *mv,
                size_t *n)
{
    const PorcFile_t *f;
    const GMember_t *m;
    const GMember_t *was;
    eGRel_t rel;
    size_t i;
    int same;
    int ok = 1;

    *n = 0U;
    for (i = 0U; i < g->n; i++) {
        m = &g->v[i];
        f = porc_find(&c->porc, m->id);
        if ((f == NULL) || (f->path.len == 0U) || state_is(f, "unlinked") ||
            state_is(f, "absent")) {
            gcore_error("%s: member of the group, not linked in this repository: "
                        "link it with 'git shared link' first", str_cstr(&m->path));
            ok = 0;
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
    return ok;
}

/* Che cosa e' cambiato, membro per membro; old: il gruppo in HEAD prima. */
static void print_moves(const GCore_t *c, const GFile_t *old, const GFile_t *g,
                        const GMove_t *mv, size_t n)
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
    int unknown = 0;
    int changes;
    int rc = GS_EXIT_ERROR;

    group = gcmd_pick_group(c, args, n);
    if ((group == NULL) || !group_ready(c, group)) {
        goto exit;
    }
    path = str_cstr(&group->path);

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

    /* 2. Che cosa chiedere al core. */
    mv = xmalloc(g.n * sizeof *mv);
    if (!plan(c, &old, &g, mv, &nmv)) {
        gcore_error("no file was changed");
        goto exit;
    }
    changes = group_moves;
    for (i = 0U; i < nmv; i++) {
        str_addf(&list, "%s %s\n", mv[i].m->version, mv[i].m->id);
        unknown = unknown || (mv[i].unknown != 0);
        /* to-publish con il contenuto dichiarato: un revert fatto con git,
         * a cui il core mette il segno (D-160) */
        changes = changes || (mv[i].moves != 0) ||
                  (state_is(mv[i].f, "to-publish") &&
                   (strcmp(mv[i].f->head, mv[i].f->tip_blob) != 0));
    }
    if (group_moves || (latest && gcore_dirty(c, path))) {
        str_addf(&list, "%s %s\n", group->tip, group->id);
    }

    /* 3. Tutti o nessuno: lo fa il core, e gli errori li dice lui. */
    if (g.label.len > 0U) {
        str_add_printable(&label, str_cstr(&g.label));
    }
    if (list.len > 0U) {
        str_addf(&msg, "Update the group %s%s%s", path, (label.len > 0U) ? ": " : "",
                 str_cstr(&label));
        run[a++] = "update";
        run[a++] = "--to";
        run[a++] = "-";
        if (o->force != 0) {
            run[a++] = "-f";
        }
        if (unknown != 0) {
            run[a++] = "--scan"; /* un avviso perso: si chiede a tutti */
        }
        if (o->commit != 0) {
            run[a++] = "-m";
            run[a++] = (o->message != NULL) ? o->message : str_cstr(&msg);
        }
        run[a] = NULL;
        rc = gcore_run_in(c, run, &list);
        if (rc != GS_EXIT_OK) {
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

    /* 4. Com'e' andata. */
    if (changes == 0) {
        printf("%s: every file is at the version of the group%s%s\n", path,
               (label.len > 0U) ? " " : "", str_cstr(&label));
    } else {
        printf((o->commit != 0)
                   ? "%s: the files are at the version of the group%s%s, committed:\n"
                   : "%s: the files are at the version of the group%s%s. Commit to "
                     "confirm:\n",
               path, (label.len > 0U) ? " " : "", str_cstr(&label));
        print_moves(c, &old, &g, mv, nmv);
    }
    rc = GS_EXIT_OK;

exit:
    free(mv);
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

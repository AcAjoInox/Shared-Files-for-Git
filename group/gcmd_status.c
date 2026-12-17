/*
 * gcmd_status.c - "git shared group status" (D-157).
 *
 * Lo stato del gruppo e' il confronto tra due cose committate: la versione
 * di ogni membro scritta nel file del gruppo di HEAD, e quella del membro
 * in HEAD. Tre stati per le persone:
 *   aligned               ogni membro e' alla versione dichiarata;
 *   new version to apply  il gruppo ha una versione nuova;
 *   not aligned           un membro e' altrove, o il file del gruppo non
 *                         e' una dichiarazione valida.
 * Il perche' sta sotto, membro per membro.
 *
 * Lo stato di ogni file lo dice git shared status: un membro tenuto
 * indietro apposta per lui e' "new version to apply", qui e' "aligned".
 * Un processo in piu' solo per i membri alla versione sbagliata.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "err.h"
#include "gcmd.h"
#include "mem.h"

#define SHORT 7
/* Path dei membri piu' lunghi di cosi' non allargano la colonna. */
#define WIDTH_MAX 48U

/* Un membro rispetto alla versione dichiarata. */
typedef enum {
    MEM_ALIGNED = 0,
    MEM_AHEAD,
    MEM_BEHIND,
    MEM_DIVERGED, /* una versione che non sta sulla stessa linea */
    MEM_MODIFIED, /* modifiche non pubblicate, o da unire */
    MEM_UNKNOWN,  /* la versione dichiarata non e' ancora qui */
    MEM_PENDING,  /* set o link non ancora committato */
    MEM_MISSING,  /* non collegato in questa repo */
    MEM_COUNT
} eMember_t;

/* Parole di --porcelain: non si traducono e non cambiano. */
static const char *member_keyword(eMember_t m)
{
    static const char *const words[] = { "aligned", "ahead", "behind", "diverged",
                                         "modified", "unknown", "pending",
                                         "missing" };

    return words[m];
}

static const char *member_text(eMember_t m)
{
    static const char *const words[] = {
        "aligned", "ahead", "behind", "on another version",
        "modified", "declared version not received here", "to commit",
        "not linked here"
    };

    return words[m];
}

typedef enum {
    GROUP_ALIGNED = 0,
    GROUP_TO_APPLY,
    GROUP_NOT_ALIGNED
} eGroup_t;

static int state_is(const PorcFile_t *f, const char *st)
{
    return strcmp(str_cstr(&f->state), st) == 0;
}

static eMember_t member_state(const GCore_t *c, const PorcFile_t *f,
                              const GMember_t *m)
{
    static const eMember_t by_rel[] = {
        [GREL_SAME] = MEM_ALIGNED,     [GREL_AHEAD] = MEM_AHEAD,
        [GREL_BEHIND] = MEM_BEHIND,    [GREL_DIVERGED] = MEM_DIVERGED,
        [GREL_UNKNOWN] = MEM_UNKNOWN,
    };
    eMember_t s;

    if ((f == NULL) || state_is(f, "unlinked") || state_is(f, "inconsistent") ||
        state_is(f, "absent")) {
        s = MEM_MISSING;
    } else if (state_is(f, "pending")) {
        s = MEM_PENDING;
    } else if (strcmp(f->head, m->blob) == 0) {
        s = MEM_ALIGNED; /* il contenuto dichiarato, comunque ci sia arrivato */
    } else if (state_is(f, "diverged") || state_is(f, "merging") ||
               (state_is(f, "to-publish") && (strcmp(f->head, f->tip_blob) != 0))) {
        s = MEM_MODIFIED;
    } else {
        s = by_rel[gcore_relation(c, str_cstr(&f->path), m->version)];
    }
    return s;
}

static void field(const char *name, const char *text)
{
    printf("    %-6s %s\n", name, text);
}

/* Il passo da fare, o niente: prima cio' che riguarda il file del gruppo,
 * poi i membri. cnt: quanti membri per ogni stato. */
static void print_next(const GCore_t *c, const PorcFile_t *f, const GFile_t *g,
                       int valid, int dirty, int committed, eGroup_t st,
                       const size_t cnt[MEM_COUNT])
{
    Str_t cmd = STR_INIT;
    const char *p;

    gcore_user_path(c, str_cstr(&f->path), &cmd);
    p = str_cstr(&cmd);

    if ((committed == 0) || state_is(f, "pending")) {
        printf("    next   commit it: the group is not created yet\n");
    } else if (state_is(f, "unlinked")) {
        printf("    next   link the file: 'git shared status' shows the command\n");
    } else if (state_is(f, "merging")) {
        printf("    next   two versions of the group in parallel: keep one with "
               "'git shared update --ours %s' or '--theirs', or bring the members "
               "to the versions you want, try them, then 'git shared group "
               "publish %s'\n", p, p);
    } else if (state_is(f, "diverged")) {
        printf("    next   another version of the group was published in parallel: "
               "'git shared update %s'\n", p);
    } else if (state_is(f, "to-commit")) {
        printf("    next   the new version of the group is applied: commit it\n");
    } else if (dirty != 0) {
        printf("    next   the file is changed and not committed: commit it, then "
               "'git shared group publish %s'\n", p);
    } else if (st == GROUP_TO_APPLY) {
        printf("    next   'git shared update %s' takes the new version of the "
               "group\n", p);
    } else if (valid == 0) {
        printf("    next   take the file back from a commit where it was valid\n");
    } else if (g->check_ok == 0) {
        printf("    next   the file was merged or changed by hand, nobody declared "
               "these versions: try them, then 'git shared group publish %s'\n", p);
    } else if (state_is(f, "to-publish")) {
        printf("    next   not published yet: 'git shared group publish %s'\n", p);
    } else if (cnt[MEM_PENDING] > 0U) {
        printf("    next   commit the files that wait for it\n");
    } else if (cnt[MEM_MISSING] > 0U) {
        printf("    next   link the missing files with 'git shared link'\n");
    } else if (cnt[MEM_MODIFIED] > 0U) {
        printf("    next   publish the changed files with 'git shared publish', try "
               "them together, then 'git shared group publish %s'\n", p);
    } else if ((cnt[MEM_BEHIND] + cnt[MEM_UNKNOWN]) > 0U) {
        printf("    next   'git shared update <file>' takes a file that is behind to "
               "its latest version\n");
    } else if (st == GROUP_NOT_ALIGNED) {
        printf("    next   to declare the versions that are here, try them, then "
               "'git shared group publish %s'\n", p);
    } else {
        /* niente da fare */
    }
    str_free(&cmd);
}

static void print_group(GCore_t *c, const PorcFile_t *f, const GOpts_t *o)
{
    static const char *const keys[] = { "aligned", "to-apply", "not-aligned" };
    static const char *const texts[] = { "aligned", "new version to apply",
                                         "not aligned" };
    GFile_t g = GFILE_INIT;
    Str_t rev = STR_INIT;
    Str_t text = STR_INIT;
    Str_t why = STR_INIT;
    Str_t shown = STR_INIT;
    const PorcFile_t *mf;
    const char *path = str_cstr(&f->path);
    const char *id = f->id;
    eMember_t *ms = NULL;
    eGroup_t st = GROUP_NOT_ALIGNED;
    size_t i;
    size_t w = 0U;
    int committed;
    int valid = 0;
    int all = 1;
    size_t cnt[MEM_COUNT] = { 0U };
    int dirty = gcore_dirty(c, path);

    str_addf(&rev, "HEAD:%s", path);
    committed = gcore_blob(str_cstr(&rev), &text);
    if (committed != 0) {
        valid = gfile_parse(&text, &g, &why);
    }
    ms = xmalloc((g.n + 1U) * sizeof *ms);
    for (i = 0U; i < g.n; i++) {
        mf = porc_find(&c->porc, g.v[i].id);
        ms[i] = member_state(c, mf, &g.v[i]);
        all = all && (ms[i] == MEM_ALIGNED);
        cnt[ms[i]]++;
        if ((g.v[i].path.len > w) && (g.v[i].path.len <= WIDTH_MAX)) {
            w = g.v[i].path.len;
        }
    }
    if (state_is(f, "to-apply") || state_is(f, "to-commit")) {
        st = GROUP_TO_APPLY;
    } else if ((valid != 0) && (g.check_ok != 0) && (all != 0) &&
               !state_is(f, "merging") && !state_is(f, "diverged")) {
        st = GROUP_ALIGNED;
    } else {
        st = GROUP_NOT_ALIGNED;
    }

    if (o->porcelain != 0) {
        printf("group %s %s %s%c", id, keys[st], path, o->eol);
        printf("file %s %s%c", id, str_cstr(&f->state), o->eol);
        printf("check %s %s%c", id,
               (committed == 0)      ? "uncommitted"
               : (valid == 0)        ? "malformed"
               : (g.check_ok != 0) ? "ok"
                                     : "mismatch",
               o->eol);
        if (dirty != 0) {
            printf("changed %s%c", id, o->eol);
        }
        if (g.label.len > 0U) {
            str_add_printable(&shown, str_cstr(&g.label));
            printf("label %s %s%c", id, str_cstr(&shown), o->eol);
        }
        if (g.note.len > 0U) {
            str_reset(&shown);
            str_add_printable(&shown, str_cstr(&g.note));
            printf("note %s %s%c", id, str_cstr(&shown), o->eol);
        }
        for (i = 0U; i < g.n; i++) {
            mf = porc_find(&c->porc, g.v[i].id);
            printf("member %s %s %s %s %s %s%c", id, g.v[i].id,
                   member_keyword(ms[i]), g.v[i].version, g.v[i].blob,
                   ((mf != NULL) && (mf->path.len > 0U)) ? str_cstr(&mf->path)
                                                         : str_cstr(&g.v[i].path),
                   o->eol);
        }
        goto exit;
    }

    puts(path);
    field("id", id);
    if (g.label.len > 0U) {
        str_add_printable(&shown, str_cstr(&g.label));
        field("label", str_cstr(&shown));
    }
    if (g.note.len > 0U) {
        str_reset(&shown);
        str_add_printable(&shown, str_cstr(&g.note));
        field("note", str_cstr(&shown));
    }
    field("state", texts[st]);
    if ((committed != 0) && (valid == 0)) {
        printf("    file   not a valid group file: %s\n", str_cstr(&why));
    }
    for (i = 0U; i < g.n; i++) {
        mf = porc_find(&c->porc, g.v[i].id);
        str_reset(&shown);
        str_add_printable(&shown, ((mf != NULL) && (mf->path.len > 0U))
                                      ? str_cstr(&mf->path)
                                      : str_cstr(&g.v[i].path));
        printf("      %-*s  %.*s  %s\n", (int)w, str_cstr(&shown), SHORT,
               g.v[i].version, member_text(ms[i]));
    }
    print_next(c, f, &g, valid, dirty, committed, st, cnt);

exit:
    free(ms);
    gfile_free(&g);
    str_free(&rev);
    str_free(&text);
    str_free(&why);
    str_free(&shown);
}

int gcmd_status(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    const PorcFile_t *f = NULL;
    size_t i;
    size_t shown = 0U;

    if (n > 0U) {
        f = gcmd_find_group(c, args[0]);
        if (f == NULL) {
            return GS_EXIT_ERROR;
        }
    }
    if (o->porcelain != 0) {
        printf("# porcelain 1%c# repo %s%c", o->eol, str_cstr(&c->porc.top), o->eol);
    }
    for (i = gcore_next_group(c, 0U); i < c->porc.n; i = gcore_next_group(c, i + 1U)) {
        if ((f != NULL) && (f != &c->porc.files[i])) {
            continue;
        }
        if ((shown > 0U) && (o->porcelain == 0)) {
            putchar('\n');
        }
        print_group(c, &c->porc.files[i], o);
        shown++;
    }
    if ((shown == 0U) && (o->porcelain == 0)) {
        puts("No groups in this repository.");
    }
    return GS_EXIT_OK;
}

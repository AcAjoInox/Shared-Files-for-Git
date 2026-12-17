/*
 * gcmd_publish.c - "git shared group create" e "git shared group publish"
 * (D-150, D-152, D-154).
 *
 * Dichiarano la combinazione delle versioni in HEAD. Solo versioni
 * committate e pubblicate: se un membro ha modifiche il comando si ferma,
 * dice quali membri e che cosa fare, e non scrive niente. Non pubblicano
 * mai i membri al posto dell'utente.
 *
 * publish scrive il file del gruppo e lo mette in staging; dopo il commit,
 * rilanciato, trova la combinazione gia' dichiarata e la pubblica. Con -c
 * fa tutto in un passo.
 */
#include <stdio.h>
#include <string.h>

#include "err.h"
#include "gcmd.h"
#include "path.h"
#include "proc.h"
#include "sys.h"

#define SHORT 7

/* Lunghezza della cartella del path, con la '/' finale: 0 nella radice. */
static size_t dir_len(const char *path)
{
    const char *slash = strrchr(path, '/');

    return (slash != NULL) ? (size_t)(slash - path) + 1U : 0U;
}

/*
 * La versione in HEAD di un membro, se si puo' dichiarare: committata,
 * pubblicata, senza modifiche. 0 con l'errore stampato.
 */
static int member_version(GCore_t *c, const PorcFile_t *f,
                          char version[PORC_OID_MAX + 1U])
{
    const char *path = str_cstr(&f->path);
    const char *st = str_cstr(&f->state);
    Str_t cmd = STR_INIT; /* il path nei comandi suggeriti */
    int ok = 0;

    version[0] = '\0';
    gcore_user_path(c, path, &cmd);
    if (strcmp(st, "pending") == 0) {
        gcore_error("%s: shared but not committed yet: commit it first", path);
    } else if (strcmp(st, "to-commit") == 0) {
        gcore_error("%s: a new version is applied but not committed: "
                    "commit it first", path);
    } else if (strcmp(st, "to-publish") == 0) {
        gcore_error("%s: changes not published: run 'git shared publish %s'",
                    path, str_cstr(&cmd));
    } else if ((strcmp(st, "diverged") == 0) || (strcmp(st, "merging") == 0)) {
        gcore_error("%s: %s: run 'git shared update %s' first", path,
                    (st[0] == 'd') ? "diverged" : "merge in progress",
                    str_cstr(&cmd));
    } else if ((strcmp(st, "aligned") != 0) && (strcmp(st, "to-apply") != 0)) {
        gcore_error("%s: %s: 'git shared status' says why", path, st);
    } else if (gcore_dirty(c, path)) {
        gcore_error("%s: changes not committed: commit and publish them, or "
                    "discard them", path);
    } else {
        if (strcmp(st, "aligned") == 0) {
            (void)strcpy(version, f->tip);
        } else {
            /* non all'ultima: una versione piu' vecchia, tenuta apposta */
            (void)gcore_base(c, path, version);
        }
        ok = (version[0] != '\0') && (f->head[0] != '\0');
        if (!ok) {
            gcore_error("%s: cannot tell which version is in the last commit",
                        path);
        }
    }
    str_free(&cmd);
    return ok;
}

/* --label e --note: una riga, della misura che il file ammette. */
static int text_ok(const char *opt, const char *text)
{
    int ok = (text == NULL) ||
             ((strlen(text) <= GFILE_TEXT_MAX) && (strpbrk(text, "\r\n") == NULL));

    if (!ok) {
        gcore_error("%s: one line, at most %u bytes", opt, GFILE_TEXT_MAX);
    }
    return ok;
}

/* ---- create ---- */

/* Toglie il file appena creato: il gruppo non e' nato. */
static void undo_create(const char *path)
{
    const char *const args[] = { "git", "update-index", "--force-remove", "--",
                                 path, NULL };
    Str_t out = STR_INIT;
    int code = 0;

    (void)sys_remove(path);
    (void)proc_capture(args, PROC_STDERR_NULL, &out, &code);
    str_free(&out);
}

int gcmd_create(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    GFile_t g = GFILE_INIT;
    Str_t path = STR_INIT;
    Str_t file = STR_INIT;
    Str_t text = STR_INIT;
    Str_t msg = STR_INIT;
    char version[PORC_OID_MAX + 1U];
    const char *set_args[] = { "set", "--", NULL, NULL };
    const char *commit_paths[] = { NULL, ".gitshared", NULL };
    const PorcFile_t *f;
    FILE *there;
    const char *rel;
    size_t dir;
    size_t i;
    size_t k;
    int bad = 0;
    int rc = GS_EXIT_ERROR;

    if (!gcore_path(c, args[0], &path) || !gfile_path_ok(str_cstr(&path))) {
        gcore_error("'%s' cannot be a group file", args[0]);
        goto exit;
    }
    there = sys_fopen(str_cstr(&path), "rb");
    if ((there != NULL) || sys_is_dir(str_cstr(&path)) ||
        (gcore_file(c, str_cstr(&path)) != NULL)) {
        if (there != NULL) {
            (void)fclose(there);
        }
        gcore_error("'%s' already exists: choose another name, or change the "
                    "group with 'git shared group publish'", args[0]);
        goto exit;
    }
    dir = dir_len(str_cstr(&path));

    for (i = 1U; i < n; i++) {
        f = gcore_path(c, args[i], &file) ? gcore_file(c, str_cstr(&file)) : NULL;
        if (f == NULL) {
            gcore_error("'%s' is not a shared file: run 'git shared set' or "
                        "'git shared link' first", args[i]);
            bad = 1;
            continue;
        }
        rel = str_cstr(&f->path);
        if ((f->path.len <= dir) || (strncmp(rel, str_cstr(&path), dir) != 0)) {
            /* i path del gruppo partono dalla sua cartella, che ogni repo
             * mette dove vuole: un "../" uscirebbe da li' */
            gcore_error("'%s' is outside the folder of the group file: put the "
                        "group file in a folder that contains every member",
                        rel);
            bad = 1;
            continue;
        }
        rel += dir;
        if (!gfile_path_ok(rel)) {
            gcore_error("'%s' cannot be in a group: the path is not valid on "
                        "every system", rel);
            bad = 1;
            continue;
        }
        for (k = 0U; k < g.n; k++) {
            if (path_eq_nocase(str_cstr(&g.v[k].path), rel) &&
                (strcmp(g.v[k].id, f->id) != 0)) {
                gcore_error("'%s' and '%s' differ only in upper and lower case",
                            str_cstr(&g.v[k].path), rel);
                bad = 1;
            }
        }
        if (!member_version(c, f, version)) {
            bad = 1;
        } else if (!gfile_add(&g, f->id, version, f->head, rel)) {
            gcore_error("'%s' is given twice", args[i]);
            bad = 1;
        } else {
            /* aggiunto */
        }
    }
    if (g.n > GFILE_MEMBERS_MAX) {
        gcore_error("too many members (at most %u)", GFILE_MEMBERS_MAX);
        bad = 1;
    }
    if (bad != 0) {
        goto exit;
    }

    gfile_format(&g, &text);
    if (!gcore_write(str_cstr(&path), &text)) {
        undo_create(str_cstr(&path));
        goto exit;
    }
    set_args[2] = str_cstr(&path);
    if (gcore_run(c, set_args, 0) != GS_EXIT_OK) {
        undo_create(str_cstr(&path));
        goto exit;
    }
    if (o->commit == 0) {
        printf("%s: group of %u file%s. Commit it to confirm.\n", str_cstr(&path),
               (unsigned)g.n, (g.n == 1U) ? "" : "s");
        rc = GS_EXIT_OK;
        goto exit;
    }
    str_addf(&msg, "Create the group %s", str_cstr(&path));
    commit_paths[0] = str_cstr(&path);
    if (!gcore_commit((o->message != NULL) ? o->message : str_cstr(&msg),
                      commit_paths)) {
        gcore_error("commit failed: %s and .gitshared are staged, commit them "
                    "by hand", str_cstr(&path));
        goto exit;
    }
    printf("%s: group of %u file%s, created.\n", str_cstr(&path), (unsigned)g.n,
           (g.n == 1U) ? "" : "s");
    rc = GS_EXIT_OK;

exit:
    gfile_free(&g);
    str_free(&path);
    str_free(&file);
    str_free(&text);
    str_free(&msg);
    return rc;
}

/* ---- publish ---- */

const PorcFile_t *gcmd_find_group(const GCore_t *c, const char *user)
{
    const PorcFile_t *f = NULL;
    Str_t path = STR_INIT;
    size_t i;
    int is_group = 0;

    if (gcore_path(c, user, &path)) {
        f = gcore_file(c, str_cstr(&path));
    }
    for (i = gcore_next_group(c, 0U); (f != NULL) && (i < c->porc.n);
         i = gcore_next_group(c, i + 1U)) {
        is_group = is_group || (f == &c->porc.files[i]);
    }
    if (f == NULL) {
        gcore_error("'%s' is not a shared file", user);
    } else if (is_group == 0) {
        gcore_error("'%s' is not a group file", user);
        f = NULL;
    } else {
        /* trovato */
    }
    str_free(&path);
    return f;
}

/* Il gruppo su cui lavora publish: quello indicato, o l'unico. */
static const PorcFile_t *pick_group(const GCore_t *c, char *const *args, size_t n)
{
    const PorcFile_t *f = NULL;
    size_t i;

    if (n > 0U) {
        return gcmd_find_group(c, args[0]);
    }
    i = gcore_next_group(c, 0U);
    if (i == c->porc.n) {
        gcore_error("no group in this repository: create one with "
                    "'git shared group create'");
    } else if (gcore_next_group(c, i + 1U) != c->porc.n) {
        gcore_error("more than one group in this repository: say which one");
    } else {
        f = &c->porc.files[i];
    }
    return f;
}

/* Lo stage k del file in conflitto, come gruppo: vuoto se non c'e'. 0 se
 * c'e' e non e' un file del gruppo valido. */
static int read_stage(const char *path, int k, GFile_t *g)
{
    Str_t rev = STR_INIT;
    Str_t text = STR_INIT;
    Str_t why = STR_INIT;
    int ok = 1;

    str_addf(&rev, ":%d:%s", k, path);
    if (gcore_blob(str_cstr(&rev), &text)) {
        ok = gfile_parse(&text, g, &why);
    }
    str_free(&rev);
    str_free(&text);
    str_free(&why);
    return ok;
}

/*
 * I membri del gruppo con due versioni in parallelo: quelli di entrambe,
 * piu' quelli aggiunti da una parte, meno quelli tolti da una parte. Solo
 * l'elenco: le versioni sono poi quelle di HEAD di questa repo.
 * 0 se il conflitto non e' tra due file del gruppo validi.
 */
static int merge_members(const char *path, GFile_t *out)
{
    GFile_t base = GFILE_INIT;
    GFile_t ours = GFILE_INIT;
    GFile_t theirs = GFILE_INIT;
    const GMember_t *m;
    size_t i;
    int ok;

    ok = read_stage(path, 1, &base) && read_stage(path, 2, &ours) &&
         read_stage(path, 3, &theirs) && (ours.n > 0U) && (theirs.n > 0U);
    for (i = 0U; ok && (i < ours.n); i++) {
        m = &ours.v[i];
        if ((gfile_find(&theirs, m->id) != NULL) || (gfile_find(&base, m->id) == NULL)) {
            (void)gfile_add(out, m->id, m->version, m->blob, str_cstr(&m->path));
        }
    }
    for (i = 0U; ok && (i < theirs.n); i++) {
        m = &theirs.v[i];
        if ((gfile_find(&ours, m->id) == NULL) && (gfile_find(&base, m->id) == NULL)) {
            (void)gfile_add(out, m->id, m->version, m->blob, str_cstr(&m->path));
        }
    }
    gfile_free(&base);
    gfile_free(&ours);
    gfile_free(&theirs);
    return ok && (out->n > 0U);
}

/* 1 se lo stato del file del gruppo permette di dichiarare una versione
 * nuova; altrimenti l'errore con il passo da fare prima. */
static int group_ready(const GCore_t *c, const PorcFile_t *f)
{
    const char *path = str_cstr(&f->path);
    const char *st = str_cstr(&f->state);
    Str_t cmd = STR_INIT;
    int ok = 0;

    gcore_user_path(c, path, &cmd);
    if ((strcmp(st, "aligned") == 0) || (strcmp(st, "to-publish") == 0) ||
        (strcmp(st, "merging") == 0)) {
        ok = 1;
    } else if (strcmp(st, "to-apply") == 0) {
        gcore_error("%s: a newer version of the group exists: take it with "
                    "'git shared update %s', then look at 'git shared group "
                    "status'", path, str_cstr(&cmd));
    } else if (strcmp(st, "to-commit") == 0) {
        gcore_error("%s: a new version of the group is applied but not "
                    "committed: commit it first", path);
    } else if (strcmp(st, "diverged") == 0) {
        gcore_error("%s: another version of the group was published in "
                    "parallel: run 'git shared update %s', then publish again",
                    path, str_cstr(&cmd));
    } else if (strcmp(st, "pending") == 0) {
        gcore_error("%s: created but not committed yet: commit it first", path);
    } else {
        gcore_error("%s: %s: 'git shared status' says why", path, st);
    }
    str_free(&cmd);
    return ok;
}

/* Le differenze tra la versione del gruppo in HEAD e quella nuova. */
static void print_changes(const GFile_t *old, const GFile_t *g)
{
    const GMember_t *m;
    size_t i;

    for (i = 0U; i < g->n; i++) {
        m = gfile_find(old, g->v[i].id);
        if (m == NULL) {
            printf("    %s: %.*s, new in the group\n", str_cstr(&g->v[i].path), SHORT,
                   g->v[i].version);
        } else if (strcmp(m->version, g->v[i].version) != 0) {
            printf("    %s: %.*s -> %.*s\n", str_cstr(&g->v[i].path), SHORT,
                   m->version, SHORT, g->v[i].version);
        } else {
            /* come prima */
        }
    }
}

int gcmd_publish(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    GFile_t cur = GFILE_INIT;  /* il file com'e' adesso */
    GFile_t old = GFILE_INIT;  /* quello di HEAD */
    GFile_t next = GFILE_INIT; /* la combinazione in HEAD dei membri */
    Str_t text = STR_INIT;
    Str_t head = STR_INIT;
    Str_t rev = STR_INIT;
    Str_t why = STR_INIT;
    Str_t msg = STR_INIT;
    char version[PORC_OID_MAX + 1U];
    const char *pub_args[] = { "publish", "--", NULL, NULL };
    const char *upd_args[] = { "update", NULL, NULL, NULL, NULL, NULL };
    const char *commit_paths[] = { NULL, NULL };
    const char *message;
    const PorcFile_t *group;
    const PorcFile_t *f;
    const char *path;
    size_t i;
    size_t a = 1U;
    int merging;
    int same;
    int to_commit;
    int bad = 0;
    int rc = GS_EXIT_ERROR;

    if (!text_ok("--label", o->label) || !text_ok("--note", o->note)) {
        goto exit;
    }
    group = pick_group(c, args, n);
    if ((group == NULL) || !group_ready(c, group)) {
        goto exit;
    }
    path = str_cstr(&group->path);
    merging = str_eq(&group->state, "merging");

    /* 1. I membri: dal file com'e', o da tutte e due le versioni se sono
     * in conflitto. Un check che non torna qui va bene: si ricalcola. */
    if (!gcore_read(path, &text)) {
        gcore_error("cannot read '%s'", path);
        goto exit;
    }
    if (!gfile_parse(&text, &cur, &why) &&
        ((merging == 0) || !merge_members(path, &cur))) {
        gcore_error("%s: not a valid group file: %s", path, str_cstr(&why));
        goto exit;
    }

    /* 2. La combinazione in HEAD. Tutti i problemi insieme, poi ci si ferma. */
    for (i = 0U; i < cur.n; i++) {
        f = porc_find(&c->porc, cur.v[i].id);
        if ((f == NULL) || (f->path.len == 0U) || str_eq(&f->state, "unlinked")) {
            gcore_error("%s: member of the group, not linked in this repository",
                        str_cstr(&cur.v[i].path));
            bad = 1;
        } else if (!member_version(c, f, version)) {
            bad = 1;
        } else {
            (void)gfile_add(&next, f->id, version, f->head, str_cstr(&cur.v[i].path));
        }
    }
    if (bad != 0) {
        goto exit;
    }

    /* 3. label e note sono della combinazione: una nuova non le eredita. */
    same = cur.check_ok && gfile_same_members(&cur, &next);
    str_add(&next.label, (o->label != NULL) ? o->label
                         : (same != 0)      ? str_cstr(&cur.label)
                                            : "");
    str_add(&next.note, (o->note != NULL) ? o->note
                        : (same != 0)     ? str_cstr(&cur.note)
                                          : "");
    gfile_format(&next, &text);

    /* 4. Il file, se quello di HEAD non lo dice gia'. */
    str_addf(&rev, "HEAD:%s", path);
    to_commit = !gcore_blob(str_cstr(&rev), &head) ||
                !str_eq(&head, str_cstr(&text));
    if (((to_commit != 0) || (merging != 0) || gcore_dirty(c, path)) &&
        !gcore_write(path, &text)) {
        goto exit;
    }
    str_addf(&msg, "New version of the group %s%s%s", path,
             (next.label.len > 0U) ? ": " : "", str_cstr(&next.label));
    message = (o->message != NULL) ? o->message : str_cstr(&msg);

    if (merging != 0) {
        /* la risoluzione e' in staging: update chiude l'unione */
        if ((o->commit != 0) && (to_commit != 0)) {
            upd_args[a++] = "-m";
            upd_args[a++] = message;
        }
        upd_args[a++] = "--";
        upd_args[a] = path;
        if (gcore_run(c, upd_args, 1) != GS_EXIT_OK) {
            goto exit;
        }
    } else if ((o->commit != 0) && (to_commit != 0)) {
        commit_paths[0] = path;
        if (!gcore_commit(message, commit_paths)) {
            gcore_error("commit failed: %s is staged: commit it, then run 'git "
                        "shared group publish' again", path);
            goto exit;
        }
    } else {
        /* niente da committare, o lo fa l'utente */
    }
    if ((to_commit != 0) && (o->commit == 0)) {
        (void)gfile_parse(&head, &old, &why);
        printf("%s: new version of the group written:\n", path);
        print_changes(&old, &next);
        printf("Commit it, then run 'git shared group publish%s%s' again to send "
               "it.\n", (n > 0U) ? " " : "", (n > 0U) ? args[0] : "");
        rc = GS_EXIT_OK;
        goto exit;
    }

    /* 5. Committata: la pubblica il core, come ogni file shared. */
    pub_args[2] = path;
    rc = gcore_run(c, pub_args, 1);

exit:
    gfile_free(&cur);
    gfile_free(&old);
    gfile_free(&next);
    str_free(&text);
    str_free(&head);
    str_free(&rev);
    str_free(&why);
    str_free(&msg);
    return rc;
}

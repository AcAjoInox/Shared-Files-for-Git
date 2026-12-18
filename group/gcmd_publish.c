/*
 * gcmd_publish.c - "git shared group create", "publish", "add" e "rm"
 * (D-150, D-152, D-154, D-163).
 *
 * Dichiarano la combinazione delle versioni in HEAD. Solo versioni
 * committate e pubblicate: se un membro ha modifiche il comando si ferma,
 * dice quali membri e che cosa fare, e non scrive niente. Non pubblicano
 * mai i membri al posto dell'utente.
 *
 * publish scrive il file del gruppo e lo mette in staging; dopo il commit,
 * rilanciato, trova la combinazione gia' dichiarata e la pubblica. Con -c
 * fa tutto in un passo.
 *
 * add e rm sono una publish con l'elenco dei membri cambiato: anche gli
 * altri membri entrano alla versione che hanno in HEAD, perche' una
 * versione del gruppo e' sempre la combinazione che c'e' qui.
 */
#include <stdio.h>
#include <string.h>

#include "err.h"
#include "gcmd.h"
#include "glink.h"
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
 * pubblicata, senza modifiche. Committata e non pubblicata si puo'
 * dichiarare dopo averla pubblicata: *publish a 1, version vuota. 0 con
 * l'errore stampato.
 */
static int member_version(GCore_t *c, const PorcFile_t *f,
                          char version[PORC_OID_MAX + 1U], int *publish)
{
    const char *path = str_cstr(&f->path);
    const char *st = str_cstr(&f->state);
    Str_t cmd = STR_INIT; /* il path nei comandi suggeriti */
    int ok = 0;

    version[0] = '\0';
    *publish = 0;
    gcore_user_path(c, path, &cmd);
    if (strcmp(st, "pending") == 0) {
        gcore_error("%s: shared but not committed yet: commit it first", path);
    } else if (strcmp(st, "to-commit") == 0) {
        gcore_error("%s: a new version is applied but not committed: "
                    "commit it first", path);
    } else if ((strcmp(st, "to-publish") == 0) && !gcore_dirty(c, path)) {
        *publish = 1; /* la pubblica publish_members */
        ok = 1;
    } else if ((strcmp(st, "diverged") == 0) || (strcmp(st, "merging") == 0)) {
        gcore_error("%s: %s: run 'git shared update %s' first", path,
                    (st[0] == 'd') ? "diverged" : "merge in progress",
                    str_cstr(&cmd));
    } else if ((strcmp(st, "aligned") != 0) && (strcmp(st, "to-apply") != 0) &&
               (strcmp(st, "to-publish") != 0)) {
        gcore_error("%s: %s: 'git shared status' says why", path, st);
    } else if (gcore_dirty(c, path)) {
        gcore_error("%s: changes not committed: commit them, or discard them",
                    path);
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

/* Un path della repo scritto dalla cartella del file del gruppo, dir
 * caratteri di group; NULL se e' fuori di li'. */
static const char *from_folder(const char *group, size_t dir, const char *path)
{
    return ((strncmp(path, group, dir) == 0) && (path[dir] != '\0')) ? (path + dir)
                                                                     : NULL;
}

/*
 * Aggiunge a g i file dati dall'utente, con il path dalla cartella del file
 * del gruppo. Solo l'elenco: le versioni le mette head_versions. 0 se uno
 * non puo' starci, con tutti gli errori stampati.
 */
static int add_files(const GCore_t *c, const char *group, char *const *files,
                     size_t n, GFile_t *g)
{
    const size_t dir = dir_len(group);
    const size_t had = g->n;
    Str_t file = STR_INIT;
    const PorcFile_t *f;
    const char *rel;
    size_t i;
    size_t k;
    int bad = 0;

    for (i = 0U; i < n; i++) {
        f = gcore_path(c, files[i], &file) ? gcore_file(c, str_cstr(&file)) : NULL;
        if (f == NULL) {
            gcore_error("'%s' is not a shared file: run 'git shared set' or "
                        "'git shared link' first", files[i]);
            bad = 1;
            continue;
        }
        if (!glink_linked(f)) {
            gcore_error("%s: %s: 'git shared status' says why", str_cstr(&f->path),
                        str_cstr(&f->state));
            bad = 1;
            continue;
        }
        if (gcore_path_same(str_cstr(&f->path), group)) {
            gcore_error("'%s' is the group file itself", files[i]);
            bad = 1;
            continue;
        }
        if (gfile_find(g, f->id) != NULL) {
            gcore_error((had > 0U) ? "'%s' is already in the group, or is given twice"
                                   : "'%s' is given twice", files[i]);
            bad = 1;
            continue;
        }
        rel = from_folder(group, dir, str_cstr(&f->path));
        if (rel == NULL) {
            /* i path del gruppo partono dalla sua cartella, che ogni repo
             * mette dove vuole: un "../" uscirebbe da li' */
            gcore_error("'%s' is outside the folder of the group file: put the "
                        "group file in a folder that contains every member",
                        str_cstr(&f->path));
            bad = 1;
            continue;
        }
        if (!gfile_path_ok(rel)) {
            gcore_error("'%s' cannot be in a group: the path is not valid on "
                        "every system", rel);
            bad = 1;
            continue;
        }
        for (k = 0U; k < g->n; k++) {
            /* in un gruppo che c'era gia' il membro puo' stare altrove qui,
             * e il suo path nel gruppo essere proprio questo */
            if (path_eq_nocase(str_cstr(&g->v[k].path), rel)) {
                gcore_error((strcmp(str_cstr(&g->v[k].path), rel) == 0)
                                ? "'%s' and '%s': two files of the group with the "
                                  "same path"
                                : "'%s' and '%s' differ only in upper and lower case",
                            str_cstr(&g->v[k].path), rel);
                bad = 1;
            }
        }
        (void)gfile_add(g, f->id, "", f->tip, f->head, rel);
    }
    if (g->n > GFILE_MEMBERS_MAX) {
        gcore_error("too many members (at most %u)", GFILE_MEMBERS_MAX);
        bad = 1;
    }
    str_free(&file);
    return bad == 0;
}

/* I membri di cur alle versioni che hanno in HEAD, in next; i path di quelli
 * da pubblicare prima in todo (lista str_addz), e non in next. 0 se uno non
 * si puo' dichiarare, con tutti gli errori stampati. */
static int collect_versions(GCore_t *c, const GFile_t *cur, GFile_t *next,
                            Str_t *todo)
{
    char version[PORC_OID_MAX + 1U];
    char birth[PORC_OID_MAX + 1U];
    const PorcFile_t *f;
    size_t i;
    int publish;
    int bad = 0;

    for (i = 0U; i < cur->n; i++) {
        f = porc_find(&c->porc, cur->v[i].id);
        if ((f == NULL) || (f->path.len == 0U) || str_eq(&f->state, "unlinked")) {
            gcore_error("%s: member of the group, not linked in this repository",
                        str_cstr(&cur->v[i].path));
            bad = 1;
        } else if (!member_version(c, f, version, &publish)) {
            bad = 1;
        } else if (publish != 0) {
            str_addz(todo, str_cstr(&f->path));
        } else {
            gfile_birth_of(f->birth, version, birth);
            (void)gfile_add(next, f->id, birth, version, f->head,
                            str_cstr(&cur->v[i].path));
        }
    }
    return bad == 0;
}

/*
 * Come collect_versions, ma prima pubblica i membri committati e non
 * pubblicati, con "git shared publish" uno alla volta: avvisi, mutex e firme
 * sono quelli del core. Solo se tutti gli altri si possono dichiarare. Una
 * versione pubblicata non si ritira: se uno fallisce, quelli prima restano
 * pubblicati, e il gruppo non si dichiara. Rilegge lo stato: i puntatori ai
 * file di c non valgono piu'.
 */
static int head_versions(GCore_t *c, const GFile_t *cur, GFile_t *next)
{
    const char *args[] = { "publish", "--", NULL, NULL };
    const GFile_t empty = GFILE_INIT;
    Str_t todo = STR_INIT;
    Str_t done = STR_INIT;
    const char *p;
    int ok = collect_versions(c, cur, next, &todo);

    for (p = str_znext(&todo, NULL); ok && (p != NULL); p = str_znext(&todo, p)) {
        args[2] = p;
        if (gcore_run(c, args, 1) != GS_EXIT_OK) {
            gcore_error("%s: not published, so the group is not declared%s%s%s", p,
                        (done.len > 0U) ? "; already published, and they stay so: "
                                        : "",
                        str_cstr(&done),
                        (done.len > 0U) ? " (the group declares them next time)" : "");
            ok = 0;
        } else {
            str_addf(&done, "%s%s", (done.len > 0U) ? ", " : "", p);
        }
    }
    if (ok && (todo.len > 0U)) {
        /* le versioni appena pubblicate: si rilegge, e ora sono aligned */
        gfile_free(next);
        *next = empty;
        str_reset(&todo);
        ok = (gcore_status(c, 0) == GS_EXIT_OK) &&
             collect_versions(c, cur, next, &todo) && (todo.len == 0U);
    }
    str_free(&done);
    str_free(&todo);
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
    GFile_t files = GFILE_INIT; /* i file dati, senza le versioni */
    GFile_t g = GFILE_INIT;
    Str_t path = STR_INIT;
    Str_t text = STR_INIT;
    Str_t msg = STR_INIT;
    const char *set_args[] = { "set", "--", NULL, NULL };
    Str_t commit_paths = STR_INIT;
    FILE *there;
    int bad;
    int rc = GS_EXIT_ERROR;

    if (!gfile_named(args[0])) {
        gcore_error("'%s': the name of a group file must end in .group, for "
                    "example can.group", args[0]);
        goto exit;
    }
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
    /* Tutti i problemi insieme, poi ci si ferma. */
    bad = !add_files(c, str_cstr(&path), args + 1, n - 1U, &files);
    if (!head_versions(c, &files, &g) || (bad != 0)) {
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
    str_addz(&commit_paths, str_cstr(&path));
    str_addz(&commit_paths, ".gitshared");
    if (!gcore_commit((o->message != NULL) ? o->message : str_cstr(&msg),
                      &commit_paths)) {
        gcore_error("commit failed: %s and .gitshared are staged, commit them "
                    "by hand", str_cstr(&path));
        goto exit;
    }
    printf("%s: group of %u file%s, created.\n", str_cstr(&path), (unsigned)g.n,
           (g.n == 1U) ? "" : "s");
    rc = GS_EXIT_OK;

exit:
    gfile_free(&g);
    gfile_free(&files);
    str_free(&commit_paths);
    str_free(&path);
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

    if (!gfile_named(user)) {
        gcore_error("'%s' is not a group file: the name of a group file ends in "
                    ".group", user);
        return NULL;
    }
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

const PorcFile_t *gcmd_pick_group(const GCore_t *c, char *const *args, size_t n)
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
            (void)gfile_add(out, m->id, m->birth, m->version, m->blob,
                            str_cstr(&m->path));
        }
    }
    for (i = 0U; ok && (i < theirs.n); i++) {
        m = &theirs.v[i];
        if ((gfile_find(&ours, m->id) == NULL) && (gfile_find(&base, m->id) == NULL)) {
            (void)gfile_add(out, m->id, m->birth, m->version, m->blob,
                            str_cstr(&m->path));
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
                    "'git shared group update %s'", path, str_cstr(&cmd));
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
    for (i = 0U; i < old->n; i++) {
        if (gfile_find(g, old->v[i].id) == NULL) {
            printf("    %s: no longer in the group\n", str_cstr(&old->v[i].path));
        }
    }
}

/* Come cambia l'elenco dei membri. */
typedef enum {
    EDIT_NONE = 0, /* publish: resta com'e' */
    EDIT_ADD,
    EDIT_RM
} eEdit_t;

/*
 * Toglie da g i file dati dall'utente: il membro che qui sta a quel path,
 * o, se li' non c'e' un file shared (dopo un unlink, o perche' qui il
 * membro sta altrove), quello che il gruppo mette li'.
 * 0 se uno non e' un membro, con tutti gli errori stampati.
 */
static int remove_files(const GCore_t *c, const char *group, char *const *files,
                        size_t n, GFile_t *g)
{
    const size_t dir = dir_len(group);
    Str_t file = STR_INIT;
    const PorcFile_t *f;
    const GMember_t *m;
    const char *rel;
    size_t i;
    size_t k;
    int bad = 0;

    for (i = 0U; i < n; i++) {
        m = NULL;
        if (gcore_path(c, files[i], &file)) {
            f = gcore_file(c, str_cstr(&file));
            m = (f != NULL) ? gfile_find(g, f->id) : NULL;
            rel = from_folder(group, dir, str_cstr(&file));
            for (k = 0U; (f == NULL) && (m == NULL) && (rel != NULL) && (k < g->n); k++) {
                if (gcore_path_same(str_cstr(&g->v[k].path), rel)) {
                    m = &g->v[k];
                }
            }
        }
        if (m == NULL) {
            gcore_error("'%s' is not in the group", files[i]);
            bad = 1;
        } else {
            gfile_remove(g, m->id);
        }
    }
    if ((bad == 0) && (g->n == 0U)) {
        gcore_error("a group needs at least one file: to give up the group here, run "
                    "'git shared unlink' on the group file");
        bad = 1;
    }
    str_free(&file);
    return bad == 0;
}

/* Il messaggio del commit: "New version of the group ...", "Add x.h to the
 * group ...", "Remove 2 files from the group ...". */
static void commit_message(eEdit_t edit, const char *path, char *const *files,
                           size_t n, const GFile_t *g, Str_t *msg)
{
    Str_t dir = STR_INIT;
    const char *name;

    if (edit == EDIT_NONE) {
        str_add(msg, "New version of the group ");
    } else {
        str_add(msg, (edit == EDIT_ADD) ? "Add " : "Remove ");
        if (n == 1U) {
            path_split(files[0], &dir, &name);
            str_add(msg, name);
        } else {
            str_addf(msg, "%u files", (unsigned)n);
        }
        str_add(msg, (edit == EDIT_ADD) ? " to the group " : " from the group ");
    }
    str_addf(msg, "%s%s%s", path, (g->label.len > 0U) ? ": " : "",
             str_cstr(&g->label));
    str_free(&dir);
}

/*
 * Dichiara una versione nuova del gruppo: i membri, cambiati come dice edit
 * con i file dati, alle versioni che hanno in HEAD. args: il gruppo come lo
 * ha scritto l'utente, o niente (n = 0) per l'unico della repo.
 */
static int declare(GCore_t *c, const GOpts_t *o, char *const *args, size_t n,
                   eEdit_t edit, char *const *files, size_t nfiles)
{
    GFile_t cur = GFILE_INIT;  /* il file com'e' adesso */
    GFile_t old = GFILE_INIT;  /* quello di HEAD */
    GFile_t next = GFILE_INIT; /* la combinazione in HEAD dei membri */
    Str_t text = STR_INIT;
    Str_t head = STR_INIT;
    Str_t rev = STR_INIT;
    Str_t why = STR_INIT;
    Str_t msg = STR_INIT;
    const char *pub_args[] = { "publish", "--", NULL, NULL };
    const char *upd_args[] = { "update", NULL, NULL, NULL, NULL, NULL };
    Str_t commit_paths = STR_INIT;
    Str_t gpath = STR_INIT; /* copia: head_versions rilegge lo stato */
    const char *message;
    const PorcFile_t *group;
    const char *path;
    size_t a = 1U;
    const GFile_t *from; /* di chi sono label e note, se valgono ancora */
    int in_head;
    int merging;
    int same;
    int to_commit;
    int bad = 0;
    int rc = GS_EXIT_ERROR;

    if (!text_ok("--label", o->label) || !text_ok("--note", o->note)) {
        goto exit;
    }
    group = gcmd_pick_group(c, args, n);
    if ((group == NULL) || !group_ready(c, group)) {
        goto exit;
    }
    str_add(&gpath, str_cstr(&group->path));
    path = str_cstr(&gpath);
    merging = str_eq(&group->state, "merging");
    group = NULL; /* da qui non vale piu' */
    if ((merging != 0) && (edit != EDIT_NONE)) {
        gcore_error("%s: two versions of the group in parallel: choose one first, "
                    "'git shared group status' says how", path);
        goto exit;
    }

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

    if ((edit == EDIT_ADD) && !add_files(c, path, files, nfiles, &cur)) {
        bad = 1;
    }
    if ((edit == EDIT_RM) && !remove_files(c, path, files, nfiles, &cur)) {
        bad = 1;
    }

    /* 2. La combinazione in HEAD. Tutti i problemi insieme, poi ci si ferma. */
    if (!head_versions(c, &cur, &next) || (bad != 0)) {
        goto exit;
    }

    /* 3. label e note sono della combinazione: una nuova non le eredita.
     * add e poi rm dello stesso file tornano a quella di HEAD. */
    str_addf(&rev, "HEAD:%s", path);
    in_head = gcore_blob(str_cstr(&rev), &head);
    if (in_head != 0) {
        (void)gfile_parse(&head, &old, &why); /* non valido: senza confronto */
    }
    from = (edit == EDIT_NONE) ? &cur : &old;
    same = from->check_ok && gfile_same_members(from, &next);
    str_add(&next.label, (o->label != NULL) ? o->label
                         : (same != 0)      ? str_cstr(&from->label)
                                            : "");
    str_add(&next.note, (o->note != NULL) ? o->note
                        : (same != 0)     ? str_cstr(&from->note)
                                          : "");
    gfile_format(&next, &text);

    /* 4. Il file, se quello di HEAD non lo dice gia'. */
    to_commit = (in_head == 0) || !str_eq(&head, str_cstr(&text));
    if (((to_commit != 0) || (merging != 0) || gcore_dirty(c, path)) &&
        !gcore_write(path, &text)) {
        goto exit;
    }
    commit_message(edit, path, files, nfiles, &next, &msg);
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
        str_addz(&commit_paths, path);
        if (!gcore_commit(message, &commit_paths)) {
            gcore_error("commit failed: %s is staged: commit it, then run 'git "
                        "shared group publish' again", path);
            goto exit;
        }
    } else {
        /* niente da committare, o lo fa l'utente */
    }
    if ((to_commit != 0) && ((o->commit == 0) || (edit != EDIT_NONE))) {
        /* add e rm dichiarano anche i membri che nel frattempo sono andati
         * avanti: si dice sempre */
        printf("%s: new version of the group %s:\n", path,
               (o->commit == 0) ? "written" : "committed");
        print_changes(&old, &next);
    }
    if ((to_commit != 0) && (o->commit == 0)) {
        printf("Commit it, then run 'git shared group publish%s%s'%s to send "
               "it.\n", (n > 0U) ? " " : "", (n > 0U) ? args[0] : "",
               (edit == EDIT_NONE) ? " again" : "");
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
    str_free(&gpath);
    str_free(&commit_paths);
    str_free(&text);
    str_free(&head);
    str_free(&rev);
    str_free(&why);
    str_free(&msg);
    return rc;
}

int gcmd_publish(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    return declare(c, o, args, n, EDIT_NONE, NULL, 0U);
}

int gcmd_add(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    return declare(c, o, args, 1U, EDIT_ADD, args + 1, n - 1U);
}

int gcmd_rm(GCore_t *c, const GOpts_t *o, char *const *args, size_t n)
{
    return declare(c, o, args, 1U, EDIT_RM, args + 1, n - 1U);
}

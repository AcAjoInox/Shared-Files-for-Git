/*
 * cmd_common.c - parti comuni ai sottocomandi.
 */
#include "cmd_common.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "chain.h"
#include "heirs.h"
#include "remote.h"
#include "signers.h"
#include "hooks.h"
#include "mem.h"
#include "path.h"
#include "inbox.h"
#include "peers.h"
#include "receive.h"
#include "sys.h"

static const char gitshared_header[] =
    "# Managed by 'git shared': do not edit by hand.\n"
    "# This repository shares files with other repositories: "
    "run 'git shared status'.\n";

int cmd_parse(int argc, char **argv, unsigned allowed, eMsgId_t usage,
              CmdOpts_t *o)
{
    int i = 1;
    int end_opts = 0;
    int rc = -1;

    o->message = NULL;
    o->peer_ids = NULL;
    o->to = NULL;
    o->commit = 0U;
    o->force = 0U;
    o->dry_run = 0U;
    o->abort = 0U;
    o->scan = 0U;
    o->peers = 0U;
    o->as_peer = 0U;
    o->merge = 0U;
    o->adopt = 0U;
    o->ours = 0U;
    o->theirs = 0U;
    o->one_way = 0U;
    o->from_copy = 0U;
    o->sign = 0U;
    o->dashdash = 0U;
    o->named = 0U;
    while ((i < argc) && (end_opts == 0) && (argv[i][0] == '-') &&
           (argv[i][1] != '\0')) {
        if (strcmp(argv[i], "--") == 0) {
            end_opts = 1;
            o->dashdash = 1U;
        } else if (((allowed & CMD_OPT_COMMIT) != 0U) &&
                   ((strcmp(argv[i], "-c") == 0) ||
                    (strcmp(argv[i], "--commit") == 0))) {
            o->commit = 1U;
        } else if (((allowed & CMD_OPT_COMMIT) != 0U) &&
                   (strcmp(argv[i], "-m") == 0)) {
            if ((i + 1) >= argc) {
                msg_error(MSG_ERR_OPT_VALUE, argv[i]);
                goto exit;
            }
            i++;
            o->message = argv[i];
            o->commit = 1U;
        } else if (((allowed & CMD_OPT_FORCE) != 0U) &&
                   ((strcmp(argv[i], "-f") == 0) ||
                    (strcmp(argv[i], "--force") == 0))) {
            o->force = 1U;
        } else if (((allowed & CMD_OPT_DRY_RUN) != 0U) &&
                   ((strcmp(argv[i], "-n") == 0) ||
                    (strcmp(argv[i], "--dry-run") == 0))) {
            o->dry_run = 1U;
        } else if (((allowed & CMD_OPT_ONE_WAY) != 0U) &&
                   (strcmp(argv[i], "--one-way") == 0)) {
            o->one_way = 1U;
        } else if (((allowed & CMD_OPT_ABORT) != 0U) &&
                   (strcmp(argv[i], "--abort") == 0)) {
            o->abort = 1U;
        } else if (((allowed & CMD_OPT_SCAN) != 0U) &&
                   (strcmp(argv[i], "--scan") == 0)) {
            o->scan = 1U;
        } else if (((allowed & CMD_OPT_PEERS) != 0U) &&
                   (strcmp(argv[i], "--peers") == 0)) {
            o->peers = 1U;
        } else if (((allowed & CMD_OPT_PEERS) != 0U) &&
                   (strcmp(argv[i], "--as-peer") == 0)) {
            /* interna: la passa update --peers al figlio in ogni peer */
            if ((i + 1) >= argc) {
                msg_error(MSG_ERR_OPT_VALUE, argv[i]);
                goto exit;
            }
            i++;
            o->peer_ids = argv[i];
            o->as_peer = 1U;
        } else if (((allowed & CMD_OPT_TO) != 0U) &&
                   (strcmp(argv[i], "--to") == 0)) {
            if ((i + 1) >= argc) {
                msg_error(MSG_ERR_OPT_VALUE, argv[i]);
                goto exit;
            }
            i++;
            o->to = argv[i];
        } else if (((allowed & CMD_OPT_MERGE) != 0U) &&
                   (strcmp(argv[i], "--merge") == 0)) {
            o->merge = 1U;
        } else if (((allowed & CMD_OPT_ADOPT) != 0U) &&
                   (strcmp(argv[i], "--adopt") == 0)) {
            o->adopt = 1U;
        } else if (((allowed & CMD_OPT_FROM_COPY) != 0U) &&
                   (strcmp(argv[i], "--from-copy") == 0)) {
            o->from_copy = 1U;
        } else if (((allowed & CMD_OPT_SIGN) != 0U) &&
                   (strcmp(argv[i], "--sign") == 0)) {
            o->sign = 1U;
        } else if (((allowed & CMD_OPT_CHOOSE) != 0U) &&
                   (strcmp(argv[i], "--ours") == 0)) {
            o->ours = 1U;
        } else if (((allowed & CMD_OPT_CHOOSE) != 0U) &&
                   (strcmp(argv[i], "--theirs") == 0)) {
            o->theirs = 1U;
        } else {
            msg_error(MSG_ERR_UNKNOWN_OPT, argv[i]);
            goto exit;
        }
        i++;
    }
    rc = i;

exit:
    if (rc < 0) {
        fputs(msg(usage), stderr);
    }
    return rc;
}

eGsErr_t cmd_complete(Repo_t *r, GitBatch_t *b, int may_discard)
{
    int had = repo_has_pending(r);
    eGsErr_t err = repo_complete_pending(r, b, may_discard);

    /* L'ultima attesa chiusa: il post-commit non serve piu' (D-100). */
    if (had && !repo_has_pending(r)) {
        (void)hooks_sync_post_commit(r);
    }
    return err;
}

int cmd_open(Repo_t *r, GitBatch_t *b)
{
    int rc = GS_EXIT_FATAL;
    eGsErr_t err = repo_open(r);

    if (err != GS_OK) {
        msg_fatal((err == GS_ERR_NOT_REPO)  ? MSG_ERR_NOT_REPO
                  : (err == GS_ERR_FORMAT) ? cmd_gitshared_unreadable(r)
                                           : MSG_ERR_PROC,
                  "git");
        repo_close(r);
    } else if (git_batch_open(b) != GS_OK) {
        msg_fatal(MSG_ERR_PROC, "git cat-file");
        repo_close(r);
    } else {
        rc = GS_EXIT_OK;
        if (cmd_complete(r, b, 1) != GS_OK) {
            msg_error(MSG_ERR_PENDING); /* si prosegue: lo stato lo mostra */
        }
        repo_check_self(r);
    }
    return rc;
}

/* "git config shared.<id>.<field> <value>" */
static eGsErr_t set_key(const char *id, const char *field, const char *value)
{
    const char *args[] = { "config", NULL, value, NULL };
    Str_t key = STR_INIT;
    eGsErr_t err;

    str_addf(&key, "shared.%s.%s", id, field);
    args[1] = str_cstr(&key);
    err = git_run(args, 0U, NULL);
    str_free(&key);
    return err;
}

eGsErr_t cmd_set_pending(const Repo_t *r, const char *id, const char *op,
                         const char *path, const char *src, int remote,
                         const char *commit)
{
    /* Una chiave sola, scritta in una volta (D-113): niente attese a
     * meta' (D-077) ne' campi rimasti da un'attesa interrotta (D-106). */
    Str_t value = STR_INIT;
    eGsErr_t err = GS_ERR_USAGE;

    if (shared_pending_value(&value, op, path, str_cstr(&r->branch), src,
                             remote, commit)) {
        err = set_key(id, "pending", str_cstr(&value));
    }
    str_free(&value);
    return err;
}

/* 1 se nella cartella .git c'e' un'operazione di git a meta' (merge,
 * rebase, cherry-pick, revert, am): un commit ci finirebbe dentro. */
int cmd_git_dir_busy(const char *git_dir)
{
    static const char *const marks[] = { "MERGE_HEAD", "CHERRY_PICK_HEAD",
                                         "REVERT_HEAD", "rebase-merge",
                                         "rebase-apply" };
    Str_t path = STR_INIT;
    FILE *f;
    size_t i;
    int busy = 0;

    for (i = 0U; (i < (sizeof marks / sizeof marks[0])) && (busy == 0); i++) {
        str_reset(&path);
        str_addf(&path, "%s/%s", git_dir, marks[i]);
        if (sys_is_dir(str_cstr(&path))) {
            busy = 1;
        } else {
            f = sys_fopen(str_cstr(&path), "rb");
            if (f != NULL) {
                busy = 1;
                (void)fclose(f);
            }
        }
    }
    str_free(&path);
    return busy;
}

int cmd_repo_busy(const Repo_t *r)
{
    return (r->git_dir.len > 0U) && cmd_git_dir_busy(str_cstr(&r->git_dir));
}

eGsErr_t cmd_set_birth_seen(const char *id, const Oid_t *birth)
{
    char hex[OID_HEX_SIZE];

    oid_to_hex(birth, hex);
    return set_key(id, "birth", hex);
}

eBirth_t cmd_birth(const SharedEntry_t *e, GitBatch_t *b, Oid_t *out)
{
    char hex[OID_HEX_SIZE];
    Str_t ref = STR_INIT;
    Oid_t t;
    Oid_t cb;
    Oid_t gb;
    eBirth_t res = BIRTH_LOCAL;

    out->len = 0U;
    gb.len = 0U;
    cb.len = 0U;
    if (e->id[0] == '\0') {
        return BIRTH_LOCAL;
    }
    if (shared_birth_is_zero(e->birth) ||
        !oid_from_hex(&gb, e->birth, strlen(e->birth))) {
        gb.len = 0U; /* zero o assente: non ancora nota */
    }
    if ((e->birth_seen[0] != '\0') &&
        oid_from_hex(&cb, e->birth_seen, strlen(e->birth_seen))) {
        /* ricordata: nessun processo */
    } else {
        cb.len = 0U;
        chain_ref(&ref, e->id);
        if ((git_batch_query(b, str_cstr(&ref), &t) == GIT_OBJ_COMMIT) &&
            chain_has_creator(b, &t)) {
            if (chain_birth(b, &t, &cb) != GS_OK) {
                res = BIRTH_BAD;
                goto exit;
            }
            /* la prima volta: si ricorda. Un errore costa solo il
             * calcolo la prossima volta. */
            oid_to_hex(&cb, hex);
            (void)set_key(e->id, "birth", hex);
        }
    }
    if ((gb.len > 0U) && (cb.len > 0U) && !oid_eq(&gb, &cb)) {
        *out = gb;
        res = BIRTH_MISMATCH;
    } else if (gb.len > 0U) {
        *out = gb;
        res = BIRTH_KNOWN;
    } else if (cb.len > 0U) {
        *out = cb;
        res = BIRTH_KNOWN;
    } else {
        /* solo locale */
    }

exit:
    str_free(&ref);
    return res;
}

/* ---- Sezione nuova di .gitshared --------------------------------------- */

/* Tentativi di rinomina del lock: su Windows un antivirus o un editor che
 * tiene aperto .gitshared la fa fallire per un momento (git per Windows
 * riprova allo stesso modo). */
#define GITSHARED_RENAME_TRIES 5U
#define GITSHARED_RENAME_WAIT_MS 50U

/* Tutto il file in out. 0 se non si apre (anche se non c'e'). */
static int gitshared_read(const char *path, Str_t *out)
{
    char buf[4096];
    FILE *f = sys_fopen(path, "rb");
    size_t got;
    int ok = 0;

    str_reset(out);
    if (f != NULL) {
        ok = 1;
        while ((got = fread(buf, 1U, sizeof buf, f)) > 0U) {
            str_addn(out, buf, got);
        }
        if (ferror(f)) {
            ok = 0;
        }
        (void)fclose(f);
    }
    return ok;
}

eMsgId_t cmd_gitshared_unreadable(const Repo_t *r)
{
    Str_t file = STR_INIT;
    Str_t text = STR_INIT;
    const char *p;
    eMsgId_t id = MSG_ERR_READ_GITSHARED;

    /* D-137: i marker di un merge in conflitto, a inizio riga */
    if (r->top.len > 0U) {
        str_addf(&file, "%s/.gitshared", str_cstr(&r->top));
        if (gitshared_read(str_cstr(&file), &text)) {
            for (p = str_cstr(&text); (p != NULL) && (id == MSG_ERR_READ_GITSHARED);) {
                if (strncmp(p, "<<<<<<< ", 8U) == 0) {
                    id = MSG_ERR_GITSHARED_CONFLICT;
                }
                p = strchr(p, '\n');
                p = (p != NULL) ? (p + 1) : NULL;
            }
        }
    }
    str_free(&text);
    str_free(&file);
    return id;
}

/* "<tab><chiave> = <valore>" come lo scrive git config (config.c,
 * write_pair): a capo e tab come \n e \t, '"' e '\' preceduti da '\'; tra
 * virgolette se comincia o finisce con uno spazio o contiene ';', '#' o un
 * ritorno carrello, che la lettura perderebbe. */
static void gitshared_pair(Str_t *out, const char *key, const char *value)
{
    size_t n = strlen(value);
    size_t i;
    int quote = (n > 0U) && ((value[0] == ' ') || (value[n - 1U] == ' '));

    for (i = 0U; i < n; i++) {
        if ((value[i] == ';') || (value[i] == '#') || (value[i] == '\r')) {
            quote = 1;
        }
    }
    str_addf(out, "\t%s = ", key);
    if (quote != 0) {
        str_addch(out, '"');
    }
    for (i = 0U; i < n; i++) {
        switch (value[i]) {
        case '\n':
            str_add(out, "\\n");
            break;
        case '\t':
            str_add(out, "\\t");
            break;
        case '"':
        case '\\':
            str_addch(out, '\\');
            str_addch(out, value[i]);
            break;
        default:
            str_addch(out, value[i]);
            break;
        }
    }
    if (quote != 0) {
        str_addch(out, '"');
    }
    str_addch(out, '\n');
}

/* "[shared "<nome>"]" come lo scrive git config (store_create_section):
 * '"' e '\' preceduti da '\'. */
static void gitshared_header_line(Str_t *out, const char *name)
{
    const char *c;

    str_add(out, "[shared \"");
    for (c = name; *c != '\0'; c++) {
        if ((*c == '"') || (*c == '\\')) {
            str_addch(out, '\\');
        }
        str_addch(out, *c);
    }
    str_add(out, "\"]\n");
}

/* Il testo nuovo nel lock gia' aperto (f), poi la rinomina sopra il file.
 * exists: il file c'era, se ne copiano i permessi. Un errore toglie il
 * lock, che e' nostro, e lascia il file com'era. */
static eGsErr_t gitshared_replace(const Str_t *file, const Str_t *lock, FILE *f,
                                  const Str_t *text, int exists)
{
    unsigned tries;
    int ok = (fwrite(text->buf, 1U, text->len, f) == text->len);

    ok = (fclose(f) == 0) && ok;
    if (ok && (exists != 0)) {
        ok = (sys_copy_mode(str_cstr(file), str_cstr(lock)) == 0);
    }
    if (ok) {
        ok = 0;
        for (tries = 0U; (tries < GITSHARED_RENAME_TRIES) && (ok == 0); tries++) {
            if (tries > 0U) {
                sys_sleep_ms(GITSHARED_RENAME_WAIT_MS);
            }
            ok = (sys_rename(str_cstr(lock), str_cstr(file)) == 0);
        }
    }
    if (!ok) {
        (void)sys_remove(str_cstr(lock));
    }
    return ok ? GS_OK : GS_ERR_SYS;
}

/*
 * La sezione nuova si scrive come git config, ma in un passo solo invece
 * di un processo per chiave (4 processi in set e link): il lock di git
 * (.gitshared.lock creato in esclusiva), il file com'era piu' la sezione,
 * la rinomina sopra .gitshared. O tutto o niente: un errore lascia il file
 * com'era. Il risultato e' byte per byte quello di git config (t0044):
 * a capo aggiunto se il file non finisce con uno, righe nuove con LF anche
 * in un file CRLF, intestazione in un file nuovo (C-18). Il file e' gia'
 * stato letto con git config all'apertura: uno non valido non arriva qui.
 */
eGsErr_t cmd_write_gitshared(const Repo_t *r, const char *name,
                             const char *id, const char *birth,
                             const char *path, const char *base)
{
    char zero[GS_OID_HEX_MAX + 1U];
    Str_t file = STR_INIT;
    Str_t lock = STR_INIT;
    Str_t text = STR_INIT;
    FILE *f;
    int exists;
    eGsErr_t err = GS_ERR_SYS;

    /* Un a capo nel nome non si scrive (git config: "invalid key"). */
    if (strchr(name, '\n') != NULL) {
        return GS_ERR_FORMAT;
    }
    str_addf(&file, "%s/.gitshared", str_cstr(&r->top));
    str_addf(&lock, "%s.lock", str_cstr(&file));
    f = sys_fopen_excl(str_cstr(&lock));
    if (f == NULL) {
        msg_error(MSG_ERR_GITSHARED_LOCKED);
        goto exit;
    }

    /* Letto sotto il lock: si aggiunge a quello che c'e' adesso. */
    exists = gitshared_read(str_cstr(&file), &text);
    if (exists == 0) {
        str_add(&text, gitshared_header);
    } else if ((text.len > 0U) && (text.buf[text.len - 1U] != '\n')) {
        str_addch(&text, '\n');
    } else {
        /* finisce gia' con un a capo, o e' vuoto */
    }
    gitshared_header_line(&text, name);
    /* D-130: la nascita; NULL o vuota = zero, non ancora nota */
    if ((birth == NULL) || (birth[0] == '\0')) {
        shared_null_birth(r, zero);
        birth = zero;
    }
    gitshared_pair(&text, "id", id);
    gitshared_pair(&text, "birth", birth);
    gitshared_pair(&text, "path", path);
    if (r->branch.len > 0U) {
        gitshared_pair(&text, "branch", str_cstr(&r->branch));
    }
    /* D-137: la base; NULL o vuota = zero, la prima versione */
    if ((base == NULL) || (base[0] == '\0')) {
        shared_null_birth(r, zero);
        base = zero;
    }
    gitshared_pair(&text, "base", base);

    err = gitshared_replace(&file, &lock, f, &text, exists);

exit:
    str_free(&text);
    str_free(&lock);
    str_free(&file);
    return err;
}

/* ---- Una chiave di .gitshared ------------------------------------------- */

/* Una riga del testo: [b, e) senza il fine riga (anche "\r\n"), *next =
 * inizio della riga dopo. */
static void gitshared_line(const Str_t *t, size_t at, size_t *b, size_t *e,
                           size_t *next)
{
    const char *nl = memchr(t->buf + at, '\n', t->len - at);

    *b = at;
    *next = (nl != NULL) ? ((size_t)(nl - t->buf) + 1U) : t->len;
    *e = (nl != NULL) ? (size_t)(nl - t->buf) : t->len;
    if ((*e > *b) && (t->buf[*e - 1U] == '\r')) {
        (*e)--;
    }
}

static size_t skip_ws(const char *s, size_t p, size_t e)
{
    while ((p < e) && ((s[p] == ' ') || (s[p] == '\t'))) {
        p++;
    }
    return p;
}

/*
 * Intestazione di sezione sulla riga [p, e) di s. 1 se e' "[shared "<nome>"]"
 * con il nome dato, 2 se e' un'altra sezione, 0 se non e' un'intestazione,
 * -1 se e' una forma che qui non si tratta (sottosezione con il punto,
 * altro testo dopo la parentesi): si lascia fare a git config.
 */
static int gitshared_header_is(const char *s, size_t p, size_t e,
                               const char *name)
{
    static const char section[] = "shared";
    Str_t sub = STR_INIT;
    size_t q;
    size_t qe;
    size_t k;
    int quoted = 0;
    int same = 0;
    int r = -1;

    p = skip_ws(s, p, e);
    if ((p == e) || (s[p] != '[')) {
        return 0;
    }
    q = ++p; /* il nome della sezione: [q, qe) */
    while ((p < e) && (isalnum((unsigned char)s[p]) || (s[p] == '-'))) {
        p++;
    }
    qe = p;
    if ((p < e) && (s[p] == '.')) {
        goto exit; /* [sezione.sotto], la forma vecchia */
    }
    p = skip_ws(s, p, e);
    if ((p < e) && (s[p] == '"')) {
        quoted = 1;
        for (p++; (p < e) && (s[p] != '"'); p++) {
            if (s[p] == '\\') {
                p++; /* \" e \\; ogni altro \x vale x, come in git */
                if (p == e) {
                    goto exit;
                }
            }
            str_addch(&sub, s[p]);
        }
        if (p == e) {
            goto exit;
        }
        p++;
    }
    if ((p == e) || (s[p] != ']')) {
        goto exit;
    }
    p = skip_ws(s, p + 1U, e);
    if ((p < e) && (s[p] != '#') && (s[p] != ';')) {
        goto exit; /* una chiave sulla stessa riga */
    }
    /* "shared" senza distinzione di maiuscole, come git; la sottosezione
     * invece le distingue */
    same = ((qe - q) == (sizeof section - 1U));
    for (k = 0U; (same != 0) && (k < (qe - q)); k++) {
        same = (tolower((unsigned char)s[q + k]) == section[k]);
    }
    r = ((same != 0) && (quoted != 0) && str_eq(&sub, name)) ? 1 : 2;

exit:
    str_free(&sub);
    return r;
}

/*
 * Chiave sulla riga [p, e) di s: 1 se e' una chiave (il nome, in minuscolo,
 * in key), 0 se la riga e' vuota o un commento, -1 se e' una forma che qui
 * non si tratta.
 */
static int gitshared_key_is(const char *s, size_t p, size_t e, Str_t *key)
{
    str_reset(key);
    p = skip_ws(s, p, e);
    if ((p == e) || (s[p] == '#') || (s[p] == ';')) {
        return 0;
    }
    if (!isalpha((unsigned char)s[p])) {
        return -1;
    }
    while ((p < e) && (isalnum((unsigned char)s[p]) || (s[p] == '-'))) {
        str_addch(key, (char)tolower((unsigned char)s[p]));
        p++;
    }
    p = skip_ws(s, p, e);
    return ((p == e) || (s[p] == '=') || (s[p] == '#') || (s[p] == ';')) ? 1 : -1;
}

/*
 * Imposta shared.<nome>.<chiave> = <valore> in .gitshared come "git config
 * -f .gitshared", in un passo e senza processi: sotto il lock di git, la
 * riga della chiave riscritta con la forma di git ("\t<chiave> = <valore>"),
 * oppure, se manca, aggiunta dopo l'ultima chiave della sezione, oppure, se
 * manca la sezione, la sezione nuova in fondo. Byte per byte come git config
 * (t0044). Le forme che qui non si leggono con sicurezza (righe continuate
 * con '\', una chiave sulla riga dell'intestazione, [shared.nome]) si
 * lasciano a git config, come prima. Due righe della stessa chiave: errore,
 * come git ("cannot overwrite multiple values").
 */
eGsErr_t cmd_gitshared_set(const Repo_t *r, const char *name, const char *key,
                           const char *value)
{
    return cmd_gitshared_set_top(str_cstr(&r->top), name, key, value);
}

eGsErr_t cmd_gitshared_set_top(const char *top, const char *name,
                               const char *key, const char *value)
{
    const char *args[] = { "config", "-f", NULL, NULL, NULL, NULL };
    Str_t file = STR_INIT;
    Str_t lock = STR_INIT;
    Str_t text = STR_INIT;
    Str_t out = STR_INIT;
    Str_t line = STR_INIT;
    Str_t k = STR_INIT;
    size_t at = 0U;
    size_t b;
    size_t e;
    size_t next;
    size_t insert_at = 0U;
    size_t key_b = 0U;
    size_t key_next = 0U;
    unsigned nkey = 0U;
    int in_section = 0;
    int found = 0;
    int h;
    int simple = 1;
    int exists;
    FILE *f;
    eGsErr_t err = GS_ERR_SYS;

    if (strchr(name, '\n') != NULL) {
        return GS_ERR_FORMAT; /* git config: "invalid key" */
    }
    str_addf(&file, "%s/.gitshared", top);
    str_addf(&lock, "%s.lock", str_cstr(&file));
    f = sys_fopen_excl(str_cstr(&lock));
    if (f == NULL) {
        msg_error(MSG_ERR_GITSHARED_LOCKED);
        goto exit;
    }
    exists = gitshared_read(str_cstr(&file), &text);

    while ((simple != 0) && (at < text.len)) {
        gitshared_line(&text, at, &b, &e, &next);
        if ((e > b) && (text.buf[e - 1U] == '\\')) {
            simple = 0; /* riga continuata */
        } else if ((h = gitshared_header_is(text.buf, b, e, name)) != 0) {
            simple = (h > 0);
            in_section = (h == 1);
            if (in_section != 0) {
                found = 1;
                insert_at = next;
            }
        } else if ((h = gitshared_key_is(text.buf, b, e, &k)) < 0) {
            simple = 0;
        } else if ((h == 1) && (in_section != 0)) {
            insert_at = next;
            if (str_eq(&k, key)) {
                nkey++;
                key_b = b;
                key_next = next;
            }
        } else {
            /* riga vuota, commento, chiave di un'altra sezione */
        }
        at = next;
    }

    if (simple == 0) {
        /* git config, come prima di D-137: il lock si toglie prima */
        (void)fclose(f);
        (void)sys_remove(str_cstr(&lock));
        str_reset(&k); /* conteneva l'ultima chiave letta */
        str_addf(&k, "shared.%s.%s", name, key);
        args[2] = str_cstr(&file);
        args[3] = str_cstr(&k);
        args[4] = value;
        err = git_run(args, 0U, NULL);
        goto exit;
    }
    if (nkey > 1U) {
        (void)fclose(f);
        (void)sys_remove(str_cstr(&lock));
        err = GS_ERR_FORMAT;
        goto exit;
    }

    gitshared_pair(&line, key, value);
    if (nkey == 1U) {
        /* la riga della chiave, fine riga compreso, sostituita */
        str_addn(&out, text.buf, key_b);
        str_add(&out, str_cstr(&line));
        str_addn(&out, text.buf + key_next, text.len - key_next);
    } else if (found != 0) {
        str_addn(&out, text.buf, insert_at);
        if ((insert_at > 0U) && (text.buf[insert_at - 1U] != '\n')) {
            str_addch(&out, '\n');
        }
        str_add(&out, str_cstr(&line));
        str_addn(&out, text.buf + insert_at, text.len - insert_at);
    } else {
        str_addn(&out, text.buf, text.len);
        if (exists == 0) {
            str_add(&out, gitshared_header);
        } else if ((text.len > 0U) && (text.buf[text.len - 1U] != '\n')) {
            str_addch(&out, '\n');
        } else {
            /* finisce gia' con un a capo, o e' vuoto */
        }
        gitshared_header_line(&out, name);
        str_add(&out, str_cstr(&line));
    }
    err = gitshared_replace(&file, &lock, f, &out, exists);

exit:
    str_free(&k);
    str_free(&line);
    str_free(&out);
    str_free(&text);
    str_free(&lock);
    str_free(&file);
    return err;
}

eGsErr_t cmd_drop_gitshared(const Repo_t *r, const char *name)
{
    const char *args[] = { "config", "-f", NULL, "--remove-section", NULL,
                           NULL };
    Repo_t left = REPO_INIT;
    Str_t file = STR_INIT;
    Str_t section = STR_INIT;
    eGsErr_t err;

    str_addf(&file, "%s/.gitshared", str_cstr(&r->top));
    str_addf(&section, "shared.%s", name);
    args[2] = str_cstr(&file);
    args[4] = str_cstr(&section);
    err = git_run(args, 0U, NULL);
    if (err == GS_OK) {
        err = repo_load_gitshared(&left, str_cstr(&file), 0, 0);
    }
    if ((err == GS_OK) && (left.n == 0U) && (sys_remove(str_cstr(&file)) != 0)) {
        err = GS_ERR_SYS;
    }
    if (err == GS_OK) {
        err = cmd_stage(r, ".gitshared");
    }
    repo_close(&left);
    str_free(&section);
    str_free(&file);
    return err;
}

/*
 * Un solo processo (ls-files), con i pathspec letterali: "*.h" non e' un
 * glob. Con -z il path arriva cosi' com'e': senza, git mette tra virgolette
 * e in ottale i path con caratteri non ASCII (core.quotePath, reportIdea
 * C-01).
 */
eGsErr_t cmd_resolve_tracked(const char *dir, const char *path, Str_t *full)
{
    const char *args[] = { "-C", ".", "--literal-pathspecs", "ls-files", "-s",
                           "-z", "--full-name", "--", NULL, NULL };
    Str_t out = STR_INIT;
    Str_t on_disk = STR_INIT;
    const char *line;
    const char *tab;
    size_t rec_len;
    int code = 0;
    eGsErr_t err = GS_ERR_USAGE;

    if (strchr(path, '\n') != NULL) {
        msg_error(MSG_ERR_PATH_NEWLINE);
        goto exit;
    }
    if (dir != NULL) {
        args[1] = dir;
        str_addf(&on_disk, "%s/%s", dir, path);
    } else {
        str_add(&on_disk, path);
    }
    if (sys_is_dir(str_cstr(&on_disk))) {
        msg_error(MSG_ERR_IS_DIR, path);
        goto exit;
    }
    args[8] = path;
    if (git_capture(args, 0U, &out, &code) != GS_OK) {
        msg_fatal(MSG_ERR_PROC, "git ls-files");
        err = GS_ERR_GIT;
        goto exit;
    }
    str_trim_eol(&out); /* come faceva git_run */
    if (code != 0) {
        /* C-14: git e' partito e ha rifiutato il path (fuori dalla repo) */
        msg_error(MSG_ERR_PATH_OUTSIDE, path);
        goto exit;
    }
    /* Record: "<modo> <oid> <stage>\t<path>\0"; piu' record = stage di
     * conflitto. str_cstr vede solo il primo record. */
    line = str_cstr(&out);
    rec_len = strlen(line);
    tab = strchr(line, '\t');
    if ((out.len == 0U) || (tab == NULL)) {
        msg_error(MSG_ERR_NOT_TRACKED, path);
    } else if (((rec_len + 1U) < out.len) || (tab[-1] != '0')) {
        msg_error(MSG_ERR_CONFLICT, path);
    } else if ((strncmp(line, "100644 ", 7U) != 0) &&
               (strncmp(line, "100755 ", 7U) != 0)) {
        msg_error(MSG_ERR_NOT_REGULAR, path);
    } else {
        str_add(full, tab + 1);
        err = GS_OK;
    }

exit:
    str_free(&on_disk);
    str_free(&out);
    return err;
}

int cmd_path_exists(const Repo_t *r, GitBatch_t *b, const char *path)
{
    Str_t full = STR_INIT;
    Str_t name = STR_INIT;
    Oid_t oid;
    FILE *f;
    int exists;

    str_addf(&full, "%s/%s", str_cstr(&r->top), path);
    str_addf(&name, ":%s", path); /* ":<path>" = voce dell'index */
    f = sys_fopen(str_cstr(&full), "rb");
    exists = (f != NULL) || sys_is_dir(str_cstr(&full)) ||
             (git_batch_query(b, str_cstr(&name), &oid) != GIT_OBJ_MISSING);
    if (f != NULL) {
        (void)fclose(f);
    }
    str_free(&name);
    str_free(&full);
    return exists;
}

eGsErr_t cmd_stage(const Repo_t *r, const char *path)
{
    const char *args[] = { "-C", NULL, "-c", "core.safecrlf=false",
                           "update-index", "--add", "--remove", "--", path,
                           NULL };

    /* core.safecrlf=false (D-140): .gitshared e' sempre in LF; con
     * core.autocrlf=true git avviserebbe a ogni scrittura, con
     * core.safecrlf=true fallirebbe. */
    args[1] = str_cstr(&r->top);
    return git_run(args, 0U, NULL);
}

eGsErr_t cmd_write_file(const Repo_t *r, const char *path, const Oid_t *blob)
{
    const char *a_index[] = { "-C", NULL, "update-index", "--add",
                              "--cacheinfo", NULL, NULL };
    const char *a_out[] = { "-C", NULL, "checkout-index", "-f", "--", path,
                            NULL };
    char hex[OID_HEX_SIZE];
    Str_t info = STR_INIT;
    eGsErr_t err;

    /* Modo sempre 100644 nella v0 (bit di esecuzione: A-15). */
    oid_to_hex(blob, hex);
    str_addf(&info, "100644,%s,%s", hex, path);
    a_index[1] = str_cstr(&r->top);
    a_index[5] = str_cstr(&info);
    err = git_run(a_index, 0U, NULL);
    if (err == GS_OK) {
        a_out[1] = str_cstr(&r->top);
        err = git_run(a_out, 0U, NULL);
    }
    str_free(&info);
    return err;
}

eGsErr_t cmd_worktree_changed(const Repo_t *r, Str_t *paths)
{
    /* Come cmd_worktree_differs. Senza elencare i path, che con molti file
     * non entrerebbero in una riga di comando di Windows. */
    const char *args[] = { "-C", NULL, "-c", "diff.autoRefreshIndex=true", "diff",
                           "--name-only", "-z", "--no-renames", "--no-ext-diff",
                           "--no-relative", "--ignore-submodules", "--", NULL };
    int code = 1;
    eGsErr_t err;

    args[1] = str_cstr(&r->top);
    str_reset(paths);
    err = git_capture(args, PROC_STDERR_NULL, paths, &code);
    return ((err == GS_OK) && (code != 0)) ? GS_ERR_GIT : err;
}

int cmd_pin_uncommitted(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b)
{
    char base[GS_OID_HEX_MAX + 1U];
    char pin[GS_OID_HEX_MAX + 1U];

    if (e->base_pin[0] == '\0') {
        return 0; /* il caso comune: nessun processo */
    }
    state_head_base(r, e, b, base, pin);
    return (strcmp(base, e->base) != 0) || (strcmp(pin, e->base_pin) != 0);
}

void cmd_pinned_base(const Oid_t *v, const Oid_t *tip, Str_t *out)
{
    char hex[OID_HEX_SIZE];

    oid_to_hex(v, hex);
    str_reset(out);
    str_add(out, hex);
    if (!oid_eq(v, tip)) {
        oid_to_hex(tip, hex);
        str_addf(out, " pinned %s", hex);
    }
}

eGsErr_t cmd_base_restore(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b)
{
    char base[GS_OID_HEX_MAX + 1U];
    char pin[GS_OID_HEX_MAX + 1U];
    Str_t value = STR_INIT;
    eGsErr_t err;

    state_head_base(r, e, b, base, pin);
    str_add(&value, base);
    if (pin[0] != '\0') {
        str_addf(&value, " pinned %s", pin);
    }
    err = cmd_gitshared_set(r, str_cstr(&e->name), "base", str_cstr(&value));
    str_free(&value);
    return err;
}

int cmd_worktree_differs(const Repo_t *r, const char *path)
{
    /* "git diff" senza revisioni confronta l'index con il working tree,
     * normalizzando i fine riga come fa git: 0 = uguali, 1 = diversi.
     * E' porcelain: con diff.autoRefreshIndex=false un file solo toccato
     * (stesso contenuto, data diversa) risulterebbe diverso, quindi la si
     * fissa a true (reportIdea B-32, D-094). diff.external e textconv non
     * contano con --quiet (provato). */
    const char *args[] = { "-C", NULL, "-c", "diff.autoRefreshIndex=true",
                           "--literal-pathspecs", "diff", "--quiet", "--",
                           path, NULL };
    Str_t out = STR_INIT;
    int code = 1;

    args[1] = str_cstr(&r->top);
    if (git_capture(args, PROC_STDERR_NULL, &out, &code) != GS_OK) {
        code = 1;
    }
    str_free(&out);
    return code != 0;
}

int cmd_has_local_changes(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b)
{
    return cmd_local_changes(r, e, b, cmd_worktree_differs(r, str_cstr(&e->path)));
}

int cmd_local_changes(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                      int differs)
{
    const char *path = str_cstr(&e->path);
    OidList_t chain = OIDLIST_INIT;
    Str_t name = STR_INIT;
    char tip_hex[OID_HEX_SIZE];
    Oid_t h;
    Oid_t i;
    Oid_t tip;
    int local = 1; /* nel dubbio, il lavoro dell'utente si protegge */
    size_t base = 0U;
    size_t k;
    int found = 0;
    eBaseProblem_t problem = BASE_OK;

    h.len = 0U;

    /* 1. Working tree diverso dall'index: modifica non in staging. */
    if (differs != 0) {
        goto exit;
    }
    /* 2. Index (stage 0; assente se in conflitto o tolto dall'index). */
    str_addf(&name, ":%s", path);
    if (git_batch_blob(b, str_cstr(&name), &i) == 0) {
        goto exit;
    }
    /* 3. Index uguale a HEAD: nessuna modifica. */
    str_reset(&name);
    str_addf(&name, "HEAD:%s", path);
    if ((git_batch_blob(b, str_cstr(&name), &h) != 0) && oid_eq(&i, &h)) {
        local = 0;
        goto exit;
    }
    /* La versione messa da update --to e non ancora committata (D-160): la
     * base scritta nel working tree e' la sua, e quella di HEAD no. */
    if (cmd_pin_uncommitted(r, e, b)) {
        str_reset(&name);
        str_addf(&name, "%s:content", e->base);
        if ((git_batch_blob(b, str_cstr(&name), &tip) != 0) && oid_eq(&tip, &i)) {
            local = 0;
            goto exit;
        }
    }
    /* 4. Index uguale a una versione della catena piu' recente della base:
     * e' un update applicato e non committato, non lavoro dell'utente
     * (D-076). Uguale alla base o a una versione piu' vecchia e' un revert
     * voluto, e si protegge (B-43). Senza base, come prima: basta che sia
     * una versione. */
    chain_ref(&name, e->id);
    if (git_batch_query(b, str_cstr(&name), &tip) != GIT_OBJ_COMMIT) {
        goto exit; /* catena assente: nel dubbio si protegge */
    }
    oid_to_hex(&tip, tip_hex);
    /* D-137: la base scritta in .gitshared (con H per la regola 4) */
    if ((state_base(r, e, b, tip_hex, &h, &chain, &base, &found, &problem,
                    NULL) == GS_OK) &&
        oidlist_has(&chain, &i)) {
        if ((problem == BASE_OK) && (found != 0)) {
            for (k = 0U; (k < base) && (local != 0); k++) {
                if (oid_eq(&chain.v[k], &i)) {
                    local = 0;
                }
            }
        } else {
            local = 0;
        }
    }

exit:
    oidlist_free(&chain);
    str_free(&name);
    return local;
}

eGsErr_t cmd_commit(const Repo_t *r, const char *message, const Str_t *paths)
{
    size_t n = str_zcount(paths);
    const char **args = xmalloc((n + 12U) * sizeof *args); /* 11 fissi, NULL */
    const char *p;
    size_t i = 0U;
    eGsErr_t err;

    /* --only: solo questi path, anche se in staging c'e' altro (B-25).
     * --literal-pathspecs: un nome con '*' o '?' non diventa un glob che
     * fa entrare altri file nel commit (C-06). core.safecrlf=false: i
     * path sono file scritti da git-shared, .gitshared in LF (D-140). */
    args[i++] = "-C";
    args[i++] = str_cstr(&r->top);
    args[i++] = "-c";
    args[i++] = "core.safecrlf=false";
    args[i++] = "--literal-pathspecs";
    args[i++] = "commit";
    args[i++] = "-q";
    args[i++] = "-m";
    args[i++] = message;
    args[i++] = "--only";
    args[i++] = "--";
    for (p = str_znext(paths, NULL); p != NULL; p = str_znext(paths, p)) {
        args[i++] = p;
    }
    args[i] = NULL;
    err = git_run(args, 0U, NULL);
    free((void *)args);
    return err;
}

int cmd_reopen(Repo_t *r, GitBatch_t *b)
{
    /* Da capo: il post-commit puo' aver gia' completato delle attese
     * durante il commit (D-100), e la repo letta prima non vale piu'. */
    git_batch_close(b);
    repo_close(r);
    return cmd_open(r, b);
}

/* Nuova versione: blob di HEAD, genitore T, creatore e sovrani di T
 * (D-103, D-111), ref condizionata a T. H e T sono quelli da cui e' stato
 * ricavato lo stato (reportIdea B-31). */
static eGsErr_t new_version(const SharedEntry_t *e, GitBatch_t *b,
                            const StateInfo_t *si, Oid_t *v_out)
{
    Str_t ref = STR_INIT;
    AuthBlobs_t auth;
    Oid_t head;
    Oid_t v;
    eGsErr_t err;

    /* D-137: il commit di origine e' HEAD, che contiene H. Senza HEAD
     * (non succede: H viene da HEAD) la versione nasce senza origine. */
    if (git_batch_query(b, "HEAD", &head) != GIT_OBJ_COMMIT) {
        head.len = 0U;
    }
    auth_blobs(b, &si->tip, &auth);
    err = chain_commit_from(b, e->id, &si->h, &si->tip, NULL, &auth,
                            str_cstr(&e->name), &head, &v);

    if (err == GS_OK) {
        /* Condizionata: se nel frattempo un peer ha cambiato T, non si
         * sovrascrive niente (REQ-NF-005, D-072). */
        chain_ref(&ref, e->id);
        err = git_update_ref(str_cstr(&ref), &v, &si->tip, "git shared: publish");
    }
    if (err == GS_OK) {
        vec_landed(b, e->id, &v);
        *v_out = v;
    }
    str_free(&ref);
    return err;
}

/*
 * Peer a cui manca la versione t (file allineato): chi ha gia' t come
 * ultima versione, o l'avviso di t (ricevera' da solo, D-099), non va
 * avvisato di nuovo. In todo gli altri, compresi quelli irraggiungibili
 * (l'avviso lo dice). Ritorna quanti hanno gia' t.
 */
static unsigned peers_missing(const SharedEntry_t *e, const Oid_t *t,
                              Str_t *todo)
{
    size_t n = str_zcount(&e->peers);
    Oid_t *tips = xmalloc(((n > 0U) ? n : 1U) * sizeof *tips);
    const char *p;
    size_t k;
    unsigned have = 0U;

    peers_tips(e->id, &e->peers, tips);
    for (k = 0U, p = str_znext(&e->peers, NULL); p != NULL;
         k++, p = str_znext(&e->peers, p)) {
        if (((tips[k].len > 0U) && oid_eq(&tips[k], t)) ||
            inbox_has(p, e->id, t)) {
            have++;
        } else {
            str_addz(todo, p);
        }
    }
    free(tips);
    return have;
}

int cmd_publish_entry(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                      const StateInfo_t *create, Oid_t *tip)
{
    PeerTally_t tally = { 0U, 0U, 0U };
    Str_t push = STR_INIT; /* peer con .git file: ripiego sul push */
    Str_t todo = STR_INIT; /* peer da avvisare */
    const char *label = str_cstr(&e->path);
    const char *p;
    unsigned npeers = (unsigned)str_zcount(&e->peers);
    unsigned have = 0U; /* peer che hanno gia' T */
    Oid_t t = *tip;
    AuthBlobs_t auth;
    int rc = GS_EXIT_OK;
    int failed = 0; /* la versione non e' nata: niente e' stato annunciato */

    if (create != NULL) {
        if (new_version(e, b, create, &t) != GS_OK) {
            msg_error(MSG_ERR_PUBLISH, label);
            rc = GS_EXIT_ERROR;
            failed = 1;
            goto exit;
        }
        *tip = t;
        printf(msg(MSG_PUB_CREATED), label);
        putchar('\n');
    }
    if (npeers == 0U) {
        /* Con un creatore le versioni vanno in remoto: niente da dire qui
         * (D-104). */
        auth_blobs(b, &t, &auth);
        if (auth.creator.len == 0U) {
            printf(msg(MSG_PUB_NO_PEERS), label);
            putchar('\n');
        }
        goto exit;
    }
    if (create == NULL) {
        /* Allineato: si avvisa solo chi non ha ancora T. Se ce l'hanno
         * tutti non c'e' niente da fare. */
        have = peers_missing(e, &t, &todo);
        if (have == npeers) {
            printf(msg(MSG_PUB_UP_TO_DATE), label);
            putchar('\n');
            goto exit;
        }
    } else {
        for (p = str_znext(&e->peers, NULL); p != NULL;
             p = str_znext(&e->peers, p)) {
            str_addz(&todo, p);
        }
    }
    /* In locale una notifica, non la catena (D-099): nessun processo. */
    inbox_notify(label, e->id, &todo, str_cstr(&r->top), &t, &tally, &push);
    if (push.len > 0U) {
        peers_push(label, e->id, &push, &tally);
    }
    if (have == 0U) {
        printf(msg(MSG_PUB_NOTIFIED), label, tally.ok, npeers);
    } else {
        printf(msg(MSG_PUB_NOTIFIED_SOME), label, tally.ok, npeers - have, have);
    }
    putchar('\n');
    if (tally.rejected > 0U) {
        rc = GS_EXIT_ERROR;
    }

exit:
    /* U-01: annunciata (un peer che non risponde lo dice l'avviso), o non
     * piu' T: il segno "da annunciare" ha finito */
    if ((failed == 0) && (e->to_announce[0] != '\0')) {
        receive_announced(e);
    }
    str_free(&todo);
    str_free(&push);
    return rc;
}

void cmd_auth_how(const SharedEntry_t *e, const Received_t *rv, size_t k, Str_t *how)
{
    str_reset(how);
    if (receive_pending_changes(rv) > 1U) {
        str_addf(how, "%s ", str_cstr(&rv->changes[k].authority));
    }
    str_add(how, str_cstr(&e->path));
}

/* "<oid breve>, <autore>, <data>" di una versione: chi l'ha creata
 * (D-111; chi l'ha spinta git non lo registra). */
static void version_info(const Oid_t *v, Str_t *out)
{
    const char *args[] = { "log", "-1", "--format=%h, %an, %as", NULL, NULL };
    char hex[OID_HEX_SIZE];
    Str_t raw = STR_INIT;

    oid_to_hex(v, hex);
    args[3] = hex;
    str_reset(out);
    if ((git_run(args, 0U, &raw) != GS_OK) || (raw.len == 0U)) {
        str_add(out, hex);
    } else {
        str_add_printable(out, str_cstr(&raw)); /* l'autore (S-07) */
    }
    str_free(&raw);
}

void cmd_auth_describe(const AuthChange_t *c, Str_t *from, Str_t *info)
{
    version_info(&c->version, info);
    str_reset(from);
    if (c->by_authority != 0U) {
        str_add(from, msg(MSG_AUTH_BY_AUTHORITY));
    } else if (c->from.len > 0U) {
        str_addf(from, msg(MSG_AUTH_BY_PEER), str_cstr(&c->from));
    } else {
        str_add(from, msg(MSG_AUTH_BY_UNKNOWN));
    }
    if (c->unsig != 0U) {
        str_add(from, msg(MSG_AUTH_UNSIGNED)); /* D-133 */
    }
}

void cmd_print_auth_changes(const SharedEntry_t *e, const Received_t *rv, int warn)
{
    const AuthChange_t *c;
    const char *tab;
    Str_t how = STR_INIT;
    Str_t info = STR_INIT;
    Str_t from = STR_INIT;
    size_t k;

    for (k = 0U; k < rv->nchanges; k++) {
        c = &rv->changes[k];
        if (c->rejected != 0U) {
            continue; /* gia' deciso */
        }
        cmd_auth_how(e, rv, k, &how);
        if (warn != 0) {
            msg_warning(MSG_WARN_AUTH_PENDING, str_cstr(&e->path),
                        str_cstr(&c->authority), str_cstr(&how));
            continue;
        }
        cmd_auth_describe(c, &from, &info);
        printf("    %-6s ", msg(MSG_STATUS_FIELD_AUTHORITY));
        printf(msg(MSG_AUTH_CHANGE), str_cstr(&c->authority), str_cstr(&from),
               str_cstr(&info));
        putchar('\n');
        tab = strchr(str_cstr(&c->key), '\t');
        if ((c->creator != 0U) && (tab != NULL)) {
            printf("    %-9s ", "");
            printf(msg(MSG_AUTH_NEW_CREATOR), tab + 1);
            putchar('\n');
        }
        printf("    %-9s ", "");
        printf(msg(MSG_AUTH_HOW), str_cstr(&how));
        putchar('\n');
    }
    str_free(&from);
    str_free(&info);
    str_free(&how);
}

void cmd_warn_suspended(const SharedEntry_t *e, BranchNames_t *bn)
{
    Str_t list = STR_INIT;

    msg_warning(MSG_WARN_SUSPENDED, str_cstr(&e->path));
    if (shared_branches_gone(bn, e, &list)) {
        msg_warning(MSG_WARN_BRANCHES_GONE, str_cstr(&e->path), str_cstr(&list),
                    str_cstr(&e->path));
    }
    str_free(&list);
}

/* 1 se i due caratteri sono uguali per il file system: separatori uguali,
 * e su Windows senza distinzione di maiuscole. */
static int path_char_eq(char a, char b)
{
    if (((a == '/') || (a == '\\')) && ((b == '/') || (b == '\\'))) {
        return 1;
    }
#ifdef _WIN32
    return tolower((unsigned char)a) == tolower((unsigned char)b);
#else
    return a == b;
#endif
}

/*
 * C-13: un path assoluto dentro la repo vale come il path relativo alla
 * radice, come per git (set lo passa a git). Fuori dalla repo: 0. *rest
 * punta al resto dopo la radice.
 */
static int abs_in_repo(const Repo_t *r, const char *user_path, const char **rest)
{
    const char *top = str_cstr(&r->top);
    size_t n = r->top.len;
    size_t k;

    while ((n > 1U) && ((top[n - 1U] == '/') || (top[n - 1U] == '\\'))) {
        n--;
    }
    for (k = 0U; k < n; k++) {
        if ((user_path[k] == '\0') || !path_char_eq(top[k], user_path[k])) {
            return 0;
        }
    }
    if ((user_path[n] != '\0') && (user_path[n] != '/') && (user_path[n] != '\\')) {
        return 0; /* /repo2 non e' dentro /repo */
    }
    *rest = user_path + n;
    return 1;
}

int cmd_repo_path(const Repo_t *r, const char *user_path, Str_t *out)
{
    const char *rest = NULL;
    Str_t real = STR_INIT;
    int ok;

    if (path_is_absolute(user_path)) {
        ok = abs_in_repo(r, user_path, &rest);
        /* La radice di git e' il path reale: un path che passa da un
         * collegamento (su macOS /var -> /private/var) si riprova con le
         * cartelle risolte. */
        if (!ok && (sys_abs_path(user_path, &real) == GS_OK)) {
            ok = abs_in_repo(r, str_cstr(&real), &rest);
        }
        ok = ok && path_join_norm("", rest, out);
    } else {
        ok = path_join_norm(str_cstr(&r->prefix), user_path, out);
    }
    str_free(&real); /* dopo path_join_norm: rest puo' puntare dentro real */
    /* REQ-NF-011: anche un path scritto dall'utente al piu' GS_PATH_MAX */
    return ok && (out->len <= GS_PATH_MAX);
}

int cmd_url_arg(const Repo_t *r, const char *arg, Str_t *url)
{
    Str_t cwd = STR_INIT;
    int ok;

    str_addf(&cwd, "%s/%s", str_cstr(&r->top), str_cstr(&r->prefix));
    ok = (remote_arg_url(str_cstr(&r->top), str_cstr(&cwd), arg, url) == GS_OK);
    if (!ok) {
        msg_error(MSG_ERR_CROWN_BAD_URL, arg);
    }
    str_free(&cwd);
    return ok;
}

int cmd_skip_entry(const char *path, eState_t st, int named)
{
    eMsgId_t id = MSG_SKIP_STATE;
    int rc = GS_EXIT_OK;

    if ((st == STATE_INCONSISTENT) && (named != 0)) {
        msg_error(MSG_ERR_INCONSISTENT, path);
        rc = GS_EXIT_ERROR;
    } else {
        if (st == STATE_INCONSISTENT) {
            id = MSG_SKIP_INCONSISTENT;
        } else if (st == STATE_UNLINKED) {
            id = MSG_SKIP_UNLINKED;
        } else {
            /* in attesa: basta il commit */
        }
        printf(msg(id), path, state_name(st));
        putchar('\n');
    }
    return rc;
}

int cmd_select(Repo_t *r, const char *user_path, unsigned char *sel)
{
    Str_t full = STR_INIT;
    const SharedEntry_t *named = NULL; /* la voce di user_path */
    const SharedEntry_t *e;
    size_t i;
    int ok = 1;

    if ((user_path != NULL) && cmd_repo_path(r, user_path, &full)) {
        named = repo_find_path(r, str_cstr(&full));
    }
    for (i = 0U; i < r->n; i++) {
        e = &r->v[i];
        sel[i] = (e->in_gitshared && e->valid && e->in_config &&
                  (e->pending == SHARED_PENDING_NONE) &&
                  ((user_path == NULL) || (e == named)))
                     ? 1U
                     : 0U;
    }
    /* Un file che non si puo' scegliere lo dice, con il motivo
     * (reportIdea B-37): errore se indicato, una riga se no. */
    e = named;
    if ((user_path != NULL) && ((e == NULL) || !e->valid)) {
        msg_error(MSG_ERR_NOT_SHARED_PATH, user_path);
        ok = 0;
    } else if ((e != NULL) && (e->pending != SHARED_PENDING_NONE)) {
        msg_error(MSG_ERR_PENDING_OP, str_cstr(&e->path));
        ok = 0;
    } else if ((e != NULL) && !e->in_config) {
        msg_error(MSG_ERR_NOT_LINKED, str_cstr(&e->path));
        ok = 0;
    } else if (user_path == NULL) {
        for (i = 0U; i < r->n; i++) {
            e = &r->v[i];
            if (e->in_gitshared && e->valid && (sel[i] == 0U)) {
                (void)cmd_skip_entry(str_cstr(&e->path),
                                     (e->pending != SHARED_PENDING_NONE)
                                         ? STATE_PENDING
                                         : STATE_UNLINKED,
                                     0);
            }
        }
    } else {
        /* scelto */
    }
    str_free(&full);
    return ok;
}

void cmd_fetch_creators(Repo_t *r, GitBatch_t *b, const unsigned char *sel,
                        unsigned char *res, Str_t *urls, unsigned char *sov)
{
    size_t n = r->n;
    uint8_t *got = xmalloc((n > 0U) ? n : 1U);
    size_t *idx = xmalloc(((n > 0U) ? n : 1U) * sizeof *idx);
    Str_t ref = STR_INIT;
    Str_t ids = STR_INIT;
    Oid_t t;
    size_t i;
    size_t j;
    size_t k;
    size_t m;
    int sovereign;

    for (i = 0U; i < n; i++) {
        res[i] = CMD_NO_CREATOR;
        str_reset(&urls[i]);
        sovereign = 0;
        if (sel[i] != 0U) {
            /* Catena assente: prima si ricostruisce, senza rete (B-51). */
            chain_ref(&ref, r->v[i].id);
            if (((git_batch_query(b, str_cstr(&ref), &t) != GIT_OBJ_COMMIT) &&
                 (receive_restore_chain(&r->v[i], b, &t) != GS_OK)) ||
                (auth_target(b, &t, &urls[i], &sovereign) != GS_OK)) {
                str_reset(&urls[i]);
                sovereign = 0;
            }
        }
        if (sov != NULL) {
            sov[i] = (unsigned char)sovereign;
        }
    }
    /* Un fetch per autorita': le voci con lo stesso URL, anche scritto in
     * un'altra forma (D-112, P-04), vanno insieme. */
    for (i = 0U; i < n; i++) {
        if ((sel[i] == 0U) || (urls[i].len == 0U) || (res[i] != CMD_NO_CREATOR)) {
            continue;
        }
        str_reset(&ids);
        m = 0U;
        for (j = i; j < n; j++) {
            if ((sel[j] != 0U) && (res[j] == CMD_NO_CREATOR) && (urls[j].len > 0U) &&
                remote_same(str_cstr(&urls[j]), str_cstr(&urls[i]))) {
                str_addz(&ids, r->v[j].id);
                idx[m++] = j;
            }
        }
        remote_fetch_seen(str_cstr(&urls[i]), &ids, got);
        for (k = 0U; k < m; k++) {
            res[idx[k]] = got[k];
            /* Vista adesso su questo URL (D-112): la data per status e il
             * confronto valgono solo per l'URL su cui e' stata vista. */
            if (got[k] == (uint8_t)REMOTE_GOT) {
                (void)remote_seen_write(r->v[idx[k]].id, str_cstr(&urls[i]),
                                        &r->v[idx[k]].seen_url,
                                        &r->v[idx[k]].seen_at);
            }
        }
    }
    str_free(&ids);
    str_free(&ref);
    free(idx);
    free(got);
}

/* shared.<id>.unsigned: la scrive (la versione che non vale e, se c'e',
 * l'ultima valida sotto) o la toglie (bad = NULL). */
static void set_unsigned(SharedEntry_t *e, const Oid_t *bad, const Oid_t *good)
{
    const char *args[] = { "config", "--unset-all", NULL, NULL };
    Str_t key = STR_INIT;

    e->unsigned_v[0] = '\0';
    e->unsigned_good[0] = '\0';
    if (bad != NULL) {
        oid_to_hex(bad, e->unsigned_v);
        str_add(&key, e->unsigned_v);
        if (good->len > 0U) {
            oid_to_hex(good, e->unsigned_good);
            str_addf(&key, " %s", e->unsigned_good);
        }
        (void)set_key(e->id, "unsigned", str_cstr(&key));
    } else {
        str_addf(&key, "shared.%s.unsigned", e->id);
        args[2] = str_cstr(&key);
        (void)git_run(args, PROC_STDERR_NULL, NULL);
    }
    str_free(&key);
}

/* La piu' vecchia versione di tip, fuori dalla storia di trusted, che non
 * vale per le firme; len = 0 se valgono tutte o il file non e' firmato. */
static void signed_bad(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                       const Oid_t *tip, const Oid_t *trusted, Oid_t *bad, Oid_t *good)
{
    Oid_t st;
    Oid_t sn;
    Oid_t birth;

    bad->len = 0U;
    good->len = 0U;
    st.len = 0U;
    if ((trusted != NULL) && (trusted->len > 0U)) {
        if (oid_eq(trusted, tip)) {
            return;
        }
        signers_blob(b, trusted, &st);
    }
    signers_blob(b, tip, &sn);
    if ((st.len == 0U) && (sn.len == 0U)) {
        return; /* un file senza firme: nessun processo */
    }
    receive_family_birth(e, b, trusted, &birth);
    (void)signers_verify(b, str_cstr(&r->git_dir), tip, trusted, &birth, st.len > 0U,
                         bad, good);
}

int cmd_signed_ok(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                  const Oid_t *tip, const Oid_t *trusted)
{
    Oid_t bad;
    Oid_t good;

    signed_bad(r, e, b, tip, trusted, &bad, &good);
    return bad.len == 0U;
}

void cmd_verify_fetched(Repo_t *r, GitBatch_t *b, const unsigned char *res,
                        const Str_t *urls)
{
    char hex[OID_HEX_SIZE];
    Str_t ref = STR_INIT;
    SharedEntry_t *e;
    Oid_t t;
    Oid_t n;
    Oid_t bad;
    Oid_t good;
    size_t i;

    for (i = 0U; i < r->n; i++) {
        if (res[i] != (unsigned char)REMOTE_GOT) {
            continue;
        }
        e = &r->v[i];
        chain_ref(&ref, e->id);
        if (git_batch_query(b, str_cstr(&ref), &t) != GIT_OBJ_COMMIT) {
            t.len = 0U;
        }
        remote_seen_ref(&ref, e->id);
        if (git_batch_query(b, str_cstr(&ref), &n) != GIT_OBJ_COMMIT) {
            continue;
        }
        signed_bad(r, e, b, &n, &t, &bad, &good);
        if (bad.len > 0U) {
            set_unsigned(e, &bad, &good);
            oid_to_hex(&bad, hex);
            hex[10] = '\0';
            msg_warning(MSG_WARN_UNSIGNED, str_cstr(&e->path), hex, str_cstr(&urls[i]));
        } else if (e->unsigned_v[0] != '\0') {
            set_unsigned(e, NULL, NULL);
        } else {
            /* tutto firmato, o un file senza firme */
        }
    }
    str_free(&ref);
}

/* Domanda [y/N] della ratifica: 1 = si'. */
static int ratify_ask(const char *label, const Signer_t *s)
{
    char line[16];
    Str_t key = STR_INIT;
    int yes;

    signers_key_short(str_cstr(&s->key), &key);
    printf(msg(MSG_RATIFY_ASK), label,
           (s->url.len > 0U) ? str_cstr(&s->url) : "-", str_cstr(&key));
    (void)fflush(stdout);
    yes = (fgets(line, sizeof line, stdin) != NULL) &&
          ((line[0] == 'y') || (line[0] == 'Y'));
    str_free(&key);
    return yes;
}

int cmd_ratify_pending(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                       Oid_t *tip)
{
    const char *label = str_cstr(&e->path);
    const char *own = signers_own_key();
    char hex[OID_HEX_SIZE];
    Auth_t a = AUTH_INIT;
    Heirs_t h = HEIRS_INIT;
    Signers_t s = SIGNERS_INIT;
    AuthBlobs_t ab;
    Str_t ref = STR_INIT;
    const Signer_t *me;
    Oid_t blob;
    Oid_t v;
    size_t k;
    size_t pending = 0U;
    int changed = 0;
    int rc = GS_EXIT_OK;

    if ((own == NULL) || (heirs_of(b, tip, &a, &ab, &h) != GS_OK) ||
        (ab.signers.len == 0U) || (signers_read(b, &ab.signers, &s) != GS_OK)) {
        goto exit;
    }
    me = signers_find(&s, own);
    for (k = 0U; k < s.n; k++) {
        pending += (s.v[k].ratified == 0U) ? 1U : 0U;
    }
    if ((me == NULL) || (me->ratified == 0U) || (pending == 0U)) {
        goto exit;
    }
    if (!sys_stdin_is_tty()) {
        msg_warning(MSG_WARN_HEIR_PENDING, label, (unsigned)pending, label);
        goto exit;
    }
    k = 0U;
    while (k < s.n) {
        if (s.v[k].ratified != 0U) {
            k++;
        } else if (ratify_ask(label, &s.v[k])) {
            s.v[k].ratified = 1U;
            changed = 1;
            k++;
        } else {
            if (s.v[k].url.len > 0U) {
                (void)heirs_drop(&h, str_cstr(&s.v[k].url));
            }
            signers_drop(&s, k);
            changed = 1;
        }
    }
    if (changed == 0) {
        goto exit;
    }
    oid_to_hex(tip, hex);
    str_addf(&ref, "%s:content", hex);
    if (!git_batch_blob(b, str_cstr(&ref), &blob) ||
        (signers_write(&s, &ab.signers) != GS_OK) ||
        (heirs_write(&h, &ab.heirs) != GS_OK) ||
        (chain_commit(b, e->id, &blob, tip, NULL, &ab, str_cstr(&e->name), &v) != GS_OK)) {
        msg_error(MSG_ERR_PUBLISH, label);
        rc = GS_EXIT_ERROR;
        goto exit;
    }
    chain_ref(&ref, e->id);
    if (git_update_ref(str_cstr(&ref), &v, tip, "git shared: signers") != GS_OK) {
        msg_error(MSG_ERR_CHAIN, str_cstr(&e->name));
        rc = GS_EXIT_ERROR;
        goto exit;
    }
    vec_landed(b, e->id, &v);
    *tip = v;
    printf(msg(MSG_SIGNERS_CHANGED), label);
    putchar('\n');
    rc = cmd_publish_entry(r, e, b, NULL, &v); /* i peer locali */

exit:
    str_free(&ref);
    signers_free(&s);
    heirs_free(&h);
    auth_free(&a);
    return rc;
}

/* Autore dichiarato della versione che fonda l'asse (user.name di chi l'ha
 * creata: senza firme non e' verificato). out vuoto se non si legge. */
void cmd_axis_author(GitBatch_t *b, const Oid_t *axis, Str_t *out)
{
    Str_t body = STR_INIT;
    Str_t name = STR_INIT;
    const char *p;
    const char *end;

    str_reset(out);
    if (git_batch_read(b, axis, &body) == GIT_OBJ_COMMIT) {
        /* intestazione del commit: righe "chiave valore" fino alla riga
         * vuota; "author <nome> <<email>> <data> <fuso>" */
        p = str_cstr(&body);
        while ((*p != '\0') && (*p != '\n') && (strncmp(p, "author ", 7U) != 0)) {
            p = strchr(p, '\n');
            p = (p != NULL) ? (p + 1) : "";
        }
        if (strncmp(p, "author ", 7U) == 0) {
            p += 7;
            end = strstr(p, " <");
            if ((end != NULL) && (memchr(p, '\n', (size_t)(end - p)) == NULL)) {
                str_addn(&name, p, (size_t)(end - p));
                str_add_printable(out, str_cstr(&name));
            }
        }
    }
    str_free(&name);
    str_free(&body);
}

void cmd_axis_label(GitBatch_t *b, const Oid_t *axis, Str_t *out)
{
    char hex[OID_HEX_SIZE];
    Str_t author = STR_INIT;

    oid_to_hex(axis, hex);
    hex[10] = '\0'; /* abbreviato, come nei messaggi */
    cmd_axis_author(b, axis, &author);
    str_reset(out);
    if (author.len > 0U) {
        str_addf(out, "%s (%s)", str_cstr(&author), hex);
    } else {
        str_add(out, hex);
    }
    str_free(&author);
}

void cmd_porc(int eol, const char *type, const char *key, const char *fmt, ...)
{
    va_list ap;

    printf("%s %s", type, ((key != NULL) && (key[0] != '\0')) ? key : "-");
    if (fmt != NULL) {
        putchar(' ');
        va_start(ap, fmt);
        (void)vprintf(fmt, ap);
        va_end(ap);
    }
    putchar(eol);
}

const char *cmd_local_date(unsigned long at, char *buf, size_t size)
{
    time_t tt = (time_t)at;
    const struct tm *tm = localtime(&tt);

    if ((tm == NULL) || (strftime(buf, size, "%Y-%m-%d %H:%M", tm) == 0U)) {
        (void)snprintf(buf, size, "%lu", at);
    }
    return buf;
}

/* ---- il file e la base di un comando che guarda la catena (log, compare) */

/* Nome breve di una versione: le cifre da cui si parte, come git. */
#define ABBREV_MIN 7U
/* Il nome piu' corto che git accetta per un oggetto. */
#define NAME_MIN   4U

void cmd_short_name(GitBatch_t *b, const Oid_t *v, char out[OID_HEX_SIZE])
{
    char hex[OID_HEX_SIZE];
    Oid_t got;
    size_t len;
    size_t n;
    int done = 0;

    oid_to_hex(v, hex);
    len = strlen(hex);
    for (n = ABBREV_MIN; (done == 0) && (n < len); n++) {
        eGitObj_t t;

        (void)memcpy(out, hex, n);
        out[n] = '\0';
        t = git_batch_query(b, out, &got);
        if (t == GIT_OBJ_ERROR) {
            n = len; /* dialogo interrotto: il nome intero */
        } else if ((t != GIT_OBJ_MISSING) && oid_eq(&got, v)) {
            done = 1;
        } else {
            /* ambiguo: una cifra in piu' */
        }
    }
    if (done == 0) {
        (void)strcpy(out, hex);
    }
}

int cmd_version_named(GitBatch_t *b, const char *file, const char *name,
                      const Oid_t *tip, const Oid_t *auth_tip,
                      const Oid_t *base, Oid_t *out)
{
    Str_t q = STR_INIT;
    size_t len = strlen(name);
    eMsgId_t id = MSG_COUNT; /* l'errore */

    out->len = 0U;
    if (strcmp(name, "latest") == 0) {
        *out = *tip;
    } else if (strcmp(name, "authority") == 0) {
        *out = *auth_tip;
        id = (auth_tip->len > 0U) ? MSG_COUNT : MSG_ERR_COMPARE_NO_AUTHORITY;
    } else if (strcmp(name, "base") == 0) {
        *out = *base;
        id = (base->len > 0U) ? MSG_COUNT : MSG_ERR_COMPARE_NO_BASE;
    } else {
        id = MSG_ERR_COMPARE_NOT_VERSION;
        if ((len >= NAME_MIN) && (len <= GS_OID_HEX_MAX) &&
            (strspn(name, "0123456789abcdefABCDEF") == len)) {
            str_addf(&q, "%s^{commit}", name);
            if (git_batch_query(b, str_cstr(&q), out) == GIT_OBJ_COMMIT) {
                id = MSG_COUNT;
            }
        }
    }
    if (id == MSG_ERR_COMPARE_NOT_VERSION) {
        msg_error(id, name, file);
    } else if (id != MSG_COUNT) {
        msg_error(id, file);
    } else {
        /* trovata */
    }
    str_free(&q);
    return id == MSG_COUNT;
}

SharedEntry_t *cmd_find_file(Repo_t *r, const char *arg)
{
    Str_t full = STR_INIT;
    SharedEntry_t *e = NULL;

    if (cmd_repo_path(r, arg, &full)) {
        e = repo_find_path(r, str_cstr(&full));
    }
    if (e == NULL) {
        e = repo_find_id(r, arg);
    }
    str_free(&full);
    return e;
}

const SharedEntry_t *cmd_pick_file(Repo_t *r, const char *arg, const char *cmd)
{
    SharedEntry_t *e = NULL;
    size_t i;
    size_t n = 0U;

    if (arg != NULL) {
        e = cmd_find_file(r, arg);
        if ((e == NULL) || (e->in_gitshared && !e->valid)) {
            msg_error(MSG_ERR_NOT_SHARED_PATH, arg);
            e = NULL;
        }
    } else {
        for (i = 0U; i < r->n; i++) {
            if (r->v[i].in_config && (r->v[i].id[0] != '\0')) {
                e = &r->v[i];
                n++;
            }
        }
        if (n == 0U) {
            msg_error(MSG_ERR_LOG_NONE);
        } else if (n > 1U) {
            msg_error(MSG_ERR_LOG_WHICH, cmd);
            e = NULL;
        } else {
            /* l'unico */
        }
    }
    if ((e != NULL) && !e->in_config) {
        msg_error(MSG_ERR_NOT_LINKED, e->in_gitshared ? str_cstr(&e->path) : arg);
        e = NULL;
    }
    return e;
}

eGsErr_t cmd_branch_base(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                         Oid_t *base, int *changed)
{
    OidList_t blobs = OIDLIST_INIT;
    OidList_t commits = OIDLIST_INIT;
    Str_t name = STR_INIT;
    char tip_hex[OID_HEX_SIZE];
    Oid_t h;
    Oid_t tip;
    size_t at = 0U;
    int found = 0;
    eBaseProblem_t problem = BASE_OK;
    eGsErr_t err = GS_OK;

    base->len = 0U;
    *changed = 0;
    if (!e->in_gitshared || !e->valid) {
        goto exit;
    }
    str_addf(&name, "HEAD:%s", str_cstr(&e->path));
    if (git_batch_blob(b, str_cstr(&name), &h) == 0) {
        goto exit; /* file non in HEAD: nessuna base */
    }
    chain_ref(&name, e->id);
    err = chain_versions_ref(b, str_cstr(&name), &blobs, &commits);
    if ((err == GS_OK) && (blobs.n > 0U) &&
        (git_batch_query(b, str_cstr(&name), &tip) == GIT_OBJ_COMMIT)) {
        /* D-137: la base scritta in .gitshared; stesso ordine di commits */
        oid_to_hex(&tip, tip_hex);
        err = state_base(r, e, b, tip_hex, &h, &blobs, &at, &found, &problem,
                         NULL);
        found = found && (problem == BASE_OK) && (at < commits.n);
    }
    if ((err == GS_OK) && (found != 0)) {
        *base = commits.v[at];
        *changed = !oid_eq(&h, &blobs.v[at]);
    }

exit:
    oidlist_free(&blobs);
    oidlist_free(&commits);
    str_free(&name);
    return err;
}

/*
 * peers.c - operazioni verso le altre repo.
 */
#include "peers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfgtext.h"
#include "git.h"
#include "mem.h"
#include "msg.h"
#include "sys.h"

typedef struct {
    Proc_t p;
    unsigned started : 1U;
} Job_t;

static void git_dir_arg(Str_t *arg, const char *repo)
{
    str_reset(arg);
    str_addf(arg, "--git-dir=%s/.git", repo);
}

eGsErr_t peers_of(const char *repo, const char *id, Str_t *out)
{
    const char *args[] = { NULL, "config", "--get-all", NULL, NULL };
    Str_t dir = STR_INIT;
    Str_t key = STR_INIT;
    Str_t lines = STR_INIT;
    char *line;
    char *nl;
    int code = 0;
    eGsErr_t err;

    git_dir_arg(&dir, repo);
    str_addf(&key, "shared.%s.peer", id);
    args[0] = str_cstr(&dir);
    args[3] = str_cstr(&key);
    err = git_capture(args, PROC_STDERR_NULL | PROC_CLEAN_ENV, &lines, &code);
    if ((err == GS_OK) && (code == 0)) {
        line = lines.buf;
        while ((line != NULL) && (*line != '\0')) {
            nl = strchr(line, '\n');
            if (nl != NULL) {
                *nl = '\0';
            }
            str_addz(out, line);
            line = (nl != NULL) ? (nl + 1) : NULL;
        }
    } else if ((err == GS_OK) && (code != 1)) { /* 1 = nessun peer */
        err = GS_ERR_GIT;
    } else {
        /* errore di avvio gia' in err, oppure nessun peer */
    }
    str_free(&lines);
    str_free(&key);
    str_free(&dir);
    return err;
}

/*
 * Un fetch o un push verso il peer e' fallito (C-14): se la repo c'e', il
 * motivo e' un altro (non ha il file, la ref e' bloccata): `exists` lo
 * dice; altrimenti "not reachable".
 */
static void peer_failed(const char *label, const char *peer, eMsgId_t exists)
{
    msg_warning(peers_repo_exists(peer) ? exists : MSG_WARN_PEER_UNREACHABLE, label,
                peer);
}

void peers_incoming_ref(Str_t *ref, const char *id, unsigned k)
{
    str_reset(ref);
    str_addf(ref, "refs/shared-incoming/%s/%u", id, k);
}

void peers_tmp_ref(Str_t *ref, const char *id)
{
    static char tag[9] = "";
    static const char digits[] = "0123456789abcdef";
    uint8_t raw[4] = { 0U, 0U, 0U, 0U };
    size_t k;

    if (tag[0] == '\0') {
        (void)sys_random(raw, sizeof raw); /* se fallisce: tutti zero */
        for (k = 0U; k < sizeof raw; k++) {
            tag[2U * k] = digits[raw[k] >> 4U];
            tag[(2U * k) + 1U] = digits[raw[k] & 0x0FU];
        }
        tag[8] = '\0';
    }
    str_reset(ref);
    str_addf(ref, "refs/shared-incoming/%s/t%s", id, tag);
}

void peers_push(const char *label, const char *id, const Str_t *peers,
                PeerTally_t *t)
{
    /* --no-verify: il push di refs/shared/<id> non e' un push dell'utente;
     * il suo pre-push (test, lint, lfs) non deve girare ne' bloccarlo
     * (reportIdea C-20). */
    const char *args[] = { "push", "--porcelain", "--no-verify", NULL, NULL,
                           NULL };
    size_t n = str_zcount(peers);
    Job_t *jobs = xmalloc(((n > 0U) ? n : 1U) * sizeof *jobs);
    Str_t spec = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    const char *o;
    size_t k;
    int code;
    int rejected;

    str_addf(&spec, "refs/shared/%s:refs/shared/%s", id, id);
    args[4] = str_cstr(&spec);
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        args[3] = peer;
        jobs[k].started = (git_start(&jobs[k].p, args, PROC_STDERR_NULL) == GS_OK);
    }
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        code = -1;
        if (jobs[k].started && (proc_collect(&jobs[k].p, &out, &code) != GS_OK)) {
            code = -1;
        }
        /* --porcelain: una riga per ref, "!" in testa se rifiutata. */
        o = str_cstr(&out);
        rejected = (code == 1) &&
                   ((strncmp(o, "!\t", 2U) == 0) || (strstr(o, "\n!\t") != NULL));
        if (code == 0) {
            t->ok++;
        } else if (rejected) {
            t->rejected++;
            msg_error(MSG_ERR_PEER_REJECTED, label, peer);
        } else {
            t->unreachable++;
            peer_failed(label, peer, MSG_WARN_PEER_NOT_UPDATED);
        }
        str_reset(&out);
    }
    str_free(&out);
    str_free(&spec);
    free(jobs);
}

void peers_fetch(const char *label, const char *id, const Str_t *peers,
                 uint8_t *ok, PeerTally_t *t)
{
    /* Fetch paralleli nella stessa repo: niente FETCH_HEAD condiviso e
     * niente gc automatico a meta' (git >= 2.29). */
    const char *args[] = { "fetch", "-q", "--no-tags", "--no-write-fetch-head",
                           "--no-auto-gc", NULL, NULL, NULL };
    size_t n = str_zcount(peers);
    Job_t *jobs = xmalloc(((n > 0U) ? n : 1U) * sizeof *jobs);
    Str_t spec = STR_INIT;
    Str_t ref = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;
    int code;

    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        peers_incoming_ref(&ref, id, (unsigned)k);
        str_reset(&spec);
        str_addf(&spec, "+refs/shared/%s:%s", id, str_cstr(&ref));
        args[5] = peer;
        args[6] = str_cstr(&spec);
        jobs[k].started = (git_start(&jobs[k].p, args, PROC_STDERR_NULL) == GS_OK);
    }
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        code = -1;
        if (jobs[k].started && (proc_collect(&jobs[k].p, &out, &code) != GS_OK)) {
            code = -1;
        }
        ok[k] = (code == 0) ? 1U : 0U;
        if (code == 0) {
            t->ok++;
        } else {
            t->unreachable++;
            peer_failed(label, peer, MSG_WARN_PEER_NO_CHAIN);
        }
    }
    str_free(&out);
    str_free(&ref);
    str_free(&spec);
    free(jobs);
}

int peers_repo_exists(const char *repo)
{
    Str_t path = STR_INIT;
    FILE *f;
    int found;

    str_addf(&path, "%s/.git", repo);
    found = sys_is_dir(str_cstr(&path));
    if (!found) {
        f = sys_fopen(str_cstr(&path), "rb");
        found = (f != NULL);
        if (f != NULL) {
            (void)fclose(f);
        }
    }
    str_free(&path);
    return found;
}

void peers_check(const char *id, const Str_t *peers, uint8_t *state)
{
    /* config --local --get-regexp sulla sezione: 0 = c'e', 1 = non c'e'.
     * Senza --local, con --git-dir verso una cartella che non esiste git
     * legge solo la configurazione globale e risponde 1 (provato con git
     * 2.43): un peer cancellato sembrerebbe "uscito". */
    const char *args[] = { NULL, "config", "--local", "--get-regexp", NULL,
                           NULL };
    size_t n = str_zcount(peers);
    Job_t *jobs = xmalloc(((n > 0U) ? n : 1U) * sizeof *jobs);
    Str_t regex = STR_INIT;
    Str_t dir = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;
    int code;

    str_addf(&regex, "^shared\\.%s\\.", id);
    args[4] = str_cstr(&regex);
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        git_dir_arg(&dir, peer);
        args[0] = str_cstr(&dir);
        jobs[k].started = (git_start(&jobs[k].p, args,
                                     PROC_STDERR_NULL | PROC_CLEAN_ENV) == GS_OK);
    }
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        code = -1;
        if (jobs[k].started && (proc_collect(&jobs[k].p, &out, &code) != GS_OK)) {
            code = -1;
        }
        if (code == 0) {
            state[k] = (uint8_t)PEER_MEMBER;
        } else if ((code == 1) && peers_repo_exists(peer)) {
            state[k] = (uint8_t)PEER_LEFT;
        } else if (!peers_repo_exists(peer)) {
            state[k] = (uint8_t)PEER_GONE;
        } else {
            state[k] = (uint8_t)PEER_UNREACHABLE;
        }
    }
    str_free(&out);
    str_free(&dir);
    str_free(&regex);
    free(jobs);
}

/* peers_tips con i processi di git: il ripiego della lettura diretta. */
static void peers_tips_git(const char *id, const Str_t *peers, Oid_t *tips)
{
    const char *args[] = { NULL, "rev-parse", "-q", "--verify", NULL, NULL };
    size_t n = str_zcount(peers);
    Job_t *jobs = xmalloc(((n > 0U) ? n : 1U) * sizeof *jobs);
    Str_t ref = STR_INIT;
    Str_t dir = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;
    int code;

    str_addf(&ref, "refs/shared/%s^{commit}", id);
    args[4] = str_cstr(&ref);
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        git_dir_arg(&dir, peer);
        args[0] = str_cstr(&dir);
        jobs[k].started = (git_start(&jobs[k].p, args,
                                     PROC_STDERR_NULL | PROC_CLEAN_ENV) == GS_OK);
    }
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        code = -1;
        tips[k].len = 0U;
        if (jobs[k].started && (proc_collect(&jobs[k].p, &out, &code) == GS_OK) &&
            (code == 0)) {
            str_trim_eol(&out);
            if (!oid_from_hex(&tips[k], out.buf, out.len)) {
                tips[k].len = 0U;
            }
        }
    }
    str_free(&out);
    str_free(&dir);
    str_free(&ref);
    free(jobs);
}

/* ---- Lettura diretta dei file del peer (D-139) -------------------------- */

/* Tutto il file in out. 0 se non si apre. */
static int read_whole(const char *path, Str_t *out)
{
    char buf[4096];
    FILE *f = sys_fopen(path, "rb");
    size_t got;
    int ok = 0;

    str_reset(out);
    if (f != NULL) {
        while ((got = fread(buf, 1U, sizeof buf, f)) > 0U) {
            str_addn(out, buf, got);
        }
        ok = !ferror(f);
        (void)fclose(f);
    }
    return ok;
}

typedef struct {
    const char *id;
    int member; /* sezione [shared "<id>"] con almeno una chiave */
    int unsafe; /* ref non in file (extensions.refStorage) */
} PeerCfgRead_t;

static void peer_cfg_fn(void *ctx, const char *sect, const char *sub,
                        const char *key, const char *val)
{
    PeerCfgRead_t *c = ctx;

    if ((strcmp(sect, "shared") == 0) && (sub != NULL) && (strcmp(sub, c->id) == 0)) {
        c->member = 1;
    } else if ((strcmp(sect, "extensions") == 0) && (sub == NULL) &&
               (strcmp(key, "refstorage") == 0) &&
               ((val == NULL) || (strcmp(val, "files") != 0))) {
        c->unsafe = 1;
    } else {
        /* altre chiavi */
    }
}

/*
 * Il peer si legge senza git: <peer>/.git e' una cartella (non il file di
 * un worktree), le ref sono file (non reftable) e la configurazione si
 * legge con sicurezza. Come "git config --local", gli include non si
 * seguono. 1 con *member e gd = la cartella .git; 0 se serve git.
 */
static int peer_plain(const char *peer, const char *id, Str_t *gd, int *member)
{
    PeerCfgRead_t c = { NULL, 0, 0 };
    Str_t path = STR_INIT;
    Str_t text = STR_INIT;
    int ok = 0;

    str_reset(gd);
    str_addf(gd, "%s/.git", peer);
    str_addf(&path, "%s/reftable", str_cstr(gd));
    if (sys_is_dir(str_cstr(gd)) && !sys_is_dir(str_cstr(&path))) {
        str_reset(&path);
        str_addf(&path, "%s/config", str_cstr(gd));
        c.id = id;
        ok = read_whole(str_cstr(&path), &text) &&
             ((text.len == 0U) || (memchr(text.buf, '\0', text.len) == NULL)) &&
             cfg_text_parse(&text, peer_cfg_fn, &c) && (c.unsafe == 0);
        *member = c.member;
    }
    str_free(&text);
    str_free(&path);
    return ok;
}

/* oid da un testo esadecimale di 40 o 64 cifre. */
static int hex_oid(Oid_t *oid, const char *p, size_t len)
{
    return ((len == 40U) || (len == 64U)) && oid_from_hex(oid, p, len);
}

/*
 * refs/shared/<id> del peer, da file: prima il file sciolto, poi
 * packed-refs, come git. 1 trovata, 0 non c'e', -1 non si capisce (una ref
 * simbolica, un valore malformato): serve git.
 */
static int peer_ref(const Str_t *gd, const char *id, Oid_t *oid)
{
    Str_t path = STR_INIT;
    Str_t text = STR_INIT;
    Str_t ref = STR_INIT;
    const char *line;
    const char *nl;
    const char *sp;
    size_t len;
    int rc = 0;

    str_addf(&ref, "refs/shared/%s", id);
    str_addf(&path, "%s/%s", str_cstr(gd), str_cstr(&ref));
    if (read_whole(str_cstr(&path), &text)) {
        str_trim_eol(&text);
        rc = hex_oid(oid, text.buf, text.len) ? 1 : -1;
        goto exit;
    }
    str_reset(&path);
    str_addf(&path, "%s/packed-refs", str_cstr(gd));
    if (!read_whole(str_cstr(&path), &text)) {
        goto exit; /* nessun packed-refs: la ref non c'e' */
    }
    for (line = str_cstr(&text); (line != NULL) && (*line != '\0') && (rc == 0);
         line = (nl != NULL) ? (nl + 1) : NULL) {
        nl = strchr(line, '\n');
        len = (nl != NULL) ? (size_t)(nl - line) : strlen(line);
        if ((len > 0U) && (line[len - 1U] == '\r')) {
            len--;
        }
        sp = memchr(line, ' ', len);
        if ((line[0] == '#') || (line[0] == '^') || (sp == NULL)) {
            continue; /* intestazione, oggetto puntato da un tag */
        }
        if ((((size_t)(line + len - (sp + 1))) == ref.len) &&
            (strncmp(sp + 1, str_cstr(&ref), ref.len) == 0)) {
            rc = hex_oid(oid, line, (size_t)(sp - line)) ? 1 : -1;
        }
    }

exit:
    str_free(&ref);
    str_free(&text);
    str_free(&path);
    return rc;
}

void peers_tips(const char *id, const Str_t *peers, Oid_t *tips)
{
    size_t n = str_zcount(peers);
    uint8_t *viagit = xmalloc((n > 0U) ? n : 1U);
    Oid_t *git_tips = xmalloc(((n > 0U) ? n : 1U) * sizeof *git_tips);
    Str_t gd = STR_INIT;
    Str_t rest = STR_INIT;
    const char *peer;
    size_t k;
    size_t j;
    int member = 0;
    int rc;

    /* D-139: i file del peer letti in C; i peer che non si leggono con
     * sicurezza (worktree, reftable, ref strane) con git, tutti insieme. */
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        tips[k].len = 0U;
        rc = peer_plain(peer, id, &gd, &member) ? peer_ref(&gd, id, &tips[k]) : -1;
        viagit[k] = (uint8_t)(rc < 0);
        if (rc <= 0) {
            tips[k].len = 0U;
        }
        if (viagit[k] != 0U) {
            str_addz(&rest, peer);
        }
    }
    if (rest.len > 0U) {
        peers_tips_git(id, &rest, git_tips);
        for (k = 0U, j = 0U; k < n; k++) {
            if (viagit[k] != 0U) {
                tips[k] = git_tips[j++];
            }
        }
    }
    str_free(&rest);
    str_free(&gd);
    free(git_tips);
    free(viagit);
}

void peers_tips_read(const char *id, const Str_t *peers, Oid_t *tips)
{
    Str_t gd = STR_INIT;
    const char *peer;
    size_t k;
    int member = 0;

    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        tips[k].len = 0U;
        if (!peer_plain(peer, id, &gd, &member) || (peer_ref(&gd, id, &tips[k]) != 1)) {
            tips[k].len = 0U;
        }
    }
    str_free(&gd);
}

void peers_check_read(const char *id, const Str_t *peers, uint8_t *state)
{
    size_t n = str_zcount(peers);
    uint8_t *viagit = xmalloc((n > 0U) ? n : 1U);
    uint8_t *git_state = xmalloc((n > 0U) ? n : 1U);
    Str_t gd = STR_INIT;
    Str_t rest = STR_INIT;
    const char *peer;
    size_t k;
    size_t j;
    int member = 0;

    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        viagit[k] = 0U;
        if (!peers_repo_exists(peer)) {
            state[k] = (uint8_t)PEER_GONE;
        } else if (peer_plain(peer, id, &gd, &member)) {
            state[k] = (uint8_t)((member != 0) ? PEER_MEMBER : PEER_LEFT);
        } else {
            viagit[k] = 1U;
            str_addz(&rest, peer);
        }
    }
    if (rest.len > 0U) {
        peers_check(id, &rest, git_state);
        for (k = 0U, j = 0U; k < n; k++) {
            if (viagit[k] != 0U) {
                state[k] = git_state[j++];
            }
        }
    }
    str_free(&rest);
    str_free(&gd);
    free(git_state);
    free(viagit);
}

void peers_value_regex(Str_t *out, const char *a, const char *b)
{
    const char *const vals[] = { a, b };
    const char *c;
    size_t i;

    str_reset(out);
    str_add(out, "^(");
    for (i = 0U; i < 2U; i++) {
        if (i > 0U) {
            str_addch(out, '|');
        }
        for (c = vals[i]; *c != '\0'; c++) {
            if (strchr(".[]()*+?{}|^$\\", *c) != NULL) {
                str_addch(out, '\\');
            }
            str_addch(out, *c);
        }
    }
    str_add(out, ")$");
}

void peers_replace(const char *label, const char *id, const Str_t *peers,
                   const char *old, const char *new_path, PeerTally_t *t)
{
    /* --replace-all con un'espressione su old|new: un solo processo per
     * peer, nessun doppione anche se relocate si ripete. */
    const char *args[] = { NULL, "config", "--replace-all", NULL, new_path,
                           NULL, NULL };
    size_t n = str_zcount(peers);
    Job_t *jobs = xmalloc(((n > 0U) ? n : 1U) * sizeof *jobs);
    Str_t key = STR_INIT;
    Str_t regex = STR_INIT;
    Str_t dir = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;
    int code;

    str_addf(&key, "shared.%s.peer", id);
    peers_value_regex(&regex, old, new_path);
    args[3] = str_cstr(&key);
    args[5] = str_cstr(&regex);
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        git_dir_arg(&dir, peer);
        args[0] = str_cstr(&dir);
        jobs[k].started = (git_start(&jobs[k].p, args,
                                     PROC_STDERR_NULL | PROC_CLEAN_ENV) == GS_OK);
    }
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        code = -1;
        if (jobs[k].started && (proc_collect(&jobs[k].p, &out, &code) != GS_OK)) {
            code = -1;
        }
        if (code == 0) {
            t->ok++;
        } else {
            t->unreachable++;
            msg_warning(MSG_WARN_PEER_UNREACHABLE, label, peer);
        }
    }
    str_free(&out);
    str_free(&dir);
    str_free(&regex);
    str_free(&key);
    free(jobs);
}

void peers_forget(const char *label, const char *id, const Str_t *peers,
                  const char *self, PeerTally_t *t)
{
    /* --fixed-value --unset-all: toglie solo la riga uguale a self. */
    const char *args[] = { NULL, "config", "--fixed-value", "--unset-all",
                           NULL, self, NULL };
    size_t n = str_zcount(peers);
    Job_t *jobs = xmalloc(((n > 0U) ? n : 1U) * sizeof *jobs);
    Str_t key = STR_INIT;
    Str_t dir = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;
    int code;

    str_addf(&key, "shared.%s.peer", id);
    args[4] = str_cstr(&key);
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        git_dir_arg(&dir, peer);
        args[0] = str_cstr(&dir);
        jobs[k].started = (git_start(&jobs[k].p, args,
                                     PROC_STDERR_NULL | PROC_CLEAN_ENV) == GS_OK);
    }
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        code = -1;
        if (jobs[k].started && (proc_collect(&jobs[k].p, &out, &code) != GS_OK)) {
            code = -1;
        }
        if ((code == 0) || (code == 5)) { /* 5 = non c'era */
            t->ok++;
        } else {
            t->unreachable++;
            msg_warning(MSG_WARN_PEER_UNREACHABLE, label, peer);
        }
    }
    str_free(&out);
    str_free(&dir);
    str_free(&key);
    free(jobs);
}

void peers_announce(const char *label, const char *id, const Str_t *peers,
                    const char *self, PeerTally_t *t)
{
    /* --replace-all --fixed-value: sostituisce la riga uguale a self o la
     * aggiunge se manca. Un processo per peer, nessun duplicato. */
    const char *args[] = { NULL, "config", "--replace-all", "--fixed-value",
                           NULL, self, self, NULL };
    size_t n = str_zcount(peers);
    Job_t *jobs = xmalloc(((n > 0U) ? n : 1U) * sizeof *jobs);
    Str_t key = STR_INIT;
    Str_t dir = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;
    int code;

    str_addf(&key, "shared.%s.peer", id);
    args[4] = str_cstr(&key);
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        git_dir_arg(&dir, peer);
        args[0] = str_cstr(&dir);
        jobs[k].started = (git_start(&jobs[k].p, args,
                                     PROC_STDERR_NULL | PROC_CLEAN_ENV) == GS_OK);
    }
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        code = -1;
        if (jobs[k].started && (proc_collect(&jobs[k].p, &out, &code) != GS_OK)) {
            code = -1;
        }
        if (code == 0) {
            t->ok++;
        } else {
            t->unreachable++;
            msg_warning(MSG_WARN_PEER_UNREACHABLE, label, peer);
        }
    }
    str_free(&out);
    str_free(&dir);
    str_free(&key);
    free(jobs);
}

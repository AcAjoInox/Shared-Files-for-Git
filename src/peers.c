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

/* Un git per peer: partono tutti insieme, poi si raccolgono in ordine. */
typedef struct {
    Proc_t p;
    unsigned started : 1U;
} Job_t;

static Job_t *jobs_new(const Str_t *peers)
{
    size_t n = str_zcount(peers);

    return xmalloc(((n > 0U) ? n : 1U) * sizeof(Job_t));
}

static void job_start(Job_t *j, const char *const args[], unsigned flags)
{
    j->started = (git_start(&j->p, args, flags) == GS_OK);
}

/* Attende il job: lo stdout in out e il codice di uscita, -1 se non e'
 * partito o non si raccoglie. */
static int job_wait(Job_t *j, Str_t *out)
{
    int code = -1;

    str_reset(out);
    if (j->started && (proc_collect(&j->p, out, &code) != GS_OK)) {
        code = -1;
    }
    return code;
}

/* Con only == NULL si lavora su tutti i peer, altrimenti solo su quelli
 * con only[k] != 0. */
static int wanted(const uint8_t *only, size_t k)
{
    return (only == NULL) || (only[k] != 0U);
}

/*
 * "git --git-dir=<peer>/.git args[1..]" in ogni peer voluto, tutti insieme:
 * args[0] e' il posto di --git-dir. I job si raccolgono con job_wait e si
 * liberano con free.
 */
static Job_t *peer_jobs_start(const Str_t *peers, const uint8_t *only,
                              const char *args[])
{
    Job_t *jobs = jobs_new(peers);
    Str_t dir = STR_INIT;
    const char *peer;
    size_t k;

    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        jobs[k].started = 0U;
        if (wanted(only, k)) {
            str_reset(&dir);
            str_addf(&dir, "--git-dir=%s/.git", peer);
            args[0] = str_cstr(&dir);
            job_start(&jobs[k], args, PROC_STDERR_NULL | PROC_CLEAN_ENV);
        }
    }
    args[0] = NULL;
    str_free(&dir);
    return jobs;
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

    str_addf(&dir, "--git-dir=%s/.git", repo);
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
 * dice; altrimenti la repo non c'e' piu'.
 */
static void peer_failed(const char *label, const char *peer, eMsgId_t exists)
{
    msg_warning(peers_repo_exists(peer) ? exists : MSG_WARN_PEER_GONE, label, peer);
}

void peers_warn_unreachable(const char *label, const char *peer)
{
    peer_failed(label, peer, MSG_WARN_PEER_UNREACHABLE);
}

void peers_incoming_ref(Str_t *ref, const char *id, unsigned k)
{
    str_reset(ref);
    str_addf(ref, "refs/shared-incoming/%s/%u", id, k);
}

void peers_tmp_ref(Str_t *ref, const char *id)
{
    static char tag[9] = "";
    uint8_t raw[4] = { 0U, 0U, 0U, 0U };

    if (tag[0] == '\0') {
        (void)sys_random(raw, sizeof raw); /* se fallisce: tutti zero */
        (void)snprintf(tag, sizeof tag, "%02x%02x%02x%02x", (unsigned)raw[0],
                       (unsigned)raw[1], (unsigned)raw[2], (unsigned)raw[3]);
    }
    str_reset(ref);
    str_addf(ref, "refs/shared-incoming/%s/t%s", id, tag);
}

/* push --porcelain: una riga per ref, "!" in testa se rifiutata. */
static int push_rejected(const char *out)
{
    return ((out[0] == '!') && (out[1] == '\t')) || (strstr(out, "\n!\t") != NULL);
}

void peers_push(const char *label, const char *id, const Str_t *peers,
                PeerTally_t *t)
{
    /* --no-verify: il push di refs/shared/<id> non e' un push dell'utente;
     * il suo pre-push (test, lint, lfs) non deve girare ne' bloccarlo
     * (reportIdea C-20). */
    const char *args[] = { "push", "--porcelain", "--no-verify", NULL, NULL,
                           NULL };
    Job_t *jobs = jobs_new(peers);
    Str_t spec = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;
    int code;

    str_addf(&spec, "refs/shared/%s:refs/shared/%s", id, id);
    args[4] = str_cstr(&spec);
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        args[3] = peer;
        job_start(&jobs[k], args, PROC_STDERR_NULL);
    }
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        code = job_wait(&jobs[k], &out);
        if (code == 0) {
            t->ok++;
        } else if ((code == 1) && push_rejected(str_cstr(&out))) {
            t->rejected++;
            msg_error(MSG_ERR_PEER_REJECTED, label, peer);
        } else {
            t->unreachable++;
            peer_failed(label, peer, MSG_WARN_PEER_NOT_UPDATED);
        }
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
    Job_t *jobs = jobs_new(peers);
    Str_t spec = STR_INIT;
    Str_t ref = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;

    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        peers_incoming_ref(&ref, id, (unsigned)k);
        str_reset(&spec);
        str_addf(&spec, "+refs/shared/%s:%s", id, str_cstr(&ref));
        args[5] = peer;
        args[6] = str_cstr(&spec);
        job_start(&jobs[k], args, PROC_STDERR_NULL);
    }
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        ok[k] = (job_wait(&jobs[k], &out) == 0) ? 1U : 0U;
        if (ok[k] != 0U) {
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

/* peers_check con git, sui peer voluti (wanted). */
static void check_git(const char *id, const Str_t *peers, const uint8_t *only,
                      uint8_t *state)
{
    /* config --local --get-regexp sulla sezione: 0 = c'e', 1 = non c'e'.
     * Senza --local, con --git-dir verso una cartella che non esiste git
     * legge solo la configurazione globale e risponde 1 (provato con git
     * 2.43): un peer cancellato sembrerebbe "uscito". */
    const char *args[] = { NULL, "config", "--local", "--get-regexp", NULL,
                           NULL };
    Job_t *jobs;
    Str_t regex = STR_INIT;
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;
    int code;

    str_addf(&regex, "^shared\\.%s\\.", id);
    args[4] = str_cstr(&regex);
    jobs = peer_jobs_start(peers, only, args);
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        if (wanted(only, k)) {
            code = job_wait(&jobs[k], &out);
            if (code == 0) {
                state[k] = (uint8_t)PEER_MEMBER;
            } else if (!peers_repo_exists(peer)) {
                state[k] = (uint8_t)PEER_GONE;
            } else {
                state[k] = (uint8_t)((code == 1) ? PEER_LEFT : PEER_UNREACHABLE);
            }
        }
    }
    str_free(&out);
    str_free(&regex);
    free(jobs);
}

void peers_check(const char *id, const Str_t *peers, uint8_t *state)
{
    check_git(id, peers, NULL, state);
}

/* peers_tips con i processi di git, sui peer voluti (wanted): il ripiego
 * della lettura diretta. */
static void tips_git(const char *id, const Str_t *peers, const uint8_t *only,
                     Oid_t *tips)
{
    const char *args[] = { NULL, "rev-parse", "-q", "--verify", NULL, NULL };
    Job_t *jobs;
    Str_t ref = STR_INIT;
    Str_t out = STR_INIT;
    size_t n = str_zcount(peers);
    size_t k;
    int ok;

    str_addf(&ref, "refs/shared/%s^{commit}", id);
    args[4] = str_cstr(&ref);
    jobs = peer_jobs_start(peers, only, args);
    for (k = 0U; k < n; k++) {
        if (wanted(only, k)) {
            ok = (job_wait(&jobs[k], &out) == 0);
            str_trim_eol(&out);
            if (!ok || !oid_from_hex(&tips[k], str_cstr(&out), out.len)) {
                tips[k].len = 0U;
            }
        }
    }
    str_free(&out);
    str_free(&ref);
    free(jobs);
}

/* ---- Lettura diretta dei file del peer (D-139) -------------------------- */

int peers_file_read(const char *path, Str_t *out)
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
        ok = peers_file_read(str_cstr(&path), &text) &&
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

/* Cerca ref nel testo di packed-refs ("<oid> <ref>" per riga): 1 trovata,
 * 0 non c'e', -1 valore malformato. */
static int packed_ref_find(const char *text, const char *ref, Oid_t *oid)
{
    const size_t rlen = strlen(ref);
    const char *line;
    const char *nl;
    const char *sp;
    size_t len;
    int rc = 0;

    for (line = text; (line != NULL) && (*line != '\0') && (rc == 0);
         line = (nl != NULL) ? (nl + 1) : NULL) {
        nl = strchr(line, '\n');
        len = (nl != NULL) ? (size_t)(nl - line) : strlen(line);
        if ((len > 0U) && (line[len - 1U] == '\r')) {
            len--;
        }
        sp = memchr(line, ' ', len);
        /* "#": intestazione; "^": oggetto puntato da un tag */
        if ((line[0] != '#') && (line[0] != '^') && (sp != NULL) &&
            (((size_t)((line + len) - (sp + 1))) == rlen) &&
            (strncmp(sp + 1, ref, rlen) == 0)) {
            rc = hex_oid(oid, line, (size_t)(sp - line)) ? 1 : -1;
        }
    }
    return rc;
}

int peers_ref_read(const char *git_dir, const char *ref, Oid_t *oid)
{
    Str_t path = STR_INIT;
    Str_t text = STR_INIT;
    int rc = 0;

    str_addf(&path, "%s/%s", git_dir, ref);
    if (peers_file_read(str_cstr(&path), &text)) {
        str_trim_eol(&text);
        rc = hex_oid(oid, str_cstr(&text), text.len) ? 1 : -1;
    } else {
        str_reset(&path);
        str_addf(&path, "%s/packed-refs", git_dir);
        if (peers_file_read(str_cstr(&path), &text)) {
            rc = packed_ref_find(str_cstr(&text), ref, oid);
        }
    }
    str_free(&text);
    str_free(&path);
    return rc;
}

/*
 * Le ultime versioni lette dai file dei peer (D-139): tips[k].len = 0 se
 * la ref non c'e' o non si legge. viagit, se non NULL: viagit[k] = 1 per i
 * peer che non si leggono con sicurezza (worktree, reftable, ref strane).
 */
static void tips_files(const char *id, const Str_t *peers, Oid_t *tips,
                       uint8_t *viagit)
{
    Str_t gd = STR_INIT;
    Str_t ref = STR_INIT;
    const char *peer;
    size_t k;
    int member = 0;
    int rc;

    str_addf(&ref, "refs/shared/%s", id);
    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        rc = peer_plain(peer, id, &gd, &member)
                 ? peers_ref_read(str_cstr(&gd), str_cstr(&ref), &tips[k])
                 : -1;
        if (rc != 1) {
            tips[k].len = 0U;
        }
        if (viagit != NULL) {
            viagit[k] = (rc < 0) ? 1U : 0U;
        }
    }
    str_free(&ref);
    str_free(&gd);
}

void peers_tips(const char *id, const Str_t *peers, Oid_t *tips)
{
    size_t n = str_zcount(peers);
    uint8_t *viagit = xmalloc((n > 0U) ? n : 1U);

    tips_files(id, peers, tips, viagit);
    tips_git(id, peers, viagit, tips); /* tutti insieme, solo quelli segnati */
    free(viagit);
}

void peers_tips_read(const char *id, const Str_t *peers, Oid_t *tips)
{
    tips_files(id, peers, tips, NULL);
}

void peers_check_read(const char *id, const Str_t *peers, uint8_t *state)
{
    size_t n = str_zcount(peers);
    uint8_t *viagit = xmalloc((n > 0U) ? n : 1U);
    Str_t gd = STR_INIT;
    const char *peer;
    size_t k;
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
        }
    }
    check_git(id, peers, viagit, state); /* tutti insieme, solo quelli segnati */
    str_free(&gd);
    free(viagit);
}

/* Aggiunge s con i caratteri speciali delle ERE preceduti da "\". */
static void regex_quote(Str_t *out, const char *s)
{
    const char *c;

    for (c = s; *c != '\0'; c++) {
        if (strchr(".[]()*+?{}|^$\\", *c) != NULL) {
            str_addch(out, '\\');
        }
        str_addch(out, *c);
    }
}

void peers_value_regex(Str_t *out, const char *a, const char *b)
{
    str_reset(out);
    str_add(out, "^(");
    regex_quote(out, a);
    str_addch(out, '|');
    regex_quote(out, b);
    str_add(out, ")$");
}

/*
 * Una scrittura di "git config" in ogni peer, tutti insieme: args come per
 * peer_jobs_start. also_ok: un altro codice di uscita che vale riuscito
 * (0 = nessuno).
 */
static void peers_config(const char *label, const Str_t *peers,
                         const char *args[], int also_ok, PeerTally_t *t)
{
    Job_t *jobs = peer_jobs_start(peers, NULL, args);
    Str_t out = STR_INIT;
    const char *peer;
    size_t k;
    int code;

    for (k = 0U, peer = str_znext(peers, NULL); peer != NULL;
         k++, peer = str_znext(peers, peer)) {
        code = job_wait(&jobs[k], &out);
        if ((code == 0) || ((also_ok != 0) && (code == also_ok))) {
            t->ok++;
        } else {
            t->unreachable++;
            msg_warning(MSG_WARN_PEER_UNREACHABLE, label, peer);
        }
    }
    str_free(&out);
    free(jobs);
}

void peers_replace(const char *label, const char *id, const Str_t *peers,
                   const char *old, const char *new_path, PeerTally_t *t)
{
    /* --replace-all con un'espressione su old|new: un solo processo per
     * peer, nessun doppione anche se relocate si ripete. */
    const char *args[] = { NULL, "config", "--replace-all", NULL, new_path,
                           NULL, NULL };
    Str_t key = STR_INIT;
    Str_t regex = STR_INIT;

    str_addf(&key, "shared.%s.peer", id);
    peers_value_regex(&regex, old, new_path);
    args[3] = str_cstr(&key);
    args[5] = str_cstr(&regex);
    peers_config(label, peers, args, 0, t);
    str_free(&regex);
    str_free(&key);
}

void peers_forget(const char *label, const char *id, const Str_t *peers,
                  const char *self, PeerTally_t *t)
{
    /* --fixed-value --unset-all: toglie solo la riga uguale a self. */
    const char *args[] = { NULL, "config", "--fixed-value", "--unset-all",
                           NULL, self, NULL };
    Str_t key = STR_INIT;

    str_addf(&key, "shared.%s.peer", id);
    args[4] = str_cstr(&key);
    peers_config(label, peers, args, 5, t); /* 5 = non c'era */
    str_free(&key);
}

void peers_announce(const char *label, const char *id, const Str_t *peers,
                    const char *self, PeerTally_t *t)
{
    /* --replace-all --fixed-value: sostituisce la riga uguale a self o la
     * aggiunge se manca. Un processo per peer, nessun duplicato. */
    const char *args[] = { NULL, "config", "--replace-all", "--fixed-value",
                           NULL, self, self, NULL };
    Str_t key = STR_INIT;

    str_addf(&key, "shared.%s.peer", id);
    args[4] = str_cstr(&key);
    peers_config(label, peers, args, 0, t);
    str_free(&key);
}

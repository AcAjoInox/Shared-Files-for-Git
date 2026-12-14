/*
 * mutex.c - mutex tra repo locali su un file shared (D-147, REQ-F-042).
 */
#include "mutex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bounds.h"
#include "events.h"
#include "mem.h"
#include "path.h"
#include "sys.h"

/* Attesa del .lock: MUTEX_LOCK_TRIES tentativi, uno ogni MUTEX_LOCK_MS.
 * Piu' lunga di MUTEX_LOCK_STALE: un .lock abbandonato si toglie prima. */
#define MUTEX_LOCK_MS    10U
#define MUTEX_LOCK_TRIES 1500U

/* Tentativi di rinomina o cancellazione della verita': su Windows non
 * riescono mentre un altro processo la sta leggendo. */
#define MUTEX_REPLACE_TRIES 100U

/* Dimensione massima di una verita' che vale. */
#define MUTEX_TEXT_MAX ((size_t)(GS_MUTEX_QUEUE_MAX + 1U) * ((size_t)GS_PATH_MAX + 64U))

/* ---- struttura ---------------------------------------------------------- */

static void queue_clear(Mutex_t *m)
{
    size_t i;

    for (i = 0U; i < m->nq; i++) {
        free(m->q[i].repo);
    }
    free(m->q);
    m->q = NULL;
    m->nq = 0U;
}

void mutex_free(Mutex_t *m)
{
    queue_clear(m);
    str_free(&m->holder);
    m->since = 0UL;
    m->expires = 0UL;
}

static void queue_add(Mutex_t *m, const char *repo, unsigned long at)
{
    m->q = xrealloc(m->q, (m->nq + 1U) * sizeof *m->q);
    m->q[m->nq].repo = xstrdup(repo);
    m->q[m->nq].at = at;
    m->nq++;
}

static void queue_remove(Mutex_t *m, size_t idx)
{
    size_t i;

    free(m->q[idx].repo);
    for (i = idx; (i + 1U) < m->nq; i++) {
        m->q[i] = m->q[i + 1U];
    }
    m->nq--;
}

size_t mutex_queued(const Mutex_t *m, const char *repo)
{
    size_t i = 0U;

    while ((i < m->nq) && (strcmp(m->q[i].repo, repo) != 0)) {
        i++;
    }
    return i;
}

static void set_holder(Mutex_t *m, const char *repo, unsigned long since,
                       unsigned long lease)
{
    str_reset(&m->holder);
    str_add(&m->holder, repo);
    m->since = since;
    m->expires = since + lease;
}

static void copy(Mutex_t *dst, const Mutex_t *src)
{
    size_t i;

    mutex_free(dst);
    str_add(&dst->holder, str_cstr(&src->holder));
    dst->since = src->since;
    dst->expires = src->expires;
    for (i = 0U; i < src->nq; i++) {
        queue_add(dst, src->q[i].repo, src->q[i].at);
    }
}

/* ---- tempo -------------------------------------------------------------- */

unsigned long mutex_now(void)
{
    const time_t t = time(NULL);

    return (t > (time_t)0) ? (unsigned long)t : 0UL;
}

/* Durata del mutex. Per i test: GIT_SHARED_TEST_MUTEX_LEASE, in secondi. */
static unsigned long lease(void)
{
    static unsigned long cached = 0UL;
    char *v;
    char *end = NULL;
    unsigned long n;

    if (cached == 0UL) {
        cached = MUTEX_LEASE;
        v = sys_getenv("GIT_SHARED_TEST_MUTEX_LEASE");
        if (v != NULL) {
            n = strtoul(v, &end, 10);
            if ((n > 0UL) && (n <= MUTEX_LEASE) && (*end == '\0')) {
                cached = n;
            }
            free(v);
        }
    }
    return cached;
}

/* Applica le scadenze passate: la repo successiva riceve il mutex
 * all'istante in cui scade alla precedente. */
static void settle(Mutex_t *m, unsigned long now)
{
    unsigned long t;

    if ((m->holder.len == 0U) && (m->nq > 0U)) {
        /* una coda senza chi tiene: la prima lo riceve adesso */
        set_holder(m, m->q[0].repo, now, lease());
        queue_remove(m, 0U);
    }
    while ((m->holder.len > 0U) && (m->expires <= now)) {
        if (m->nq == 0U) {
            str_reset(&m->holder);
            m->since = 0UL;
            m->expires = 0UL;
        } else {
            t = m->expires;
            set_holder(m, m->q[0].repo, t, lease());
            queue_remove(m, 0U);
        }
    }
}

/* ---- testo -------------------------------------------------------------- */

/* Numero decimale seguito da uno spazio; avanza *p oltre lo spazio. */
static int take_num(const char **p, unsigned long *out)
{
    char *end = NULL;
    int ok = ((*p)[0] >= '0') && ((*p)[0] <= '9');

    if (ok) {
        *out = strtoul(*p, &end, 10);
        ok = (*end == ' ');
        if (ok) {
            *p = end + 1;
        }
    }
    return ok;
}

/* Legge la verita' (o una vista) dal testo. 0 se non vale: m vuoto. */
static int parse(const char *text, Mutex_t *m)
{
    Str_t line = STR_INIT;
    const char *p = text;
    const char *eol;
    const char *q;
    unsigned long a = 0UL;
    unsigned long b = 0UL;
    int ok = 1;

    mutex_free(m);
    while (ok && (*p != '\0')) {
        eol = strchr(p, '\n');
        ok = (eol != NULL);
        if (!ok) {
            break;
        }
        str_reset(&line);
        str_addn(&line, p, (size_t)(eol - p));
        q = str_cstr(&line);
        if (strncmp(q, "holder ", 7U) == 0) {
            q += 7;
            ok = (m->holder.len == 0U) && (m->nq == 0U) && take_num(&q, &a) &&
                 take_num(&q, &b) && (q[0] != '\0') && (strlen(q) <= GS_PATH_MAX);
            if (ok) {
                str_add(&m->holder, q);
                m->since = a;
                m->expires = b;
            }
        } else if (strncmp(q, "queue ", 6U) == 0) {
            q += 6;
            ok = (m->nq < GS_MUTEX_QUEUE_MAX) && take_num(&q, &a) &&
                 (q[0] != '\0') && (strlen(q) <= GS_PATH_MAX) &&
                 (mutex_queued(m, q) == m->nq);
            if (ok) {
                queue_add(m, q, a);
            }
        } else {
            ok = 0;
        }
        p = eol + 1;
    }
    if (!ok) {
        mutex_free(m);
    }
    str_free(&line);
    return ok;
}

static void format(const Mutex_t *m, Str_t *out)
{
    size_t i;

    str_reset(out);
    if (m->holder.len > 0U) {
        str_addf(out, "holder %lu %lu %s\n", m->since, m->expires,
                 str_cstr(&m->holder));
    }
    for (i = 0U; i < m->nq; i++) {
        str_addf(out, "queue %lu %s\n", m->q[i].at, m->q[i].repo);
    }
}

/* Il file in out, se c'e' e non supera MUTEX_TEXT_MAX. 0 altrimenti. */
static int read_text(const char *path, Str_t *out)
{
    char buf[4096];
    FILE *f = sys_fopen(path, "rb");
    size_t n;
    int ok = (f != NULL);

    str_reset(out);
    while (ok && ((n = fread(buf, 1U, sizeof buf, f)) > 0U)) {
        if (memchr(buf, '\0', n) != NULL) {
            ok = 0;
        } else {
            str_addn(out, buf, n);
            ok = (out->len <= MUTEX_TEXT_MAX);
        }
    }
    if (f != NULL) {
        (void)fclose(f);
    }
    return ok;
}

/* Legge e interpreta un file; m libero se non c'e' o non vale. */
static void load(const char *path, Mutex_t *m)
{
    Str_t text = STR_INIT;

    mutex_free(m);
    if (read_text(path, &text)) {
        (void)parse(str_cstr(&text), m);
    }
    str_free(&text);
}

/* ---- cartella della verita' ---------------------------------------------- */

int mutex_dir(const Repo_t *r, Str_t *dir)
{
    char *base = NULL;
    int ok = 0;

    str_reset(dir);
    if (r->mutex_dir.len > 0U) {
        if (path_is_absolute(str_cstr(&r->mutex_dir))) {
            str_add(dir, str_cstr(&r->mutex_dir));
            ok = 1;
        }
    } else {
#ifdef _WIN32
        base = sys_getenv("LOCALAPPDATA");
        if ((base != NULL) && (base[0] != '\0')) {
            str_addf(dir, "%s/git-shared/mutex", base);
            ok = 1;
        }
#else
        base = sys_getenv("XDG_STATE_HOME");
        if ((base != NULL) && (base[0] == '/')) {
            str_addf(dir, "%s/git-shared/mutex", base);
            ok = 1;
        } else {
            free(base);
            base = sys_getenv("HOME");
            if ((base != NULL) && (base[0] == '/')) {
                str_addf(dir, "%s/.local/state/git-shared/mutex", base);
                ok = 1;
            }
        }
#endif
        free(base);
    }
    return ok;
}

/* Crea la cartella con quelle che la contengono. 1 se alla fine c'e'. */
static int make_dirs(const char *dir)
{
    Str_t part = STR_INIT;
    size_t i;

    for (i = 1U; dir[i] != '\0'; i++) {
        if ((dir[i] == '/') || (dir[i] == '\\')) {
            str_reset(&part);
            str_addn(&part, dir, i);
            (void)sys_mkdir(str_cstr(&part)); /* "C:" e simili: non riesce */
        }
    }
    (void)sys_mkdir(dir);
    str_free(&part);
    return sys_is_dir(dir);
}

/* Toglie la cartella se e' vuota; quella dell'utente anche un livello
 * sopra (git-shared), che e' solo nostra. */
static void drop_dirs(const Repo_t *r, const char *dir)
{
    Str_t up = STR_INIT;
    const char *name;

    if ((sys_rmdir(dir) == 0) && (r->mutex_dir.len == 0U)) {
        path_split(dir, &up, &name);
        (void)sys_rmdir(str_cstr(&up));
    }
    str_free(&up);
}

/* Prende <dir>/<id>.lock: il file aperto, il suo path in lockp. NULL se
 * non riesce. */
static FILE *truth_lock(const char *dir, const char *id, Str_t *lockp)
{
    FILE *f = NULL;
    unsigned long age = 0UL;
    unsigned tries;

    str_reset(lockp);
    str_addf(lockp, "%s/%s.lock", dir, id);
    for (tries = 0U; (f == NULL) && (tries < MUTEX_LOCK_TRIES); tries++) {
        f = sys_fopen_excl(str_cstr(lockp));
        if (f != NULL) {
            /* preso */
        } else if (!sys_is_dir(dir)) {
            if (!make_dirs(dir)) {
                break;
            }
        } else {
            if ((sys_file_age(str_cstr(lockp), &age) == 0) &&
                (age > MUTEX_LOCK_STALE)) {
                (void)sys_remove(str_cstr(lockp)); /* abbandonato */
            }
            sys_sleep_ms(MUTEX_LOCK_MS);
        }
    }
    return f;
}

/* 1 se il file c'e'. */
static int exists(const char *path)
{
    unsigned long age;

    return sys_file_age(path, &age) == 0;
}

/*
 * Scrive m al posto della verita' e lascia il .lock. Libero: toglie il
 * file, poi la cartella se e' vuota. 0 se non riesce (il .lock si toglie
 * comunque).
 */
static int truth_commit(const Repo_t *r, const char *dir, const char *id,
                        FILE *f, const Str_t *lockp, const Mutex_t *m)
{
    Str_t path = STR_INIT;
    Str_t text = STR_INIT;
    unsigned tries;
    int ok;

    str_addf(&path, "%s/%s", dir, id);
    if ((m->holder.len == 0U) && (m->nq == 0U)) {
        (void)fclose(f);
        for (tries = 0U; exists(str_cstr(&path)) && (tries < MUTEX_REPLACE_TRIES);
             tries++) {
            if (sys_remove(str_cstr(&path)) != 0) {
                sys_sleep_ms(MUTEX_LOCK_MS);
            }
        }
        ok = !exists(str_cstr(&path));
        (void)sys_remove(str_cstr(lockp));
        drop_dirs(r, dir);
    } else {
        format(m, &text);
        ok = (fputs(str_cstr(&text), f) >= 0);
        ok = (fclose(f) == 0) && ok;
        if (ok) {
            ok = 0;
            for (tries = 0U; !ok && (tries < MUTEX_REPLACE_TRIES); tries++) {
                ok = (sys_rename(str_cstr(lockp), str_cstr(&path)) == 0);
                if (!ok) {
                    sys_sleep_ms(MUTEX_LOCK_MS);
                }
            }
        }
        if (!ok) {
            (void)sys_remove(str_cstr(lockp));
        }
    }
    str_free(&text);
    str_free(&path);
    return ok;
}

void mutex_peek(const char *dir, const char *id, Mutex_t *m)
{
    Str_t path = STR_INIT;

    str_addf(&path, "%s/%s", dir, id);
    load(str_cstr(&path), m);
    settle(m, mutex_now());
    str_free(&path);
}

/* ---- vista -------------------------------------------------------------- */

int mutex_has_view(const char *top)
{
    Str_t dir = STR_INIT;
    int ok;

    str_addf(&dir, "%s/.git", top);
    ok = sys_is_dir(str_cstr(&dir));
    str_free(&dir);
    return ok;
}

/* <top>/.git/shared/mutex in dir; create: la crea se manca. 0 se la repo
 * non riceve la vista o la cartella non c'e'. */
static int view_dir(const char *top, int create, Str_t *dir)
{
    int ok = mutex_has_view(top);

    str_reset(dir);
    if (ok) {
        str_addf(dir, "%s/.git/shared", top);
        if (create) {
            (void)sys_mkdir(str_cstr(dir));
        }
        str_add(dir, "/mutex");
        if (create) {
            (void)sys_mkdir(str_cstr(dir));
        }
        ok = sys_is_dir(str_cstr(dir));
    }
    return ok;
}

/* Scrive (o toglie, se libero) la vista del file nella repo. Si chiama
 * tenendo il .lock della verita': una scrittura alla volta per ID. */
static void view_write(const char *top, const char *id, const Mutex_t *m,
                       const Str_t *text)
{
    Str_t dir = STR_INIT;
    Str_t path = STR_INIT;
    Str_t tmp = STR_INIT;
    FILE *f;
    int is_free = (m->holder.len == 0U) && (m->nq == 0U);

    if (view_dir(top, !is_free, &dir)) {
        str_addf(&path, "%s/%s", str_cstr(&dir), id);
        if (is_free) {
            (void)sys_remove(str_cstr(&path));
        } else {
            str_addf(&tmp, "%s.new", str_cstr(&path));
            f = sys_fopen(str_cstr(&tmp), "wb");
            if (f != NULL) {
                if ((fputs(str_cstr(text), f) < 0) || (fclose(f) != 0) ||
                    (sys_rename(str_cstr(&tmp), str_cstr(&path)) != 0)) {
                    (void)sys_remove(str_cstr(&tmp));
                }
            }
        }
    }
    str_free(&tmp);
    str_free(&path);
    str_free(&dir);
}

/* La vista in questa repo e in ogni peer del file. */
static void views_update(const Repo_t *r, const SharedEntry_t *e, const Mutex_t *m)
{
    Str_t text = STR_INIT;
    const char *peer;

    format(m, &text);
    view_write(str_cstr(&r->top), e->id, m, &text);
    for (peer = str_znext(&e->peers, NULL); peer != NULL;
         peer = str_znext(&e->peers, peer)) {
        view_write(peer, e->id, m, &text);
    }
    str_free(&text);
}

/* <top>/.git/shared/mutex/<id><suffix> in path. 0 se la cartella manca. */
static int own_path(const Repo_t *r, const char *id, const char *suffix,
                    int create, Str_t *path)
{
    Str_t dir = STR_INIT;
    int ok = view_dir(str_cstr(&r->top), create, &dir);

    str_reset(path);
    if (ok) {
        str_addf(path, "%s/%s%s", str_cstr(&dir), id, suffix);
    }
    str_free(&dir);
    return ok;
}

void mutex_view(const Repo_t *r, const char *id, Mutex_t *m)
{
    Str_t path = STR_INIT;

    mutex_free(m);
    if (own_path(r, id, "", 0, &path)) {
        load(str_cstr(&path), m);
    }
    str_free(&path);
}

/* <id>.held: "<da quando> <scadenza>". 1 se c'e' e vale. */
static int held_read(const Repo_t *r, const char *id, unsigned long *since,
                     unsigned long *expires)
{
    Str_t path = STR_INIT;
    Str_t text = STR_INIT;
    const char *p;
    int ok = 0;

    if (own_path(r, id, ".held", 0, &path) && read_text(str_cstr(&path), &text)) {
        p = str_cstr(&text);
        ok = take_num(&p, since) && (p[0] >= '0') && (p[0] <= '9');
        if (ok) {
            *expires = strtoul(p, NULL, 10);
        }
    }
    str_free(&text);
    str_free(&path);
    return ok;
}

static void held_write(const Repo_t *r, const char *id, const Mutex_t *m)
{
    Str_t path = STR_INIT;
    FILE *f;

    if (own_path(r, id, ".held", 1, &path)) {
        f = sys_fopen(str_cstr(&path), "wb");
        if (f != NULL) {
            (void)fprintf(f, "%lu %lu\n", m->since, m->expires);
            (void)fclose(f);
        }
    }
    str_free(&path);
}

static void held_drop(const Repo_t *r, const char *id)
{
    Str_t path = STR_INIT;

    if (own_path(r, id, ".held", 0, &path)) {
        (void)sys_remove(str_cstr(&path));
    }
    str_free(&path);
}

int mutex_acked(const Repo_t *r, const char *id, unsigned long since)
{
    unsigned long s = 0UL;
    unsigned long x = 0UL;

    return held_read(r, id, &s, &x) && (s == since);
}

/* ---- operazioni --------------------------------------------------------- */

eMutexRes_t mutex_lock(const Repo_t *r, const SharedEntry_t *e, const char *dir,
                       Mutex_t *m, size_t *ahead)
{
    Mutex_t t = MUTEX_INIT; /* la verita' */
    Mutex_t view = MUTEX_INIT;
    Str_t lockp = STR_INIT;
    Str_t path = STR_INIT;
    const char *me = str_cstr(&r->top);
    const unsigned long now = mutex_now();
    FILE *f;
    eMutexRes_t res = MUTEX_IO;
    int mismatch = 0;
    int added = 0; /* entrata in coda adesso: evento "queue" */

    *ahead = 0U;
    mutex_free(m);
    f = truth_lock(dir, e->id, &lockp);
    if (f == NULL) {
        goto exit;
    }
    str_addf(&path, "%s/%s", dir, e->id);
    load(str_cstr(&path), &t);
    settle(&t, now);
    if (str_eq(&t.holder, me)) {
        res = mutex_acked(r, e->id, t.since) ? MUTEX_RENEWED : MUTEX_TAKEN;
        t.expires = now + lease();
    } else if (t.holder.len == 0U) {
        /* Libero qui, ma per la vista di un'altra repo, non scaduta: le
         * due repo guardano cartelle diverse. */
        mutex_view(r, e->id, &view);
        if ((view.holder.len > 0U) && !str_eq(&view.holder, me) &&
            (view.expires > now)) {
            mismatch = 1;
            res = MUTEX_MISMATCH;
        } else {
            set_holder(&t, me, now, lease());
            res = MUTEX_TAKEN;
        }
    } else {
        *ahead = mutex_queued(&t, me);
        if (*ahead < t.nq) {
            res = MUTEX_QUEUED; /* il posto non cambia */
        } else if (t.nq >= GS_MUTEX_QUEUE_MAX) {
            res = MUTEX_FULL;
        } else {
            queue_add(&t, me, now);
            res = MUTEX_QUEUED;
            added = 1;
        }
    }
    if (!truth_commit(r, dir, e->id, f, &lockp, &t)) {
        res = MUTEX_IO;
    } else if (mismatch == 0) {
        views_update(r, e, &t);
        if ((res == MUTEX_TAKEN) || (res == MUTEX_RENEWED)) {
            held_write(r, e->id, &t);
            events_add(me, (res == MUTEX_TAKEN) ? "lock" : "renew", e->id, NULL);
        } else if (added != 0) {
            events_add(me, "queue", e->id, "%lu", (unsigned long)t.nq);
        } else {
            /* gia' in coda: il posto non cambia, nessun evento */
        }
    } else {
        /* niente: la vista resta quella dell'altra repo */
    }
    copy(m, (mismatch != 0) ? &view : &t);

exit:
    mutex_free(&view);
    mutex_free(&t);
    str_free(&path);
    str_free(&lockp);
    return res;
}

eMutexRes_t mutex_unlock(const Repo_t *r, const SharedEntry_t *e, const char *dir,
                         const char *next, Mutex_t *m, unsigned long *expired_at)
{
    Mutex_t t = MUTEX_INIT;
    Str_t lockp = STR_INIT;
    Str_t path = STR_INIT;
    const char *me = str_cstr(&r->top);
    const unsigned long now = mutex_now();
    unsigned long since = 0UL;
    FILE *f;
    size_t idx;
    eMutexRes_t res = MUTEX_IO;

    *expired_at = 0UL;
    mutex_free(m);
    f = truth_lock(dir, e->id, &lockp);
    if (f == NULL) {
        goto exit;
    }
    str_addf(&path, "%s/%s", dir, e->id);
    load(str_cstr(&path), &t);
    settle(&t, now);
    idx = mutex_queued(&t, me);
    if (str_eq(&t.holder, me)) {
        if (next != NULL) {
            idx = mutex_queued(&t, next);
            if (idx < t.nq) {
                queue_remove(&t, idx);
            }
            set_holder(&t, next, now, lease());
            res = MUTEX_PASSED;
        } else if (t.nq > 0U) {
            set_holder(&t, t.q[0].repo, now, lease());
            queue_remove(&t, 0U);
            res = MUTEX_PASSED;
        } else {
            str_reset(&t.holder);
            t.since = 0UL;
            t.expires = 0UL;
            res = MUTEX_RELEASED;
        }
    } else if ((next == NULL) && (idx < t.nq)) {
        queue_remove(&t, idx);
        res = MUTEX_WITHDRAWN;
    } else if (held_read(r, e->id, &since, expired_at)) {
        res = MUTEX_EXPIRED;
    } else {
        res = MUTEX_NOT_HELD;
    }
    if (!truth_commit(r, dir, e->id, f, &lockp, &t)) {
        res = MUTEX_IO;
    } else {
        views_update(r, e, &t);
        if ((next == NULL) || (res == MUTEX_PASSED)) {
            held_drop(r, e->id);
        }
        if (res == MUTEX_PASSED) {
            events_add(me, "pass", e->id, "%s", str_cstr(&t.holder));
        } else if (res == MUTEX_RELEASED) {
            events_add(me, "unlock", e->id, NULL);
        } else if (res == MUTEX_WITHDRAWN) {
            events_add(me, "withdraw", e->id, NULL);
        } else {
            /* nessun cambio fatto da questa repo */
        }
    }
    copy(m, &t);

exit:
    mutex_free(&t);
    str_free(&path);
    str_free(&lockp);
    return res;
}

eMutexRes_t mutex_leave(const Repo_t *r, const SharedEntry_t *e, Mutex_t *m)
{
    Str_t dir = STR_INIT;
    const char *me = str_cstr(&r->top);
    unsigned long expired_at = 0UL;
    eMutexRes_t res = MUTEX_NOT_HELD;

    mutex_free(m);
    if (mutex_has_view(me) && mutex_dir(r, &dir)) {
        mutex_peek(str_cstr(&dir), e->id, m);
        if (str_eq(&m->holder, me) || (mutex_queued(m, me) < m->nq)) {
            res = mutex_unlock(r, e, str_cstr(&dir), NULL, m, &expired_at);
        }
    }
    str_free(&dir);
    return res;
}

void mutex_forget(const char *top, const char *id)
{
    static const char *const suffix[] = { "", ".held", ".new", NULL };
    Str_t dir = STR_INIT;
    Str_t path = STR_INIT;
    size_t i;

    if (view_dir(top, 0, &dir)) {
        for (i = 0U; suffix[i] != NULL; i++) {
            str_reset(&path);
            str_addf(&path, "%s/%s%s", str_cstr(&dir), id, suffix[i]);
            (void)sys_remove(str_cstr(&path));
        }
        (void)sys_rmdir(str_cstr(&dir)); /* se e' rimasta vuota */
    }
    str_free(&path);
    str_free(&dir);
}

/*
 * cmd_lock.c - "git shared lock [--wait] [--timeout <seconds>] [--] <path>..."
 *              "git shared unlock [--next <repo>] [--] <path>..."
 * (REQ-F-042, D-147).
 *
 * Il mutex tra repo locali (mutex.h). lock lo prende, o mette la repo in
 * coda; unlock e' l'unico modo di rilasciarlo: alla prima repo in coda, o
 * a quella indicata con --next, che passa davanti a tutte. Nessun altro
 * comando legge o cambia il mutex: publish e update restano com'erano.
 *
 * Con piu' path i mutex si prendono nell'ordine degli ID, lo stesso per
 * tutte le repo: due repo che chiedono gli stessi file in un comando solo
 * non si bloccano a vicenda.
 *
 * Codici d'uscita di lock: 0 tutti i mutex sono di questa repo,
 * GS_EXIT_NOT_YET almeno uno e' di un'altra (questa e' in coda), 1 errore.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cmd.h"
#include "cmd_common.h"
#include "mem.h"
#include "mutex.h"
#include "sys.h"

/* Ogni quanto lock --wait rilegge la verita'. */
#define LOCK_POLL_MS 200U

/* Tetto di --timeout: un anno. */
#define LOCK_TIMEOUT_MAX 31536000UL

static const char *label_of(const SharedEntry_t *e)
{
    return e->in_gitshared ? str_cstr(&e->path) : e->id;
}

static int by_id(const void *a, const void *b)
{
    const SharedEntry_t *const *ea = a;
    const SharedEntry_t *const *eb = b;

    return strcmp((*ea)->id, (*eb)->id);
}

/*
 * Apre la repo e ricava la cartella dei mutex. GS_EXIT_OK, oppure il
 * codice d'uscita con l'errore stampato (la repo e' chiusa).
 */
static int open_repo(Repo_t *r, Str_t *dir)
{
    int rc = GS_EXIT_FATAL;
    eGsErr_t err = repo_open(r);

    if (err != GS_OK) {
        msg_fatal((err == GS_ERR_NOT_REPO)  ? MSG_ERR_NOT_REPO
                  : (err == GS_ERR_FORMAT) ? cmd_gitshared_unreadable(r)
                                           : MSG_ERR_PROC,
                  "git");
    } else if (!mutex_has_view(str_cstr(&r->top))) {
        msg_error(MSG_ERR_MUTEX_NO_VIEW);
        rc = GS_EXIT_ERROR;
    } else if (!mutex_dir(r, dir)) {
        msg_error(MSG_ERR_MUTEX_DIR);
        rc = GS_EXIT_ERROR;
    } else {
        rc = GS_EXIT_OK;
    }
    if (rc != GS_EXIT_OK) {
        repo_close(r);
    }
    return rc;
}

/*
 * Le voci dei path, senza doppioni, nell'ordine degli ID. NULL con
 * l'errore stampato se un path non e' un file shared collegato qui.
 */
static const SharedEntry_t **pick(Repo_t *r, const char **pos, size_t npos,
                                  const char *cmd, size_t *n)
{
    const SharedEntry_t **v = xmalloc(((npos > 0U) ? npos : 1U) * sizeof *v);
    const SharedEntry_t *e;
    size_t i;
    size_t k;

    *n = 0U;
    for (i = 0U; i < npos; i++) {
        e = cmd_pick_file(r, pos[i], cmd);
        if (e == NULL) {
            free(v);
            return NULL;
        }
        for (k = 0U; (k < *n) && (v[k] != e); k++) {
            /* gia' scelta? */
        }
        if (k == *n) {
            v[*n] = e;
            (*n)++;
        }
    }
    qsort(v, *n, sizeof *v, by_id);
    return v;
}

/* Secondi di --timeout: solo cifre. 0 se il testo non vale. */
static int parse_seconds(const char *s, unsigned long *out)
{
    char *end = NULL;
    unsigned long v;
    int ok = (s[0] >= '0') && (s[0] <= '9');

    if (ok) {
        v = strtoul(s, &end, 10);
        ok = (*end == '\0') && (v <= LOCK_TIMEOUT_MAX);
        if (ok) {
            *out = v;
        }
    }
    return ok;
}

/* ---- lock ---------------------------------------------------------------- */

/* Dice l'esito di mutex_lock. waited: secondi passati in coda con --wait,
 * -1 se non si e' aspettato. Ritorna il codice d'uscita che gli spetta. */
static int say_lock(const SharedEntry_t *e, eMutexRes_t res, const Mutex_t *m,
                    size_t ahead, const char *dir, long waited)
{
    char when[32];
    const char *label = label_of(e);
    int rc = GS_EXIT_OK;

    (void)cmd_local_date(m->expires, when, sizeof when);
    if ((res == MUTEX_TAKEN) && (waited >= 0L)) {
        /* preso dopo un'attesa in coda (--wait): quanto e' durata */
        printf(msg(MSG_LOCK_TAKEN_WAITED), label, (unsigned long)waited, when);
        putchar('\n');
    } else if (res == MUTEX_TAKEN) {
        printf(msg(MSG_LOCK_TAKEN), label, when);
        putchar('\n');
    } else if (res == MUTEX_RENEWED) {
        printf(msg(MSG_LOCK_RENEWED), label, when);
        putchar('\n');
    } else if (res == MUTEX_QUEUED) {
        if (ahead == 0U) {
            printf(msg(MSG_LOCK_QUEUED_NEXT), label, str_cstr(&m->holder), when);
        } else {
            printf(msg(MSG_LOCK_QUEUED), label, str_cstr(&m->holder), when,
                   (unsigned long)ahead);
        }
        putchar('\n');
        rc = GS_EXIT_NOT_YET;
    } else if (res == MUTEX_MISMATCH) {
        msg_error(MSG_ERR_LOCK_MISMATCH, label, str_cstr(&m->holder), when, dir);
        rc = GS_EXIT_ERROR;
    } else if (res == MUTEX_FULL) {
        msg_error(MSG_ERR_LOCK_FULL, label);
        rc = GS_EXIT_ERROR;
    } else {
        msg_error(MSG_ERR_MUTEX_WRITE, dir);
        rc = GS_EXIT_ERROR;
    }
    (void)fflush(stdout);
    return rc;
}

/* Un mutex gia' preso in questo comando: si rinnova mentre si aspettano
 * gli altri, quando resta meno di meta' della sua durata. */
typedef struct {
    const SharedEntry_t *e;
    unsigned long expires;
    unsigned long span;
} Held_t;

static void renew_held(const Repo_t *r, const char *dir, Held_t *held, size_t n)
{
    Mutex_t m = MUTEX_INIT;
    const unsigned long now = mutex_now();
    size_t ahead;
    size_t i;

    for (i = 0U; i < n; i++) {
        if ((held[i].expires <= now) || ((held[i].expires - now) < (held[i].span / 2UL))) {
            if (mutex_lock(r, held[i].e, dir, &m, &ahead) == MUTEX_RENEWED) {
                held[i].expires = m.expires;
            }
        }
    }
    mutex_free(&m);
}

int cmd_lock(int argc, char **argv)
{
    Repo_t repo = REPO_INIT;
    Str_t dir = STR_INIT;
    Mutex_t m = MUTEX_INIT;
    const SharedEntry_t **ent = NULL;
    const char **pos = NULL;
    Held_t *held = NULL;
    const char *me;
    unsigned long timeout = 0UL;
    time_t start;
    time_t queued_at;
    eMutexRes_t res;
    size_t npos = 0U;
    size_t nent = 0U;
    size_t nheld = 0U;
    size_t ahead = 0U;
    size_t i;
    int wait = 0;
    int has_timeout = 0;
    int end_opts = 0;
    int opened = 0;
    int one;
    int k;
    int rc = GS_EXIT_USAGE;

    pos = xmalloc(((argc > 0) ? (size_t)argc : 1U) * sizeof *pos);
    for (k = 1; k < argc; k++) {
        if ((end_opts == 0) && (strcmp(argv[k], "--") == 0)) {
            end_opts = 1;
        } else if ((end_opts == 0) && (strcmp(argv[k], "--wait") == 0)) {
            wait = 1;
        } else if ((end_opts == 0) && (strcmp(argv[k], "--timeout") == 0)) {
            if ((k + 1) >= argc) {
                msg_error(MSG_ERR_OPT_VALUE, argv[k]);
                goto usage;
            }
            k++;
            if (!parse_seconds(argv[k], &timeout)) {
                msg_error(MSG_ERR_WAIT_SECONDS, argv[k]);
                goto usage;
            }
            has_timeout = 1;
        } else if ((end_opts == 0) && (argv[k][0] == '-') && (argv[k][1] != '\0')) {
            msg_error(MSG_ERR_UNKNOWN_OPT, argv[k]);
            goto usage;
        } else {
            pos[npos] = argv[k];
            npos++;
        }
    }
    if (npos == 0U) {
        msg_error(MSG_ERR_MISSING_PATH);
        goto usage;
    }
    if ((has_timeout != 0) && (wait == 0)) {
        msg_error(MSG_ERR_LOCK_TIMEOUT_ALONE);
        goto usage;
    }

    rc = open_repo(&repo, &dir);
    if (rc != GS_EXIT_OK) {
        goto exit;
    }
    opened = 1;
    rc = GS_EXIT_ERROR;
    ent = pick(&repo, pos, npos, "lock", &nent);
    if (ent == NULL) {
        goto exit;
    }
    me = str_cstr(&repo.top);
    held = xmalloc(nent * sizeof *held);
    start = time(NULL);
    rc = GS_EXIT_OK;

    for (i = 0U; i < nent; i++) {
        res = mutex_lock(&repo, ent[i], str_cstr(&dir), &m, &ahead);
        one = say_lock(ent[i], res, &m, ahead, str_cstr(&dir), -1L);
        queued_at = time(NULL);
        if ((res == MUTEX_QUEUED) && (wait != 0)) {
            /* la riga di prima sembra un rifiuto: si dice che si aspetta */
            printf(msg(MSG_LOCK_WAITING), label_of(ent[i]));
            putchar('\n');
            (void)fflush(stdout);
        }
        while ((res == MUTEX_QUEUED) && (wait != 0)) {
            if ((has_timeout != 0) &&
                (difftime(time(NULL), start) >= (double)timeout)) {
                break; /* resta in coda */
            }
            sys_sleep_ms(LOCK_POLL_MS);
            renew_held(&repo, str_cstr(&dir), held, nheld);
            mutex_peek(str_cstr(&dir), ent[i]->id, &m);
            /* E' di questa repo, oppure la repo non e' piu' in coda (la
             * verita' e' stata tolta a mano): si richiede. */
            if (str_eq(&m.holder, me) || (mutex_queued(&m, me) == m.nq)) {
                res = mutex_lock(&repo, ent[i], str_cstr(&dir), &m, &ahead);
                if (res != MUTEX_QUEUED) {
                    one = say_lock(ent[i], res, &m, ahead, str_cstr(&dir),
                                   (long)difftime(time(NULL), queued_at));
                }
            }
        }
        if ((res == MUTEX_TAKEN) || (res == MUTEX_RENEWED)) {
            held[nheld].e = ent[i];
            held[nheld].expires = m.expires;
            held[nheld].span = m.expires - mutex_now();
            nheld++;
        }
        if (one == GS_EXIT_ERROR) {
            rc = GS_EXIT_ERROR;
            break;
        }
        if (one == GS_EXIT_NOT_YET) {
            rc = GS_EXIT_NOT_YET;
            if (wait != 0) {
                break; /* tempo scaduto: gli altri non si chiedono */
            }
        }
    }
    /* In coda senza --wait: che cosa si puo' fare adesso. */
    if ((rc == GS_EXIT_NOT_YET) && (wait == 0)) {
        puts(msg(MSG_LOCK_HINT_WAIT));
    }
    goto exit;

usage:
    fputs(msg(MSG_USAGE_LOCK), stderr);
    rc = GS_EXIT_USAGE;

exit:
    free(held);
    free(ent);
    free(pos);
    mutex_free(&m);
    str_free(&dir);
    if (opened != 0) {
        repo_close(&repo);
    }
    return rc;
}

/* ---- unlock -------------------------------------------------------------- */

int cmd_unlock(int argc, char **argv)
{
    Repo_t repo = REPO_INIT;
    Str_t dir = STR_INIT;
    Str_t next = STR_INIT;
    Str_t prefix = STR_INIT;
    Str_t objfmt = STR_INIT;
    Mutex_t m = MUTEX_INIT;
    const SharedEntry_t **ent = NULL;
    const char **pos = NULL;
    const char *next_arg = NULL;
    const char *label;
    char when[32];
    unsigned long expired_at = 0UL;
    eMutexRes_t res;
    size_t npos = 0U;
    size_t nent = 0U;
    size_t i;
    int end_opts = 0;
    int opened = 0;
    int k;
    int rc = GS_EXIT_USAGE;

    pos = xmalloc(((argc > 0) ? (size_t)argc : 1U) * sizeof *pos);
    for (k = 1; k < argc; k++) {
        if ((end_opts == 0) && (strcmp(argv[k], "--") == 0)) {
            end_opts = 1;
        } else if ((end_opts == 0) && (strcmp(argv[k], "--next") == 0)) {
            if ((k + 1) >= argc) {
                msg_error(MSG_ERR_OPT_VALUE, argv[k]);
                goto usage;
            }
            k++;
            next_arg = argv[k];
        } else if ((end_opts == 0) && (argv[k][0] == '-') && (argv[k][1] != '\0')) {
            msg_error(MSG_ERR_UNKNOWN_OPT, argv[k]);
            goto usage;
        } else {
            pos[npos] = argv[k];
            npos++;
        }
    }
    if (npos == 0U) {
        msg_error(MSG_ERR_MISSING_PATH);
        goto usage;
    }

    rc = open_repo(&repo, &dir);
    if (rc != GS_EXIT_OK) {
        goto exit;
    }
    opened = 1;
    rc = GS_EXIT_ERROR;
    ent = pick(&repo, pos, npos, "unlock", &nent);
    if (ent == NULL) {
        goto exit;
    }
    /* --next: la radice della repo indicata, che deve essere un peer di
     * ogni file. Si controlla prima di rilasciare qualcosa. */
    if (next_arg != NULL) {
        if (repo_locate(next_arg, &next, &prefix, &objfmt) != GS_OK) {
            msg_error(MSG_ERR_UNLOCK_NEXT_REPO, next_arg);
            goto exit;
        }
        for (i = 0U; i < nent; i++) {
            if (!str_zhas(&ent[i]->peers, str_cstr(&next))) {
                msg_error(MSG_ERR_UNLOCK_NEXT_PEER, str_cstr(&next), label_of(ent[i]));
                goto exit;
            }
        }
    }

    rc = GS_EXIT_OK;
    for (i = 0U; i < nent; i++) {
        label = label_of(ent[i]);
        res = mutex_unlock(&repo, ent[i], str_cstr(&dir),
                           (next_arg != NULL) ? str_cstr(&next) : NULL, &m,
                           &expired_at);
        if (res == MUTEX_RELEASED) {
            printf(msg(MSG_UNLOCK_RELEASED), label);
            putchar('\n');
        } else if (res == MUTEX_PASSED) {
            printf(msg(MSG_UNLOCK_PASSED), label, str_cstr(&m.holder));
            putchar('\n');
        } else if (res == MUTEX_WITHDRAWN) {
            printf(msg(MSG_UNLOCK_WITHDRAWN), label);
            putchar('\n');
        } else if (res == MUTEX_EXPIRED) {
            msg_error(MSG_ERR_UNLOCK_EXPIRED, label,
                      cmd_local_date(expired_at, when, sizeof when));
            rc = GS_EXIT_ERROR;
        } else if (res == MUTEX_NOT_HELD) {
            if (m.holder.len > 0U) {
                msg_error(MSG_ERR_UNLOCK_NOT_HELD_BY, label, str_cstr(&m.holder));
            } else {
                msg_error(MSG_ERR_UNLOCK_NOT_HELD, label);
            }
            rc = GS_EXIT_ERROR;
        } else {
            msg_error(MSG_ERR_MUTEX_WRITE, str_cstr(&dir));
            rc = GS_EXIT_ERROR;
        }
    }
    goto exit;

usage:
    fputs(msg(MSG_USAGE_UNLOCK), stderr);
    rc = GS_EXIT_USAGE;

exit:
    free(ent);
    free(pos);
    mutex_free(&m);
    str_free(&objfmt);
    str_free(&prefix);
    str_free(&next);
    str_free(&dir);
    if (opened != 0) {
        repo_close(&repo);
    }
    return rc;
}

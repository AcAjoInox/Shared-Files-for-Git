/*
 * cmd_wait.c - "git shared wait [--timeout <seconds>] [--] [<path>...]"
 * (REQ-F-041, D-146).
 *
 * Resta fermo finche' un peer annuncia una versione di uno dei file, poi
 * lo dice ed esce. Chi pubblica lascia un avviso nella cartella .git di
 * ogni peer (inbox.h, D-099): qui si guarda quella cartella, a intervalli.
 *
 *   - Non riceve e non scrive: non scarica, non fa avanzare T, non
 *     cancella avvisi e non completa le operazioni in attesa. Il passo
 *     dopo e' "git shared update".
 *   - Mentre aspetta nessun processo git (REQ-NF-007): solo file system.
 *     I processi sono quelli di repo_open, all'avvio.
 *   - Un avviso gia' presente all'avvio fa uscire subito: cio' che arriva
 *     tra un giro e l'altro non si perde. Anche un avviso rimasto per una
 *     versione da unire: c'e' qualcosa da fare.
 *   - Le proprie versioni non svegliano: publish scrive solo nei peer.
 *   - Una repo con .git file (worktree secondario, --separate-git-dir)
 *     non riceve avvisi (reportIdea B-50): errore.
 *   - Solo locale: una versione vista sull'autorita' non sveglia.
 *   - Sveglia anche il mutex di un file passato a questa repo (D-147,
 *     mutex.h): da unlock di chi lo teneva, o perche' a chi lo teneva e'
 *     scaduto. Finche' "git shared lock" non lo conferma, wait lo ridice.
 *
 * Codici d'uscita: 0 una versione annunciata, GS_EXIT_NOT_YET tempo
 * scaduto, 1 errore.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cmd.h"
#include "cmd_common.h"
#include "inbox.h"
#include "mem.h"
#include "mutex.h"
#include "sys.h"

/* Ogni quanto si rilegge la cartella degli avvisi. */
#define WAIT_POLL_MS 100U

/* Tetto di --timeout: un anno. */
#define WAIT_TIMEOUT_MAX 31536000UL

/* Secondi di --timeout: solo cifre, al piu' WAIT_TIMEOUT_MAX. 0 se il
 * testo non vale. */
static int parse_seconds(const char *s, unsigned long *out)
{
    char *end = NULL;
    unsigned long v;
    int ok = (s[0] >= '0') && (s[0] <= '9');

    if (ok) {
        v = strtoul(s, &end, 10);
        ok = (*end == '\0') && (v <= WAIT_TIMEOUT_MAX);
        if (ok) {
            *out = v;
        }
    }
    return ok;
}

/*
 * Stampa gli avvisi delle voci scelte, una riga per file e per repo che
 * annuncia (piu' versioni della stessa repo: una riga). Ritorna quante
 * righe.
 */
static size_t report(const Repo_t *r, const unsigned char *sel, const char *mdir)
{
    Inbox_t in = INBOX_INIT;
    Mutex_t m = MUTEX_INIT;
    char when[32];
    Str_t said = STR_INIT;
    const char *label;
    const char *from;
    size_t lines = 0U;
    size_t i;
    size_t k;

    for (i = 0U; i < r->n; i++) {
        if (sel[i] == 0U) {
            continue;
        }
        inbox_read(r, r->v[i].id, &in);
        label = r->v[i].in_gitshared ? str_cstr(&r->v[i].path) : r->v[i].id;
        str_reset(&said);
        for (k = 0U, from = str_znext(&in.from, NULL); k < in.oids.n;
             k++, from = str_znext(&in.from, from)) {
            if ((from == NULL) || (from[0] == '\0')) {
                from = "";
            }
            if (str_zhas(&said, from)) {
                continue;
            }
            str_addz(&said, from);
            if (from[0] != '\0') {
                printf(msg(MSG_WAIT_NEW_FROM), label, from);
            } else {
                printf(msg(MSG_WAIT_NEW), label);
            }
            putchar('\n');
            lines++;
        }
        inbox_free(&in); /* torna vuoto: si riusa */
        /* Il mutex del file passato a questa repo (D-147), che ancora
         * non lo sa: lock lo conferma. */
        if (mdir[0] != '\0') {
            mutex_peek(mdir, r->v[i].id, &m);
            if (str_eq(&m.holder, str_cstr(&r->top)) &&
                !mutex_acked(r, r->v[i].id, m.since)) {
                printf(msg(MSG_WAIT_MUTEX), label,
                       cmd_local_date(m.expires, when, sizeof when));
                putchar('\n');
                lines++;
            }
        }
    }
    mutex_free(&m);
    str_free(&said);
    return lines;
}

int cmd_wait(int argc, char **argv)
{
    Repo_t repo = REPO_INIT;
    Str_t dir = STR_INIT;
    Str_t mdir = STR_INIT;
    const SharedEntry_t *e;
    const char **pos = NULL;
    unsigned char *sel = NULL;
    unsigned long timeout = 0UL;
    time_t start;
    size_t npos = 0U;
    size_t nsel = 0U;
    size_t i;
    int has_timeout = 0;
    int end_opts = 0;
    int k;
    int rc = GS_EXIT_USAGE;
    eGsErr_t err;

    pos = xmalloc(((argc > 0) ? (size_t)argc : 1U) * sizeof *pos);
    for (k = 1; k < argc; k++) {
        if ((end_opts == 0) && (strcmp(argv[k], "--") == 0)) {
            end_opts = 1;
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

    rc = GS_EXIT_FATAL;
    err = repo_open(&repo);
    if (err != GS_OK) {
        msg_fatal((err == GS_ERR_NOT_REPO)  ? MSG_ERR_NOT_REPO
                  : (err == GS_ERR_FORMAT) ? cmd_gitshared_unreadable(&repo)
                                           : MSG_ERR_PROC,
                  "git");
        goto exit;
    }
    rc = GS_EXIT_ERROR;
    if (!inbox_root(str_cstr(&repo.top), &dir)) {
        msg_error(MSG_ERR_WAIT_NO_INBOX);
        goto exit;
    }

    /* Le voci da guardare: quelle indicate, o tutte quelle collegate. */
    sel = xmalloc((repo.n > 0U) ? repo.n : 1U);
    memset(sel, 0, (repo.n > 0U) ? repo.n : 1U);
    for (i = 0U; i < npos; i++) {
        e = cmd_pick_file(&repo, pos[i], "wait");
        if (e == NULL) {
            goto exit;
        }
        sel[(size_t)(e - repo.v)] = 1U;
        nsel++;
    }
    for (i = 0U; (npos == 0U) && (i < repo.n); i++) {
        e = &repo.v[i];
        if (e->in_gitshared && e->valid && e->in_config &&
            (e->pending == SHARED_PENDING_NONE)) {
            sel[i] = 1U;
            nsel++;
        }
    }
    if (nsel == 0U) {
        msg_error(MSG_ERR_WAIT_NONE);
        goto exit;
    }

    (void)mutex_dir(&repo, &mdir); /* "" se non si ricava: solo gli avvisi */
    start = time(NULL);
    for (;;) {
        if (report(&repo, sel, str_cstr(&mdir)) > 0U) {
            rc = GS_EXIT_OK;
            break;
        }
        if ((has_timeout != 0) &&
            (difftime(time(NULL), start) >= (double)timeout)) {
            puts(msg(MSG_WAIT_TIMEOUT));
            rc = GS_EXIT_NOT_YET;
            break;
        }
        sys_sleep_ms(WAIT_POLL_MS);
    }
    goto exit;

usage:
    fputs(msg(MSG_USAGE_WAIT), stderr);
    rc = GS_EXIT_USAGE;

exit:
    free(sel);
    free(pos);
    str_free(&mdir);
    str_free(&dir);
    repo_close(&repo);
    return rc;
}

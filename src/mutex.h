/*
 * mutex.h - mutex tra repo locali su un file shared (D-147, REQ-F-042).
 *
 * Un patto: chi vuole modificare un file shared ne prende il mutex, e
 * finche' lo tiene le altre repo aspettano in coda. Non blocca il file e
 * nessun altro comando lo guarda: da' ordine, non correttezza.
 *
 * Verita': un file per ID, <cartella>/<id>, in una cartella dell'utente
 * sulla macchina (mutex_dir). Una riga per chi lo tiene e una per ogni
 * repo in coda, nell'ordine della coda:
 *
 *     holder SP <da quando> SP <scadenza> SP <radice della repo> LF
 *     queue SP <ora della richiesta> SP <radice della repo> LF
 *
 * (tempi in secondi dal 1970). Mutex libero = il file non c'e': file e
 * cartella esistono solo finche' qualcuno tiene o aspetta.
 *
 * Si modifica come le ref di git: <id>.lock creato in esclusiva, il
 * contenuto nuovo scritto li', poi rinominato sul file. Un .lock piu'
 * vecchio di MUTEX_LOCK_STALE secondi e' abbandonato e si toglie.
 *
 * Scadenza: MUTEX_LEASE secondi da quando una repo lo riceve. Nessun
 * processo resta in attesa: chi legge la verita' applica le scadenze
 * passate, una dopo l'altra (la repo successiva lo riceve all'istante in
 * cui scade alla precedente), cosi' l'esito non dipende da chi legge.
 *
 * Vista: <repo>/.git/shared/mutex/<id>, una copia della verita' scritta
 * in questa repo e nei peer a ogni cambio, come gli avvisi (inbox.h): un
 * suggerimento, non stato (D-041). Serve a chi legge senza conoscere la
 * cartella, e a riconoscere due repo che guardano cartelle diverse.
 * <id>.held, solo in questa repo: il "da quando" del mutex che la repo sa
 * di tenere, scritto da mutex_lock e tolto da mutex_unlock.
 *
 * Dato scritto da altri processi (D-107): una riga che non rispetta la
 * forma, o piu' di GS_MUTEX_QUEUE_MAX repo in coda, e il file non vale.
 */
#ifndef GS_MUTEX_H
#define GS_MUTEX_H

#include <stddef.h>

#include "shared.h"
#include "str.h"

#define MUTEX_LEASE      600UL /* secondi: 10 minuti */
#define MUTEX_LOCK_STALE 5UL   /* secondi */

typedef struct {
    char *repo;       /* radice della repo */
    unsigned long at; /* ora della richiesta */
} MutexReq_t;

typedef struct {
    Str_t holder; /* radice della repo che lo tiene; "" = libero */
    unsigned long since;
    unsigned long expires;
    MutexReq_t *q; /* coda, la prima e' la prossima */
    size_t nq;
} Mutex_t;

#define MUTEX_INIT { STR_INIT, 0UL, 0UL, NULL, 0U }

void mutex_free(Mutex_t *m);

/* Posto della repo in coda; m->nq se non c'e'. */
size_t mutex_queued(const Mutex_t *m, const char *repo);

/* Adesso, in secondi dal 1970. */
unsigned long mutex_now(void);

/*
 * Cartella della verita': shared.mutexDir se detta (deve essere un path
 * assoluto), altrimenti quella dell'utente (Windows: %LOCALAPPDATA%\
 * git-shared\mutex; altrove $XDG_STATE_HOME o ~/.local/state, poi
 * git-shared/mutex). 0 se non si ricava; dir resta vuota.
 */
int mutex_dir(const Repo_t *r, Str_t *dir);

/* 1 se la repo riceve la vista: <top>/.git e' una cartella (come gli
 * avvisi, reportIdea B-50). */
int mutex_has_view(const char *top);

/*
 * La verita' com'e' adesso, con le scadenze applicate, senza prendere il
 * .lock e senza scrivere: per chi guarda (wait, lock --wait). Un file che
 * non c'e' o non vale: m libero.
 */
void mutex_peek(const char *dir, const char *id, Mutex_t *m);

/* La vista del file in questa repo, com'e' scritta: senza applicare le
 * scadenze. m libero se non c'e' o non vale. */
void mutex_view(const Repo_t *r, const char *id, Mutex_t *m);

/* 1 se questa repo sa gia' di tenere il mutex da `since` (<id>.held). */
int mutex_acked(const Repo_t *r, const char *id, unsigned long since);

typedef enum {
    MUTEX_TAKEN = 0, /* lock: ora e' di questa repo */
    MUTEX_RENEWED,   /* lock: lo era gia', scadenza rinnovata */
    MUTEX_QUEUED,    /* lock: di un'altra, questa e' in coda (*ahead) */
    MUTEX_RELEASED,  /* unlock: libero */
    MUTEX_PASSED,    /* unlock: passato a m->holder */
    MUTEX_WITHDRAWN, /* unlock: richiesta tolta dalla coda */
    MUTEX_NOT_HELD,  /* unlock: questa repo non lo tiene */
    MUTEX_EXPIRED,   /* unlock: lo teneva, e' scaduto (*expired_at) */
    MUTEX_MISMATCH,  /* lock: libero nella verita', di un'altra repo per
                      * la vista: cartelle diverse */
    MUTEX_FULL,      /* lock: coda piena */
    MUTEX_IO         /* cartella o file non si scrivono */
} eMutexRes_t;

/*
 * Prende il mutex del file per questa repo, o la mette in coda. m: la
 * verita' dopo l'operazione (per MUTEX_MISMATCH la vista). *ahead: quante
 * repo ha davanti, lei compresa chi lo tiene esclusa (0 = e' la prossima).
 */
eMutexRes_t mutex_lock(const Repo_t *r, const SharedEntry_t *e, const char *dir,
                       Mutex_t *m, size_t *ahead);

/*
 * Rilascia il mutex: alla prima repo in coda, o a `next` (radice di una
 * repo, che passa davanti a tutte; NULL = la prima in coda). Da una repo
 * in coda che non lo tiene, senza next, ritira la richiesta. m: la verita'
 * dopo l'operazione.
 */
eMutexRes_t mutex_unlock(const Repo_t *r, const SharedEntry_t *e, const char *dir,
                         const char *next, Mutex_t *m, unsigned long *expired_at);

/*
 * La repo smette di condividere il file (unlink): rilascia il mutex se lo
 * tiene, alla prima repo in coda, o ritira la richiesta se e' in coda,
 * come mutex_unlock. Se la repo non c'entra non scrive e non crea nulla:
 * MUTEX_NOT_HELD. m: la verita' dopo.
 */
eMutexRes_t mutex_leave(const Repo_t *r, const SharedEntry_t *e, Mutex_t *m);

/* Toglie dalla repo con radice top la vista del file e il segno del mutex
 * tenuto: il file non e' piu' condiviso li'. */
void mutex_forget(const char *top, const char *id);

#endif /* GS_MUTEX_H */

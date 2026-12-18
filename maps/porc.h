/*
 * porc.h - lettura di "git-shared status --porcelain -z" (D-119) per
 * git-shared-maps (D-123), git-shared-live (D-149) e git-shared-group
 * (D-158).
 *
 * maps non ricava stati: li legge dal core, cosi' non ci sono due motori
 * destinati a divergere (frontiera.md, "Git shared maps"). Qui si tiene
 * solo quello che la mappa mostra; le righe con parole chiave sconosciute
 * si ignorano, come chiede il patto di --porcelain.
 */
#ifndef GS_MAPS_PORC_H
#define GS_MAPS_PORC_H

#include <stddef.h>

#include "str.h"
#include "vec.h"

/* ID di un file shared: 32 cifre esadecimali (D-008). */
#define PORC_ID_LEN 32U
/* Un oid completo: SHA-1 (40) o SHA-256 (64). */
#define PORC_OID_MAX 64U

/* Un file shared come lo vede una repo. */
typedef struct {
    char id[PORC_ID_LEN + 1U]; /* "-" per una voce non valida senza ID */
    Str_t state;     /* parola chiave: aligned, to-apply, ... */
    Str_t path;      /* path nella repo (puo' essere vuoto) */
    Str_t name;      /* nome in .gitshared (puo' essere vuoto) */
    char tip[PORC_OID_MAX + 1U]; /* commit di refs/shared/<id>, "" se no */
    char tip_blob[PORC_OID_MAX + 1U]; /* il suo contenuto */
    char head[PORC_OID_MAX + 1U]; /* riga head: il file in HEAD, "" se no */
    char birth[PORC_OID_MAX + 1U]; /* riga birth (D-130), "" prima del primo
                                    * push */
    int suspended;   /* 1 se sospeso su questo branch */
    int invalid;     /* riga invalid: voce di .gitshared non valida */
    int chain_missing;
    Str_t peer_state; /* elenco compatto: same, behind, ..., gone */
    Str_t peer_path;  /* elenco compatto, stesso ordine */
    Str_t announced;  /* repo con una versione annunciata non in T */
    Str_t strangers;  /* repo non peer con una versione annunciata */
    Str_t to_merge;   /* repo con una versione da unire */
    Str_t pending_on; /* branch dove un'attesa aspetta il commit */
    size_t auth_changes; /* cambi di autorita' da decidere */
    /* Remoto (D-127): vuoti per un file solo locale. */
    Str_t creator;    /* riga creator */
    Str_t authority;  /* URL della riga authority */
    Str_t auth_cmp;   /* same, ahead, behind, diverged, unseen, missing */
    long long auth_seen; /* secondi dal 1970, 0 se mai vista */
    Str_t succession; /* righe heir, nell'ordine di successione */
    Str_t sovereigns; /* righe sovereign, dal piu' vecchio */
    Str_t desc_heir;  /* righe descent: l'erede della coppia k */
    Str_t desc_parent; /* righe descent-parent: il padre, stesso ordine */
    MapVec_t vec;     /* righe vector (status --vectors, D-145): il vettore
                       * di tip; vuoto se non c'e' */
    /* Mutex tra repo locali (D-147, D-148): vuoti se nessuno lo tiene. */
    Str_t mutex_holder;  /* riga mutex: la repo che lo tiene */
    unsigned long mutex_since;   /* da quando, secondi dal 1970 */
    unsigned long mutex_expires; /* scadenza, secondi dal 1970 */
    Str_t mutex_queue;   /* righe mutex-queue: le repo in coda, in ordine
                          * (elenco compatto) */
    Str_t mutex_asked;   /* per ognuna l'ora della richiesta, in cifre
                          * (elenco compatto, stesso ordine) */
} PorcFile_t;

/* Una repo: intestazione e file. */
typedef struct {
    Str_t top;       /* "# repo": radice, come rev-parse --show-toplevel */
    Str_t branch;    /* "# branch"; vuoto con "# detached" */
    int detached;
    PorcFile_t *files;
    size_t n;
    Str_t mutex_dir; /* "# mutex-dir" (D-148); vuoto se status non la dice */
} PorcRepo_t;

#define PORCREPO_INIT { STR_INIT, STR_INIT, 0, NULL, 0U, STR_INIT }

/*
 * Legge l'output di status --porcelain -z (record chiusi da NUL). 0 se
 * manca l'intestazione "# porcelain 1": formato sconosciuto o comando
 * fallito.
 */
int porc_parse(const char *buf, size_t len, PorcRepo_t *r);

void porc_free(PorcRepo_t *r);

/* Il file con quell'ID, o NULL. */
const PorcFile_t *porc_find(const PorcRepo_t *r, const char *id);

#endif /* GS_MAPS_PORC_H */

/*
 * rlist.h - le catene di una repo remota (D-131).
 *
 * "git shared ls <url>" e "git shared link <url> [<nome>]" non conoscono
 * gli ID dei file dell'URL: un solo fetch con un refspec a wildcard porta
 * tutte le sue refs/shared/<x> in ref temporanee di questo processo
 * (refs/shared-incoming/<x>/t<8 cifre>, peers_tmp_ref), senza ls-remote.
 * Di ogni catena si legge l'ultima versione: nome (dal messaggio,
 * "shared: <nome>"), creatore, autorita', nascita.
 *
 * Tutto cio' che si legge e' scritto da altri. Le catene che non si
 * possono collegare restano nell'elenco con il motivo: senza creatore (mai
 * pubblicate in remoto: arrivate con un push --mirror o a mano), o non
 * valide (ref che non e' un UUID, ultima versione senza "content", voci
 * dell'autorita' o degli eredi malformate, piu' di una nascita).
 *
 * La nascita e' quella che la catena dichiara: qui non si verifica contro
 * niente. Chi collega per nome la accetta solo se l'URL e' l'autorita'
 * dichiarata dalla catena (campo here; remoto-design §4.13).
 */
#ifndef GS_RLIST_H
#define GS_RLIST_H

#include <stddef.h>

#include "err.h"
#include "git.h"
#include "shared.h"
#include "str.h"

/* Perche' una catena non si puo' collegare. */
typedef enum {
    RLIST_OK = 0,
    RLIST_NO_CREATOR, /* mai pubblicata in remoto */
    RLIST_INVALID     /* non e' una catena valida */
} eRlistWhy_t;

typedef struct {
    Str_t ref;       /* la ref temporanea, in questa repo */
    Str_t rest;      /* il nome all'URL, dopo "refs/shared/" */
    char id[GS_ID_HEX_LEN + 1U]; /* l'UUID; "" se rest non lo e' */
    Oid_t tip;       /* l'ultima versione */
    Oid_t birth;     /* la nascita dichiarata dalla catena */
    Str_t name;      /* nome del file, ripulito per il terminale */
    Str_t creator;
    Str_t authority; /* l'ultimo sovrano, o il creatore */
    int sovereign;   /* l'autorita' e' un sovrano, non il creatore */
    int here;        /* l'autorita' e' l'URL letto (forma stretta, S-06) */
    eRlistWhy_t why;
} RlistChain_t;

typedef struct {
    RlistChain_t *v;
    size_t n;
    size_t cap;
} Rlist_t;

#define RLIST_INIT { NULL, 0U, 0U }

/*
 * Nome del file dal messaggio della versione v ("shared: <nome>"), senza
 * caratteri non stampabili (S-07); `fallback` se il messaggio non ha quella
 * forma o il nome e' vuoto. Nessun processo: una lettura dal cat-file.
 */
void rlist_version_name(GitBatch_t *b, const Oid_t *v, const char *fallback,
                        Str_t *name);

/*
 * Le catene di url, nell'ordine delle ref. Un comando di rete (fetch).
 * GS_ERR_GIT se la repo non si raggiunge: l'elenco resta vuoto e nessuna
 * ref resta nella repo. Una repo senza refs/shared/ da' un elenco vuoto.
 * Dopo l'uso: rlist_drop, che toglie le ref temporanee.
 */
eGsErr_t rlist_fetch(GitBatch_t *b, const char *url, Rlist_t *l);

/* Toglie le ref temporanee e libera l'elenco. */
void rlist_drop(Rlist_t *l);

/* L'ID firmato <uuid><nascita> della catena (valida). */
void rlist_signed_id(const RlistChain_t *c, Str_t *out);

#endif /* GS_RLIST_H */

/*
 * peers.h - le altre repo che usano un file shared (D-012, D-040).
 *
 * I peer sono radici di repo (path assoluti) in un elenco compatto
 * (str_addz). Le operazioni verso piu' peer partono tutte insieme e si
 * raccolgono dopo: il tempo totale e' quello del peer piu' lento, non la
 * somma (REQ-NF-007: 32 peer in meno di 1 s).
 *
 * Verso un peer si usa sempre --git-dir=<peer>/.git: se il peer non c'e'
 * piu', git non risale a una repo che contiene quella cartella.
 */
#ifndef GS_PEERS_H
#define GS_PEERS_H

#include <stdint.h>

#include "err.h"
#include "git.h"
#include "str.h"

/* Che cosa c'e' al path di un peer (prune, REQ-F-014). */
typedef enum {
    PEER_MEMBER = 0,  /* repo con la sezione [shared "<id>"] */
    PEER_LEFT,        /* repo che non condivide piu' il file */
    PEER_GONE,        /* nessuna repo a quel path */
    PEER_UNREACHABLE, /* la repo c'e' ma git non la legge (lock, permessi) */
    PEER_ONE_WAY      /* membro che non elenca questa repo tra i suoi peer
                       * (prune --one-way, D-118): non lo da' peers_check */
} ePeerState_t;

typedef struct {
    unsigned ok;
    unsigned rejected;    /* push rifiutato: il peer ha una versione nuova */
    unsigned unreachable; /* path inesistente, permessi, lock (REQ-F-008) */
} PeerTally_t;

/* Peer che la repo `repo` conosce per l'ID dato. GS_ERR_GIT se la repo
 * non e' raggiungibile. */
eGsErr_t peers_of(const char *repo, const char *id, Str_t *out);

/* Push di refs/shared/<id> a tutti i peer, senza forzare (D-040).
 * `label` identifica il file nei messaggi. */
void peers_push(const char *label, const char *id, const Str_t *peers,
                PeerTally_t *t);

/*
 * Fetch di refs/shared/<id> da tutti i peer in refs/shared-incoming/<id>/<k>
 * (k = posizione del peer). ok[k] = 1 se il fetch dal peer k e' riuscito.
 */
void peers_fetch(const char *label, const char *id, const Str_t *peers,
                 uint8_t *ok, PeerTally_t *t);

/* Ref temporanea del peer k: refs/shared-incoming/<id>/<k>. */
void peers_incoming_ref(Str_t *ref, const char *id, unsigned k);

/*
 * Ref temporanea di questo processo: refs/shared-incoming/<id>/t<8 cifre
 * esadecimali casuali, le stesse per tutto il processo>. Per crown e push
 * (B-SA3): con l'indice 0, due comandi sullo stesso ID in parallelo si
 * cancellerebbero la ref a vicenda, e quella di un link in attesa. prune
 * la toglie se resta.
 */
void peers_tmp_ref(Str_t *ref, const char *id);

/* Scrive `self` tra i peer di ogni peer (senza duplicati). label: il
 * file, nei messaggi (C-14). */
void peers_announce(const char *label, const char *id, const Str_t *peers,
                    const char *self, PeerTally_t *t);

/* Toglie `self` dai peer di ogni peer (unlink, REQ-F-003). Un peer che
 * non lo conosceva gia' piu' non e' un errore. */
void peers_forget(const char *label, const char *id, const Str_t *peers,
                  const char *self, PeerTally_t *t);

/* Stato di ogni peer (state[k], ePeerState_t), in parallelo. "Sparito"
 * solo se al path non c'e' piu' una cartella .git: un errore di git su
 * una repo che c'e' vale "irraggiungibile" (reportIdea B-07). */
void peers_check(const char *id, const Str_t *peers, uint8_t *state);

/* Come peers_check, ma leggendo .git/config del peer in C (D-139); con git,
 * tutti insieme, solo i peer che non si leggono con sicurezza (worktree,
 * reftable, configurazione strana). Solo per mostrare (status --peers):
 * prune e relocate, che tolgono peer, restano su peers_check. */
void peers_check_read(const char *id, const Str_t *peers, uint8_t *state);

/* Ultima versione (refs/shared/<id>) di ogni peer, senza fetch:
 * tips[k].len = 0 se il peer non ha la ref o non si legge. Le ref si
 * leggono dai file del peer (sciolte, packed-refs, D-139); con git solo i
 * peer che non si leggono con sicurezza. */
void peers_tips(const char *id, const Str_t *peers, Oid_t *tips);

/* Come peers_tips, ma solo dai file: nessun processo. tips[k].len = 0 anche
 * per un peer che si leggerebbe solo con git (chi chiama ha un'altra
 * strada: la ricezione, che per lui fa il fetch). */
void peers_tips_read(const char *id, const Str_t *peers, Oid_t *tips);

/* Tutto il file in out. 0 se non si apre (anche se non c'e') o non si
 * legge. */
int peers_file_read(const char *path, Str_t *out);

/*
 * Una ref di un'altra repo, dai file della sua cartella .git: prima il file
 * sciolto, poi packed-refs, come git. 1 trovata, 0 non c'e', -1 non si
 * capisce (una ref simbolica, un valore malformato): serve git. Chi chiama
 * ha gia' escluso reftable.
 */
int peers_ref_read(const char *git_dir, const char *ref, Oid_t *oid);

/* 1 se <repo>/.git esiste (cartella, o file di un worktree). */
int peers_repo_exists(const char *repo);

/* Avviso per un peer che non risponde: non c'e' piu' nessuna repo a quel
 * path ("not found", con prune come rimedio), o c'e' ma non si raggiunge. */
void peers_warn_unreachable(const char *label, const char *peer);

/* Espressione regolare (ERE) che riconosce esattamente a oppure b. */
void peers_value_regex(Str_t *out, const char *a, const char *b);

/* In ogni peer: la voce `old` (o `new`, se c'e' gia') diventa una sola
 * voce `new`; se nessuna delle due c'e', `new` si aggiunge (relocate). */
void peers_replace(const char *label, const char *id, const Str_t *peers,
                   const char *old, const char *new_path, PeerTally_t *t);

#endif /* GS_PEERS_H */

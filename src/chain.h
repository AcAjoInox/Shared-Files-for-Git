/*
 * chain.h - la catena delle versioni refs/shared/<id> (D-013, D-042).
 *
 * Ogni versione e' un commit il cui tree ha la voce a nome fisso
 * "100644 blob <oid>	content" (§6.3). Da quando il file e' in remoto
 * (D-103) il tree ha anche la voce "creator" e, da quando il file ha un
 * sovrano, la voce "sovereigns" (D-111, auth.h). Ogni versione nuova le
 * prende con l'unione a 3 vie dell'autorita' (auth_merge).
 */
#ifndef GS_CHAIN_H
#define GS_CHAIN_H

#include "auth.h"
#include "err.h"
#include "git.h"
#include "str.h"
#include "vector.h"

/*
 * 1 se la versione a e' antenata di c, o la stessa. Dai vettori (D-142),
 * senza processi, se le due versioni sono verificate; altrimenti dal grafo
 * (merge_is_ancestor, un processo).
 */
int chain_is_ancestor(GitBatch_t *b, const Oid_t *a, const Oid_t *c);

/* "refs/shared/<id>" in ref (che viene prima svuotata). */
void chain_ref(Str_t *ref, const char *id);

/*
 * Commit di versione con il blob dato e i genitori dati: parent = NULL per
 * la prima versione; parent2 != NULL per l'unione di due versioni (D-078).
 * Autore e data dell'utente (D-013), messaggio "shared: <name>". auth:
 * blob delle voci "creator" (D-103), "sovereigns" (D-111) e "heirs"
 * (D-114), ognuna solo se len > 0; NULL per nessuna. Non tocca nessuna ref.
 * Con la voce "signers" (D-133) il commit e' firmato in formato SSH con la
 * chiave di user.signingKey; se la chiave manca nasce non firmato, con un
 * avviso.
 * La voce "vector" (D-142, vector.h) si calcola qui dai genitori, letti da
 * b, e dall'asse che la repo ricorda per id. Quando la versione entra
 * nella catena, o esce dalla repo con un push, chi chiama lo dice con
 * vec_landed. id = NULL: un commit provvisorio che non e' una versione
 * della catena (l'unione in conflitto di update), senza vettore.
 */
eGsErr_t chain_commit(GitBatch_t *b, const char *id, const Oid_t *blob,
                      const Oid_t *parent, const Oid_t *parent2,
                      const AuthBlobs_t *auth, const char *name, Oid_t *out);

/* Come chain_commit, con il commit di origine (D-137): la riga
 * "From: <commit>" nel messaggio dice da quale commit della repo che
 * pubblica viene il contenuto. Lo scrivono publish e un'unione di update
 * che lascia il file di HEAD (U-23). from NULL o vuoto: nessuna riga. */
eGsErr_t chain_commit_from(GitBatch_t *b, const char *id, const Oid_t *blob,
                           const Oid_t *parent, const Oid_t *parent2,
                           const AuthBlobs_t *auth, const char *name,
                           const Oid_t *from, Oid_t *out);

/* Prima versione: chain_commit + ref creata solo se non esiste. */
eGsErr_t chain_create_first(GitBatch_t *b, const char *id, const Oid_t *blob,
                            const char *name);

/*
 * Blob di tutte le versioni raggiungibili da T, con entrambi i genitori
 * delle unioni (reportIdea B-46): out->v[0] = T, e ogni versione viene prima
 * dei suoi genitori (indici crescenti = piu' vecchie). Tra versioni nessuna
 * delle quali discende dall'altra l'ordine e' quello della visita: la linea
 * dei primi genitori prima di quella dei secondi. Tre domande per versione
 * sullo stesso processo cat-file: nessun processo nuovo. Catena assente:
 * lista vuota.
 */
eGsErr_t chain_blobs(GitBatch_t *b, const char *id, OidList_t *out);

/* Come chain_blobs, a partire da una ref qualunque (es. la ref temporanea
 * del fetch di link, D-062). */
eGsErr_t chain_blobs_ref(GitBatch_t *b, const char *ref, OidList_t *out);

/* Come chain_blobs_ref, e in commits (se non NULL) il commit di ogni
 * versione, nello stesso ordine: commits->v[i] ha il blob out->v[i]
 * (git shared log, D-120). */
eGsErr_t chain_versions_ref(GitBatch_t *b, const char *ref, OidList_t *out,
                            OidList_t *commits);

/* Come chain_versions_ref, e in par1/par2 (se non NULL) i genitori di ogni
 * versione nello stesso ordine (len 0 se mancano): il grafo per la base
 * (D-137). Nessun processo in piu': i genitori si chiedono gia'. */
eGsErr_t chain_graph_ref(GitBatch_t *b, const char *ref, OidList_t *out,
                         OidList_t *commits, OidList_t *par1, OidList_t *par2);

/*
 * La nascita (D-130): la versione con cui il file e' entrato in remoto,
 * cioe' una versione con la voce "creator" nessuno dei cui genitori ce
 * l'ha (una "versione d'ingresso"). In una catena della famiglia ce n'e'
 * una sola, e ogni versione con "creator" ne discende.
 *
 * chain_birth: la nascita della storia di tip. birth->len = 0 se nessuna
 * versione ha "creator" (file solo locale). GS_ERR_FORMAT se le versioni
 * d'ingresso sono piu' d'una (non e' una famiglia sola) o la storia supera
 * GS_SCAN_MAX versioni. Un processo (rev-list --parents) e una domanda al
 * cat-file per versione.
 */
eGsErr_t chain_birth(GitBatch_t *b, const Oid_t *tip, Oid_t *birth);

/* 1 se la versione v ha la voce "creator": una domanda al cat-file. */
int chain_has_creator(GitBatch_t *b, const Oid_t *v);

/*
 * 1 se la storia di tip e' della famiglia della nascita `birth` (D-130):
 * birth e' l'unica versione d'ingresso, quindi ogni versione con
 * "creator", e tip se ce l'ha, ne discende. 0 altrimenti, anche se tip non
 * ha nessuna versione con "creator" o la storia non si legge.
 */
int chain_family(GitBatch_t *b, const Oid_t *tip, const Oid_t *birth);

/*
 * 1 se le versioni nuove tra base (esclusa, gia' della famiglia) e tip,
 * che ne discende, non aprono un'altra famiglia (D-130): ognuna ha
 * "creator" e almeno un genitore che ce l'ha. Il caso normale, un
 * fast-forward di una o due versioni: un processo (rev-list base..tip).
 */
int chain_family_range(GitBatch_t *b, const Oid_t *base, const Oid_t *tip);

#endif /* GS_CHAIN_H */

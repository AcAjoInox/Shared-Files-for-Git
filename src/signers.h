/*
 * signers.h - le firme delle versioni (D-133).
 *
 * Un file nato con "git shared push --sign" ha nel tree di ogni versione,
 * dalla nascita, la voce "signers": un blob con una riga per chiave,
 *
 *     <url di chi la possiede> TAB <ratified|pending> TAB <chiave pubblica> LF
 *
 * dove la chiave e' "<tipo> <base64>", come in un file .pub di SSH senza
 * il commento. L'URL e' vuoto per un editore senza un posto nella linea
 * di successione ("git shared signers add" senza --owner). Le chiavi
 * iniziali stanno nella nascita, che l'ID firmato garantisce (D-130):
 * niente TOFU. Un file nato senza la voce resta senza.
 *
 * Ogni versione di un file firmato e' un commit firmato in formato SSH
 * (git commit-tree -S, gpg.format=ssh, chiave di user.signingKey).
 *
 * Regola di verifica. Una versione vale se e' firmata da una chiave
 * "ratified" dei signers del genitore che la governa: il suo genitore, o
 * per un'unione il primo dei due la cui voce ammette quella firma (di
 * solito il primo; il secondo quando un signer unisce versioni che da sole
 * non valgono: quelle di un lettore, o le sue di prima della ratifica). E'
 * il signer che risponde del contenuto dell'unione; la storia dell'altro
 * genitore non si verifica. Se la voce cambia rispetto a quel genitore:
 *   - solo ratifiche (pending -> ratified) o chiavi pending tolte: una
 *     chiave ratified qualunque;
 *   - iscrizione di un erede (D-114): una sola riga nuova, pending, con
 *     l'URL dell'erede che la stessa versione aggiunge a "heirs", stesso
 *     contenuto e stessa autorita': firmata dalla chiave che aggiunge. E'
 *     l'unica eccezione, e quella chiave non firma altro finche' un signer
 *     non la ratifica;
 *   - ogni altro cambio (chiave ratified aggiunta o tolta, URL cambiato):
 *     una chiave ratified il cui URL e' l'autorita' del genitore.
 * Una versione senza la voce, in un file che ce l'ha, non vale mai.
 * La nascita non si verifica: la fissa l'ID firmato.
 *
 * Dato scritto da altri (D-107): una riga malformata, un URL che non si
 * puo' usare, una chiave che non ha la forma di una chiave SSH, un blob
 * troppo grande rendono la voce non valida (signers_read ritorna
 * GS_ERR_FORMAT), e la versione che la porta non vale.
 *
 * Solo comandi git (D-017): git log --format=%G? con un file di chiavi
 * ammesse (gpg.ssh.allowedSignersFile) scritto qui e cancellato subito.
 * Valgono solo le firme SSH: una firma OpenPGP o X.509 non vale mai.
 */
#ifndef GS_SIGNERS_H
#define GS_SIGNERS_H

#include <stddef.h>

#include "err.h"
#include "git.h"
#include "str.h"

#define SIGNERS_MAX     64U   /* chiavi nella voce */
#define SIGNERS_KEY_MAX 2048U /* caratteri di una chiave pubblica */

typedef struct {
    Str_t url;  /* di chi la possiede; "" = nessuna repo */
    Str_t key;  /* "<tipo> <base64>" */
    unsigned char ratified; /* 0 = pending */
} Signer_t;

typedef struct {
    Signer_t *v;
    size_t n;
} Signers_t;

#define SIGNERS_INIT { NULL, 0U }

void signers_free(Signers_t *s);

/* Chiavi del blob (len = 0: nessuna). GS_ERR_FORMAT se la voce non e'
 * valida: s resta vuota. */
eGsErr_t signers_read(GitBatch_t *b, const Oid_t *blob, Signers_t *s);

/* Scrive nella repo il blob della voce; nessuna chiave: blob->len = 0. */
eGsErr_t signers_write(const Signers_t *s, Oid_t *blob);

/* Blob della voce "signers" della versione v; len = 0 se non c'e'. Una
 * domanda al cat-file. */
void signers_blob(GitBatch_t *b, const Oid_t *v, Oid_t *blob);

/* La riga della chiave, NULL se non c'e'. */
Signer_t *signers_find(const Signers_t *s, const char *key);

/* Aggiunge una riga in fondo. */
void signers_add(Signers_t *s, const char *url, int ratified, const char *key);

/* Toglie la riga k. */
void signers_drop(Signers_t *s, size_t k);

/* 1 se una riga ha l'URL dato (in forma normale); url "" non vale mai. */
int signers_has_url(const Signers_t *s, const char *url);

/*
 * Chiave pubblica in forma normale, "<tipo> <base64>", da un testo che la
 * contiene (una riga di un file .pub, con o senza commento). 0 se il testo
 * non e' una chiave SSH.
 */
int signers_key_norm(const char *text, Str_t *key);

/* Chiave scritta dall'utente: la chiave stessa, o il path di un file .pub. */
int signers_key_arg(const char *arg, Str_t *key);

/*
 * La chiave pubblica con cui questo utente firma: user.signingKey, una
 * chiave scritta per esteso ("key::ssh-..." o "ssh-...") o il path di una
 * chiave, privata (si legge <path>.pub) o pubblica. NULL se non c'e' o non
 * si legge. Un processo, una volta per comando.
 */
const char *signers_own_key(void);

/* Forma breve di una chiave per i messaggi: tipo e ultimi caratteri. */
void signers_key_short(const char *key, Str_t *out);

/*
 * Verifica delle firme (regola in testa) delle versioni di tip che la
 * storia di `trusted` non contiene, lungo i genitori che governano.
 * trusted: una versione gia' fidata (T), NULL o len 0 se non c'e'. birth:
 * la nascita nota (len 0 se nessuna): la storia deve passare da li'.
 * signed_base: 1 se il file si sa firmato (trusted o la nascita hanno la
 * voce): allora tip deve averla. In *bad la piu' vecchia versione che non
 * vale; len = 0 se valgono tutte. In *good (se non NULL) la versione
 * valida subito sotto, se e' anche lei nuova (fuori dalla storia di
 * trusted): fin li' si puo' arrivare; len = 0 se non c'e'. git_dir: dove
 * scrivere il file temporaneo delle chiavi ammesse. Processi: un rev-list
 * e un git log per ogni insieme diverso di chiavi (di solito uno).
 * GS_ERR_GIT se git fallisce: *bad = tip.
 */
eGsErr_t signers_verify(GitBatch_t *b, const char *git_dir, const Oid_t *tip,
                        const Oid_t *trusted, const Oid_t *birth, int signed_base,
                        Oid_t *bad, Oid_t *good);

#endif /* GS_SIGNERS_H */

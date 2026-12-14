/*
 * events.h - registro degli eventi di una repo (D-149, REQ-F-044).
 *
 * Ogni comando che cambia qualcosa di un file shared aggiunge una riga a
 * <repo>/.git/shared/events, che legge chi guarda le repo dal vivo
 * ("git shared live", REQ-F-045):
 *
 *     <n> SP <ms> SP <evento> SP <id> SP <attore> [SP <campi>] LF
 *
 *   n       numero dell'evento nella repo, da 1, crescente: chi legge
 *           chiede gli eventi dopo l'ultimo che ha visto;
 *   ms      ora, in millisecondi dal 1970 (UTC);
 *   evento  lock, renew, queue <posto>, withdraw, pass <repo>, unlock
 *           (mutex, D-147); publish <versione>; update <versione> <modo>
 *           con modo ff, merge, conflict, ours o theirs; link, unlink;
 *   attore  GIT_SHARED_ACTOR (es. il nome di un agente), "-" se manca:
 *           al piu' EVENTS_ACTOR_MAX caratteri ASCII stampabili, gli
 *           altri diventano '_'.
 *
 * <repo> e' l'ultimo campo e puo' contenere spazi. publish e' la nascita
 * di una versione: quella di un'unione nasce con update (merge, ours), e
 * il publish che poi la annuncia non e' un evento. La scadenza di un mutex
 * non e' un evento: nessun comando la vede accadere.
 *
 * Quando events arriva a GS_EVENTS_FILE_MAX righe diventa events.1 (quello
 * di prima si perde): restano sempre gli ultimi eventi, al piu'
 * GS_EVENTS_MAX. Il numero dell'ultimo evento si legge dalla coda del
 * file, senza leggerlo tutto.
 *
 * Una riga, una scrittura in aggiunta, senza fsync e senza lock: due
 * comandi nello stesso istante nella stessa repo possono dare lo stesso
 * numero. Il registro e' un suggerimento per chi guarda, non stato
 * (D-041): un errore non ferma il comando e non si dice. Le repo con .git
 * file (B-50) non hanno registro.
 */
#ifndef GS_EVENTS_H
#define GS_EVENTS_H

#include "str.h"

#define EVENTS_ACTOR_MAX 64U

/*
 * Aggiunge l'evento `event` del file `id` al registro della repo con
 * radice `top`. fmt (NULL = nessuno): i campi dopo l'attore, come printf.
 */
void events_add(const char *top, const char *event, const char *id,
                const char *fmt, ...) GS_PRINTF(4, 5);

#endif /* GS_EVENTS_H */

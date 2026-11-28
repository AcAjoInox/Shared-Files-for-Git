/*
 * remote.h - la parte remota di git-shared-maps (--remote, --all; D-127).
 *
 * Senza rete: tutto dalla catena locale, come la dicono
 * "git-shared status --porcelain" (creator, authority, heir, sovereign,
 * descent, descent-parent) e "git-shared log --porcelain --no-receive"
 * (le righe creator e authority, con la data della versione). Per ogni
 * gruppo di file con lo stesso albero e la stessa storia dell'autorita':
 * i file con il confronto di T con l'ultima versione vista, l'albero della
 * discendenza (creatore alla radice, eredi 1 e 2 di ogni padre, sovrani,
 * autorita', ordine di successione tra parentesi quadre) e la cronologia.
 * Poi le anomalie del remoto. I lettori non si vedono mai (R-07).
 */
#ifndef GS_MAPS_REMOTE_H
#define GS_MAPS_REMOTE_H

#include <stddef.h>

#include "porc.h"

/* Un file con creatore, come lo vede una repo della mappa. */
typedef struct {
    const PorcFile_t *f;
    const char *head; /* intestazione del file (nome), gia' ripulita */
    const char *top;  /* radice della repo da cui lo si vede */
    const char *who;  /* la repo nelle anomalie: "this repository", "../B" */
    const char *where; /* "" per la repo corrente, altrimenti "../B" */
} RemoteFile_t;

/*
 * Stampa la parte remota per n file (n > 0). exe: il git-shared da
 * lanciare per log. auth_changes: anche i cambi di autorita' da decidere
 * tra le anomalie (con --all li dice gia' la parte locale). 1 se tutto si
 * e' letto, 0 se la storia di qualche file non si e' potuta leggere.
 */
int remote_print(const char *exe, const RemoteFile_t *files, size_t n,
                 int auth_changes);

#endif /* GS_MAPS_REMOTE_H */

/*
 * suggest.h - suggerimenti per un comando scritto male ("did you mean").
 *
 * Distanza di Damerau-Levenshtein nella variante OSA (optimal string
 * alignment: ogni sottostringa si modifica al piu' una volta), con costi
 * pesati sulla tastiera QWERTY. I costi sono in mezze modifiche, interi:
 *
 *   inserimento, cancellazione, scambio di due vicine      2
 *   sostituzione con un tasto lontano                      2
 *   sostituzione con un tasto adiacente (q/w, n/m, a/q)    1
 *   stessa lettera, maiuscola invece di minuscola          0
 *
 * Un candidato e' plausibile se la distanza non supera un terzo della
 * lunghezza della parola scritta (in mezze modifiche: 2 * len / 3), cosi'
 * le parole corte non pescano a caso ("rm" e "ls" sono a 2 modifiche).
 * Se la parola e' l'inizio di un solo candidato, il suggerimento e' quello.
 */
#ifndef GS_SUGGEST_H
#define GS_SUGGEST_H

#include <stddef.h>

/* Parole piu' lunghe non si confrontano: nessun suggerimento. */
#define SUGGEST_LEN_MAX 64U

/* Distanza OSA pesata tra a e b in mezze modifiche; SUGGEST_FAR se una
 * delle due supera SUGGEST_LEN_MAX caratteri. */
#define SUGGEST_FAR ((unsigned)-1)
unsigned suggest_distance(const char *a, const char *b);

/*
 * Candidati piu' vicini a word tra i names[0..n-1]: i loro indici in
 * out[0..out_max-1], nell'ordine di names. Restituisce quanti sono: 0 se
 * nessuno e' plausibile, piu' di uno a pari distanza.
 */
size_t suggest_pick(const char *word, const char *const *names, size_t n,
                    size_t *out, size_t out_max);

#endif /* GS_SUGGEST_H */

/*
 * out.h - stampa comune alle parti di git-shared-maps (D-123, D-127, D-141).
 */
#ifndef GS_MAPS_OUT_H
#define GS_MAPS_OUT_H

#include <stddef.h>

#include "str.h"
#include "term.h"

/* Larghezza a schermo di un testo UTF-8: un carattere per sequenza. */
size_t out_width(const char *s);

/* n spazi. */
void out_pad(size_t n);

/* s colorato, poi spazi fino a larghezza w. */
void out_cell(eTermColor_t c, const char *s, size_t w);

/*
 * Titolo di una sezione: "TITOLO  <sommario>", il titolo in grassetto;
 * prima una riga vuota, tranne per la prima sezione.
 */
void out_section(const char *title, const char *fmt, ...) GS_PRINTF(2, 3);

/*
 * Un'anomalia di <testa> (un file, ".gitshared", una repo), raccolta per
 * la sezione finale. Un comando tra parentesi alla fine del testo,
 * "(git shared ...)", va su una riga a parte. Testi gia' ripuliti.
 */
void out_anomaly(const char *head, const char *fmt, ...) GS_PRINTF(2, 3);

/* La sezione ANOMALIES: le anomalie raccolte, per testa, o "none". */
void out_anomalies_print(void);

#endif /* GS_MAPS_OUT_H */

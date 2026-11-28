/*
 * out.h - stampa comune alle parti di git-shared-maps (D-123, D-127).
 */
#ifndef GS_MAPS_OUT_H
#define GS_MAPS_OUT_H

#include <stddef.h>

#include "str.h"

/* Larghezza a schermo di un testo UTF-8: un carattere per sequenza. */
size_t out_width(const char *s);

/* n spazi. */
void out_pad(size_t n);

/*
 * Una riga di anomalia, "  <testa>: <testo>"; la prima di un blocco
 * (*count == 0) e' preceduta da "anomalies:". Testi gia' ripuliti.
 */
void out_anomaly(size_t *count, const char *head, const char *fmt, ...)
    GS_PRINTF(3, 4);

/* Fine di un blocco di anomalie: "no anomalies" se non ce n'erano. */
void out_anomalies_end(size_t count);

#endif /* GS_MAPS_OUT_H */

/*
 * vec.h - il vettore delle versioni (D-142) come lo legge git-shared-maps
 * dalle righe "vector" di status --porcelain --vectors (D-145).
 *
 * maps usa solo utils/ e non src/: le quattro operazioni sul vettore sono
 * riscritte qui sugli assi come testo. Hanno lo stesso significato di
 * vec_cmp, vec_meet, vec_join e vec_ahead di src/vector.h (D-143): il test
 * t0055 confronta le due risposte sulle stesse versioni.
 */
#ifndef GS_MAPS_VEC_H
#define GS_MAPS_VEC_H

#include <stddef.h>

#include "str.h"

/* Nome di un asse: un oid completo, SHA-1 (40) o SHA-256 (64). */
#define MV_AXIS_MAX 64U
/* Assi al piu' in un vettore, come nel core (REQ-NF-011). */
#define MV_AXES_MAX 4096U

typedef struct {
    char axis[MV_AXIS_MAX + 1U];
    unsigned long n;  /* contatore */
    unsigned long at; /* data dell'ultimo contributo, dichiarata */
    char *author;     /* autore dichiarato di chi ha fondato l'asse; "" */
} MvAxis_t;

typedef struct {
    MvAxis_t *v; /* nell'ordine di nascita degli assi */
    size_t n;
} MapVec_t;

#define MAPVEC_INIT { NULL, 0U }

typedef enum {
    MV_EQUAL = 0, /* stesse componenti */
    MV_BEFORE,    /* a e' contenuto in b */
    MV_AFTER,     /* a contiene b */
    MV_DIVERGED
} eMvRel_t;

void mv_free(MapVec_t *v);

/* Aggiunge un asse in fondo; 0 se il nome non vale, c'e' gia' o gli assi
 * sono troppi (il vettore resta com'era). */
int mv_add(MapVec_t *v, const char *axis, unsigned long n, unsigned long at,
           const char *author);

/* Componente sull'asse; 0 se non c'e'. */
unsigned long mv_get(const MapVec_t *v, const char *axis);

eMvRel_t mv_cmp(const MapVec_t *a, const MapVec_t *b);

/* dst = massimo per componente; gli assi nuovi in fondo. */
void mv_join(MapVec_t *dst, const MapVec_t *src);

/* dst = minimo per componente; un asse che src non ha esce. Su un asse
 * vale la data di chi ha il contatore piu' basso. */
void mv_meet(MapVec_t *dst, const MapVec_t *src);

/* Quante versioni a ha e b no; in out (svuotato prima, puo' essere NULL)
 * una componente per asse con la differenza. Si ferma a ULONG_MAX. */
unsigned long mv_ahead(const MapVec_t *a, const MapVec_t *b, MapVec_t *out);

/* Somma dei contatori; si ferma a ULONG_MAX. */
unsigned long mv_total(const MapVec_t *v);

#endif /* GS_MAPS_VEC_H */

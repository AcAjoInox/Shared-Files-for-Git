/*
 * group.h - la visita del gruppo di repo, comune a git-shared-maps (D-123)
 * e git-shared-live (D-149, REQ-F-045).
 *
 * Si parte dalla repo corrente e si seguono i peer di ogni file, un
 * livello alla volta, con fino a MAPS_PARALLEL repo lette insieme: in
 * ogni repo "git-shared status --porcelain -z --peers --no-receive
 * --vectors" (porc.h). Le repo si riconoscono dal path in forma normale
 * (separatore '/', minuscole su Windows): quello con cui si raggiungono e
 * la radice che dicono di avere.
 */
#ifndef GS_MAPS_GROUP_H
#define GS_MAPS_GROUP_H

#include <stddef.h>

#include "err.h"
#include "porc.h"
#include "proc.h"
#include "str.h"

/* Repo al piu' nella mappa: 32 peer per file (REQ-NF-011) per qualche
 * file bastano a riempirla. */
#define MAPS_MAX_REPOS 256U
/* Repo lette insieme: un processo ciascuna. */
#define MAPS_PARALLEL 16U

#ifdef _WIN32
#define EXE_SUFFIX ".exe"
#else
#define EXE_SUFFIX ""
#endif

typedef struct {
    Str_t via;     /* path con cui la si raggiunge; "" per la prima */
    Str_t key;     /* via in forma normale */
    Str_t top_key; /* "# repo" in forma normale, dopo la lettura */
    Str_t label;   /* come si mostra */
    PorcRepo_t porc;
    int ok;        /* status ha risposto con il formato atteso */
    int dup;       /* la stessa repo di una prima, raggiunta da un altro path */
} MapRepo_t;

typedef struct {
    MapRepo_t *v;
    size_t n;
    int truncated; /* altre repo oltre MAPS_MAX_REPOS */
} Map_t;

/* Forma normale di un path per i confronti: '/', senza '/' finali,
 * minuscole su Windows (come i path dei peer in REQ-F-024). */
void map_norm_path(const char *p, Str_t *out);

/* Aggiunge una repo da leggere, raggiunta con il path via. */
MapRepo_t *map_add(Map_t *m, const char *via);

void map_free(Map_t *m);

/* La repo con quel path (via o radice, in forma normale), o NULL. */
MapRepo_t *map_find(const Map_t *m, const char *path);

/* I peer della repo ri non ancora nella mappa, aggiunti in coda. */
void map_discover(Map_t *m, size_t ri);

/* Avvia status in una repo (cambia la cartella corrente del processo).
 * dir = NULL: la cartella corrente. */
eGsErr_t map_status_start(const char *exe, const char *dir, unsigned flags,
                          Proc_t *p);

/* Legge l'uscita di status in r (r->ok, r->porc, r->top_key); il codice
 * di uscita in *code. */
void map_status_finish(Proc_t *p, int started, MapRepo_t *r, int *code);

/*
 * Visita: la repo corrente, poi (follow) un livello di peer alla volta.
 * GS_OK se la repo corrente ha risposto; *code e' il codice di status se
 * non ha risposto.
 */
eGsErr_t map_explore(Map_t *m, const char *exe, int follow, int *code);

/* git-shared accanto a questo eseguibile, se c'e'; altrimenti dal PATH. */
void map_core_exe(Str_t *exe);

#endif /* GS_MAPS_GROUP_H */

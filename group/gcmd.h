/*
 * gcmd.h - i comandi di git-shared-group (D-150...D-158).
 */
#ifndef GS_GROUP_GCMD_H
#define GS_GROUP_GCMD_H

#include "gcore.h"

/* Opzioni dei comandi. */
typedef struct {
    const char *label;   /* --label; NULL = non detta */
    const char *note;    /* --note */
    const char *message; /* -m */
    int commit;          /* -c, o -m */
    int force;           /* -f */
    int porcelain;
    int eol;             /* '\n', o NUL con -z */
} GOpts_t;

/*
 * Ogni comando riceve gli argomenti dopo le opzioni e ritorna il codice di
 * uscita; gli errori sono gia' stampati. c e' gia' aperto (gcore_open).
 */
int gcmd_create(GCore_t *c, const GOpts_t *o, char *const *args, size_t n);
int gcmd_publish(GCore_t *c, const GOpts_t *o, char *const *args, size_t n);
int gcmd_add(GCore_t *c, const GOpts_t *o, char *const *args, size_t n);
int gcmd_rm(GCore_t *c, const GOpts_t *o, char *const *args, size_t n);
int gcmd_status(GCore_t *c, const GOpts_t *o, char *const *args, size_t n);
int gcmd_link(GCore_t *c, const GOpts_t *o, char *const *args, size_t n);
int gcmd_update(GCore_t *c, const GOpts_t *o, char *const *args, size_t n);

/* Il gruppo indicato dall'utente: il file shared, con l'errore stampato e
 * NULL se il path non e' un file del gruppo di questa repo. */
const PorcFile_t *gcmd_find_group(const GCore_t *c, const char *user);

/* Il gruppo su cui lavora un comando: args[0], o con n = 0 l'unico della
 * repo. NULL con l'errore stampato. */
const PorcFile_t *gcmd_pick_group(const GCore_t *c, char *const *args, size_t n);

#endif /* GS_GROUP_GCMD_H */

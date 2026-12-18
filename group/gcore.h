/*
 * gcore.h - il dialogo di git-shared-group con git shared e con git.
 *
 * Lo strato non ricava stati e non tocca catene, .gitshared ne' avvisi
 * (D-158): legge "git-shared status --porcelain -z" e "git-shared compare
 * --porcelain", e per agire lancia i comandi di git shared. Con git fa solo
 * cio' che farebbe l'utente a mano con il file del gruppo: leggerlo da
 * HEAD, metterlo in staging, committarlo.
 */
#ifndef GS_GROUP_GCORE_H
#define GS_GROUP_GCORE_H

#include "gfile.h"
#include "porc.h"
#include "str.h"

typedef struct {
    Str_t exe;       /* git-shared, accanto a questo eseguibile o dal PATH */
    Str_t prefix;    /* cartella da cui si e' lanciato, relativa alla radice */
    PorcRepo_t porc; /* la repo, come la dice status */
    Str_t dirty;     /* path diversi da HEAD (working tree o index), elenco
                      * compatto, se dirty_read */
    int dirty_read;
} GCore_t;

#define GCORE_INIT { STR_INIT, STR_INIT, PORCREPO_INIT, STR_INIT, 0 }

/*
 * Legge lo stato della repo (status riceve le versioni annunciate, come
 * sempre) e si sposta nella sua radice: da qui ogni path e' relativo alla
 * radice. 0, o il codice di uscita con l'errore gia' stampato.
 */
int gcore_open(GCore_t *c);
void gcore_free(GCore_t *c);

/* Rilegge lo stato della repo; con peers anche i peer di ogni file
 * (peer_path). I puntatori ai file letti prima non valgono piu'. 0, o il
 * codice di uscita con l'errore gia' stampato. */
int gcore_status(GCore_t *c, int peers);

/* Path dell'utente, relativo alla cartella da cui ha lanciato il comando o
 * assoluto, in path relativo alla radice. 0 se e' fuori dalla repo. */
int gcore_path(const GCore_t *c, const char *user, Str_t *out);

/* Un path relativo alla radice come lo si scrive in un comando dalla
 * cartella dell'utente: "can.h" o "../inc/can.h" da dentro "lib/". */
void gcore_user_path(const GCore_t *c, const char *path, Str_t *out);

/* Il file shared con quel path (relativo alla radice), o NULL. Su Windows
 * anche con maiuscole diverse. */
const PorcFile_t *gcore_file(const GCore_t *c, const char *path);

/* Lo stesso in un'altra repo. */
const PorcFile_t *gcore_file_in(const PorcRepo_t *r, const char *path);

/* Uguali come path: su Windows anche con maiuscole diverse. */
int gcore_path_same(const char *a, const char *b);

/* 1 se il path e' diverso da HEAD, nel working tree o nell'index. */
int gcore_dirty(GCore_t *c, const char *path);

/* Lancia git-shared con gli argomenti dati (args[0] e' il sottocomando,
 * NULL in fondo) e, se print, stampa la sua uscita; gli errori passano
 * sempre. Il suo codice di uscita. */
int gcore_run(const GCore_t *c, const char *const args[], int print);

/* Lo stesso, con l'uscita in out invece che a schermo. */
int gcore_capture(const GCore_t *c, const char *const args[], Str_t *out);

/* Lo stesso, con un testo sullo stdin del comando. La sua uscita non si
 * stampa; gli errori passano. */
int gcore_run_in(const GCore_t *c, const char *const args[], const Str_t *in);

/* Contenuto del blob "<rev>" ("HEAD:<path>", ":2:<path>"). 0 se non c'e'. */
int gcore_blob(const char *rev, Str_t *out);

/* Tutto il file del working tree. 0 se non si legge. */
int gcore_read(const char *path, Str_t *out);

/* Scrive il file e lo mette in staging; se era in conflitto, e' la sua
 * risoluzione. 0 con l'errore stampato. */
int gcore_write(const char *path, const Str_t *text);

/* Lancia git con gli argomenti dati (NULL in fondo) su un elenco compatto
 * di path. 1 se e' riuscito (altrimenti git ha gia' detto perche'). */
int gcore_git_paths(const char *const args[], const Str_t *paths);

/* Commit dei soli path dati (elenco compatto). 0 se fallisce (git ha gia'
 * detto perche'). */
int gcore_commit(const char *message, const Str_t *paths);

/* La versione in HEAD rispetto a quella dichiarata dal gruppo. */
typedef enum {
    GREL_SAME = 0,
    GREL_AHEAD,
    GREL_BEHIND,
    GREL_DIVERGED,
    GREL_UNKNOWN /* la versione dichiarata qui non c'e' */
} eGRel_t;

/* from (puo' essere NULL) riceve la versione da cui parte il file in HEAD,
 * "" se non si sa. */
eGRel_t gcore_relation(const GCore_t *c, const char *path, const char *declared,
                       char from[PORC_OID_MAX + 1U]);

/* Il commit della versione da cui parte il file in HEAD, per un file
 * che non e' all'ultima (to-apply). 0 se non si ricava. */
int gcore_base(const GCore_t *c, const char *path, char out[PORC_OID_MAX + 1U]);

/* I file shared il cui contenuto e' un file del gruppo: indice del primo
 * da from in poi, c->porc.n se non ce ne sono altri. */
size_t gcore_next_group(const GCore_t *c, size_t from);

/* Messaggi: "error: ..." su stderr, con a capo. */
void gcore_error(const char *fmt, ...) GS_PRINTF(1, 2);

#endif /* GS_GROUP_GCORE_H */

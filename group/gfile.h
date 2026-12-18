/*
 * gfile.h - il file del gruppo (D-151, D-152): lettura, scrittura, check.
 *
 *   # git-shared group 1
 *   check <oid delle righe member>
 *   label v1.2                              facoltativa
 *   note test HIL ok, build 412             facoltativa
 *   member <id> <nascita> <versione> <blob> <path>
 *                                           una per membro, per id crescente
 *
 * Una versione del gruppo e' la combinazione esatta delle versioni dei suoi
 * file che qualcuno ha dichiarato buona. <nascita> e' quella del file
 * (D-130): con l'id da' l'ID firmato, con cui chi riceve il gruppo da un
 * remoto scarica anche i membri (D-164); tutti zeri se il file non era
 * ancora stato inviato a un remoto. <path> e' relativo alla cartella
 * del file del gruppo. check e' il nome che git darebbe a un blob con le
 * sole righe member: due combinazioni diverse hanno check diversi sulla
 * stessa riga, quindi due versioni in parallelo sono sempre un conflitto,
 * mai un'unione silenziosa. label e note ne restano fuori.
 *
 * Il file arriva da altre repo: tutto cio' che non e' nella forma scritta
 * da gfile_format si rifiuta (path assoluti, "..", ".git", righe fuori
 * posto, id o path doppi).
 */
#ifndef GS_GROUP_GFILE_H
#define GS_GROUP_GFILE_H

#include <stddef.h>

#include "porc.h"
#include "str.h"

/* Membri al piu' in un gruppo. */
#define GFILE_MEMBERS_MAX 4096U
/* Lunghezza massima di un path (GS_PATH_MAX del core, REQ-NF-011). */
#define GFILE_PATH_MAX 4096U
/* Lunghezza massima di label e note, in byte. */
#define GFILE_TEXT_MAX 1000U

/* Un membro. */
typedef struct {
    char id[PORC_ID_LEN + 1U];
    char birth[PORC_OID_MAX + 1U];   /* tutti zeri: non ancora nata */
    char version[PORC_OID_MAX + 1U]; /* commit della versione */
    char blob[PORC_OID_MAX + 1U];    /* il suo contenuto */
    Str_t path; /* relativo alla cartella del file del gruppo */
} GMember_t;

typedef struct {
    Str_t label; /* "" se non c'e' */
    Str_t note;
    GMember_t *v; /* per id crescente */
    size_t n;
    char check[PORC_OID_MAX + 1U]; /* quello scritto nel file */
    int check_ok; /* 1 se e' quello delle righe member */
} GFile_t;

#define GFILE_INIT { STR_INIT, STR_INIT, NULL, 0U, "", 0 }

void gfile_free(GFile_t *g);

/* 1 se il testo comincia come un file del gruppo, di qualunque versione
 * del formato. */
int gfile_is_group(const char *text);

/*
 * 1 se il nome (un path, un nome di file) finisce in ".group", minuscolo,
 * con qualcosa prima (D-165). Un file del gruppo si chiama cosi': chi cerca
 * i gruppi non apre gli altri. Il contenuto si controlla comunque.
 */
int gfile_named(const char *name);

/*
 * Legge il testo. 0 se non e' un file del gruppo valido: in why il motivo,
 * con il numero di riga. Un check che non torna non e' un errore di
 * lettura: lo dice g->check_ok.
 */
int gfile_parse(const Str_t *text, GFile_t *g, Str_t *why);

/* Il testo del file, con il check ricalcolato. */
void gfile_format(GFile_t *g, Str_t *out);

/* Aggiunge un membro al suo posto nell'ordine per id. 0 se l'id c'e' gia'. */
int gfile_add(GFile_t *g, const char *id, const char *birth, const char *version,
              const char *blob, const char *path);

/* La nascita di f, o tutti zeri lunghi come version se non ce l'ha. */
void gfile_birth_of(const char *birth, const char *version,
                    char out[PORC_OID_MAX + 1U]);

/* 1 se la nascita c'e' (non tutti zeri). */
int gfile_birth_known(const GMember_t *m);

/* Toglie il membro con quell'id, se c'e'. */
void gfile_remove(GFile_t *g, const char *id);

/* Il membro con quell'id, o NULL. */
GMember_t *gfile_find(const GFile_t *g, const char *id);

/* 1 se il path puo' stare in un file del gruppo: relativo, senza "..",
 * ".git" ne' componenti vuoti, e scrivibile su ogni sistema (niente '\',
 * ':' ne' caratteri di controllo). */
int gfile_path_ok(const char *path);

/* 1 se i due gruppi hanno la stessa combinazione (id, nascita, versione,
 * blob e path di ogni membro). */
int gfile_same_members(const GFile_t *a, const GFile_t *b);

#endif /* GS_GROUP_GFILE_H */

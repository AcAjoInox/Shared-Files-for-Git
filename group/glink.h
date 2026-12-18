/*
 * glink.h - collegare piu' file insieme, tutti o nessuno (D-162).
 *
 * Ogni file lo collega il core, con "git-shared link --to <versione>"
 * (D-161) senza commit; qui si controlla tutto il controllabile prima del
 * primo, e se uno fallisce si tolgono quelli gia' fatti: file, index,
 * .gitshared e attese tornano come prima. .gitshared torna esattamente
 * com'era, nel working tree e nell'index: puo' avere modifiche dell'utente
 * (un "git shared pull" che ha applicato il file del gruppo). Serve a "group link" e a "group
 * update", quando il gruppo ha un membro nuovo.
 */
#ifndef GS_GROUP_GLINK_H
#define GS_GROUP_GLINK_H

#include "gcore.h"

/* La repo da cui si prendono i file. */
typedef struct {
    PorcRepo_t porc;
    Str_t prefix; /* la cartella data, relativa alla sua radice, con '/' */
} GSource_t;

#define GSOURCE_INIT { PORCREPO_INIT, STR_INIT }

/* Legge la repo che contiene la cartella dir (relativa alla radice della
 * repo corrente, o assoluta), senza farle ricevere niente. 0 se non e' una
 * repo con git shared. La cartella corrente non cambia. */
int gsource_open(const GCore_t *c, const char *dir, GSource_t *s);
void gsource_free(GSource_t *s);

/* Il contenuto di una versione nella repo sorgente. 0 se non c'e'. */
int gsource_version(const GCore_t *c, const GSource_t *s, const char *version,
                    Str_t *out);

/* ---- da un remoto (D-164) ---- */

/* Un file shared di un remoto, come lo dice "git shared ls". */
typedef struct {
    char id[PORC_ID_LEN + 1U];
    char birth[PORC_OID_MAX + 1U];
    int copy;        /* l'autorita' e' un'altra repo */
    Str_t name;
    Str_t authority; /* "" se e' l'URL stesso */
} GChain_t;

typedef struct {
    Str_t url; /* come lo si passa al core */
    GChain_t *v;
    size_t n;
} GRemote_t;

#define GREMOTE_INIT { STR_INIT, NULL, 0U }

/* L'URL dato dall'utente come lo si passa al core, che gira nella radice:
 * una cartella relativa diventa assoluta, un URL o un remote restano. */
void gremote_url(const GCore_t *c, const char *user, Str_t *out);

/* I file del remoto, con "git shared ls" (una fetch, niente scritto). 0 se
 * non risponde: l'errore lo ha gia' detto ls. */
int gremote_open(const GCore_t *c, const char *url, GRemote_t *r);
void gremote_free(GRemote_t *r);

/* La catena con quell'id, o NULL. */
const GChain_t *gremote_find(const GRemote_t *r, const char *id);

/* 1 se il file e' collegato nella sua repo, su questo branch. */
int glink_linked(const PorcFile_t *f);

/* Un file da collegare. */
typedef struct {
    char id[PORC_ID_LEN + 1U];
    char version[PORC_OID_MAX + 1U];
    Str_t src;  /* path assoluto nella repo sorgente, o l'URL */
    Str_t sid;  /* da un remoto: l'ID firmato; "" in locale */
    Str_t dest; /* path qui */
    int relink;  /* .gitshared lo dichiara gia' (un clone): niente commit */
    int keep;    /* c'e' gia', con il contenuto dichiarato */
    int existed; /* c'e' gia': si sovrascrive (-f) */
    Str_t was;   /* allora il suo contenuto, per tornare indietro */
    size_t dir;  /* quanto di dest e' una cartella che c'era gia' */
    int done;
} GLink_t;

typedef struct {
    GLink_t *v;
    size_t n;
    int gs_there; /* .gitshared c'era nel working tree */
    Str_t gs_was; /* il suo contenuto */
    Str_t gs_index; /* il suo blob nell'index, "" se non c'era */
} GLinks_t;

#define GLINKS_INIT { NULL, 0U, 0, STR_INIT, STR_INIT }

void glink_free(GLinks_t *l);

/*
 * Mette in elenco il file f della sorgente, alla versione data (blob: il
 * suo contenuto), con destinazione dest. 0 con l'errore stampato se non si
 * puo' collegare; non scrive niente.
 */
int glink_add(GCore_t *c, GLinks_t *l, const GSource_t *s, const PorcFile_t *f,
              const char *version, const char *blob, const char *dest, int force);

/*
 * Lo stesso per un file del remoto r. version NULL: l'ultima; blob NULL: il
 * contenuto non si sa, e un file che c'e' gia' vuole -f.
 */
int glink_add_remote(GCore_t *c, GLinks_t *l, const GRemote_t *r, const GChain_t *ch,
                     const char *version, const char *blob, const char *dest,
                     int force);

/* Un membro del gruppo dal remoto r, dopo i controlli che solo il gruppo
 * permette: c'e', e' la stessa nascita, non e' una copia. 0 con l'errore. */
int glink_add_member(GCore_t *c, GLinks_t *l, const GRemote_t *r, const GMember_t *m,
                     const char *dest, int force);

/* Collega i file dell'elenco, in staging. 0 con l'errore stampato, e tutto
 * come prima. */
int glink_run(GCore_t *c, GLinks_t *l);

/* Torna a prima di glink_run. */
void glink_undo(const GCore_t *c, GLinks_t *l);

/* Il file in elenco con quell'id, o NULL. */
const GLink_t *glink_find(const GLinks_t *l, const char *id);

/* Aggiunge a paths quello che il commit deve contenere: niente se erano
 * tutti ri-agganci. */
void glink_paths(const GLinks_t *l, Str_t *paths);

#endif /* GS_GROUP_GLINK_H */

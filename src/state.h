/*
 * state.h - stato di un file shared, ricavato ogni volta (D-041, D-054,
 * D-065, D-076). Nessuno stato salvato, salvo l'unione in corso (D-078): solo H (blob in HEAD), I (blob
 * nell'index), T (blob dell'ultima versione), la catena e la storia del
 * file sul branch.
 */
#ifndef GS_STATE_H
#define GS_STATE_H

#include "err.h"
#include "git.h"
#include "shared.h"

typedef enum {
    STATE_ALIGNED = 0, /* H = T */
    STATE_TO_APPLY,    /* base piu' vecchia di T, nessuna modifica locale */
    STATE_TO_PUBLISH,  /* base = T, H diverso: modifica non pubblicata */
    STATE_DIVERGED,    /* modifica da una base vecchia, o nessuna base */
    STATE_TO_COMMIT,   /* H diverso da T, index = T: update da committare */
    STATE_MERGING,     /* unione in corso: conflitto o risoluzione in staging */
    STATE_PENDING,     /* set/link/unlink non ancora committato */
    STATE_UNLINKED,    /* in .gitshared ma non in .git/config (es. clone) */
    STATE_INCONSISTENT, /* in config ma non in .gitshared, o file assente */
    STATE_ABSENT       /* in config, non dichiarato su questo branch ma su un
                        * altro branch locale: qui non e' shared (B-16) */
} eState_t;

/* 1 per gli stati che dipendono dal branch (possono essere "sospesi"). */
int state_is_derived(eState_t st);

/* Nome dello stato per l'utente. */
const char *state_name(eState_t st);

/* Parola chiave fissa dello stato per status --porcelain (D-119): non si
 * traduce e non cambia. */
const char *state_keyword(eState_t st);

/* Cio' che lo stato ha usato: chi agisce dopo (publish, update) parte da
 * questi valori invece di rileggerli (reportIdea B-31). Un oid con
 * len = 0 non e' stato ricavato. */
/* Perche' la base scritta in .gitshared non vale (D-137). */
typedef enum {
    BASE_OK = 0,
    BASE_MISSING,     /* campo base assente: ricollegare il file */
    BASE_NOT_VERSION  /* non e' una versione della catena di questo file */
} eBaseProblem_t;

typedef struct {
    Oid_t h;    /* blob del file in HEAD */
    Oid_t t;    /* blob dell'ultima versione */
    Oid_t tip;  /* commit dell'ultima versione (refs/shared/<id>) */
    Oid_t base; /* blob della base; solo per "divergente", 0 = nessuna base */
    eBaseProblem_t base_problem; /* se lo stato e' incoerente per la base */
    char base_written[GS_OID_HEX_MAX + 1U]; /* la base scritta in .gitshared,
                                             * se e' lei la base finale
                                             * (regole 1-2); "" se no */
} StateInfo_t;

/* info puo' essere NULL. */
eGsErr_t state_derive(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                      eState_t *st, StateInfo_t *info);

/*
 * La base effettiva (D-137) tra le versioni della catena da tip_hex: in
 * *blobs le versioni (v[0] = T, indici crescenti = piu' vecchie), in *base
 * l'indice della base, *found = 0 se non c'e' (base "none" e nessuna
 * versione propria o uguale a h). h: il blob del file in HEAD (regola 4),
 * len 0 per non usarla. *problem != BASE_OK: la base scritta non vale.
 * Con "pinned <T>" (D-160) le versioni pubblicate da qui fino a T non
 * spostano la base in avanti: il file e' tornato indietro apposta.
 */
eGsErr_t state_base(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                    const char *tip_hex, const Oid_t *h, OidList_t *blobs,
                    size_t *base, int *found, eBaseProblem_t *problem,
                    char *written);

/*
 * Controllo 2 (D-137): il commit che ha introdotto in .gitshared la riga
 * "base = <br>" ha cambiato anche il file. Cosi' entra una base scritta da
 * link e update; una spostata a mano entra con un commit del solo
 * .gitshared. Un processo (git log -1 -S). Zero: esente (la prima versione,
 * scritta da set). 1 se va bene.
 */
int state_base_with_file(const Repo_t *r, const SharedEntry_t *e,
                         const char *br);

/*
 * La base scritta nel .gitshared di HEAD (D-137), in out (almeno
 * GS_OID_HEX_MAX + 1 byte): "" se assente, "?" se non valida. In pin (la
 * stessa misura) il segno di update --to (D-160), "" se non c'e'. Nessun
 * processo se il .gitshared del working tree e' quello di HEAD (B-61),
 * altrimenti uno.
 */
void state_head_base(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                     char *out, char *pin);

/*
 * Base nella storia del file (path e old_paths, che puo' essere NULL) tra
 * le versioni di chain (v[0] = T, indici crescenti = piu' vecchie):
 * *found = 0 se nessuna versione compare; altrimenti *base e' il suo
 * indice in chain. Serve anche a link su una destinazione che esiste
 * (D-062), con la catena appena ricevuta.
 */
eGsErr_t state_find_base(const Repo_t *r, const char *path,
                         const Str_t *old_paths, const OidList_t *chain,
                         size_t *base, int *found);

/*
 * Rinomina con git shared mv non ancora committata (D-101): il file non e'
 * in HEAD al path di .gitshared, ma il .gitshared di HEAD lo dichiara a un
 * altro path, che in HEAD c'e'. *found = 1 e, se from non e' NULL, quel
 * path. Un processo (il .gitshared di HEAD), solo quando serve.
 */
eGsErr_t state_renamed(GitBatch_t *b, const SharedEntry_t *e, Str_t *from,
                       int *found);

#endif /* GS_STATE_H */

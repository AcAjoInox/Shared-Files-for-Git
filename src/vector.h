/*
 * vector.h - il vettore di una versione (D-142, REQ-F-038).
 *
 * Il tree di ogni versione ha, accanto a "content", la voce "vector": un
 * blob con una riga per asse,
 *
 *     <asse> SP <contatore> SP <data> LF
 *
 * nell'ordine in cui gli assi sono nati (il primo e' di chi ha creato il
 * file).
 *   - Un asse e' una repo che scrive quel file. Il suo nome e' l'oid della
 *     prima versione che la repo ha creato sull'asse; in quella versione,
 *     che non puo' contenere il proprio oid, al posto del nome c'e'
 *     VEC_MAGIC con il contatore 1. Chi legge lo risolve con l'oid della
 *     versione.
 *   - Il contatore dice quante versioni dell'asse ci sono tra gli antenati,
 *     la versione compresa.
 *   - La data e' quella dell'ultima versione dell'asse, in secondi dal
 *     1970: la dichiara chi scrive, non ordina nulla.
 *
 * Regola: il vettore di una versione e' il massimo per componente dei
 * vettori dei genitori, piu' 1 sull'asse di chi la crea (un asse nuovo
 * parte da 1).
 *
 * L'asse di questa repo si ricorda in <git_dir>/shared-axis/<id>, con
 * l'ultimo contatore usato e il path della cartella .git. La repo continua
 * il suo asse solo se il contatore ricordato e' quello dei genitori e il
 * path e' lo stesso; altrimenti (versioni proprie perse, repo copiata o
 * spostata, clone) fonda un asse nuovo. Cosi' una coordinata
 * (asse, contatore) non si riusa mai per un'altra versione, e i contatori
 * restano senza buchi. Niente di tutto questo va nella versione.
 *
 * Il blob e' scritto da altri: dato non fidato (D-107). Una voce che non
 * rispetta la forma, con piu' di GS_AXIS_MAX assi o con un asse due volte
 * non vale: GS_ERR_FORMAT. La voce e' obbligatoria: una versione senza non
 * vale, e una versione ricevuta entra solo se il suo vettore segue la
 * regola sui genitori (vec_check). Cosi' ogni vettore nella catena locale
 * e' verificato, e un confronto tra due vettori vale quanto il grafo.
 */
#ifndef GS_VECTOR_H
#define GS_VECTOR_H

#include <stddef.h>

#include "err.h"
#include "git.h"
#include "str.h"

#define VEC_NAME  "vector"   /* nome della voce nel tree */
#define VEC_MAGIC "big-bang" /* al posto del nome, nella versione che fonda
                              * l'asse */

typedef struct {
    Oid_t axis;       /* nome dell'asse */
    unsigned long n;  /* contatore, >= 1 */
    unsigned long at; /* data dell'ultimo contributo */
} VecAxis_t;

typedef struct {
    VecAxis_t *v; /* nell'ordine di nascita degli assi */
    size_t n;
    size_t cap;
} Vec_t;

#define VEC_INIT { NULL, 0U, 0U }

void vec_free(Vec_t *v);

/* La cartella .git della repo, per la memoria dell'asse: la da' repo_open.
 * Senza, ogni versione fonda un asse nuovo. */
void vec_set_git_dir(const char *git_dir);

/*
 * Legge il testo di una voce. self: la versione che la porta, con cui si
 * risolve VEC_MAGIC. GS_ERR_FORMAT se non vale; out resta vuoto.
 */
eGsErr_t vec_parse(const char *text, size_t len, const Oid_t *self, Vec_t *out);

/*
 * Vettore della versione v: una domanda al cat-file e una lettura dal
 * lettore gia' aperto, nessun processo nuovo. Senza la voce: out vuoto e
 * *has = 0 (has puo' essere NULL). GS_ERR_FORMAT se la voce non vale.
 */
eGsErr_t vec_of(GitBatch_t *b, const Oid_t *v, Vec_t *out, int *has);

/* Componente di v sull'asse dato; 0 se l'asse non c'e'. */
unsigned long vec_get(const Vec_t *v, const Oid_t *axis);

/* dst = massimo per componente di dst e src; gli assi che dst non ha si
 * aggiungono in fondo, nell'ordine di src. A parita' di contatore vale la
 * data piu' alta. */
void vec_join(Vec_t *dst, const Vec_t *src);

/*
 * Vettore di una versione nuova con i genitori dati (NULL se mancano):
 * scrive il blob della voce e ne da' l'oid (rawlen: lunghezza degli oid
 * della repo). Senza processi se la repo ha la sua cartella objects,
 * altrimenti un hash-object.
 * L'asse e' quello ricordato per id, o uno nuovo. Un genitore senza la
 * voce, o con una voce che non vale: GS_ERR_FORMAT. Dopo commit-tree va
 * chiamata vec_created con la versione nata.
 */
eGsErr_t vec_new(GitBatch_t *b, const char *id, const Oid_t *p1, const Oid_t *p2,
                 unsigned rawlen, Oid_t *blob);
void vec_created(const Oid_t *version);

/*
 * Controllo all'ingresso: 1 se ogni versione di c che la repo non ha
 * ancora verificato porta la voce e segue la regola sui suoi genitori
 * (un solo asse avanza di 1, o nasce con la versione; gli altri sono il
 * massimo dei genitori, nello stesso ordine e con le stesse date), e la sua
 * coordinata non e' gia' di un'altra versione di t (una coordinata indica
 * una versione sola: senza, "contiene" non si leggerebbe dai vettori).
 * t: una versione gia' della catena, da cui la visita non scende (NULL o
 * vuota: tutta la storia di c, per una catena appena scaricata). Per
 * induzione le versioni sotto t sono gia' verificate.
 * known_new: 1 se chi chiama sa che c non e' una versione di t. Con 0, se
 * la coordinata di c e' gia' in t la risposta e' 1 senza che c diventi
 * verificata: o e' una versione di t, o chi chiama la ritrovera' tra le
 * versioni nuove e richiamera' con 1.
 * Domande al cat-file e letture dal lettore aperto; un processo
 * (rev-list) solo se c non sta poco sopra t. Al piu' GS_SCAN_MAX versioni.
 *
 * Esito: VEC_CHECK_OK; VEC_CHECK_DUP se una versione nuova segue la regola
 * ma ripete una coordinata che t ha gia' in un'altra versione (una repo
 * copiata, o una versione falsa): in *dup (se non e' NULL) l'asse e il
 * contatore ripetuti; VEC_CHECK_BAD per tutto il resto (voce assente o
 * malformata, regola non rispettata, storia troppo lunga, git che non
 * risponde). Con t NULL il caso DUP non si vede.
 */
typedef enum {
    VEC_CHECK_OK = 0,
    VEC_CHECK_BAD,
    VEC_CHECK_DUP
} eVecCheck_t;

eVecCheck_t vec_check(GitBatch_t *b, const Oid_t *t, const Oid_t *c, int known_new,
                      VecAxis_t *dup);

/*
 * La versione v e' della catena locale (la sua punta, o una versione che
 * chi chiama sa esserne parte): il suo vettore e' verificato per
 * induzione. vec_check lo dice da se' per le versioni che fa passare.
 */
void vec_trust(const Oid_t *v);

/*
 * "a e' antenata di c (o la stessa)?" dai due vettori, senza leggere la
 * storia: 1 se ogni componente di a e' al piu' quella di c, 0 altrimenti.
 * Vale quanto il grafo solo tra versioni verificate (vec_trust, vec_check)
 * e perche' all'ingresso una coordinata non entra due volte: -1 se una
 * delle due non lo e', o non ha una voce valida, e allora risponde il
 * grafo. Due domande al cat-file e due letture, nessun processo.
 */
int vec_is_ancestor(GitBatch_t *b, const Oid_t *a, const Oid_t *c);

/*
 * La versione v e' entrata nella catena di id, o e' uscita dalla repo
 * (push riuscito): da qui la sua coordinata e' usata, e la memoria
 * dell'asse avanza. Nessun processo se v e' l'ultima creata da questo
 * processo; altrimenti (una versione propria ritrovata sul remoto) il suo
 * vettore si legge da b.
 */
void vec_landed(GitBatch_t *b, const char *id, const Oid_t *v);

/* ---- Confronto tra due vettori (D-143, REQ-F-039) -----------------------
 * Solo sui vettori dati: niente git, niente processi, niente stato. Valgono
 * quanto il grafo se i due vettori sono verificati (vec_check, vec_trust);
 * altrimenti servono solo per mostrare. */

typedef enum {
    VEC_EQUAL = 0, /* stesse componenti (le date non contano) */
    VEC_BEFORE,    /* a e' antenata di b: ogni componente al piu' la sua */
    VEC_AFTER,     /* a discende da b */
    VEC_DIVERGED   /* ognuno ha qualcosa che l'altro non ha */
} eVecRel_t;

eVecRel_t vec_cmp(const Vec_t *a, const Vec_t *b);

/* dst = minimo per componente di dst e src, nell'ordine degli assi di dst;
 * un asse che src non ha esce da dst. Su un asse vale la data di chi ha il
 * contatore piu' basso; a parita' di contatore la data piu' bassa. */
void vec_meet(Vec_t *dst, const Vec_t *src);

/* Quante versioni a ha e b no: la somma, e in out (se non e' NULL; viene
 * svuotato prima) una componente per ogni asse su cui a ha di piu', con la
 * differenza e la data di a, nell'ordine degli assi di a. La somma si
 * ferma a ULONG_MAX. */
unsigned long vec_ahead(const Vec_t *a, const Vec_t *b, Vec_t *out);

/* Somma dei contatori; si ferma a ULONG_MAX. */
unsigned long vec_total(const Vec_t *v);

#endif /* GS_VECTOR_H */

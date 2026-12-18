/*
 * cmd_common.h - parti comuni ai sottocomandi.
 */
#ifndef GS_CMD_COMMON_H
#define GS_CMD_COMMON_H

#include <stddef.h>

#include "err.h"
#include "git.h"
#include "msg.h"
#include "receive.h"
#include "shared.h"
#include "state.h"

/* Opzioni ammesse da cmd_parse. */
#define CMD_OPT_COMMIT 0x1U /* -c, --commit, -m <msg> (D-007) */
#define CMD_OPT_FORCE  0x2U /* -f, --force */
#define CMD_OPT_DRY_RUN 0x4U /* -n, --dry-run */
#define CMD_OPT_ABORT  0x8U /* --abort (update, D-093) */
#define CMD_OPT_SCAN   0x10U /* --scan (update, pull; D-099, D-115) */
#define CMD_OPT_MERGE  0x20U /* --merge (link, D-029, D-102) */
#define CMD_OPT_ADOPT  0x40U /* --adopt (link, D-064) */
#define CMD_OPT_CHOOSE 0x100U /* --ours, --theirs (update, D-108) */
/* --peers e l'interna --as-peer <id>[,<id>...] (update, D-115) */
#define CMD_OPT_PEERS  0x200U
#define CMD_OPT_ONE_WAY 0x400U /* --one-way (prune, D-118) */
#define CMD_OPT_FROM_COPY 0x800U /* --from-copy (link, S-04, D-130) */
#define CMD_OPT_SIGN   0x1000U /* --sign (push, D-133) */
#define CMD_OPT_TO     0x2000U /* --to <versione> (update, D-159) */

typedef struct {
    const char *message; /* -m; NULL = messaggio standard */
    const char *peer_ids; /* --as-peer: ID separati da virgole (D-115) */
    const char *to;       /* --to: la versione, "-" = coppie da stdin (D-159) */
    unsigned commit : 1U;
    unsigned force : 1U;
    unsigned dry_run : 1U;
    unsigned abort : 1U;
    unsigned scan : 1U;
    unsigned peers : 1U;
    unsigned as_peer : 1U;
    unsigned merge : 1U;
    unsigned adopt : 1U;
    unsigned ours : 1U;
    unsigned theirs : 1U;
    unsigned one_way : 1U;
    unsigned from_copy : 1U;
    unsigned sign : 1U;
    unsigned dashdash : 1U; /* le opzioni sono finite con "--" */
    unsigned named : 1U; /* il file l'ha indicato l'utente (lo mette il comando) */
} CmdOpts_t;

/*
 * Opzioni comuni, fino al primo argomento che non e' un'opzione (o dopo
 * "--"). Ritorna l'indice del primo argomento posizionale; -1 se le
 * opzioni non vanno (errore e uso gia' stampati).
 */
int cmd_parse(int argc, char **argv, unsigned allowed, eMsgId_t usage,
              CmdOpts_t *o);

/*
 * Completa le operazioni in attesa (repo_complete_pending) e, se si e'
 * chiusa l'ultima, toglie il blocco del post-commit (D-100).
 */
eGsErr_t cmd_complete(Repo_t *r, GitBatch_t *b, int may_discard);

/*
 * Apre la repo e il processo cat-file e completa le operazioni in attesa.
 * GS_EXIT_OK oppure il codice di uscita da restituire (messaggio stampato).
 * Se riesce, il chiamante chiude con git_batch_close e repo_close.
 */
int cmd_open(Repo_t *r, GitBatch_t *b);

/* Operazione in attesa in .git/config (REQ-F-023, D-077): op = "set" |
 * "link" | "unlink"; path = path del file (per i messaggi); src = radice
 * della sorgente per link, NULL altrimenti; remote = 1 se src e' l'URL di
 * una repo remota (link remoto, D-106: nessuna membership); commit = HEAD
 * al comando per unlink (D-081), NULL altrimenti. Registra anche il branch
 * corrente, su cui si cerchera' il commit di conferma. Tutto nella sola
 * chiave shared.<id>.pending, con una scrittura (D-113). */
eGsErr_t cmd_set_pending(const Repo_t *r, const char *id, const char *op,
                         const char *path, const char *src, int remote,
                         const char *commit);

/*
 * Sezione [shared "<name>"] in .gitshared (id, nascita, path, branch
 * corrente come default, D-057); crea il file con l'intestazione se manca.
 * birth NULL o "": la nascita zero, non ancora nota (D-130). base
 * (D-137): la versione da cui deriva il contenuto; NULL o "" = zero, la
 * prima versione (set); "none" = nessuna base (link --merge, D-029). In
 * caso di errore .gitshared resta com'era.
 */
eGsErr_t cmd_write_gitshared(const Repo_t *r, const char *name,
                             const char *id, const char *birth,
                             const char *path, const char *base);

/*
 * shared.<name>.<key> = <value> in .gitshared, come "git config -f
 * .gitshared" ma senza processi nelle forme che scrive git (riga della
 * chiave riscritta, aggiunta in fondo alla sezione, o sezione nuova). Un
 * lock gia' presente: errore con il messaggio. In caso di errore
 * .gitshared resta com'era.
 */
eGsErr_t cmd_gitshared_set(const Repo_t *r, const char *name, const char *key,
                           const char *value);

/* Il messaggio per un .gitshared che non si legge: quello del conflitto se
 * ha i marker di un merge (D-137), altrimenti "cannot read". */
eMsgId_t cmd_gitshared_unreadable(const Repo_t *r);

/* Come cmd_gitshared_set, nel .gitshared della repo con radice top (un
 * peer, update --peers). */
eGsErr_t cmd_gitshared_set_top(const char *top, const char *name,
                               const char *key, const char *value);

/*
 * Toglie la sezione [shared "<name>"] da .gitshared; se non resta nessuna
 * sezione, toglie il file. Poi lo mette in staging (anche la
 * cancellazione). Usata da unlink e da link --adopt.
 */
eGsErr_t cmd_drop_gitshared(const Repo_t *r, const char *name);

/*
 * Controlla che `path` sia un file tracciato, senza conflitti, regolare
 * (100644 o 100755), con un solo processo (ls-files). dir = NULL: path
 * dell'utente, relativo alla cartella corrente; altrimenti la cartella da
 * cui leggerlo (la radice, per un path relativo alla radice). Se va bene
 * scrive in full il path relativo alla radice; altrimenti stampa l'errore
 * (con `path` com'e' scritto) e ritorna GS_ERR_USAGE.
 */
eGsErr_t cmd_resolve_tracked(const char *dir, const char *path, Str_t *full);

/* 1 se il path (relativo alla radice) esiste: su disco o nell'index. */
int cmd_path_exists(const Repo_t *r, GitBatch_t *b, const char *path);

/* Mette in staging un path relativo alla radice (update-index), anche
 * la sua cancellazione se non c'e' piu' nel working tree. */
eGsErr_t cmd_stage(const Repo_t *r, const char *path);

/* Porta un blob nell'index e nel working tree, senza passare il contenuto
 * per l'estensione (D-042): update-index --cacheinfo + checkout-index. */
eGsErr_t cmd_write_file(const Repo_t *r, const char *path, const Oid_t *blob);

/* 1 se il working tree del file e' diverso dall'index. */
int cmd_worktree_differs(const Repo_t *r, const char *path);

/* 1 se nel .gitshared del working tree c'e' il segno di update --to
 * (D-160) e in HEAD no, o un altro: il file e' stato portato a quella
 * versione e non ancora committato. Nessun processo senza il segno. */
int cmd_pin_uncommitted(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b);

/* Il valore della base per un file portato apposta alla versione v quando
 * l'ultima e' tip: "<v> pinned <tip>", o "<v>" se e' l'ultima (D-160). */
void cmd_pinned_base(const Oid_t *v, const Oid_t *tip, Str_t *out);

/* Riscrive in .gitshared la base che c'e' in HEAD, segno compreso. Lo
 * staging resta al chiamante. */
eGsErr_t cmd_base_restore(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b);

/*
 * 1 se il file ha modifiche dell'utente non committate (REQ-F-010): il
 * working tree e' diverso dall'index, oppure l'index e' diverso da HEAD e
 * da ogni versione della catena. Una versione applicata da update e non
 * ancora committata non e' una modifica locale (D-076). Controlla anche
 * l'index: una modifica in staging e' protetta (reportIdea B-30).
 */
int cmd_has_local_changes(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b);

/* Lo stesso quando si sa gia' se il working tree e' diverso dall'index
 * (cmd_worktree_changed): per molti file, un processo invece di uno per
 * file. */
int cmd_local_changes(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                      int differs);

/* I path della repo con il working tree diverso dall'index, elenco
 * compatto. Un processo. */
eGsErr_t cmd_worktree_changed(const Repo_t *r, Str_t *paths);

/* Commit dedicato dei soli path dati, relativi alla radice (D-007, A-29). */
eGsErr_t cmd_commit(const Repo_t *r, const char *message, const Str_t *paths);

/*
 * Dopo un commit lanciato dal comando: rilegge la repo e completa le
 * attese con un cat-file nuovo (che veda il nuovo HEAD). Si rilegge tutto
 * perche' il post-commit puo' aver gia' completato delle attese (D-100):
 * i puntatori alle voci di prima non valgono piu'. GS_EXIT_OK o il codice
 * di uscita (messaggio stampato); se non riesce, repo e cat-file sono
 * chiusi.
 */
int cmd_reopen(Repo_t *r, GitBatch_t *b);

/*
 * Pubblica un file: con create != NULL crea prima la nuova versione (stato
 * "da pubblicare", la base e' T: D-065) dal blob di HEAD e dalla T che lo
 * stato ha usato (reportIdea B-31), con il creatore di T (D-103), poi
 * scrive l'avviso di T in tutti i peer (D-099); un peer con .git file
 * riceve con il push. Senza create (file allineato) si avvisano solo i peer
 * che non hanno T ne' il suo avviso: se ce l'hanno tutti, "gia' pubblicata"
 * e nient'altro. tip = T come l'ha letta lo stato; all'uscita, la T
 * pubblicata. GS_EXIT_OK, oppure GS_EXIT_ERROR se la versione non si crea
 * o il push di ripiego e' rifiutato (messaggi stampati).
 */
int cmd_publish_entry(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                      const StateInfo_t *create, Oid_t *tip);

/* Path dell'utente (relativo alla cartella corrente) -> relativo alla
 * radice. 0 se assoluto o fuori dalla repo. */
int cmd_repo_path(const Repo_t *r, const char *user_path, Str_t *out);

/* L'argomento <remote|url> di link, crown e ls (AB-06): il nome di un
 * remote (il suo URL), un URL, un path relativo alla cartella corrente.
 * 1 con l'URL in url; 0 con l'errore stampato. */
int cmd_url_arg(const Repo_t *r, const char *arg, Str_t *url);

/*
 * Voci su cui lavorano publish e update: tutte quelle collegate, o quella
 * del path dato (NULL = tutte). Ritorna 0 se il path non e' un file shared
 * (errore stampato). sel[i] = 1 per le voci scelte.
 */
int cmd_select(Repo_t *r, const char *user_path, unsigned char *sel);

/*
 * Un file su cui publish e update non possono lavorare (in attesa, non
 * collegato, incoerente): una riga con lo stato e il rimedio (U-06).
 * Incoerente e indicato dall'utente (named) e' un errore, come gli altri
 * stati in cmd_select (B-37). Ritorna il codice d'uscita.
 */
int cmd_skip_entry(const char *path, eState_t st, int named);

/*
 * Ultima versione vista sull'autorita' per le voci scelte (D-110, D-111):
 * un fetch per autorita', con tutte le sue catene (remote_fetch_seen).
 * res[i] = CMD_NO_CREATOR se T non ha un creatore, altrimenti un
 * eRemoteFetch_t; urls[i] = URL dell'autorita' di T ("" = nessuna), r->n
 * elementi inizializzati dal chiamante; sov[i] (se sov non e' NULL) = 1 se
 * l'autorita' e' un sovrano (auth_role). Dopo, il cat-file va riaperto:
 * deve vedere le ref nuove.
 */
#define CMD_NO_CREATOR 0xFFU
void cmd_fetch_creators(Repo_t *r, GitBatch_t *b, const unsigned char *sel,
                        unsigned char *res, Str_t *urls, unsigned char *sov);

/*
 * Firme (D-133), dopo cmd_fetch_creators e con il cat-file riaperto: per
 * ogni voce con res[i] = REMOTE_GOT verifica le versioni viste
 * sull'autorita' che T non contiene (signers_verify). La piu' vecchia che
 * non vale va in shared.<id>.unsigned e nella voce in memoria (con
 * l'ultima valida sotto di lei, se e' nuova), con un avviso; se valgono
 * tutte la chiave si toglie. Un file senza firme non
 * costa processi.
 */
void cmd_verify_fetched(Repo_t *r, GitBatch_t *b, const unsigned char *res,
                        const Str_t *urls);

/* 1 se le versioni di tip che `trusted` non contiene valgono per le firme
 * (D-133) nel file della voce e; vale sempre per un file senza firme.
 * trusted puo' essere NULL. */
int cmd_signed_ok(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                  const Oid_t *tip, const Oid_t *trusted);

/*
 * Eredi in attesa di ratifica (D-133): se la chiave dell'utente e' una
 * chiave ratified del file e la versione *tip ha chiavi pending, chiede
 * per ognuna "ratify? [y/N]". Si': la chiave diventa ratified. No: la
 * chiave e l'erede escono. La versione firmata che lo dice entra nella
 * catena locale (condizionata a *tip, che avanza) e ai peer locali. Senza
 * terminale non cambia nulla: un avviso dice i comandi
 * ("git shared signers ratify / remove"). GS_EXIT_OK o GS_EXIT_ERROR.
 */
int cmd_ratify_pending(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                       Oid_t *tip);

/*
 * Il cuore di update (REQ-F-009) per le voci scelte, dopo le opzioni e
 * --abort / --ours / --theirs: ricezione, unioni, applicazioni, commit con
 * -c / -m e messaggi finali. Lo usa anche pull (REQ-F-028). rc: il codice
 * di uscita fin qui; ritorna quello nuovo. *batch_ok = 0 se il cat-file e'
 * stato chiuso.
 */
int cmd_update_run(Repo_t *r, GitBatch_t *b, const unsigned char *sel,
                   CmdOpts_t *o, int rc, int *batch_ok);

/*
 * Dopo un commit dedicato fallito (B-62): con based != 0 mette in staging
 * .gitshared, poi l'errore con i comandi per confermare o rinunciare.
 * applied: i path, separati da '\0'.
 */
void cmd_commit_failed(const Repo_t *r, const Str_t *applied, int based);

/*
 * update --to (D-159, cmd_update_to.c): porta path (NULL = l'unico file
 * collegato) alla versione o->to, o con "-" le coppie lette da stdin, tutte
 * o nessuna. Ritorna il codice di uscita.
 */
int cmd_update_to(Repo_t *r, GitBatch_t *b, const CmdOpts_t *o, const char *path);

/*
 * Cambi di autorita' da decidere (D-111, REQ-F-030) ricevuti in rv. warn
 * = 0: righe di status ("authority -> <url>, <provenienza> (version ...)",
 * il creatore nuovo se cambia, il comando per decidere); warn = 1: un
 * avviso per cambio (update, pull, hook).
 */
void cmd_print_auth_changes(const SharedEntry_t *e, const Received_t *rv, int warn);

/* Provenienza ("crowned by the local peer <path>", ...) e versione
 * ("<oid breve>, <autore>, <data>") di un cambio di autorita'. */
void cmd_auth_describe(const AuthChange_t *c, Str_t *from, Str_t *info);

/* Argomento di crown --accept per un cambio: "<path>", o "<url> <path>"
 * se ce n'e' piu' d'uno. */
void cmd_auth_how(const SharedEntry_t *e, const Received_t *rv, size_t k, Str_t *how);

/*
 * Visita della linea di successione (D-114, heirs.h, cmd_crown.c): per un
 * file la cui autorita' non risponde, la catena di ogni erede nell'ordine
 * di successione, fino al primo che dichiara un'autorita' nuova:
 *   - HEIR_VISIT_FOUND: un erede di T. Non si segue da solo (D-134): con
 *     apply e un terminale si chiede, e con il si' HEIR_VISIT_FOLLOWED e
 *     T avanza come con crown; senza terminale, o con il no, resta FOUND;
 *   - HEIR_VISIT_OTHER: un'autorita' che non e' un erede: solo con crown;
 *   - HEIR_VISIT_CREATOR: nessun erede, ma il creatore risponde (e
 *     l'autorita' era un sovrano): crown --restore;
 *   - HEIR_VISIT_NONE: nessuno.
 * where: l'indirizzo che l'ha detto; to: l'autorita' nuova; pos: la sua
 * posizione nell'ordine. line: quanti indirizzi ha la linea di
 * successione, answered: quanti hanno risposto con il file (AB-07: nessun
 * erede, eredi muti ed eredi che rispondono senza essersi incoronati sono
 * tre casi diversi). Il cat-file viene riaperto: ritorna 0 se non ci
 * riesce (errore fatale stampato).
 */
typedef enum {
    HEIR_VISIT_NONE = 0,
    HEIR_VISIT_FOUND,
    HEIR_VISIT_FOLLOWED,
    HEIR_VISIT_OTHER,
    HEIR_VISIT_CREATOR,
    HEIR_VISIT_ERROR
} eHeirVisit_t;

typedef struct {
    eHeirVisit_t kind;
    Str_t where;
    Str_t to;
    unsigned pos;
    unsigned line;
    unsigned answered;
} HeirVisit_t;

#define HEIRVISIT_INIT { HEIR_VISIT_NONE, STR_INIT, STR_INIT, 0U, 0U, 0U }

void heirvisit_free(HeirVisit_t *v);
int cmd_heirs_visit(Repo_t *r, SharedEntry_t *e, GitBatch_t *b, int apply,
                    HeirVisit_t *out);

/*
 * Ritorno del creatore (D-114): per un file la cui autorita' e' un sovrano,
 * *back = 1 se il creatore risponde, ha il file e la sua linea non porta
 * all'autorita' di T. Un fetch. Ritorna 0 se il cat-file non si riapre.
 */
int cmd_creator_back(Repo_t *r, SharedEntry_t *e, GitBatch_t *b, int *back);

/* Avviso per publish/update lanciati a mano su un branch sospeso (atto
 * esplicito: si fa); se nessun branch attivo esiste, anche il rimedio. */
void cmd_warn_suspended(const SharedEntry_t *e, BranchNames_t *bn);

/*
 * Nascita di un file (D-130): quella di .gitshared se non e' zero,
 * altrimenti quella della catena locale (zero = non ancora nota).
 *   - BIRTH_LOCAL: nessuna, il file e' solo locale;
 *   - BIRTH_KNOWN: in *out, da .gitshared o dalla catena, d'accordo;
 *   - BIRTH_MISMATCH: .gitshared e catena locale dicono nascite diverse
 *     (in *out quella di .gitshared): vince la catena, il file e'
 *     incoerente (D-130, ".gitshared alterato");
 *   - BIRTH_BAD: la catena locale ha piu' nascite, o non si legge.
 * La nascita della catena locale si calcola una volta (un processo,
 * rev-list) e si ricorda in .git/config, shared.<id>.birth: la catena
 * locale non cambia famiglia (ogni versione che arriva da fuori passa il
 * controllo di famiglia; unlink toglie la chiave con la sezione). Poi
 * nessun processo. Nessuno neanche se la catena non ha "creator".
 */
/* 1 se nella cartella .git c'e' un'operazione di git a meta' (merge,
 * rebase, cherry-pick, revert, am): un commit ci finirebbe dentro. */
int cmd_repo_busy(const Repo_t *r);
/* Lo stesso, per la cartella .git di un'altra repo (un peer). */
int cmd_git_dir_busy(const char *git_dir);

/* Ricorda in .git/config (shared.<id>.birth) la nascita della catena
 * locale (D-130). */
eGsErr_t cmd_set_birth_seen(const char *id, const Oid_t *birth);

typedef enum {
    BIRTH_LOCAL = 0,
    BIRTH_KNOWN,
    BIRTH_MISMATCH,
    BIRTH_BAD
} eBirth_t;

eBirth_t cmd_birth(const SharedEntry_t *e, GitBatch_t *b, Oid_t *out);

/*
 * Autore dichiarato della versione che fonda l'asse (D-142, D-143): lo
 * user.name di chi l'ha creata, reso stampabile; senza firme non e'
 * verificato. out vuoto se non si legge. Una lettura dal lettore aperto.
 */
void cmd_axis_author(GitBatch_t *b, const Oid_t *axis, Str_t *out);

/* Chi scrive su un asse, per i messaggi: "<autore> (<asse abbreviato>)",
 * o solo l'asse abbreviato se l'autore non si legge. */
void cmd_axis_label(GitBatch_t *b, const Oid_t *axis, Str_t *out);

/*
 * Riga "<tipo> <chiave>[ <campi>]" di --porcelain (D-119, D-120): eol '\n',
 * o NUL con -z; fmt NULL = nessun campo; chiave NULL o vuota = "-". Al piu'
 * un campo libero (nome, path, URL), sempre l'ultimo.
 */
void cmd_porc(int eol, const char *type, const char *key, const char *fmt, ...);

/* Data e ora locali "AAAA-MM-GG hh:mm" di un istante in secondi dal 1970,
 * in buf; i secondi se non si converte. Ritorna buf. */
const char *cmd_local_date(unsigned long at, char *buf, size_t size);

/*
 * Il file di un comando che guarda una catena (log, compare).
 * cmd_find_file: la voce con quel path (relativo alla cartella corrente) o
 * quell'id; NULL se non c'e', senza messaggi.
 * cmd_pick_file: la stessa, o con arg NULL l'unico file collegato; deve
 * essere collegato qui. NULL con l'errore stampato; cmd e' il nome del
 * comando, per l'esempio nel messaggio.
 */
SharedEntry_t *cmd_find_file(Repo_t *r, const char *arg);
const SharedEntry_t *cmd_pick_file(Repo_t *r, const char *arg, const char *cmd);

/* Il nome piu' corto che in questa repo indica solo v. Domande al cat-file
 * gia' aperto. Se non si trova, il nome intero. */
void cmd_short_name(GitBatch_t *b, const Oid_t *v, char out[OID_HEX_SIZE]);

/*
 * Versione nominata dall'utente (compare, update --to): latest, authority,
 * base (le tre che il chiamante conosce; len 0 = non c'e'), o un nome di
 * sole cifre esadecimali come lo mostra log. Non dice se la versione e'
 * della catena. file: il file, per i messaggi. 0 con l'errore stampato.
 */
int cmd_version_named(GitBatch_t *b, const char *file, const char *name,
                      const Oid_t *tip, const Oid_t *auth_tip,
                      const Oid_t *base, Oid_t *out);

/*
 * Base del branch (state_base, D-137): in *base la versione da cui parte il
 * file in HEAD, len 0 se non c'e' (file non dichiarato su questo branch,
 * non in HEAD, base che non vale); *changed = 1 se il file in HEAD e'
 * diverso dalla base. Legge le versioni della catena.
 */
eGsErr_t cmd_branch_base(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                         Oid_t *base, int *changed);

#endif /* GS_CMD_COMMON_H */

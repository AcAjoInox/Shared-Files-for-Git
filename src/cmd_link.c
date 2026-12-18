/*
 * cmd_link.c - "git shared link [-c | -m <msg>] [-f | --merge] [--adopt]
 * [--] <sorgente> [<dest>]" (REQ-F-002, D-005, D-028, D-059).
 *
 * Al comando: fetch della catena dalla sorgente in una ref temporanea,
 * file scritto dal blob dell'ultima versione, sezione in .gitshared, tutto
 * in staging; operazione in attesa con la radice della sorgente. Al commit
 * (post-commit, D-100; repo_complete_pending): catena, membership,
 * annuncio ai peer, avvisi delle versioni pubblicate nel frattempo.
 *
 * Una sorgente con il set (o il link) ancora in attesa lo completa prima
 * del fetch (D-100): il suo post-commit puo' non essere girato.
 *
 * Destinazione che esiste gia' (D-062): il file non si tocca e lo stato si
 * ricava dopo il commit come per ogni file shared. Si controlla solo che
 * una base ci sia: il contenuto nell'index e' una versione della catena, o
 * una versione compare nella storia del file. Senza base (D-029, D-102):
 * errore; -f sovrascrive con l'ultima versione; --merge collega lo stesso,
 * il file entra *divergente* e update lo unisce con la base vuota.
 *
 * Destinazione gia' shared con un altro ID (D-064): errore; con --adopt la
 * repo prende l'ID della sorgente. Due attese chiuse dallo stesso commit:
 * unlink della vecchia identita' (se collegata) e link della nuova. Il file
 * non si tocca, come per una destinazione che esiste.
 *
 * Ri-aggancio (D-043, D-079): se .gitshared dichiara gia' lo stesso ID ma
 * la repo non ha dati locali ("scollegato": un clone, o un'attesa scartata
 * durante un git stash), link non da' errore. Riprende nome e path della
 * sezione, rifa' fetch, attesa e hook, e non tocca il file: lo stato si
 * ricava poi come per ogni file shared. Se la sezione e' gia' committata
 * il collegamento vale subito.
 *
 * Forma remota (D-106): "link <url> <id> [<dest>]", riconosciuta dal
 * secondo argomento, che e' un ID. Fetch della sola catena dalla repo
 * remota (il creatore, o una sua copia: dentro c'e' scritto il creatore);
 * la catena deve avere la voce "creator", cioe' essere stata pubblicata in
 * remoto. Il nome viene dal messaggio delle versioni ("shared: <nome>"),
 * la destinazione di default e' il nome. Al commit solo la catena: nessuna
 * membership, il creatore non registra nulla. Vale anche come ri-aggancio
 * dopo un clone, con l'URL di origin (ideeRemote §4.4).
 *
 * Per nome (D-131): "link <url> [<nome> [<dest>]]". Il primo argomento
 * indica una repo e non un file (un URL di rete, il nome di un remote, una
 * cartella: remote_arg_is_repo) e il secondo non e' un ID. Un fetch porta
 * tutte le catene dell'URL (rlist.h); vale quella con quel nome, o
 * l'unica. La nascita, che l'utente non ha dato, si prende dalla catena
 * solo se l'URL e' l'autorita' che la catena dichiara: da una copia si
 * rifiuta, con l'URL dell'autorita'. Poi tutto come per ID firmato.
 *
 * --to <versione> (D-161): il file entra a quella versione invece che
 * all'ultima, con la base di update --to (il segno "pinned", D-160). Serve
 * a git shared group link, che collega i membri alle versioni dichiarate
 * con un commit solo. Solo quando il file lo scrive link.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chain.h"
#include "cmd.h"
#include "cmd_common.h"
#include "events.h"
#include "hooks.h"
#include "path.h"
#include "peers.h"
#include "remote.h"
#include "rlist.h"
#include "signers.h"
#include "state.h"
#include "sys.h"

/* La sorgente: repo, path relativo e voce in .gitshared. */
typedef struct {
    Str_t top;
    Str_t rel;
    Str_t objfmt;
    Repo_t shared; /* solo le voci del suo .gitshared */
} Source_t;

/* La vecchia identita' della destinazione, per --adopt (D-064). */
typedef struct {
    Str_t name;
    char id[GS_ID_HEX_LEN + 1U];
    char head[OID_HEX_SIZE]; /* HEAD al comando: commit dell'unlink */
    int linked;              /* ha dati locali: serve un unlink in attesa */
} Adopt_t;

/* Tutto un "git shared link", passato da una fase all'altra (cmd_link). */
typedef struct {
    CmdOpts_t o;
    Repo_t repo;
    GitBatch_t batch;
    const char *arg;      /* il primo argomento: la sorgente */
    const char *arg2;     /* il secondo (ID firmato o nome), o NULL */
    const char *arg_dest; /* la destinazione data, o NULL */
    Source_t src;
    Adopt_t old;          /* la vecchia identita', con --adopt */
    Str_t id;
    Str_t name;
    Str_t dest;
    Str_t second;         /* nome o ID firmato, per i messaggi */
    Str_t pinned;         /* --to: il valore della base (D-160) */
    char uuid[GS_ID_HEX_LEN + 1U];
    Oid_t want;           /* la nascita voluta, in remoto (D-130) */
    Oid_t blob;           /* il contenuto da scrivere */
    Oid_t in_tip;         /* la punta della catena arrivata: nascita, base, --to */
    Oid_t base_v;         /* la base trovata da check_existing (D-137) */
    int remote;           /* forma remota: <url> <id> [<dest>] (D-106) */
    int by_name;          /* forma remota per nome: <url> [<nome> [<dest>]] */
    int relink;
    int adopt;
    int existing;         /* la destinazione c'e' gia' (D-062) */
    int no_base;          /* --merge senza base (D-102) */
    int write;            /* il file si scrive dall'ultima versione */
    int dest_new;         /* il file non e' in HEAD: entra nel commit */
    int opened;           /* repo e cat-file aperti */
    int hooks;            /* hook da installare alla fine */
    int undo;             /* C-21: sezione e attesa da togliere se fallisce */
    int incoming;         /* C-33: ref temporanea da togliere se fallisce */
    int gs_new;           /* .gitshared non c'era */
} Link_t;

static void source_free(Source_t *s)
{
    str_free(&s->top);
    str_free(&s->rel);
    str_free(&s->objfmt);
    repo_close(&s->shared);
}

/* Risale dalla path del file alla repo sorgente e alla sua voce (D-005). */
static const SharedEntry_t *find_source(Repo_t *r, const char *user_path,
                                        Source_t *s)
{
    Str_t dir = STR_INIT;
    Str_t prefix = STR_INIT;
    Str_t file = STR_INIT;
    const SharedEntry_t *e = NULL;
    const char *name;

    path_split(user_path, &dir, &name);
    if ((name[0] == '\0') ||
        (repo_locate(str_cstr(&dir), &s->top, &prefix, &s->objfmt) != GS_OK) ||
        !path_join_norm(str_cstr(&prefix), name, &s->rel)) {
        msg_error(MSG_ERR_SRC_NOT_REPO, user_path);
        goto exit;
    }
    if (str_eq(&s->top, str_cstr(&r->top))) {
        /* U-11: il gesto naturale in un clone, 'link <file>' */
        e = repo_find_path(r, str_cstr(&s->rel));
        if ((e != NULL) && e->in_gitshared && e->valid && !e->in_config) {
            msg_error(MSG_ERR_SAME_REPO_UNLINKED, str_cstr(&e->path));
        } else {
            msg_error(MSG_ERR_SAME_REPO);
        }
        e = NULL;
        goto exit;
    }
    /* Tutti i peer usano lo stesso algoritmo di hash (REQ-NF-009). */
    if (!str_eq(&s->objfmt, str_cstr(&r->objfmt))) {
        msg_error(MSG_ERR_HASH_MISMATCH, str_cstr(&s->objfmt),
                  str_cstr(&r->objfmt));
        goto exit;
    }
    str_addf(&file, "%s/.gitshared", str_cstr(&s->top));
    if (repo_load_gitshared(&s->shared, str_cstr(&file), 0, 0) == GS_OK) {
        e = repo_find_path(&s->shared, str_cstr(&s->rel));
        if (e != NULL) {
            str_reset(&s->rel);
            str_add(&s->rel, str_cstr(&e->path)); /* il path dichiarato (C-12) */
        }
    }
    if ((e == NULL) || !e->valid) {
        msg_error(MSG_ERR_SRC_NOT_SHARED, user_path); /* D-019 */
        e = NULL;
    }

exit:
    str_free(&file);
    str_free(&prefix);
    str_free(&dir);
    return e;
}

/*
 * S-08: senza <dest> il path lo sceglierebbe chi ha scritto la catena
 * (.github/workflows/ci.yml, .gitattributes, Makefile in una cartella...).
 * Vale solo un nome di file semplice: niente separatori, niente '.' in
 * testa, solo ASCII stampabile, nessun carattere che Windows non ammette
 * in un nome (anche il '?' messo da str_add_printable al posto di un
 * carattere non stampabile).
 */
static int name_is_simple(const char *name)
{
    const unsigned char *c = (const unsigned char *)name;

    if ((*c == '\0') || (*c == '.')) {
        return 0;
    }
    for (; *c != '\0'; c++) {
        if ((*c < 0x20U) || (*c >= 0x7FU) || (strchr("/\\:<>\"|?*", (int)*c) != NULL)) {
            return 0;
        }
    }
    return 1;
}

/*
 * Firme (D-133): 1 se la catena tip, scaricata da url, vale dalla nascita
 * alla punta (signers_verify). La nascita la garantisce l'ID firmato, e
 * con lei le prime chiavi. Un file nato senza firme non costa processi. Se
 * non vale lo dice.
 */
static int signed_from_birth(const Repo_t *r, GitBatch_t *b, const Oid_t *tip,
                             const Oid_t *birth, const char *url, const char *id)
{
    Oid_t sb;
    Oid_t bad;

    signers_blob(b, birth, &sb);
    (void)signers_verify(b, str_cstr(&r->git_dir), tip, NULL, birth, sb.len > 0U, &bad,
                         NULL);
    if (bad.len > 0U) {
        msg_error(MSG_ERR_LINK_UNSIGNED, url, id);
        return 0;
    }
    return 1;
}

/*
 * 1 se la catena tip, scaricata da url, e' della famiglia della nascita
 * (D-130) e ogni suo vettore, dalla prima versione, vale (D-142). Se no lo
 * dice.
 */
static int chain_trusted(GitBatch_t *b, const Oid_t *tip, const Oid_t *birth,
                         const char *url, const char *id)
{
    if (!chain_family(b, tip, birth)) {
        msg_error(MSG_ERR_NOT_FAMILY, url, id);
        return 0;
    }
    if (vec_check(b, NULL, tip, 0, NULL) != VEC_CHECK_OK) {
        msg_error(MSG_ERR_BAD_VECTOR, url, id);
        return 0;
    }
    return 1;
}

/*
 * Un file gia' collegato non si tocca: il fetch sovrascriverebbe la ref
 * temporanea di un link in attesa. 1 se lo e' (errore stampato).
 */
static int already_linked(Repo_t *r, const char *id)
{
    const SharedEntry_t *e = repo_find_id(r, id);

    if ((e != NULL) && e->in_config) {
        msg_error(MSG_ERR_ALREADY_LINKED, e->in_gitshared ? str_cstr(&e->name) : id, id);
        return 1;
    }
    return 0;
}

/*
 * Se .gitshared dice gia' una nascita per l'ID (un clone), deve essere
 * want. 1 se e' un'altra (errore stampato).
 */
static int birth_differs(Repo_t *r, const char *id, const Oid_t *want)
{
    const SharedEntry_t *e = repo_find_id(r, id);
    char hex[OID_HEX_SIZE];

    if ((e == NULL) || !e->in_gitshared || shared_birth_is_zero(e->birth)) {
        return 0;
    }
    oid_to_hex(want, hex);
    if (strcmp(hex, e->birth) != 0) {
        msg_error(MSG_ERR_LINK_BIRTH_DIFFERS, str_cstr(&e->path), e->birth);
        return 1;
    }
    return 0;
}

/*
 * Forma remota (D-106): catena da <url> in refs/shared-incoming/<id>/0,
 * che deve avere un creatore; nome dal messaggio della versione. src->top
 * riceve l'URL: e' la sorgente per i messaggi e per l'attesa. GS_EXIT_OK o
 * il codice di uscita (messaggio stampato).
 */
static int remote_source(const Repo_t *r, GitBatch_t *b, const char *arg,
                         const char *id, const Oid_t *birth, int from_copy,
                         Source_t *s, Str_t *name)
{
    const char *cnt[] = { "rev-list", "--count", NULL, NULL };
    char hc[OID_HEX_SIZE];
    char ha[OID_HEX_SIZE];
    Str_t range = STR_INIT;
    Str_t out = STR_INIT;
    Oid_t copy_tip;
    unsigned long extra;
    Str_t ref = STR_INIT;
    Str_t creator = STR_INIT;
    Str_t resolved = STR_INIT;
    const char *url;
    Oid_t tip;
    int sovereign = 0;
    int drop = 0; /* la ref temporanea c'e': un errore la toglie */
    int rc = GS_EXIT_ERROR;

    /* AB-06: l'argomento si risolve come in crown: il nome di un remote
     * (il suo URL), un path relativo alla cartella corrente. Da qui in poi
     * vale l'URL risolto: fetch, confronto con l'autorita', messaggi e
     * sorgente dell'attesa. */
    if (!cmd_url_arg(r, arg, &resolved)) {
        goto exit;
    }
    url = str_cstr(&resolved);
    peers_incoming_ref(&ref, id, 0U);
    if ((remote_fetch(url, id, str_cstr(&ref)) != GS_OK) ||
        (git_batch_query(b, str_cstr(&ref), &tip) != GIT_OBJ_COMMIT)) {
        msg_error(MSG_ERR_REMOTE_FETCH, id, url);
        goto exit;
    }
    drop = 1;
    if ((remote_creator_url(b, &tip, &creator) != GS_OK) || (creator.len == 0U)) {
        msg_error(MSG_ERR_NO_CREATOR, id, url);
        goto exit;
    }
    /* D-130: la catena deve essere della famiglia della nascita data.
     * Un altro file con lo stesso UUID (una copia con un creatore scritto
     * a mano, S-04; un URL riusato) ha un'altra nascita. D-142: ogni
     * vettore della catena scaricata, dalla prima versione. */
    if (!chain_trusted(b, &tip, birth, url, id)) {
        goto exit;
    }
    /* Da una copia (D-111): chi governa il file, perche' il file seguira'
     * l'autorita' scritta nella catena, non l'URL dato. */
    if ((auth_target(b, &tip, &creator, &sovereign) == GS_OK) && (creator.len > 0U) &&
        !remote_same(str_cstr(&creator), url)) {
        printf(msg(MSG_LINK_COPY), url, str_cstr(&creator));
        putchar('\n');
        /* S-04 (D-130): una copia della stessa famiglia serve solo da
         * indirizzo. Il contenuto si prende dall'autorita'; le versioni
         * della copia che l'autorita' non ha restano fuori. Con
         * --from-copy, la copia com'e' (gia' controllata). */
        if (from_copy == 0) {
            copy_tip = tip;
            if ((remote_fetch(str_cstr(&creator), id, str_cstr(&ref)) != GS_OK) ||
                (git_batch_query(b, str_cstr(&ref), &tip) != GIT_OBJ_COMMIT)) {
                msg_error(MSG_ERR_LINK_COPY_NO_AUTH, url, str_cstr(&creator));
                goto exit;
            }
            if (!chain_trusted(b, &tip, birth, str_cstr(&creator), id)) {
                goto exit;
            }
            oid_to_hex(&tip, ha);
            oid_to_hex(&copy_tip, hc);
            str_addf(&range, "%s..%s", ha, hc);
            cnt[2] = str_cstr(&range);
            str_reset(&out);
            if ((git_run(cnt, 0U, &out) == GS_OK) &&
                ((extra = strtoul(str_cstr(&out), NULL, 10)) > 0UL)) {
                msg_warning(MSG_WARN_LINK_COPY_EXTRA, extra, url);
            }
            str_reset(&resolved);
            str_add(&resolved, str_cstr(&creator));
            url = str_cstr(&resolved);
        }
    }
    if (!signed_from_birth(r, b, &tip, birth, url, id)) { /* D-133 */
        goto exit;
    }
    rlist_version_name(b, &tip, id, name);
    str_add(&s->top, url);
    rc = GS_EXIT_OK;

exit:
    if ((rc != GS_EXIT_OK) && (drop != 0)) {
        str_reset(&out);
        str_addz(&out, str_cstr(&ref));
        (void)git_delete_refs(&out);
    }
    str_free(&out);
    str_free(&range);
    str_free(&resolved);
    str_free(&creator);
    str_free(&ref);
    return rc;
}

/*
 * Per nome (D-131): tutte le catene di <url> in ref temporanee, e tra
 * quelle valide la catena con il nome `want` (NULL: l'unica). La nascita
 * viene dalla catena, e vale solo se <url> e' l'autorita' che la catena
 * dichiara: una copia (o una repo rinominata) e' un errore che nomina
 * l'autorita'. La catena scelta passa in refs/shared-incoming/<id>/0, come
 * la lascia remote_source; le altre ref si tolgono. In uuid e birth
 * l'identita' trovata, in name il nome, in s->top l'URL. GS_EXIT_OK o il
 * codice di uscita (messaggio stampato).
 */
static int named_source(Repo_t *r, GitBatch_t *b, const char *arg,
                        const char *want, Source_t *s, Str_t *name,
                        char uuid[GS_ID_HEX_LEN + 1U], Oid_t *birth)
{
    const char *upd[] = { "update-ref", NULL, NULL, NULL };
    char hex[OID_HEX_SIZE];
    Rlist_t list = RLIST_INIT;
    Str_t resolved = STR_INIT;
    Str_t ref = STR_INIT;
    Str_t sid = STR_INIT;
    const RlistChain_t *c;
    const RlistChain_t *hit = NULL;  /* la catena di cui l'URL e' l'autorita' */
    const RlistChain_t *copy = NULL; /* una copia con quel nome */
    const char *url;
    unsigned nhit = 0U;
    unsigned ncopy = 0U;
    size_t k;
    int rc = GS_EXIT_ERROR;

    if (!cmd_url_arg(r, arg, &resolved)) {
        goto exit;
    }
    url = str_cstr(&resolved);
    if (rlist_fetch(b, url, &list) != GS_OK) {
        msg_error(MSG_ERR_LS_FETCH, url);
        goto exit;
    }
    for (k = 0U; k < list.n; k++) {
        c = &list.v[k];
        if ((c->why != RLIST_OK) ||
            ((want != NULL) && !str_eq(&c->name, want))) {
            continue;
        }
        if (c->here) {
            hit = c;
            nhit++;
        } else {
            copy = c;
            ncopy++;
        }
    }
    if ((nhit + ncopy) == 0U) {
        if (want != NULL) {
            msg_error(MSG_ERR_LINK_NO_NAME, want, url, url);
        } else {
            msg_error(MSG_ERR_LINK_NONE_AT, url);
        }
        goto exit;
    }
    if (want == NULL) {
        /* Senza nome: solo se l'URL ha un file shared solo, copie comprese
         * (chi scrive "link <url>" non sa quale delle due intende). */
        if ((nhit + ncopy) > 1U) {
            msg_error(MSG_ERR_LINK_MANY_AT, url, url);
            goto exit;
        }
    } else if ((nhit > 1U) || ((nhit == 0U) && (ncopy > 1U))) {
        /* Piu' catene con quel nome: gli ID firmati, da usare al posto
         * del nome. */
        msg_error(MSG_ERR_LINK_AMBIGUOUS, url, (nhit > 1U) ? nhit : ncopy, want);
        for (k = 0U; k < list.n; k++) {
            c = &list.v[k];
            if ((c->why == RLIST_OK) && str_eq(&c->name, want) &&
                ((nhit > 1U) ? c->here : !c->here)) {
                rlist_signed_id(c, &sid);
                (void)fprintf(stderr, "\t%s  %s\n", str_cstr(&sid),
                              str_cstr(&c->creator));
            }
        }
        goto exit;
    } else {
        /* una sola, o una dell'autorita' e delle copie: vale la prima */
    }
    if (hit == NULL) {
        /* Da una copia non si segue l'indirizzo che la copia scrive: lo
         * sceglie l'utente, ripetendo il comando. */
        msg_error(MSG_ERR_LINK_NOT_AUTH, url, str_cstr(&copy->name),
                  str_cstr(&copy->authority), str_cstr(&copy->authority),
                  str_cstr(&copy->name));
        goto exit;
    }
    /* Un file gia' collegato non si tocca: la ref /0 puo' essere quella di
     * un link in attesa. La nascita dichiarata deve reggere al controllo di
     * famiglia, come quella scritta dall'utente (D-130). */
    if (already_linked(r, hit->id) || !chain_trusted(b, &hit->tip, &hit->birth, url, hit->id)) {
        goto exit;
    }
    if (!signed_from_birth(r, b, &hit->tip, &hit->birth, url, hit->id)) { /* D-133 */
        goto exit;
    }
    peers_incoming_ref(&ref, hit->id, 0U);
    oid_to_hex(&hit->tip, hex);
    upd[1] = str_cstr(&ref);
    upd[2] = hex;
    if (git_run(upd, 0U, NULL) != GS_OK) {
        msg_error(MSG_ERR_REMOTE_FETCH, hit->id, url);
        goto exit;
    }
    /* Chi si aspettava il creatore deve vedere che comanda un altro. */
    if (hit->sovereign) {
        printf(msg(MSG_LINK_NAMED_AUTH), str_cstr(&hit->name),
               str_cstr(&hit->creator), str_cstr(&hit->authority));
        putchar('\n');
    }
    memcpy(uuid, hit->id, GS_ID_HEX_LEN + 1U);
    *birth = hit->birth;
    str_reset(name);
    str_add(name, str_cstr(&hit->name));
    str_add(&s->top, url);
    rc = GS_EXIT_OK;

exit:
    rlist_drop(&list);
    str_free(&sid);
    str_free(&ref);
    str_free(&resolved);
    return rc;
}

/* 1 se il file c'e' e si apre. */
static int file_exists(const char *path)
{
    FILE *f = sys_fopen(path, "rb");

    if (f != NULL) {
        (void)fclose(f);
    }
    return f != NULL;
}

/*
 * C-21: un antenato della destinazione che e' un file (nel working tree o
 * nell'index): update-index fallirebbe dopo la scrittura dell'attesa e di
 * .gitshared. 1 e l'antenato in which.
 */
static int parent_is_file(const Repo_t *r, GitBatch_t *b, const char *dest,
                          Str_t *which)
{
    Str_t disk = STR_INIT;
    Str_t name = STR_INIT;
    const char *slash;
    Oid_t oid;
    FILE *f;
    int found = 0;

    for (slash = strchr(dest, '/'); (slash != NULL) && (found == 0);
         slash = strchr(slash + 1, '/')) {
        str_reset(which);
        str_addn(which, dest, (size_t)(slash - dest));
        str_reset(&disk);
        str_addf(&disk, "%s/%s", str_cstr(&r->top), str_cstr(which));
        str_reset(&name);
        str_addf(&name, ":%s", str_cstr(which));
        f = sys_is_dir(str_cstr(&disk)) ? NULL : sys_fopen(str_cstr(&disk), "rb");
        found = (f != NULL) || (git_batch_query(b, str_cstr(&name), &oid) == GIT_OBJ_BLOB);
        if (f != NULL) {
            (void)fclose(f);
        }
    }
    str_free(&name);
    str_free(&disk);
    return found;
}

/*
 * C-21: la scrittura e' fallita dopo l'attesa e la sezione di .gitshared.
 * Si toglie la sezione (e .gitshared, se non dichiara altro e non c'era) e
 * l'attesa, come se il comando non fosse partito.
 */
static void undo_link(const Repo_t *r, const char *id, const char *name,
                      int gitshared_new)
{
    const char *cfg[] = { "config", "-f", NULL, "--remove-section", NULL, NULL };
    const char *pend[] = { "config", "--unset-all", NULL, NULL };
    Str_t file = STR_INIT;
    Str_t key = STR_INIT;

    str_addf(&file, "%s/.gitshared", str_cstr(&r->top));
    str_addf(&key, "shared.%s", name);
    cfg[2] = str_cstr(&file);
    cfg[4] = str_cstr(&key);
    (void)git_run(cfg, PROC_STDERR_NULL, NULL);
    if (gitshared_new != 0) {
        (void)sys_remove(str_cstr(&file));
    }
    str_reset(&key);
    str_addf(&key, "shared.%s.pending", id);
    pend[2] = str_cstr(&key);
    (void)git_run(pend, PROC_STDERR_NULL, NULL);
    str_free(&key);
    str_free(&file);
}

/*
 * B-44: link scrive l'ultima versione della catena, non il file che si
 * vede nella sorgente. 1 se sono diversi: il file committato nella
 * sorgente non e' la versione, o ha modifiche non committate.
 */
static int source_differs(const Source_t *s, const Oid_t *blob)
{
    const char *rp[] = { "-C", NULL, "rev-parse", "-q", "--verify", NULL, NULL };
    const char *df[] = { "-C", NULL, "--literal-pathspecs", "diff", "--quiet",
                         "HEAD", "--", NULL, NULL };
    Str_t spec = STR_INIT;
    Str_t out = STR_INIT;
    Oid_t head;
    int code = 0;
    int differs = 0;

    str_addf(&spec, "HEAD:%s", str_cstr(&s->rel));
    rp[1] = str_cstr(&s->top);
    rp[5] = str_cstr(&spec);
    if (git_capture(rp, PROC_STDERR_NULL | PROC_CLEAN_ENV, &out, &code) != GS_OK) {
        code = -1;
    }
    str_trim_eol(&out);
    if ((code != 0) || !oid_from_hex(&head, out.buf, out.len) || !oid_eq(&head, blob)) {
        differs = 1;
    } else {
        df[1] = str_cstr(&s->top);
        df[7] = str_cstr(&s->rel);
        differs = (git_capture(df, PROC_STDERR_NULL | PROC_CLEAN_ENV, &out, &code) == GS_OK) &&
                  (code == 1);
    }
    str_free(&out);
    str_free(&spec);
    return differs;
}

/* 1 se la sorgente ha un'operazione in attesa per l'ID (set o link). */
static int source_pending(const Source_t *s, const char *id)
{
    const char *args[] = { "-C", NULL, "config", "--local", "--get", NULL, NULL };
    Str_t key = STR_INIT;
    Str_t out = STR_INIT;
    int code = 1;

    str_addf(&key, "shared.%s.pending", id);
    args[1] = str_cstr(&s->top);
    args[5] = str_cstr(&key);
    if (git_capture(args, PROC_STDERR_NULL | PROC_CLEAN_ENV, &out, &code) != GS_OK) {
        code = 1;
    }
    str_free(&out);
    str_free(&key);
    return code == 0;
}

/*
 * Sorgente con un set o un link in attesa (D-100): di solito committato,
 * ma nessun comando git shared vi e' girato dopo (hook saltato). Lo
 * completa la sorgente stessa, con le sue regole (D-077), senza scartare
 * nulla. 1 se adesso non e' piu' in attesa.
 */
static int source_settle(const Source_t *s, const char *id)
{
    const char *args[] = { "-C", NULL, "shared", "hook", "complete", NULL };

    if (!source_pending(s, id)) {
        return 1;
    }
    args[1] = str_cstr(&s->top);
    (void)git_run(args, PROC_CLEAN_ENV, NULL); /* i suoi avvisi su stderr */
    return !source_pending(s, id);
}

/*
 * --adopt (D-064): la vecchia identita' non deve avere attese; se ha dati
 * locali, HEAD deve dichiararla, perche' il suo unlink si confermi con un
 * commit che discende da HEAD (D-081). GS_EXIT_OK o il codice di uscita.
 */
static int prepare_adopt(GitBatch_t *b, const SharedEntry_t *old, Adopt_t *a)
{
    Oid_t head;
    int declared = 0;

    if (old->pending != SHARED_PENDING_NONE) {
        msg_error(MSG_ERR_PENDING_OP, str_cstr(&old->path));
        return GS_EXIT_ERROR;
    }
    if (!old->valid) {
        msg_error(MSG_ERR_ALREADY_SHARED, str_cstr(&old->path),
                  str_cstr(&old->name));
        return GS_EXIT_ERROR;
    }
    str_add(&a->name, str_cstr(&old->name));
    memcpy(a->id, old->id, sizeof a->id);
    a->linked = old->in_config;
    if (a->linked) {
        if ((git_batch_query(b, "HEAD", &head) != GIT_OBJ_COMMIT) ||
            (repo_rev_declares(b, "HEAD", a->id, &declared) != GS_OK) ||
            (declared == 0)) {
            msg_error(MSG_ERR_UNLINK_UNCOMMITTED, str_cstr(&old->path));
            return GS_EXIT_ERROR;
        }
        oid_to_hex(&head, a->head);
    }
    return GS_EXIT_OK;
}

/*
 * Destinazione che esiste (D-062): un file tracciato e regolare, con una
 * base nella catena appena ricevuta (refs/shared-incoming/<id>/0). Il
 * contenuto nell'index e' quello che il commit di conferma portera': se e'
 * una versione la base c'e'; se no la si cerca nella storia del file.
 * Senza base: errore, salvo --merge (*no_base = 1, D-102). La base, il
 * commit della versione, in *base_v (D-137). GS_EXIT_OK o il codice di
 * uscita (messaggio stampato).
 */
static int check_existing(const Repo_t *r, GitBatch_t *b, const char *id,
                          const char *dest, int merge, int *no_base,
                          Oid_t *base_v)
{
    OidList_t chain = OIDLIST_INIT;
    OidList_t commits = OIDLIST_INIT;
    size_t k;
    Str_t full = STR_INIT;
    Str_t name = STR_INIT;
    Oid_t local;
    size_t base = 0U;
    int found = 0;
    int rc = GS_EXIT_ERROR;

    *no_base = 0;
    base_v->len = 0U;
    if (cmd_resolve_tracked(str_cstr(&r->top), dest, &full) != GS_OK) {
        goto exit; /* cartella, non tracciato, in conflitto, non regolare */
    }
    str_addf(&name, ":%s", dest);
    if (!git_batch_blob(b, str_cstr(&name), &local)) {
        msg_error(MSG_ERR_NOT_TRACKED, dest);
        goto exit;
    }
    peers_incoming_ref(&name, id, 0U);
    if ((chain_versions_ref(b, str_cstr(&name), &chain, &commits) != GS_OK) ||
        (chain.n == 0U)) {
        msg_error(MSG_ERR_CHAIN, dest);
        goto exit;
    }
    /* Il contenuto e' una versione: la piu' recente con quel contenuto. */
    for (k = 0U; (k < chain.n) && (found == 0); k++) {
        if (oid_eq(&chain.v[k], &local)) {
            found = 1;
            base = k;
        }
    }
    if ((found == 0) &&
        (state_find_base(r, dest, NULL, &chain, &base, &found) != GS_OK)) {
        msg_fatal(MSG_ERR_PROC, "git log");
        rc = GS_EXIT_FATAL;
        goto exit;
    }
    if (found != 0) {
        *base_v = commits.v[base];
        rc = GS_EXIT_OK;
    } else if (merge != 0) {
        *no_base = 1;
        rc = GS_EXIT_OK;
    } else {
        msg_error(MSG_ERR_LINK_NO_BASE, dest);
    }

exit:
    oidlist_free(&commits);
    oidlist_free(&chain);
    str_free(&name);
    str_free(&full);
    return rc;
}

/*
 * --to (D-161): la versione nella catena appena arrivata, la cui punta e'
 * tip. In blob il suo contenuto, in base il valore da scrivere in
 * .gitshared. 0 con l'errore stampato.
 */
static int link_to(GitBatch_t *b, const Oid_t *tip, const char *label,
                   const char *version, Oid_t *blob, Str_t *base)
{
    static const Oid_t none = { 0U, { 0U } };
    Str_t name = STR_INIT;
    char hex[OID_HEX_SIZE];
    Oid_t v;
    int ok = 0;

    if (!cmd_version_named(b, label, version, tip, &none, &none, &v)) {
        /* gia' detto */
    } else {
        oid_to_hex(&v, hex);
        str_addf(&name, "%s:content", hex);
        ok = (chain_is_ancestor(b, &v, tip) == 1) &&
             (git_batch_blob(b, str_cstr(&name), blob) != 0);
        if (ok) {
            cmd_pinned_base(&v, tip, base);
        } else {
            msg_error(MSG_ERR_COMPARE_NOT_VERSION, version, label);
        }
    }
    str_free(&name);
    return ok;
}

/* ------------------------------------------------------------------------
 * Le fasi di cmd_link. Ognuna ritorna GS_EXIT_OK per andare avanti, o il
 * codice di uscita con il messaggio stampato; link_finish chiude sempre.
 * ------------------------------------------------------------------------ */

static void link_init(Link_t *k)
{
    const Repo_t none = REPO_INIT;

    k->repo = none;
    k->arg = NULL;
    k->arg2 = NULL;
    k->arg_dest = NULL;
    str_init(&k->src.top);
    str_init(&k->src.rel);
    str_init(&k->src.objfmt);
    k->src.shared = none;
    str_init(&k->old.name);
    k->old.id[0] = '\0';
    k->old.head[0] = '\0';
    k->old.linked = 0;
    str_init(&k->id);
    str_init(&k->name);
    str_init(&k->dest);
    str_init(&k->second);
    str_init(&k->pinned);
    k->uuid[0] = '\0';
    k->want.len = 0U;
    k->blob.len = 0U;
    k->in_tip.len = 0U;
    k->base_v.len = 0U;
    k->remote = 0;
    k->by_name = 0;
    k->relink = 0;
    k->adopt = 0;
    k->existing = 0;
    k->no_base = 0;
    k->write = 1;
    k->dest_new = 1;
    k->opened = 0;
    k->hooks = 0;
    k->undo = 0;
    k->incoming = 0;
    k->gs_new = 0;
}

/* Il collegamento detto con il messaggio id: destinazione, nome, sorgente. */
static void link_say(const Link_t *k, eMsgId_t id)
{
    printf(msg(id), str_cstr(&k->dest), str_cstr(&k->name), str_cstr(&k->src.top));
    putchar('\n');
}

/*
 * Opzioni e argomenti; apre la repo. Forma remota (D-106, D-130): il
 * secondo argomento e' l'ID firmato <uuid><nascita>, attaccati; solo l'UUID
 * e' riconosciuto per dire che manca la nascita. Per nome (D-131): il
 * secondo argomento non e' un ID e il primo indica una repo, non il file di
 * un'altra repo locale.
 */
static int link_args(Link_t *k, int argc, char **argv)
{
    Str_t cwd = STR_INIT;
    const char *barg = NULL; /* la nascita dentro l'ID firmato */
    eSharedArg_t kind;
    int first;
    int npos;
    int rc = GS_EXIT_USAGE;

    first = cmd_parse(argc, argv,
                      CMD_OPT_COMMIT | CMD_OPT_FORCE | CMD_OPT_MERGE | CMD_OPT_ADOPT |
                          CMD_OPT_FROM_COPY | CMD_OPT_TO,
                      MSG_USAGE_LINK, &k->o);
    if (first < 0) {
        goto exit;
    }
    npos = argc - first;
    if (npos >= 2) {
        kind = shared_split_id(argv[first + 1], k->uuid, &barg);
        k->remote = (kind != SHARED_ARG_NOT_ID);
        if ((kind == SHARED_ARG_BAD) ||
            ((kind == SHARED_ARG_SIGNED) &&
             (shared_birth_is_zero(barg) || !oid_from_hex(&k->want, barg, strlen(barg))))) {
            msg_error(MSG_ERR_LINK_BAD_BIRTH, argv[first + 1]);
            fputs(msg(MSG_USAGE_LINK), stderr);
            goto exit;
        }
    }
    if ((npos < 1) || (npos > 3)) {
        msg_error((npos < 1) ? MSG_ERR_MISSING_PATH : MSG_ERR_TOO_MANY_ARGS);
        fputs(msg(MSG_USAGE_LINK), stderr);
        goto exit;
    }
    if ((k->o.force != 0U) && (k->o.merge != 0U)) {
        msg_error(MSG_ERR_FORCE_MERGE);
        fputs(msg(MSG_USAGE_LINK), stderr);
        goto exit;
    }
    rc = cmd_open(&k->repo, &k->batch);
    if (rc != GS_EXIT_OK) {
        goto exit;
    }
    k->opened = 1;
    rc = GS_EXIT_USAGE;
    str_addf(&cwd, "%s/%s", str_cstr(&k->repo.top), str_cstr(&k->repo.prefix));
    if (!k->remote && remote_arg_is_repo(str_cstr(&cwd), argv[first])) {
        k->remote = 1;
        k->by_name = 1;
    }
    if (npos > (k->remote ? 3 : 2)) {
        msg_error(MSG_ERR_TOO_MANY_ARGS);
        fputs(msg(MSG_USAGE_LINK), stderr);
        goto exit;
    }
    if (k->by_name && (k->o.from_copy != 0U)) {
        msg_error(MSG_ERR_LINK_NAME_FROM_COPY);
        goto exit;
    }
    k->arg = argv[first];
    k->arg2 = (npos >= 2) ? argv[first + 1] : NULL;
    k->arg_dest = (npos == (k->remote ? 3 : 2)) ? argv[argc - 1] : NULL;
    rc = GS_EXIT_OK;

exit:
    str_free(&cwd);
    return rc;
}

/* La sorgente: per nome, remota o locale. In id, name e src. */
static int link_source(Link_t *k)
{
    const SharedEntry_t *se;
    char hex[OID_HEX_SIZE];

    if (k->by_name) {
        if (named_source(&k->repo, &k->batch, k->arg, k->arg2, &k->src, &k->name,
                         k->uuid, &k->want) != GS_EXIT_OK) {
            return GS_EXIT_ERROR;
        }
        str_add(&k->id, k->uuid);
        k->incoming = 1;
        /* Se .gitshared dice gia' una nascita (un clone), deve essere
         * quella della catena. */
        if (birth_differs(&k->repo, k->uuid, &k->want)) {
            return GS_EXIT_ERROR;
        }
        if (k->arg2 != NULL) {
            str_add(&k->second, k->arg2);
        } else {
            oid_to_hex(&k->want, hex);
            str_addf(&k->second, "%s%s", k->uuid, hex);
        }
    } else if (k->remote) {
        str_add(&k->second, k->arg2);
        if (already_linked(&k->repo, k->uuid)) {
            return GS_EXIT_ERROR;
        }
        /* La nascita: sempre dall'utente, anche nel ri-aggancio dopo un
         * clone (decisione dell'autore). Mai dal remoto. Se .gitshared ne
         * dice gia' una, deve essere la stessa. */
        if (k->want.len == 0U) {
            msg_error(MSG_ERR_LINK_NEED_BIRTH, k->arg2);
            return GS_EXIT_USAGE;
        }
        if (birth_differs(&k->repo, k->uuid, &k->want) ||
            (remote_source(&k->repo, &k->batch, k->arg, k->uuid, &k->want,
                           (int)k->o.from_copy, &k->src, &k->name) != GS_EXIT_OK)) {
            return GS_EXIT_ERROR;
        }
        str_add(&k->id, k->uuid);
        k->incoming = 1;
    } else {
        se = find_source(&k->repo, k->arg, &k->src);
        if (se == NULL) {
            return GS_EXIT_ERROR;
        }
        str_add(&k->name, str_cstr(&se->name));
        str_add(&k->id, se->id);
    }
    return GS_EXIT_OK;
}

/*
 * La destinazione (D-028) e che cosa ne sara': ri-aggancio, --adopt
 * (D-064), file che esiste (D-062) o file nuovo.
 */
static int link_dest(Link_t *k)
{
    Str_t text = STR_INIT;
    SharedEntry_t *e;
    int rc = GS_EXIT_ERROR;

    if (k->arg_dest != NULL) {
        if (!cmd_repo_path(&k->repo, k->arg_dest, &k->dest) ||
            (strchr(k->arg_dest, '\n') != NULL) ||
            !path_is_plain(str_cstr(&k->dest))) { /* C-31: dentro .git */
            msg_error(MSG_ERR_DEST_PATH, k->arg_dest);
            goto exit;
        }
    } else if (k->remote) {
        /* il path nel creatore non si conosce: il nome del file, dalla
         * radice come in locale, se e' un nome semplice (S-08) */
        if (!name_is_simple(str_cstr(&k->name)) ||
            !path_join_norm("", str_cstr(&k->name), &k->dest)) {
            msg_error(MSG_ERR_LINK_NAME_UNSAFE, str_cstr(&k->name), k->arg,
                      str_cstr(&k->second));
            goto exit;
        }
    } else {
        str_add(&k->dest, str_cstr(&k->src.rel));
    }
    if (shared_path_reserved(str_cstr(&k->dest))) {
        msg_error(MSG_ERR_PATH_RESERVED, str_cstr(&k->dest)); /* B-36 */
        goto exit;
    }
    e = repo_find_id(&k->repo, str_cstr(&k->id));
    k->relink = (e != NULL) && e->in_gitshared && e->valid && !e->in_config;
    if (k->relink) {
        /* Ri-aggancio: vale la sezione che c'e' (nome e path locali). Il
         * file non si tocca mai: -f, --merge e --adopt non c'entrano. */
        if ((k->arg_dest != NULL) && !str_eq(&e->path, str_cstr(&k->dest))) {
            msg_error(MSG_ERR_RELINK_PATH, str_cstr(&e->name), str_cstr(&e->path));
            goto exit;
        }
        if ((k->o.force != 0U) || (k->o.merge != 0U) || (k->o.adopt != 0U) ||
            (k->o.to != NULL)) {
            msg_error(MSG_ERR_RELINK_OPTS, str_cstr(&e->path));
            goto exit;
        }
        str_reset(&k->dest);
        str_add(&k->dest, str_cstr(&e->path));
        str_reset(&k->name);
        str_add(&k->name, str_cstr(&e->name));
        k->write = 0;
        rc = GS_EXIT_OK;
        goto exit;
    }
    if ((e != NULL) && (e->in_gitshared || e->in_config)) {
        msg_error(MSG_ERR_ALREADY_LINKED, str_cstr(&k->name), str_cstr(&k->id));
        goto exit;
    }
    /* Destinazione gia' shared con un altro ID (D-064). */
    e = repo_find_path(&k->repo, str_cstr(&k->dest));
    if ((e != NULL) && (k->o.adopt == 0U)) {
        msg_error(MSG_ERR_DEST_SHARED, str_cstr(&k->dest), str_cstr(&e->name));
        goto exit;
    }
    if ((e == NULL) && (k->o.adopt != 0U)) {
        msg_error(MSG_ERR_ADOPT_NOT_SHARED, str_cstr(&k->dest));
        goto exit;
    }
    if (e != NULL) {
        str_reset(&k->dest);
        str_add(&k->dest, str_cstr(&e->path)); /* il path dichiarato (C-29) */
        rc = prepare_adopt(&k->batch, e, &k->old);
        if (rc != GS_EXIT_OK) {
            goto exit;
        }
        rc = GS_EXIT_ERROR;
        k->adopt = 1;
    }
    /* Il nome della vecchia identita' si libera con --adopt. */
    if ((repo_find_name(&k->repo, str_cstr(&k->name)) != NULL) &&
        !(k->adopt && str_eq(&k->old.name, str_cstr(&k->name)))) {
        msg_error(MSG_ERR_NAME_USED, str_cstr(&k->name));
        goto exit;
    }
    k->existing = cmd_path_exists(&k->repo, &k->batch, str_cstr(&k->dest));
    str_addf(&text, "%s/%s", str_cstr(&k->repo.top), str_cstr(&k->dest));
    if (k->existing && sys_is_dir(str_cstr(&text))) {
        msg_error(MSG_ERR_IS_DIR, str_cstr(&k->dest));
        goto exit;
    }
    if (parent_is_file(&k->repo, &k->batch, str_cstr(&k->dest), &text)) {
        msg_error(MSG_ERR_DEST_PARENT_FILE, str_cstr(&k->dest), str_cstr(&text));
        goto exit;
    }
    k->write = !k->existing || (k->o.force != 0U);
    if (!k->write && (k->o.to != NULL)) {
        msg_error(MSG_ERR_LINK_TO_KEPT, str_cstr(&k->dest));
        goto exit;
    }
    rc = GS_EXIT_OK;

exit:
    str_free(&text);
    return rc;
}

/*
 * La catena, prima di scrivere: sorgente in attesa completata (D-100),
 * limite dei peer (B-38), fetch in refs/shared-incoming/<id>/0 (D-040; in
 * remoto e' gia' arrivata), contenuto, vettori, --to e, per una
 * destinazione che esiste, la base (D-062, D-029).
 */
static int link_chain(Link_t *k)
{
    PeerTally_t tally = { 0U, 0U, 0U };
    Str_t peers = STR_INIT;
    Str_t text = STR_INIT;
    Oid_t head_blob;
    uint8_t fetched = 0U;
    int rc = GS_EXIT_ERROR;

    if (!k->remote && !source_settle(&k->src, str_cstr(&k->id))) {
        msg_error(MSG_ERR_SRC_PENDING, k->arg, str_cstr(&k->src.top));
        goto exit;
    }
    /* B-38: il gruppo (la sorgente e i suoi peer) diventa l'elenco dei peer
     * di questa repo, e questa repo entra in quello di ognuno: al piu'
     * GS_PEER_MAX. Si controlla qui, prima di scrivere qualcosa. */
    if (!k->remote && (peers_of(str_cstr(&k->src.top), str_cstr(&k->id), &peers) == GS_OK) &&
        ((str_zcount(&peers) + 1U) > GS_PEER_MAX)) {
        msg_error(MSG_ERR_TOO_MANY_PEERS, str_cstr(&k->dest), GS_PEER_MAX);
        goto exit;
    }
    str_reset(&peers);
    if (k->remote) {
        fetched = 1U;
    } else {
        str_addz(&peers, str_cstr(&k->src.top));
        peers_fetch(str_cstr(&k->dest), str_cstr(&k->id), &peers, &fetched, &tally);
        k->incoming = (fetched != 0U);
    }
    peers_incoming_ref(&text, str_cstr(&k->id), 0U);
    str_add(&text, ":content");
    if ((fetched == 0U) || (git_batch_blob(&k->batch, str_cstr(&text), &k->blob) == 0)) {
        msg_error(MSG_ERR_SRC_NO_VERSIONS, k->arg, str_cstr(&k->src.top));
        goto exit;
    }
    peers_incoming_ref(&text, str_cstr(&k->id), 0U);
    if (git_batch_query(&k->batch, str_cstr(&text), &k->in_tip) != GIT_OBJ_COMMIT) {
        msg_error(MSG_ERR_CHAIN, str_cstr(&k->dest));
        goto exit;
    }
    /* D-142: i vettori della catena del peer, dalla prima versione (in
     * remoto li ha gia' controllati remote_source) */
    if (!k->remote && (vec_check(&k->batch, NULL, &k->in_tip, 0, NULL) != VEC_CHECK_OK)) {
        msg_error(MSG_ERR_BAD_VECTOR, str_cstr(&k->src.top), str_cstr(&k->id));
        goto exit;
    }
    if ((k->o.to != NULL) &&
        !link_to(&k->batch, &k->in_tip, str_cstr(&k->dest), k->o.to, &k->blob, &k->pinned)) {
        goto exit;
    }
    if (!k->remote && k->write && (k->o.to == NULL) && source_differs(&k->src, &k->blob)) {
        msg_warning(MSG_WARN_LINK_SOURCE_DIFFERS, k->arg); /* B-44 */
    }
    if (k->existing && (k->write == 0)) {
        rc = check_existing(&k->repo, &k->batch, str_cstr(&k->id), str_cstr(&k->dest),
                            (int)k->o.merge, &k->no_base, &k->base_v);
        if (rc != GS_EXIT_OK) {
            goto exit;
        }
    }
    str_reset(&text);
    str_addf(&text, "HEAD:%s", str_cstr(&k->dest));
    k->dest_new = !git_batch_blob(&k->batch, str_cstr(&text), &head_blob);
    rc = GS_EXIT_OK;

exit:
    str_free(&text);
    str_free(&peers);
    return rc;
}

/*
 * La scrittura: l'attesa per prima (come set), la vecchia identita' con
 * --adopt, la sezione in .gitshared con nascita e base, il file, lo
 * staging.
 */
static int link_write(Link_t *k)
{
    Str_t text = STR_INIT;
    Oid_t birth;
    char birth_hex[OID_HEX_SIZE];
    char base_hex[OID_HEX_SIZE];
    int rc = GS_EXIT_ERROR;

    if (cmd_set_pending(&k->repo, str_cstr(&k->id), "link", str_cstr(&k->dest),
                        str_cstr(&k->src.top), k->remote, NULL) != GS_OK) {
        msg_error(MSG_ERR_PENDING);
        goto exit;
    }
    k->incoming = 0; /* ora la ref serve all'attesa */
    if (k->adopt) {
        /* La vecchia identita' esce con lo stesso commit (D-064). */
        if (k->old.linked &&
            (cmd_set_pending(&k->repo, k->old.id, "unlink", str_cstr(&k->dest), NULL, 0,
                             k->old.head) != GS_OK)) {
            msg_error(MSG_ERR_PENDING);
            goto exit;
        }
        if (cmd_drop_gitshared(&k->repo, str_cstr(&k->old.name)) != GS_OK) {
            msg_error(MSG_ERR_WRITE_GITSHARED);
            goto exit;
        }
    }
    /* La nascita (D-130): in locale, quella della catena della sorgente,
     * che e' fidata come ogni dato locale (S-13); zero se il file e' solo
     * locale. In remoto: quella dell'ID firmato <uuid><nascita>. */
    birth_hex[0] = '\0';
    if (k->remote) {
        oid_to_hex(&k->want, birth_hex); /* controllata da remote_source */
    } else if ((chain_birth(&k->batch, &k->in_tip, &birth) == GS_OK) && (birth.len > 0U)) {
        oid_to_hex(&birth, birth_hex);
    } else {
        /* file solo locale: nascita zero */
    }
    str_addf(&text, "%s/.gitshared", str_cstr(&k->repo.top));
    k->gs_new = !file_exists(str_cstr(&text));
    /* La base (D-137): la versione collegata, cioe' la catena arrivata;
     * per una destinazione che esiste quella trovata da check_existing, o
     * "none" se non c'e' (--merge, unione senza base, D-029). */
    if (k->existing && (k->write == 0)) {
        if (k->no_base != 0) {
            (void)snprintf(base_hex, sizeof base_hex, "none");
        } else {
            oid_to_hex(&k->base_v, base_hex);
        }
    } else {
        oid_to_hex(&k->in_tip, base_hex);
    }
    if (!k->relink &&
        (cmd_write_gitshared(&k->repo, str_cstr(&k->name), str_cstr(&k->id), birth_hex,
                             str_cstr(&k->dest),
                             (k->o.to != NULL) ? str_cstr(&k->pinned) : base_hex) != GS_OK)) {
        msg_error(MSG_ERR_WRITE_GITSHARED);
        goto exit;
    }
    k->undo = !k->relink && !k->adopt; /* C-21: da qui un errore toglie sezione e attesa */
    if (k->write && (cmd_write_file(&k->repo, str_cstr(&k->dest), &k->blob) != GS_OK)) {
        msg_error(MSG_ERR_WRITE_FILE, str_cstr(&k->dest));
        goto exit;
    }
    /* Ri-aggancio: il file non si tocca. Se non e' in HEAD (attesa
     * scartata da uno stash, poi stash pop) torna in staging con
     * .gitshared; se c'e', eventuali modifiche dell'utente restano fuori
     * dal commit. Una destinazione che esiste e' gia' nell'index
     * (check_existing): quello che c'e' in staging resta com'e'. */
    if (k->relink && k->dest_new && (cmd_stage(&k->repo, str_cstr(&k->dest)) != GS_OK)) {
        msg_error(MSG_ERR_WRITE_FILE, str_cstr(&k->dest));
        goto exit;
    }
    if (cmd_stage(&k->repo, ".gitshared") != GS_OK) {
        msg_error(MSG_ERR_STAGE_GITSHARED);
        goto exit;
    }
    k->undo = 0;
    k->hooks = 1; /* REQ-F-016: installati alla fine, in link_finish */
    rc = GS_EXIT_OK;

exit:
    str_free(&text);
    return rc;
}

/* La repo in memoria come appena scritta, per gli hook. */
static void link_memory(Link_t *k)
{
    SharedEntry_t *e;

    if (k->adopt) {
        e = repo_find_id(&k->repo, k->old.id);
        if (e != NULL) {
            e->in_gitshared = 0U;
            if (k->old.linked) {
                str_add(&e->pending_path, str_cstr(&k->dest));
                str_add(&e->pending_branch, str_cstr(&k->repo.branch));
                str_add(&e->pending_commit, k->old.head);
                e->pending = SHARED_PENDING_UNLINK;
            }
        }
    }
    if (!k->relink) {
        e = repo_add(&k->repo);
        str_add(&e->name, str_cstr(&k->name));
        str_add(&e->path, str_cstr(&k->dest));
        memcpy(e->id, str_cstr(&k->id), GS_ID_HEX_LEN + 1U);
        e->in_gitshared = 1U;
        e->valid = 1U;
    } else {
        e = repo_find_id(&k->repo, str_cstr(&k->id));
    }
    /* Come la chiave appena scritta (D-113): un ri-aggancio puo' avere
     * campi letti da chiavi vecchie rimaste. */
    str_reset(&e->pending_src);
    str_reset(&e->pending_path);
    str_reset(&e->pending_branch);
    str_reset(&e->pending_commit);
    str_add(&e->pending_src, str_cstr(&k->src.top));
    str_add(&e->pending_path, str_cstr(&k->dest));
    str_add(&e->pending_branch, str_cstr(&k->repo.branch));
    e->in_config = 1U;
    e->pending = SHARED_PENDING_LINK;
    e->pending_packed = 1U;
    e->pending_remote = (k->remote != 0) ? 1U : 0U;
}

/*
 * Ri-aggancio con la sezione gia' committata (es. un clone): niente da
 * committare, il collegamento vale subito. Senza -c: in staging. Con -c:
 * commit dedicato di .gitshared e del file (D-007), poi il completamento
 * con un cat-file che veda il nuovo HEAD.
 */
static int link_commit(Link_t *k)
{
    Str_t text = STR_INIT;
    Str_t paths = STR_INIT;
    const SharedEntry_t *e;
    const char *message = k->o.message;
    int rc = GS_EXIT_ERROR;

    if (k->relink) {
        if (cmd_reopen(&k->repo, &k->batch) != GS_EXIT_OK) {
            k->opened = 0;
            goto exit;
        }
        e = repo_find_id(&k->repo, str_cstr(&k->id));
        if ((e != NULL) && (e->pending == SHARED_PENDING_NONE)) {
            link_say(k, MSG_LINK_DONE);
            rc = GS_EXIT_OK;
            goto exit;
        }
    }
    if (k->o.commit == 0U) {
        link_say(k, MSG_LINK_STAGED);
        rc = GS_EXIT_OK;
        goto exit; /* note in link_finish */
    }
    if (message == NULL) {
        str_addf(&text, msg(MSG_LINK_COMMIT_MSG), str_cstr(&k->dest));
        message = str_cstr(&text);
    }
    str_addz(&paths, ".gitshared");
    if (k->dest_new || k->write) {
        str_addz(&paths, str_cstr(&k->dest));
    }
    if (cmd_commit(&k->repo, message, &paths) != GS_OK) {
        msg_error(MSG_ERR_COMMIT);
        goto exit;
    }
    if (cmd_reopen(&k->repo, &k->batch) != GS_EXIT_OK) {
        k->opened = 0;
        goto exit;
    }
    e = repo_find_path(&k->repo, str_cstr(&k->dest));
    if ((e != NULL) && (e->pending == SHARED_PENDING_NONE)) {
        link_say(k, MSG_LINK_DONE);
    }
    rc = GS_EXIT_OK;

exit:
    str_free(&paths);
    str_free(&text);
    return rc;
}

/*
 * Fine, con qualunque esito: se e' fallito, sezione, attesa e ref
 * temporanea tolte (C-21, C-33); se e' riuscito, l'evento (D-149) e che
 * cosa succede al file. Poi gli hook e la memoria.
 */
static void link_finish(Link_t *k, int rc)
{
    Str_t ref = STR_INIT;
    Str_t refs = STR_INIT;

    if ((rc != GS_EXIT_OK) && (k->undo != 0)) {
        undo_link(&k->repo, str_cstr(&k->id), str_cstr(&k->name), k->gs_new);
        k->incoming = 1;
    }
    if ((rc != GS_EXIT_OK) && (k->incoming != 0)) {
        /* C-33: nessun'attesa la usa, e nessun comando la toglierebbe */
        peers_incoming_ref(&ref, str_cstr(&k->id), 0U);
        str_addz(&refs, str_cstr(&ref));
        (void)git_delete_refs(&refs);
    }
    if ((rc == GS_EXIT_OK) && (k->opened != 0)) {
        events_add(str_cstr(&k->repo.top), "link", str_cstr(&k->id), NULL); /* D-149 */
    }
    /* Che cosa succede al file, dopo il messaggio del collegamento. */
    if ((rc == GS_EXIT_OK) && k->adopt) {
        printf(msg(MSG_LINK_ADOPTED), str_cstr(&k->dest), k->old.id);
        putchar('\n');
    }
    if ((rc == GS_EXIT_OK) && k->existing && (k->write == 0)) {
        printf(msg(k->no_base ? MSG_LINK_NO_BASE_NEXT : MSG_LINK_KEPT), str_cstr(&k->dest));
        putchar('\n');
    }
    /* Hook alla fine, quando l'attesa e' aperta o gia' chiusa: il
     * post-commit serve solo se resta aperta (D-100). Un errore e' solo un
     * avviso. */
    if ((k->opened != 0) && (k->hooks != 0)) {
        (void)hooks_sync(&k->repo);
    }
    if (k->opened != 0) {
        git_batch_close(&k->batch);
        repo_close(&k->repo);
    }
    source_free(&k->src);
    str_free(&k->old.name);
    str_free(&k->pinned);
    str_free(&k->second);
    str_free(&k->id);
    str_free(&k->name);
    str_free(&k->dest);
    str_free(&refs);
    str_free(&ref);
}

int cmd_link(int argc, char **argv)
{
    Link_t k;
    int rc;

    link_init(&k);
    rc = link_args(&k, argc, argv);
    if (rc == GS_EXIT_OK) {
        rc = link_source(&k);
    }
    if (rc == GS_EXIT_OK) {
        rc = link_dest(&k);
    }
    if (rc == GS_EXIT_OK) {
        rc = link_chain(&k);
    }
    if (rc == GS_EXIT_OK) {
        rc = link_write(&k);
    }
    if (rc == GS_EXIT_OK) {
        link_memory(&k);
        rc = link_commit(&k);
    }
    link_finish(&k, rc);
    return rc;
}

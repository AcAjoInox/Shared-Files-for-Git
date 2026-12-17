/*
 * cmd_verify.c - "git shared verify [--strict] [--creator <url>] [<path>...]"
 * (A-03, D-129).
 *
 * Per la CI: dice con il codice di uscita se i file shared del commit
 * sono a posto rispetto all'ultima versione della loro autorita'. Gira in
 * un clone appena fatto, dove nessun file e' collegato e non ci sono
 * peer: non usa .git/config ne' refs/shared/, e nella repo non cambia
 * nulla (le ref temporanee del fetch si cancellano alla fine).
 *
 * Per ogni file dichiarato in .gitshared (o per i path dati):
 *   1. la catena dalla copia su origin, che "git shared push" scrive per
 *      chi clona la repo (D-104); se origin e' il creatore, e' gia' la
 *      catena ufficiale. Senza copia, la catena locale refs/shared/<id>,
 *      se c'e' (verify lanciato a mano). Con --creator, la catena di quella
 *      repo, al posto della copia;
 *   2. l'autorita' della punta (l'ultimo sovrano, o il creatore, D-111):
 *      un file senza creatore e' solo locale e non si controlla. Si
 *      scarica la catena dell'autorita' e si segue ogni cambio di autorita'
 *      che vi si trova, anche non accettato: senza, la CI confronterebbe
 *      con una versione ferma. Un cambio non accettato qui (in CI: mai) lo
 *      dice un avviso, con il comando per decidere prima di un update;
 *   3. lo stato come in status (state_find_base sulla storia del commit):
 *        allineato, da pubblicare            0
 *        da applicare                        0 con avviso
 *        divergente, senza base, assente     1
 *      Non verificabile (nessuna copia, autorita' irraggiungibile o senza
 *      il file): 0 con avviso, 1 con --strict. Se la copia di partenza e'
 *      piu' avanti dell'autorita' (versioni di qui, come le unioni di
 *      update, che l'autorita' non ha: un lettore senza permessi) e il
 *      file parte da li', e' costruito sull'ultima versione: 0.
 * Un clone superficiale (fetch-depth: 1) non ha la storia per trovare la
 * base: se serve, errore con il rimedio, invece di un falso divergente.
 *
 * .gitshared alterato (D-130): la catena deve avere la nascita scritta in
 * .gitshared; con --base <rev> (il branch base della pull request) id e
 * nascita di un file non devono cambiare rispetto a quel commit (una
 * nascita a zero puo' diventare quella vera: e' il commit della nascita).
 * Un commit che modifica il file shared lo dice: un avviso (errore con
 * --strict), perche' andra' all'autorita' al prossimo push; fuori dalla
 * repo dell'autorita' l'avviso dice anche che, senza permessi, la modifica
 * si propone con una pull request sull'autorita' (D-128).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "auth.h"
#include "bounds.h"
#include "chain.h"
#include "cmd.h"
#include "cmd_common.h"
#include "mem.h"
#include "merge.h"
#include "peers.h"
#include "remote.h"
#include "state.h"

/* Passi al piu' nel seguire i cambi di autorita': la copia, il creatore e
 * ogni sovrano che l'elenco puo' contenere. */
#define VERIFY_HOPS_MAX (GS_SOVEREIGN_MAX + 2U)

typedef struct {
    Repo_t *r;
    GitBatch_t *b;
    Str_t origin;       /* URL di origin, "" se non c'e' */
    Str_t creator;      /* --creator risolto, "" se non dato */
    Str_t tmps;         /* ref temporanee da cancellare, elenco compatto */
    Repo_t base;        /* .gitshared di --base (D-130); vuoto senza */
    int strict;
    int shallow;        /* -1 non ancora chiesto, 0 no, 1 si' */
    int rc;
} Verify_t;

/* Non verificabile: avviso, o errore con --strict. */
static void unverifiable(Verify_t *v, eMsgId_t id, const char *label,
                         const char *url)
{
    if (v->strict != 0) {
        msg_error(id, label, url);
        v->rc = GS_EXIT_ERROR;
    } else {
        msg_warning(id, label, url);
    }
}

/* 1 se la repo e' un clone superficiale (un processo, solo la prima
 * volta che serve). */
static int is_shallow(Verify_t *v)
{
    static const char *const args[] = { "rev-parse",
                                        "--is-shallow-repository", NULL };
    Str_t out = STR_INIT;

    if (v->shallow < 0) {
        v->shallow = (git_run(args, PROC_STDERR_NULL, &out) == GS_OK) &&
                     str_eq(&out, "true");
    }
    str_free(&out);
    return v->shallow;
}

/* Catena di `url` in una ref temporanea; *tip la sua punta. 0 se il fetch
 * non riesce: repo irraggiungibile, o senza il file. */
static int fetch_tip(Verify_t *v, const char *url, const char *id, Oid_t *tip)
{
    const char *rp[] = { "rev-parse", "--verify", "-q", NULL, NULL };
    Str_t tmp = STR_INIT;
    Str_t out = STR_INIT;
    int ok = 0;

    peers_tmp_ref(&tmp, id);
    if (!str_zhas(&v->tmps, str_cstr(&tmp))) {
        str_addz(&v->tmps, str_cstr(&tmp));
    }
    if (remote_fetch(url, id, str_cstr(&tmp)) == GS_OK) {
        rp[3] = str_cstr(&tmp);
        ok = (git_run(rp, PROC_STDERR_NULL, &out) == GS_OK) &&
             oid_from_hex(tip, out.buf, out.len);
    }
    str_free(&out);
    str_free(&tmp);
    return ok;
}

/* La catena locale refs/shared/<id>, se c'e'. */
static int local_tip(Verify_t *v, const char *id, Oid_t *tip)
{
    Str_t ref = STR_INIT;
    int ok;

    chain_ref(&ref, id);
    ok = (git_batch_query(v->b, str_cstr(&ref), tip) == GIT_OBJ_COMMIT);
    str_free(&ref);
    return ok;
}

/* 1 se l'autorita' di `tip` e' tra quelle accettate qui (D-111). */
static int accepted_here(Verify_t *v, const SharedEntry_t *e, const Oid_t *tip)
{
    Auth_t a = AUTH_INIT;
    const char *k;
    int ok = 0;

    if (auth_of(v->b, tip, &a, NULL) == GS_OK) {
        for (k = str_znext(&e->auth_accepted, NULL); (k != NULL) && (ok == 0);
             k = str_znext(&e->auth_accepted, k)) {
            ok = auth_key_matches(&a, k);
        }
    }
    auth_free(&a);
    return ok;
}

/*
 * Passi 1 e 2: in *tip l'ultima versione dell'autorita', in auth il suo
 * URL, in *start_out la punta della catena di partenza. Ritorna 1 se
 * c'e'; 0 se il file e' solo locale o non verificabile (gia' detto).
 */
static int find_latest(Verify_t *v, const SharedEntry_t *e, Oid_t *tip,
                       Oid_t *start_out, Str_t *auth)
{
    const char *label = str_cstr(&e->path);
    Str_t url = STR_INIT;
    Str_t next = STR_INIT;
    Str_t first = STR_INIT; /* autorita' della catena di partenza */
    const char *from = NULL; /* repo da cui viene la partenza; NULL = locale */
    Oid_t start;
    unsigned hop;
    int sovereign = 0;
    int ok = 0;

    /* 1. la catena di partenza */
    if (v->creator.len > 0U) {
        if (!fetch_tip(v, str_cstr(&v->creator), e->id, &start)) {
            unverifiable(v, MSG_VERIFY_UNREACHABLE, label, str_cstr(&v->creator));
            goto exit;
        }
        from = str_cstr(&v->creator);
    } else if ((v->origin.len > 0U) &&
               fetch_tip(v, str_cstr(&v->origin), e->id, &start)) {
        from = str_cstr(&v->origin);
    } else {
        if (!local_tip(v, e->id, &start)) {
            unverifiable(v, MSG_VERIFY_NO_COPY, label,
                         (v->origin.len > 0U) ? str_cstr(&v->origin) : "origin");
            goto exit;
        }
    }

    /* 2. l'autorita', seguendo i cambi */
    if ((auth_target(v->b, &start, &first, &sovereign) != GS_OK) ||
        (first.len == 0U)) {
        if (v->creator.len > 0U) {
            /* --creator: la sua catena senza creatore e' un errore suo */
            unverifiable(v, MSG_VERIFY_NOT_REMOTE_AT, label, str_cstr(&v->creator));
        } else {
            printf(msg(MSG_VERIFY_LOCAL_ONLY), label);
            putchar('\n');
        }
        goto exit;
    }
    *tip = start;
    str_add(&url, str_cstr(&first));
    /* Se la repo di partenza e' gia' l'autorita' la sua catena e' quella
     * ufficiale: nessun fetch in piu'. */
    if ((from == NULL) || !remote_same(str_cstr(&url), from)) {
        if (!fetch_tip(v, str_cstr(&url), e->id, tip)) {
            unverifiable(v, MSG_VERIFY_UNREACHABLE, label, str_cstr(&url));
            goto exit;
        }
    }
    for (hop = 0U; hop < VERIFY_HOPS_MAX; hop++) {
        str_reset(&next);
        if ((auth_target(v->b, tip, &next, &sovereign) != GS_OK) ||
            (next.len == 0U) || remote_same(str_cstr(&next), str_cstr(&url))) {
            break;
        }
        /* l'autorita' e' passata a un altro: si segue */
        str_reset(&url);
        str_add(&url, str_cstr(&next));
        if (!fetch_tip(v, str_cstr(&url), e->id, tip)) {
            unverifiable(v, MSG_VERIFY_UNREACHABLE, label, str_cstr(&url));
            goto exit;
        }
    }
    if (!remote_same(str_cstr(&url), str_cstr(&first)) &&
        !accepted_here(v, e, tip)) {
        msg_warning(MSG_VERIFY_AUTH_CHANGED, label, str_cstr(&url),
                    str_cstr(&first));
    }
    str_add(auth, str_cstr(&url));
    *start_out = start;
    ok = 1;

exit:
    str_free(&first);
    str_free(&next);
    str_free(&url);
    return ok;
}

/* Esito del confronto con una catena. */
typedef enum {
    VERDICT_ALIGNED = 0,
    VERDICT_TO_PUBLISH,
    VERDICT_TO_APPLY,
    VERDICT_DIVERGED,  /* modificato su una versione vecchia, o senza base */
    VERDICT_NO_CONTENT, /* la versione non ha il contenuto */
    VERDICT_FAILED     /* git non risponde (gia' detto) */
} eVerdict_t;

/* Lo stato del blob h di HEAD rispetto alla catena che finisce in tip,
 * come state_derive. */
static eVerdict_t classify(Verify_t *v, const SharedEntry_t *e,
                           const Oid_t *tip, const Oid_t *h)
{
    OidList_t chain = OIDLIST_INIT;
    Str_t name = STR_INIT;
    char hex[OID_HEX_SIZE];
    Oid_t t;
    size_t base = 0U;
    int found = 0;
    eBaseProblem_t problem = BASE_OK;
    eVerdict_t vd = VERDICT_DIVERGED;

    oid_to_hex(tip, hex);
    str_addf(&name, "%s:content", hex);
    if (git_batch_blob(v->b, str_cstr(&name), &t) == 0) {
        vd = VERDICT_NO_CONTENT;
    } else if (oid_eq(h, &t)) {
        vd = VERDICT_ALIGNED;
    } else if ((state_base(v->r, e, v->b, hex, h, &chain, &base, &found,
                           &problem, NULL) != GS_OK) || (chain.n == 0U)) {
        msg_fatal(MSG_ERR_PROC, "git");
        vd = VERDICT_FAILED;
    } else if (problem == BASE_NOT_VERSION) {
        /* D-137: una base che questa catena non ha. Nella CI e' quasi
         * sempre una versione fatta altrove e non ancora inviata (un'unione
         * di pull -c senza push; nel clone l'oggetto puo' anche mancare):
         * come divergente, rosso con il rimedio; sotto si riprova con la
         * copia di partenza. Una base inventata da' lo stesso rosso. */
        vd = VERDICT_DIVERGED;
    } else if (problem != BASE_OK) {
        /* D-137: la base scritta non c'e' */
        msg_error(MSG_ERR_BASE_MISSING, str_cstr(&e->path));
        vd = VERDICT_FAILED;
    } else if ((found != 0) && (base == 0U)) {
        vd = VERDICT_TO_PUBLISH;
    } else if ((found != 0) && oid_eq(h, &chain.v[base])) {
        vd = VERDICT_TO_APPLY;
    } else {
        vd = VERDICT_DIVERGED;
    }
    oidlist_free(&chain);
    str_free(&name);
    return vd;
}

/* Passo 3 per un file. */
static void verify_entry(Verify_t *v, const SharedEntry_t *e)
{
    const char *label = str_cstr(&e->path);
    Str_t auth = STR_INIT;
    Str_t name = STR_INIT;
    Oid_t tip;
    Oid_t start;
    Oid_t h;
    Oid_t birth;
    Oid_t old_base;
    Oid_t new_base;
    SharedEntry_t *be;
    eMsgId_t id;
    eVerdict_t vd;
    eVerdict_t vc;

    /* D-130: id e nascita come nel branch base */
    if (v->base.n > 0U) {
        be = repo_find_name(&v->base, str_cstr(&e->name));
        if ((be != NULL) && be->valid && (strcmp(be->id, e->id) != 0)) {
            msg_error(MSG_VERIFY_ID_CHANGED, label, be->id, e->id);
            v->rc = GS_EXIT_ERROR;
            goto exit;
        }
        if ((be != NULL) && be->valid && !shared_birth_is_zero(be->birth) &&
            (strcmp(be->birth, e->birth) != 0)) {
            msg_error(MSG_VERIFY_BIRTH_CHANGED, label, be->birth,
                      shared_birth_is_zero(e->birth) ? "0" : e->birth);
            v->rc = GS_EXIT_ERROR;
            goto exit;
        }
        /* D-137, controllo 3: la base non torna indietro rispetto al
         * branch base (una base puo' solo avanzare, salvo un revert voluto,
         * che si fa con i comandi). Con il segno di update --to (D-160) e'
         * tornata indietro apposta: un avviso, errore con --strict. Un
         * processo, solo se le basi differiscono. */
        if ((be != NULL) && be->valid && (strcmp(be->base, e->base) != 0) &&
            oid_from_hex(&old_base, be->base, strlen(be->base)) &&
            oid_from_hex(&new_base, e->base, strlen(e->base)) &&
            !shared_birth_is_zero(be->base) && !shared_birth_is_zero(e->base) &&
            merge_is_ancestor(&new_base, &old_base)) {
            if ((e->base_pin[0] != '\0') && (v->strict == 0)) {
                msg_warning(MSG_VERIFY_PINNED, label, be->base, e->base);
            } else {
                msg_error((e->base_pin[0] != '\0') ? MSG_VERIFY_PINNED : MSG_ERR_BASE_BACK,
                          label, be->base, e->base);
                v->rc = GS_EXIT_ERROR;
                goto exit;
            }
        }
    }
    if (!find_latest(v, e, &tip, &start, &auth)) {
        goto exit;
    }
    /* D-130: la copia di partenza e la catena dell'autorita' sono della
     * famiglia della nascita di .gitshared. Senza nascita (zero: il commit
     * della nascita non e' ancora su questo branch) non si controlla. */
    if (!shared_birth_is_zero(e->birth) &&
        oid_from_hex(&birth, e->birth, strlen(e->birth)) &&
        (!chain_family(v->b, &start, &birth) || !chain_family(v->b, &tip, &birth))) {
        msg_error(MSG_VERIFY_NOT_FAMILY, label, str_cstr(&auth));
        v->rc = GS_EXIT_ERROR;
        goto exit;
    }
    str_addf(&name, "HEAD:%s", label);
    if (git_batch_blob(v->b, str_cstr(&name), &h) == 0) {
        msg_error(MSG_VERIFY_MISSING, label);
        v->rc = GS_EXIT_ERROR;
        goto exit;
    }
    vd = classify(v, e, &tip, &h);
    /* La copia di partenza piu' avanti dell'autorita' (versioni fatte qui,
     * anche le unioni di update, non ancora sull'autorita'): contiene
     * l'ultima versione e il lavoro di qui. Se il file parte da li', e'
     * costruito sull'ultima versione. */
    if (((vd == VERDICT_TO_APPLY) || (vd == VERDICT_DIVERGED)) &&
        !oid_eq(&start, &tip) && merge_is_ancestor(&tip, &start)) {
        vc = classify(v, e, &start, &h);
        if ((vc == VERDICT_ALIGNED) || (vc == VERDICT_TO_PUBLISH)) {
            printf(msg(MSG_VERIFY_AHEAD), label, str_cstr(&auth));
            putchar('\n');
            goto exit;
        }
    }
    switch (vd) {
    case VERDICT_ALIGNED:
        printf(msg(MSG_VERIFY_ALIGNED), label);
        putchar('\n');
        break;
    case VERDICT_TO_PUBLISH:
        /* D-130: il commit modifica il file shared. Avviso, errore con
         * --strict. Fuori dalla repo dell'autorita' l'avviso dice anche
         * della pull request: chi lavora qui puo' avere o no i permessi
         * sull'autorita', e verify non lo sa. */
        id = ((v->origin.len > 0U) && !remote_same(str_cstr(&v->origin), str_cstr(&auth)))
                 ? MSG_VERIFY_MODIFIES_NOT_AUTH
                 : MSG_VERIFY_MODIFIES;
        if (v->strict != 0) {
            msg_error(id, label, str_cstr(&auth));
            v->rc = GS_EXIT_ERROR;
        } else {
            msg_warning(id, label, str_cstr(&auth));
        }
        break;
    case VERDICT_TO_APPLY:
        msg_warning(MSG_VERIFY_TO_APPLY, label, str_cstr(&auth));
        break;
    case VERDICT_NO_CONTENT:
        unverifiable(v, MSG_VERIFY_UNREACHABLE, label, str_cstr(&auth));
        break;
    case VERDICT_FAILED:
        v->rc = GS_EXIT_FATAL;
        break;
    default:
        if (is_shallow(v)) {
            /* la base puo' essere in un commit che il clone non ha */
            msg_error(MSG_VERIFY_SHALLOW, label);
        } else {
            msg_error(MSG_VERIFY_DIVERGED, label, str_cstr(&auth));
        }
        v->rc = GS_EXIT_ERROR;
        break;
    }

exit:
    str_free(&name);
    str_free(&auth);
}

int cmd_verify(int argc, char **argv)
{
    Repo_t repo = REPO_INIT;
    GitBatch_t batch;
    Verify_t v;
    Str_t cwd = STR_INIT;
    Str_t rel = STR_INIT;
    const char *creator = NULL;
    const char *base = NULL;
    SharedEntry_t *e;
    Oid_t base_commit;
    unsigned char *sel = NULL;
    size_t n;
    size_t i;
    int first = 1;
    int opened = 0;
    int batch_ok = 0;
    int any = 0;
    int k;

    memset(&v, 0, sizeof v);
    str_init(&v.origin);
    str_init(&v.creator);
    str_init(&v.tmps);
    {
        Repo_t empty = REPO_INIT;

        v.base = empty;
    }
    v.shallow = -1;
    v.rc = GS_EXIT_USAGE;

    while ((first < argc) && (argv[first][0] == '-')) {
        if (strcmp(argv[first], "--") == 0) {
            first++;
            break;
        } else if (strcmp(argv[first], "--strict") == 0) {
            v.strict = 1;
        } else if (strcmp(argv[first], "--creator") == 0) {
            if ((first + 1) >= argc) {
                msg_error(MSG_ERR_OPT_VALUE, "--creator");
                fputs(msg(MSG_USAGE_VERIFY), stderr);
                goto exit;
            }
            creator = argv[++first];
        } else if (strncmp(argv[first], "--creator=", 10U) == 0) {
            creator = argv[first] + 10;
        } else if (strcmp(argv[first], "--base") == 0) {
            if ((first + 1) >= argc) {
                msg_error(MSG_ERR_OPT_VALUE, "--base");
                fputs(msg(MSG_USAGE_VERIFY), stderr);
                goto exit;
            }
            base = argv[++first];
        } else if (strncmp(argv[first], "--base=", 7U) == 0) {
            base = argv[first] + 7;
        } else {
            msg_error(MSG_ERR_UNKNOWN_OPT, argv[first]);
            fputs(msg(MSG_USAGE_VERIFY), stderr);
            goto exit;
        }
        first++;
    }

    /* Niente cmd_open: non completa attese, non scrive nulla. */
    if (repo_open(&repo) != GS_OK) {
        msg_fatal(MSG_ERR_NOT_REPO);
        v.rc = GS_EXIT_FATAL;
        goto exit;
    }
    opened = 1;
    if (git_batch_open(&batch) != GS_OK) {
        msg_fatal(MSG_ERR_PROC, "git cat-file");
        v.rc = GS_EXIT_FATAL;
        goto exit;
    }
    batch_ok = 1;
    v.r = &repo;
    v.b = &batch;
    v.rc = GS_EXIT_OK;

    if (creator != NULL) {
        str_addf(&cwd, "%s/%s", str_cstr(&repo.top), str_cstr(&repo.prefix));
        if (remote_arg_url(str_cstr(&repo.top), str_cstr(&cwd), creator,
                           &v.creator) != GS_OK) {
            msg_error(MSG_ERR_CROWN_BAD_URL, creator);
            v.rc = GS_EXIT_ERROR;
            goto exit;
        }
    }
    if (remote_url(str_cstr(&repo.top), "origin", &v.origin) != GS_OK) {
        str_reset(&v.origin);
    }
    /* --base: il .gitshared del branch base (D-130). Una revisione che non
     * c'e' e' un errore: altrimenti il controllo passerebbe in silenzio. */
    if (base != NULL) {
        str_reset(&rel);
        str_addf(&rel, "%s^{commit}", base);
        if (git_batch_query(&batch, str_cstr(&rel), &base_commit) != GIT_OBJ_COMMIT) {
            msg_error(MSG_VERIFY_BAD_BASE, base);
            v.rc = GS_EXIT_ERROR;
            goto exit;
        }
        str_reset(&rel);
        str_addf(&rel, "%s:.gitshared", base);
        (void)repo_load_gitshared(&v.base, str_cstr(&rel), 1, 0);
    }

    /* I file: quelli dichiarati in .gitshared, o i path dati. */
    n = repo.n;
    sel = xmalloc((n > 0U) ? n : 1U);
    for (i = 0U; i < n; i++) {
        e = &repo.v[i];
        sel[i] = (first >= argc) && e->in_gitshared && e->valid;
    }
    for (k = first; k < argc; k++) {
        str_reset(&rel);
        e = cmd_repo_path(&repo, argv[k], &rel)
                ? repo_find_path(&repo, str_cstr(&rel)) : NULL;
        if ((e == NULL) || !e->in_gitshared || !e->valid) {
            msg_error(MSG_VERIFY_NOT_SHARED, argv[k]);
            v.rc = GS_EXIT_ERROR;
            goto exit;
        }
        sel[e - repo.v] = 1U;
    }
    for (i = 0U; i < n; i++) {
        if (sel[i] != 0U) {
            any = 1;
            verify_entry(&v, &repo.v[i]);
        }
    }
    if (any == 0) {
        puts(msg(MSG_VERIFY_NONE));
    }

exit:
    if (v.tmps.len > 0U) {
        (void)git_delete_refs(&v.tmps);
    }
    if (batch_ok != 0) {
        git_batch_close(&batch);
    }
    if (opened != 0) {
        repo_close(&repo);
    }
    free(sel);
    repo_close(&v.base);
    str_free(&rel);
    str_free(&cwd);
    str_free(&v.tmps);
    str_free(&v.creator);
    str_free(&v.origin);
    return v.rc;
}

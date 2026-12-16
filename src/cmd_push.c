/*
 * cmd_push.c - "git shared push [<remote>] [--] [<path>]"
 * (REQ-F-025, D-104, D-110).
 *
 * Manda al creatore le versioni gia' pubblicate: non ne crea, salvo la
 * prima con il creatore. Come git push non committa, push non pubblica:
 * prima publish, poi push. Un commit del file non ancora pubblicato (da
 * pubblicare, divergente) non parte, e push lo dice (U-19): errore se non
 * c'era altro da mandare, avviso se e' partita una versione di prima.
 * Per ogni file scelto:
 *   - senza creatore, con <remote> e <path>: la repo remota diventa il
 *     creatore. Nasce una versione con lo stesso contenuto di T e la voce
 *     "creator" (D-103), che va prima nella repo remota e solo dopo, se il
 *     push riesce, nella catena locale; poi l'avviso ai peer locali, che la
 *     ricevono come ogni altra;
 *   - con creatore: T in copia nel proprio remote (<remote>, altrimenti
 *     origin: per chi clona questa repo), poi nel creatore (la versione
 *     ufficiale), saltato se l'ultima versione vista e' gia' T. Un push per
 *     repo, con tutte le catene. Il creatore accetta solo un fast-forward e
 *     solo da chi ha i permessi: se rifiuta, la versione resta qui come
 *     proposta (ideeRemote §4.7).
 * Riuscito il push al creatore, l'ultima versione vista diventa T.
 *
 * Eredi (D-114, heirs.h): se il proprio remote puo' diventare erede
 * dell'autorita' (c'e' posto, un'altra casata, shared.heir non e' false),
 * al posto di T va una versione con lo stesso contenuto e il proprio
 * remote tra gli eredi. Come il primo push va prima sull'autorita' e solo
 * dopo, se riesce, nella catena locale: rifiutata non lascia nulla. Se non
 * c'era altro da mandare, il rifiuto non e' un errore: un lettore resta
 * "already on". La copia sul proprio remote viene dopo l'autorita', con
 * la versione che e' rimasta. Se l'autorita' non risponde e il proprio
 * remote e' un erede, una nota dice come prenderne il posto.
 *
 * Firme (D-133, signers.h): "push --sign <remote> <path>", solo al primo
 * push, fa nascere il file firmato: la voce "signers" con la chiave
 * dell'utente (user.signingKey) nella nascita. In un file firmato
 * l'iscrizione tra gli eredi porta la chiave dell'erede, pending; il push
 * di un signer chiede di ratificare le chiavi in attesa; le versioni non
 * firmate da una chiave ammessa non partono.
 *
 * Il primo argomento e' un <remote> se la repo ha un remote con quel nome,
 * come in "git push <repository>"; "--" lo fa leggere come path.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chain.h"
#include "cmd.h"
#include "cmd_common.h"
#include "heirs.h"
#include "mem.h"
#include "receive.h"
#include "remote.h"
#include "signers.h"
#include "state.h"

/* 1 se .gitshared e' committato e senza modifiche: in HEAD, e index e
 * working tree uguali a HEAD. Una domanda al cat-file per HEAD e una per
 * l'index, e un processo (diff) per il working tree. */
static int gitshared_clean(const Repo_t *r, GitBatch_t *b)
{
    Oid_t h;
    Oid_t i;

    return git_batch_blob(b, "HEAD:.gitshared", &h) &&
           git_batch_blob(b, ":.gitshared", &i) && oid_eq(&h, &i) &&
           !cmd_worktree_differs(r, ".gitshared");
}

/*
 * La nascita (D-130): il primo push l'ha appena creata, v. Si scrive in
 * .gitshared e si fa un commit dedicato del solo .gitshared, come set -c
 * (D-007, D-075): cio' che l'utente ha in staging non entra. Se il commit
 * non si puo' fare (operazione di git a meta', HEAD staccata, .gitshared
 * non committato o con modifiche) la si mette solo in staging, e status lo
 * ricorda. Il branch non si spinge: puo' andare su un altro remoto, essere
 * protetto, non essere in fast-forward. Un errore e' solo un avviso: la
 * catena e' gia' sul creatore, e la nascita si ricava anche da li'.
 */
static void record_birth(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                         const Oid_t *v)
{
    const char *label = str_cstr(&e->path);
    char hex[OID_HEX_SIZE];
    Str_t text = STR_INIT;
    Str_t paths = STR_INIT;
    int clean;

    (void)cmd_set_birth_seen(e->id, v);
    if (!e->in_gitshared) {
        goto exit; /* nessuna sezione qui (non succede: push l'ha scelta) */
    }
    /* Prima di scrivere: dopo, .gitshared e' modificato per forza. */
    clean = (r->branch.len > 0U) && !cmd_repo_busy(r) && gitshared_clean(r, b);
    oid_to_hex(v, hex);
    if (cmd_gitshared_set(r, str_cstr(&e->name), "birth", hex) != GS_OK) {
        msg_warning(MSG_WARN_BIRTH_NOT_WRITTEN, label);
        goto exit;
    }
    str_addz(&paths, ".gitshared");
    str_addf(&text, msg(MSG_PUSH_BIRTH_COMMIT_MSG), label);
    if (clean && (cmd_commit(r, str_cstr(&text), &paths) == GS_OK)) {
        printf(msg(MSG_PUSH_BIRTH_COMMITTED), label);
        putchar('\n');
    } else if (cmd_stage(r, ".gitshared") == GS_OK) {
        msg_warning(MSG_WARN_BIRTH_STAGED, label);
    } else {
        msg_warning(MSG_WARN_BIRTH_NOT_WRITTEN, label);
    }

exit:
    str_free(&paths);
    str_free(&text);
}

/*
 * Primo push (D-104, D-110): la versione con il creatore va prima nella
 * repo remota, poi nella catena locale. Se il push non riesce non cambia
 * nulla: la repo remota non e' diventata il creatore. Contenuto: quello di
 * T, la versione gia' pubblicata.
 */
static int become_creator(const Repo_t *r, const SharedEntry_t *e,
                          GitBatch_t *b, const Oid_t *t, const Str_t *url, int sign)
{
    const char *own_key = NULL;
    Signers_t s = SIGNERS_INIT;
    Str_t brief = STR_INIT;
    const char *label = str_cstr(&e->path);
    char hex[OID_HEX_SIZE];
    Str_t ref = STR_INIT;
    AuthBlobs_t auth;
    Oid_t blob;
    Oid_t v;
    int rc = GS_EXIT_ERROR;

    oid_to_hex(t, hex);
    str_addf(&ref, "%s:content", hex);
    auth.sovereigns.len = 0U; /* un creatore, mai incoronato */
    auth.heirs.len = 0U;      /* e senza eredi */
    auth.signers.len = 0U;
    /* Firme (D-133): si scelgono qui, una volta. La prima chiave e' quella
     * dell'utente, del creatore; sta nella nascita, che l'ID garantisce. */
    if (sign != 0) {
        own_key = signers_own_key();
        if (own_key == NULL) {
            msg_error(MSG_ERR_SIGN_NO_KEY, label);
            goto exit;
        }
        signers_add(&s, str_cstr(url), 1, own_key);
        if (signers_write(&s, &auth.signers) != GS_OK) {
            msg_error(MSG_ERR_PUBLISH, label);
            goto exit;
        }
    }
    if (!git_batch_blob(b, str_cstr(&ref), &blob) ||
        (remote_url_blob(str_cstr(url), &auth.creator) != GS_OK) ||
        (chain_commit(b, e->id, &blob, t, NULL, &auth, str_cstr(&e->name), &v) != GS_OK)) {
        msg_error(MSG_ERR_PUBLISH, label);
        goto exit;
    }
    switch (remote_push(str_cstr(url), e->id, &v)) {
    case REMOTE_PUSH_OK:
        break;
    case REMOTE_PUSH_NEWER:
        /* P-03 (D-112): un primo push riuscito a cui e' mancato
         * l'update-ref ha lasciato la versione sul remoto: si riconosce e
         * si prende quella, invece di ricrearla con un'altra data. */
        if (remote_find_own(b, str_cstr(url), e->id, t, NULL, &auth, &v)) {
            break;
        }
        msg_error(MSG_ERR_CREATOR_PUSH, label, str_cstr(url));
        goto exit;
    default:
        msg_error(MSG_ERR_CREATOR_PUSH, label, str_cstr(url));
        goto exit;
    }
    /* La versione e' sul remoto: la sua coordinata e' usata (D-142). */
    vec_landed(b, e->id, &v);
    /* Condizionata a T. Se fallisce (T cambiata tra la lettura e qui) la
     * versione e' nella repo remota ma non nella catena locale: caso raro,
     * noto del prototipo (ideeRemote §9, P-03). */
    chain_ref(&ref, e->id);
    if (git_update_ref(str_cstr(&ref), &v, t, "git shared: push") != GS_OK) {
        msg_error(MSG_ERR_PUBLISH, label);
        goto exit;
    }
    remote_seen_ref(&ref, e->id);
    if (git_set_ref(str_cstr(&ref), &v, "git shared: push") == GS_OK) {
        (void)remote_seen_write(e->id, str_cstr(url), NULL, NULL);
    }
    printf(msg(MSG_PUSH_CREATOR_NEW), label, str_cstr(url));
    putchar('\n');
    if (own_key != NULL) {
        signers_key_short(own_key, &brief);
        printf(msg(MSG_PUSH_SIGNED), label, str_cstr(&brief));
        putchar('\n');
    }
    record_birth(r, e, b, &v); /* D-130 */
    rc = cmd_publish_entry(r, e, b, NULL, &v); /* avviso ai peer locali */

exit:
    str_free(&brief);
    signers_free(&s);
    str_free(&ref);
    return rc;
}

/* shared.heir = false: il proprio remote non diventa mai erede (D-114).
 * Un processo, letto una volta e solo se serve. */
static int heir_allowed(void)
{
    static const char *const args[] = { "config", "--bool", "--get", "shared.heir",
                                        NULL };
    static int cached = -1;
    Str_t out = STR_INIT;

    if (cached < 0) {
        cached = 1;
        if (git_run(args, PROC_STDERR_NULL, &out) == GS_OK) {
            str_trim_eol(&out);
            cached = !str_eq(&out, "false");
        }
        str_free(&out);
    }
    return cached;
}

/*
 * Iscrizione (D-114): se own puo' diventare erede dell'autorita' di T, la
 * versione che lo dice in *v (genitore T, stesso contenuto, la riga nuova
 * in heirs), le sue voci in *ab e la posizione in *pos. Non tocca nessuna
 * ref. 0 se non c'e' nulla da fare.
 */
static int enroll_prepare(GitBatch_t *b, const SharedEntry_t *e, const Oid_t *t,
                          const char *own, Oid_t *v, AuthBlobs_t *ab, unsigned *pos)
{
    char hex[OID_HEX_SIZE];
    Auth_t a = AUTH_INIT;
    Heirs_t h = HEIRS_INIT;
    Signers_t s = SIGNERS_INIT;
    Str_t ref = STR_INIT;
    const char *own_key;
    Oid_t blob;
    int ok = 0;

    *pos = 0U;
    if ((*own == '\0') || (heirs_of(b, t, &a, ab, &h) != GS_OK)) {
        goto exit;
    }
    *pos = heirs_can_join(&a, &h, own);
    if ((*pos == 0U) || !heir_allowed()) {
        goto exit;
    }
    /* Un file firmato (D-133): l'erede porta la sua chiave, pending finche'
     * un signer non la ratifica. Senza una chiave non ci si iscrive: un
     * erede che non puo' firmare non potrebbe succedere. */
    if (ab->signers.len > 0U) {
        own_key = signers_own_key();
        if ((own_key == NULL) || (signers_read(b, &ab->signers, &s) != GS_OK)) {
            goto exit;
        }
        if (signers_find(&s, own_key) == NULL) {
            signers_add(&s, own, 0, own_key);
            if (signers_write(&s, &ab->signers) != GS_OK) {
                goto exit;
            }
        }
    }
    heirs_add(&h, auth_authority(&a), own);
    oid_to_hex(t, hex);
    str_addf(&ref, "%s:content", hex);
    ok = git_batch_blob(b, str_cstr(&ref), &blob) &&
         (heirs_write(&h, &ab->heirs) == GS_OK) &&
         (chain_commit(b, e->id, &blob, t, NULL, ab, str_cstr(&e->name), v) == GS_OK);

exit:
    signers_free(&s);
    str_free(&ref);
    heirs_free(&h);
    auth_free(&a);
    return ok;
}

/*
 * Un file firmato (D-133), prima di mandare T: 1 se si puo'. Le chiavi in
 * attesa si ratificano qui (cmd_ratify_pending, che puo' far avanzare
 * *t). Se le versioni che l'autorita' non ha (seen..T) non sono firmate
 * da una chiave ammessa non partono: nessuno le prenderebbe. Senza
 * un'ultima versione vista non si sa che cosa manca all'autorita': si
 * prova.
 */
static int signed_ready(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                        Oid_t *t, const Oid_t *seen)
{
    const char *label = str_cstr(&e->path);
    const char *own_key;
    Signers_t s = SIGNERS_INIT;
    const Signer_t *me;
    Oid_t sb;
    int ok = 1;

    signers_blob(b, t, &sb);
    if (sb.len == 0U) {
        return 1; /* un file senza firme */
    }
    if (cmd_ratify_pending(r, e, b, t) != GS_EXIT_OK) {
        return 0;
    }
    if ((seen->len > 0U) && !oid_eq(seen, t) && !cmd_signed_ok(r, e, b, t, seen)) {
        own_key = signers_own_key();
        signers_blob(b, t, &sb);
        me = ((own_key != NULL) && (signers_read(b, &sb, &s) == GS_OK))
                 ? signers_find(&s, own_key)
                 : NULL;
        msg_error(((me != NULL) && (me->ratified == 0U)) ? MSG_ERR_KEY_PENDING
                                                         : MSG_ERR_PUSH_UNSIGNED,
                  label);
        ok = 0;
    }
    signers_free(&s);
    return ok;
}

/*
 * Autorita' che non risponde (D-114): se il proprio remote e' un erede di
 * T, la nota che dice come prenderne il posto. Un ls-remote, solo qui.
 */
static void heir_note(GitBatch_t *b, const SharedEntry_t *e, const Oid_t *t,
                      const char *own, const char *url, int sov)
{
    Auth_t a = AUTH_INIT;
    Heirs_t h = HEIRS_INIT;
    Str_t order = STR_INIT;
    unsigned pos;

    if ((*own != '\0') && (heirs_of(b, t, &a, NULL, &h) == GS_OK) && (h.n > 0U)) {
        heirs_order(&a, &h, &order);
        pos = heirs_position(&order, own);
        if ((pos > 0U) && !remote_reachable(url)) {
            printf(msg(MSG_PUSH_HEIR_NOTE), str_cstr(&e->path), auth_role(sov), url,
                   pos, str_cstr(&e->path));
            putchar('\n');
        }
    }
    str_free(&order);
    heirs_free(&h);
    auth_free(&a);
}

/* L'iscrizione accettata dall'autorita': la versione entra nella catena
 * locale (condizionata a T) e ai peer locali. */
static int enroll_done(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                       const Oid_t *t, Oid_t *v, const char *own, unsigned pos,
                       const char *url)
{
    const char *label = str_cstr(&e->path);
    Str_t ref = STR_INIT;
    int rc = GS_EXIT_ERROR;

    /* L'autorita' l'ha presa: la sua coordinata e' usata (D-142), anche se
     * la ref locale qui sotto non avanzasse. */
    vec_landed(b, e->id, v);
    chain_ref(&ref, e->id);
    if (git_update_ref(str_cstr(&ref), v, t, "git shared: push") != GS_OK) {
        msg_error(MSG_ERR_CHAIN, str_cstr(&e->name)); /* P-03: il prossimo push */
        goto exit;
    }
    printf(msg(MSG_PUSH_HEIR_NEW), label, own, pos, url);
    putchar('\n');
    rc = cmd_publish_entry(r, e, b, NULL, v);

exit:
    str_free(&ref);
    return rc;
}

/* Copia delle catene nel proprio remote: per chi clona questa repo. Si
 * salta il file la cui autorita' e' il proprio remote (D-111: non il
 * creatore, altrimenti dopo un passaggio di consegne si salterebbe proprio
 * la copia che informa i lettori). */
static void push_copies(const Repo_t *r, const unsigned char *sel,
                        const Str_t *urls, const Oid_t *tips, const Str_t *own)
{
    size_t n = r->n;
    Oid_t *v = xmalloc(((n > 0U) ? n : 1U) * sizeof *v);
    size_t *idx = xmalloc(((n > 0U) ? n : 1U) * sizeof *idx);
    uint8_t *res = xmalloc((n > 0U) ? n : 1U);
    Str_t ids = STR_INIT;
    const char *label;
    size_t i;
    size_t m = 0U;

    for (i = 0U; (i < n) && (own->len > 0U); i++) {
        if ((sel[i] != 0U) && !remote_same(str_cstr(&urls[i]), str_cstr(own))) {
            str_addz(&ids, r->v[i].id);
            v[m] = tips[i];
            idx[m++] = i;
        }
    }
    if (m > 0U) {
        remote_push_many(str_cstr(own), &ids, v, res);
    }
    for (i = 0U; i < m; i++) {
        label = str_cstr(&r->v[idx[i]].path);
        if (res[i] == (uint8_t)REMOTE_PUSH_OK) {
            printf(msg(MSG_PUB_COPIED), label, str_cstr(own));
            putchar('\n');
        } else {
            msg_warning(MSG_WARN_COPY_FAILED, label, str_cstr(own));
        }
    }
    str_free(&ids);
    free(res);
    free(idx);
    free(v);
}

/*
 * Push rifiutato perche' l'autorita' e' piu' avanti: se la sua versione,
 * gia' qui, porta un cambio di autorita' da decidere, pull non servirebbe
 * (riporterebbe lo stesso cambio) e si dice di decidere (D-111). 1 se e'
 * cosi', con l'argomento di crown --accept in how.
 */
static int pending_on_authority(const Repo_t *r, const SharedEntry_t *e,
                                GitBatch_t *b, Str_t *how)
{
    Received_t rv = RECEIVED_INIT;
    size_t k;
    int found = 0;

    if (receive_pending_auth(r, e, b, &rv) == GS_OK) {
        for (k = 0U; (k < rv.nchanges) && (found == 0); k++) {
            if ((rv.changes[k].by_authority != 0U) && (rv.changes[k].rejected == 0U)) {
                cmd_auth_how(e, &rv, k, how);
                found = 1;
            }
        }
    }
    received_free(&rv);
    return found;
}

/*
 * U-19: push manda T, le versioni gia' pubblicate. Un commit del file non
 * ancora pubblicato (da pubblicare, o divergente) non ci va: il testo che
 * lo dice, MSG_COUNT se non c'e'. Solo sui branch dove il file e' shared:
 * altrove una modifica non e' destinata ai peer.
 */
static eMsgId_t unpublished(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b)
{
    eState_t st;
    eMsgId_t id = MSG_COUNT;

    if (shared_is_active(e, str_cstr(&r->branch)) &&
        (state_derive(r, e, b, &st, NULL) == GS_OK)) {
        if (st == STATE_TO_PUBLISH) {
            id = MSG_PUSH_UNPUBLISHED;
        } else if (st == STATE_DIVERGED) {
            id = MSG_PUSH_UNPUBLISHED_DIVERGED;
        } else {
            /* nient'altro da pubblicare */
        }
    }
    return id;
}

/* Lo dice: errore se non c'era altro da mandare (il comando non ha fatto
 * cio' che l'utente voleva), avviso se e' partito qualcos'altro. */
static void say_unpublished(eMsgId_t id, const char *label, int nothing_else, int *rc)
{
    if (id == MSG_COUNT) {
        return;
    }
    if (nothing_else != 0) {
        msg_error(id, label);
        *rc = GS_EXIT_ERROR;
    } else {
        msg_warning(id, label);
    }
}

/*
 * U-13: l'autorita' ha rifiutato perche' e' piu' avanti. La sua versione
 * si scarica subito, come farebbe status --remote: l'ultima versione vista
 * e' quella vera, e status smette di dire "ahead: run push" per dire di
 * unire. Le firme si verificano come in ogni comando di rete (D-133).
 * Riapre il cat-file, che deve vedere le versioni nuove: 0 se non si
 * riapre. urls cambia: chi chiama non lo usa piu'.
 */
static int fetch_newer(Repo_t *r, GitBatch_t *b, const unsigned char *newer,
                       Str_t *urls)
{
    unsigned char *res = xmalloc((r->n > 0U) ? r->n : 1U);
    int ok;

    cmd_fetch_creators(r, b, newer, res, urls, NULL);
    git_batch_close(b);
    ok = (git_batch_open(b) == GS_OK);
    if (ok) {
        cmd_verify_fetched(r, b, res, urls);
    } else {
        msg_fatal(MSG_ERR_PROC, "git cat-file");
    }
    free(res);
    return ok;
}

/* Iscrizioni in corso (D-114), per voce: la versione d'iscrizione e' in
 * tips[i], T in orig[i]. */
typedef struct {
    unsigned char *on;  /* 1 se la voce prova a iscriversi */
    Oid_t *orig;        /* T */
    AuthBlobs_t *ab;    /* voci della versione d'iscrizione */
    unsigned *pos;      /* posizione che prenderebbe */
    const char *own;    /* il proprio remote */
} Enroll_t;

/* Niente da mandare: l'autorita' aveva gia' T l'ultima volta che si e'
 * vista. Adesso non la si e' contattata, o non ha risposto: si dice quando
 * (U-16). */
static void say_nothing_new(const SharedEntry_t *e, const char *role, const char *url)
{
    char date[32];

    printf(msg(MSG_PUSH_NOTHING_NEW), str_cstr(&e->path), role, url,
           cmd_local_date(e->seen_at, date, sizeof date));
    putchar('\n');
}

/*
 * Versioni ufficiali: un push per autorita', con le catene il cui T non e'
 * gia' l'ultima versione vista. GS_EXIT_ERROR se l'autorita' ne rifiuta
 * qualcuna. sov[i]: l'autorita' e' un sovrano (per i messaggi). Le
 * iscrizioni (en) finiscono qui: tips[i] torna T se non sono passate.
 * unpub[i]: il commit non pubblicato da segnalare (U-19), MSG_COUNT se no.
 * newer[i] = 1 se l'autorita' ha rifiutato perche' e' piu' avanti (U-13).
 */
static int push_creators(const Repo_t *r, GitBatch_t *b, const unsigned char *sel,
                         const Str_t *urls, const unsigned char *sov,
                         Oid_t *tips, const Oid_t *seen, const Enroll_t *en,
                         const eMsgId_t *unpub, unsigned char *newer)
{
    size_t n = r->n;
    Oid_t *v = xmalloc(((n > 0U) ? n : 1U) * sizeof *v);
    size_t *idx = xmalloc(((n > 0U) ? n : 1U) * sizeof *idx);
    uint8_t *res = xmalloc((n > 0U) ? n : 1U);
    uint8_t *done = xmalloc((n > 0U) ? n : 1U);
    Str_t ids = STR_INIT;
    Str_t ref = STR_INIT;
    const SharedEntry_t *e;
    const char *url;
    const char *label;
    Oid_t own_v;
    size_t i;
    size_t j;
    size_t k;
    size_t m;
    size_t x;
    int rc = GS_EXIT_OK;

    memset(done, 0, (n > 0U) ? n : 1U);
    for (i = 0U; i < n; i++) {
        if ((sel[i] == 0U) || (done[i] != 0U)) {
            continue;
        }
        url = str_cstr(&urls[i]);
        str_reset(&ids);
        m = 0U;
        for (j = i; j < n; j++) {
            if ((sel[j] == 0U) || (done[j] != 0U) ||
                !remote_same(str_cstr(&urls[j]), url)) {
                continue;
            }
            done[j] = 1U;
            if (oid_eq(&seen[j], &tips[j]) && (unpub[j] != MSG_COUNT)) {
                /* U-19: "already on" farebbe credere mandato il commit */
                say_unpublished(unpub[j], str_cstr(&r->v[j].path), 1, &rc);
            } else if (oid_eq(&seen[j], &tips[j])) {
                say_nothing_new(&r->v[j], auth_role(sov[j]), url);
            } else {
                str_addz(&ids, r->v[j].id);
                v[m] = tips[j];
                idx[m++] = j;
            }
        }
        if (m > 0U) {
            remote_push_many(url, &ids, v, res);
        }
        for (k = 0U; k < m; k++) {
            x = idx[k];
            e = &r->v[x];
            label = str_cstr(&e->path);
            /* P-03 (D-112): un'iscrizione riuscita a cui e' mancato
             * l'update-ref ha lasciato la versione sull'autorita'. */
            if ((en->on[x] != 0U) && (res[k] == (uint8_t)REMOTE_PUSH_NEWER) &&
                remote_find_own(b, url, e->id, &en->orig[x], NULL, &en->ab[x], &own_v)) {
                v[k] = own_v;
                tips[x] = own_v;
                res[k] = (uint8_t)REMOTE_PUSH_OK;
            }
            if ((en->on[x] != 0U) && (res[k] != (uint8_t)REMOTE_PUSH_OK)) {
                tips[x] = en->orig[x]; /* l'iscrizione non e' passata */
                if (oid_eq(&seen[x], &en->orig[x]) &&
                    (res[k] == (uint8_t)REMOTE_PUSH_NEWER)) {
                    /* AB-09: niente da mandare, ma l'autorita' ha versioni
                     * che qui mancano: lo si dice, senza errore */
                    msg_warning(MSG_WARN_CREATOR_NEWER, label, auth_role(sov[x]), url);
                    say_unpublished(unpub[x], label, 1, &rc);
                    newer[x] = 1U;
                    continue;
                }
                if (oid_eq(&seen[x], &en->orig[x])) {
                    /* non c'era altro da mandare: come prima */
                    if (unpub[x] != MSG_COUNT) {
                        say_unpublished(unpub[x], label, 1, &rc);
                    } else {
                        say_nothing_new(e, auth_role(sov[x]), url);
                    }
                    if (res[k] == (uint8_t)REMOTE_PUSH_REFUSED) {
                        heir_note(b, e, &en->orig[x], en->own, url, sov[x]);
                    }
                    continue;
                }
            }
            switch ((eRemotePush_t)res[k]) {
            case REMOTE_PUSH_OK:
                remote_seen_ref(&ref, e->id);
                if (git_set_ref(str_cstr(&ref), &v[k], "git shared: push") == GS_OK) {
                    (void)remote_seen_write(e->id, url, NULL, NULL);
                }
                printf(msg(MSG_PUSH_TO_CREATOR), label, auth_role(sov[x]), url);
                putchar('\n');
                if ((en->on[x] != 0U) &&
                    (enroll_done(r, e, b, &en->orig[x], &v[k], en->own, en->pos[x],
                                 url) != GS_EXIT_OK)) {
                    rc = GS_EXIT_ERROR;
                }
                /* partita solo l'iscrizione: per l'utente non e' partito
                 * niente (U-19) */
                say_unpublished(unpub[x], label,
                                (en->on[x] != 0U) && oid_eq(&seen[x], &en->orig[x]), &rc);
                break;
            case REMOTE_PUSH_NEWER:
                if (pending_on_authority(r, e, b, &ref)) {
                    msg_error(MSG_ERR_AUTH_DECIDE_FIRST, label, url, str_cstr(&ref));
                } else {
                    msg_error(MSG_ERR_CREATOR_NEWER, label, auth_role(sov[x]), url);
                }
                newer[x] = 1U;
                rc = GS_EXIT_ERROR;
                break;
            default:
                /* D-128: risponde ma non accetta = un lettore, che propone
                 * con una pull request; non risponde = irraggiungibile */
                msg_error(remote_reachable(url) ? MSG_ERR_CREATOR_READONLY
                                                : MSG_ERR_CREATOR_UNREACHABLE,
                          label, auth_role(sov[x]), url);
                heir_note(b, e, &tips[x], en->own, url, sov[x]);
                rc = GS_EXIT_ERROR;
                break;
            }
        }
    }
    str_free(&ref);
    str_free(&ids);
    free(done);
    free(res);
    free(idx);
    free(v);
    return rc;
}

int cmd_push(int argc, char **argv)
{
    CmdOpts_t o;
    Repo_t repo = REPO_INIT;
    GitBatch_t batch;
    unsigned char *sel = NULL;
    Str_t own = STR_INIT;  /* URL del proprio remote, "" = nessuno */
    Str_t *urls = NULL;    /* autorita' di ogni voce, "" = nessuna */
    unsigned char *sov = NULL; /* l'autorita' e' un sovrano */
    Oid_t *tips = NULL;    /* T di ogni voce */
    Oid_t *seen = NULL;    /* ultima versione vista del creatore */
    eMsgId_t *unpub = NULL; /* commit non pubblicato (U-19), MSG_COUNT se no */
    unsigned char *newer = NULL; /* rifiutato: l'autorita' e' piu' avanti (U-13) */
    Enroll_t en = { NULL, NULL, NULL, NULL, "" };
    Str_t ref = STR_INIT;
    Str_t skipped = STR_INIT; /* file senza creatore, "a, b" (U-21) */
    const SharedEntry_t *e;
    const char *remote = NULL;
    const char *path = NULL;
    const char *label;
    char **pos;
    Oid_t ref_v;
    size_t n = 0U;
    size_t i;
    int npos;
    int sovereign;
    int first;
    int any = 0;
    int opened = 0;
    int batch_ok = 0;
    int rc = GS_EXIT_USAGE;

    first = cmd_parse(argc, argv, CMD_OPT_SIGN, MSG_USAGE_PUSH, &o);
    if (first < 0) {
        goto exit;
    }
    pos = argv + first;
    npos = argc - first;
    /* <remote> -- <path>, oppure <remote> <path>: il primo e' il remote. */
    if ((o.dashdash == 0U) && (npos >= 2) && (strcmp(pos[1], "--") == 0)) {
        remote = pos[0];
        pos += 2;
        npos -= 2;
    } else if ((o.dashdash == 0U) && (npos == 2)) {
        remote = pos[0];
        pos++;
        npos--;
    } else {
        /* un solo argomento: si decide sotto, con la repo aperta */
    }
    if (npos > 1) {
        msg_error(MSG_ERR_TOO_MANY_ARGS);
        fputs(msg(MSG_USAGE_PUSH), stderr);
        goto exit;
    }
    rc = cmd_open(&repo, &batch);
    if (rc != GS_EXIT_OK) {
        goto exit;
    }
    opened = 1;
    batch_ok = 1;
    if ((remote == NULL) && (o.dashdash == 0U) && (npos == 1) &&
        (remote_url(str_cstr(&repo.top), pos[0], &own) == GS_OK)) {
        remote = pos[0]; /* un remote con quel nome: non e' un path */
        npos = 0;
    } else if (remote != NULL) {
        if (remote_url(str_cstr(&repo.top), remote, &own) != GS_OK) {
            msg_error(MSG_ERR_NO_REMOTE, remote);
            rc = GS_EXIT_ERROR;
            goto exit;
        }
    } else {
        (void)remote_url(str_cstr(&repo.top), "origin", &own);
    }
    path = (npos == 1) ? pos[0] : NULL;

    n = repo.n;
    sel = xmalloc((n > 0U) ? n : 1U);
    urls = xmalloc(((n > 0U) ? n : 1U) * sizeof *urls);
    sov = xmalloc((n > 0U) ? n : 1U);
    tips = xmalloc(((n > 0U) ? n : 1U) * sizeof *tips);
    seen = xmalloc(((n > 0U) ? n : 1U) * sizeof *seen);
    unpub = xmalloc(((n > 0U) ? n : 1U) * sizeof *unpub);
    newer = xmalloc((n > 0U) ? n : 1U);
    memset(newer, 0, (n > 0U) ? n : 1U);
    en.on = xmalloc((n > 0U) ? n : 1U);
    en.orig = xmalloc(((n > 0U) ? n : 1U) * sizeof *en.orig);
    en.ab = xmalloc(((n > 0U) ? n : 1U) * sizeof *en.ab);
    en.pos = xmalloc(((n > 0U) ? n : 1U) * sizeof *en.pos);
    en.own = str_cstr(&own);
    memset(en.on, 0, (n > 0U) ? n : 1U);
    for (i = 0U; i < n; i++) {
        str_init(&urls[i]);
    }
    if (!cmd_select(&repo, path, sel)) {
        rc = GS_EXIT_ERROR;
        goto exit;
    }

    /* T, creatore e ultima versione vista di ogni file scelto; i file senza
     * creatore si saltano, salvo il primo push. */
    for (i = 0U; i < n; i++) {
        unpub[i] = MSG_COUNT;
        if (sel[i] == 0U) {
            continue;
        }
        e = &repo.v[i];
        label = str_cstr(&e->path);
        chain_ref(&ref, e->id);
        if ((git_batch_query(&batch, str_cstr(&ref), &tips[i]) != GIT_OBJ_COMMIT) &&
            (receive_restore_chain(e, &batch, &tips[i]) != GS_OK)) { /* B-51 */
            msg_error(MSG_ERR_CHAIN, str_cstr(&e->name));
            rc = GS_EXIT_ERROR;
            sel[i] = 0U;
            continue;
        }
        unpub[i] = unpublished(&repo, e, &batch);
        sovereign = 0;
        if (auth_target(&batch, &tips[i], &urls[i], &sovereign) != GS_OK) {
            str_reset(&urls[i]);
            sovereign = 0;
        }
        sov[i] = (unsigned char)sovereign;
        /* L'ultima versione vista conta solo se e' stata vista su questa
         * autorita' (D-112): altrimenti push non sa che cosa ha. */
        remote_seen_ref(&ref, e->id);
        if ((git_batch_query(&batch, str_cstr(&ref), &seen[i]) != GIT_OBJ_COMMIT) ||
            (e->seen_url.len == 0U) || (urls[i].len == 0U) ||
            !remote_same(str_cstr(&e->seen_url), str_cstr(&urls[i]))) {
            seen[i].len = 0U;
        }
        if ((urls[i].len > 0U) && (o.sign != 0U)) {
            /* D-133: le firme si scelgono solo alla nascita */
            msg_error(MSG_ERR_SIGN_NOT_FIRST, label);
            rc = GS_EXIT_ERROR;
            sel[i] = 0U;
            continue;
        }
        if ((urls[i].len > 0U) && !signed_ready(&repo, e, &batch, &tips[i], &seen[i])) {
            any = 1; /* l'errore e' gia' detto */
            rc = GS_EXIT_ERROR;
            sel[i] = 0U;
            continue;
        }
        if (urls[i].len > 0U) {
            any = 1;
            /* Il proprio remote tra gli eredi, se puo' (D-114). */
            if (enroll_prepare(&batch, e, &tips[i], en.own, &ref_v, &en.ab[i],
                               &en.pos[i])) {
                en.on[i] = 1U;
                en.orig[i] = tips[i];
                tips[i] = ref_v;
            }
            continue;
        }
        sel[i] = 0U;
        if (path == NULL) {
            /* senza path nessun file diventa creatore: lo si dice alla fine */
            if (skipped.len > 0U) {
                str_add(&skipped, ", ");
            }
            str_add(&skipped, label);
        } else if (remote == NULL) {
            msg_error(MSG_ERR_PUSH_NO_CREATOR, label, label);
            rc = GS_EXIT_ERROR;
        } else if (become_creator(&repo, e, &batch, &tips[i], &own, (int)o.sign) !=
                   GS_EXIT_OK) {
            rc = GS_EXIT_ERROR;
        } else {
            any = 1;
            /* il creatore nasce da T, senza il commit non pubblicato */
            say_unpublished(unpub[i], label, 0, &rc);
        }
    }
    if ((any == 0) && (path == NULL)) {
        msg_error(MSG_ERR_PUSH_NOTHING);
        rc = GS_EXIT_ERROR;
        goto exit;
    }
    /* Prima l'autorita', poi la copia: con la versione che e' rimasta
     * (un'iscrizione rifiutata non va nemmeno nella copia, D-114). */
    if (push_creators(&repo, &batch, sel, urls, sov, tips, seen, &en, unpub,
                      newer) != GS_EXIT_OK) {
        rc = GS_EXIT_ERROR;
    }
    push_copies(&repo, sel, urls, tips, &own);
    if (skipped.len > 0U) {
        printf(msg(MSG_PUSH_SKIPPED), str_cstr(&skipped));
        putchar('\n');
    }
    /* U-13: per ultimo, urls non serve piu' */
    if ((memchr(newer, 1, n) != NULL) && !fetch_newer(&repo, &batch, newer, urls)) {
        batch_ok = 0;
        rc = GS_EXIT_FATAL;
    }

exit:
    str_free(&skipped);
    if (urls != NULL) {
        for (i = 0U; i < n; i++) {
            str_free(&urls[i]);
        }
    }
    free(en.pos);
    free(en.ab);
    free(en.orig);
    free(en.on);
    free(newer);
    free(unpub);
    free(seen);
    free(tips);
    free(sov);
    free(urls);
    free(sel);
    if (opened != 0) {
        if (batch_ok != 0) {
            git_batch_close(&batch);
        }
        repo_close(&repo);
    }
    str_free(&ref);
    str_free(&own);
    return rc;
}

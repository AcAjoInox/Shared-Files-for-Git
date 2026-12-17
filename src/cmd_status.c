/*
 * cmd_status.c - "git shared status" (REQ-F-012).
 *
 * "Da pubblicare" vale anche per un file allineato la cui T e' un'unione
 * o una versione ricevuta che a un peer manca (U-01, receive.h): senza,
 * dopo il commit di un'unione status direbbe "allineato" e i peer
 * resterebbero indietro.
 *
 * Processi git nel caso comune (file allineato), su qualunque numero di
 * file: tre in parallelo (radice, branch, config locale), poi .gitshared
 * e un solo cat-file per tutte le domande. La storia di un file si legge
 * solo quando H e T differiscono.
 *
 * Prima di ricavare lo stato si riceve (receive.h, D-099): senza avvisi
 * nessun processo; con avvisi un fetch per repo annunciante, una volta.
 * Per un file con creatore (remoto) conta anche l'ultima versione vista
 * del creatore, senza rete; la riga "creator" dice da dove arrivano le
 * versioni e com'e' T rispetto al creatore (D-110). Con --remote, prima
 * un fetch per creatore: l'unico caso in cui status va in rete.
 *
 * Gli eredi (D-114): la riga "heirs" li mostra nell'ordine di successione,
 * senza rete. Con --remote, se l'autorita' non risponde, la visita degli
 * eredi dice chi ha preso il suo posto (pull lo segue); se l'autorita' e'
 * un sovrano, anche se il creatore e' tornato.
 *
 * --porcelain (D-119): le stesse informazioni per un programma, una riga
 * "<tipo> <id> <campi>" ciascuna, con parole chiave fisse in inglese, oid
 * completi e date in secondi dal 1970; al piu' un campo libero (nome, path,
 * URL), sempre l'ultimo. Con -z ogni riga finisce con NUL. Il calcolo e'
 * lo stesso: cambia solo la stampa.
 *
 * --no-receive (D-123): nessuna scrittura nella repo. Niente ricezione
 * (receive_peek al posto di receive_entry: gli avvisi diventano righe
 * announced, stranger, to-merge), niente completamento delle attese,
 * shared.selfPath non scritto, catena assente non ricostruita. Per chi
 * guarda le repo degli altri: git-shared-maps.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmd.h"
#include "cmd_common.h"
#include "chain.h"
#include "err.h"
#include "git.h"
#include "heirs.h"
#include "mem.h"
#include "merge.h"
#include "msg.h"
#include "mutex.h"
#include "inbox.h"
#include "path.h"
#include "peers.h"
#include "receive.h"
#include "remote.h"
#include "shared.h"
#include "state.h"
#include "sys.h"

/* --porcelain (D-119): 1 se attivo, e il carattere di fine riga ('\n', NUL
 * con -z). Valgono per un solo comando, impostati da cmd_status. */
static int s_porc = 0;
/* --vectors: con --porcelain, il vettore di T di ogni file (D-142). */
static int s_vectors = 0;
static int s_eol = '\n';

/*
 * Il mutex del file tra le repo locali (D-147, mutex.h), se qualcuno lo
 * tiene: chi, fino a quando, e la coda. Si legge la verita' (mdir: la
 * cartella dei mutex, "" se non si ricava), senza scrivere nulla; se li'
 * e' libero vale la vista di questa repo non ancora scaduta, quella di
 * una repo che guarda un'altra cartella. Nessun processo.
 * --porcelain: "mutex <id> <da quando> <scadenza> <repo>" e, per ogni repo
 * in coda nell'ordine, "mutex-queue <id> <ora della richiesta> <repo>".
 */
static void print_mutex(const Repo_t *r, const SharedEntry_t *e, const char *mdir)
{
    Mutex_t m = MUTEX_INIT;
    Str_t list = STR_INIT;
    char when[32];
    const char *me = str_cstr(&r->top);
    size_t i;

    if (mdir[0] != '\0') {
        mutex_peek(mdir, e->id, &m);
    }
    if (m.holder.len == 0U) {
        mutex_view(r, e->id, &m);
        if ((m.holder.len > 0U) && (str_eq(&m.holder, me) || (m.expires <= mutex_now()))) {
            mutex_free(&m); /* scaduta, o di questa repo e non piu' vera */
        }
    }
    if (m.holder.len == 0U) {
        goto exit;
    }
    if (s_porc != 0) {
        cmd_porc(s_eol, "mutex", e->id, "%lu %lu %s", m.since, m.expires,
                 str_cstr(&m.holder));
        for (i = 0U; i < m.nq; i++) {
            cmd_porc(s_eol, "mutex-queue", e->id, "%lu %s", m.q[i].at, m.q[i].repo);
        }
        goto exit;
    }
    (void)cmd_local_date(m.expires, when, sizeof when);
    printf("    %-6s ", msg(MSG_STATUS_FIELD_MUTEX));
    if (!str_eq(&m.holder, me)) {
        printf(msg(MSG_STATUS_MUTEX_HELD), str_cstr(&m.holder), when);
    } else if (mutex_acked(r, e->id, m.since)) {
        printf(msg(MSG_STATUS_MUTEX_MINE), when);
    } else {
        printf(msg(MSG_STATUS_MUTEX_PASSED), when, str_cstr(&e->path));
    }
    putchar('\n');
    if (m.nq > 0U) {
        for (i = 0U; i < m.nq; i++) {
            str_addf(&list, "%s%s", (i > 0U) ? ", " : "",
                     (strcmp(m.q[i].repo, me) == 0) ? msg(MSG_STATUS_MUTEX_HERE)
                                                    : m.q[i].repo);
        }
        printf("    %-6s ", "");
        printf(msg(MSG_STATUS_MUTEX_QUEUE), str_cstr(&list));
        putchar('\n');
    }

exit:
    str_free(&list);
    mutex_free(&m);
}

/* Una nota per ogni repo dell'elenco (compatto); kw: tipo della riga di
 * --porcelain. Un avviso di una repo che non e' un peer (stranger): la
 * versione arriva solo se la porta 'update --peers' lanciato da lei. */
static void print_notes(const SharedEntry_t *e, const Str_t *from, eMsgId_t what,
                        const char *kw)
{
    const char *p;

    for (p = str_znext(from, NULL); p != NULL; p = str_znext(from, p)) {
        if (s_porc != 0) {
            cmd_porc(s_eol, kw, e->id, "%s", p);
            continue;
        }
        printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
        printf(msg(what), ((*p != '\0') || (what == MSG_STATUS_STRANGER)) ? p : "?");
        putchar('\n');
    }
}

/* alt_path: path del file sul branch che lo dichiara, per un file non
 * dichiarato su questo (STATE_ABSENT); NULL altrimenti. */
static void print_entry(const Repo_t *r, const SharedEntry_t *e, eState_t st,
                        int suspended, const char *alt_path, const Oid_t *birth)
{
    char hex[OID_HEX_SIZE];

    if (e->in_gitshared) {
        printf("%s\n", str_cstr(&e->name));
        printf("    %-6s %s\n", msg(MSG_STATUS_FIELD_PATH), str_cstr(&e->path));
    } else if ((st == STATE_PENDING) && (e->pending_path.len > 0U)) {
        /* attesa nata su un altro branch: qui .gitshared non la dichiara */
        printf("%s\n", str_cstr(&e->pending_path));
        printf("    %-6s %s\n", msg(MSG_STATUS_FIELD_PATH),
               str_cstr(&e->pending_path));
    } else if (alt_path != NULL) {
        printf("%s\n", alt_path);
        printf("    %-6s %s\n", msg(MSG_STATUS_FIELD_PATH), alt_path);
    } else {
        printf("%s\n", msg(MSG_STATUS_UNDECLARED));
    }
    /* L'ID firmato da passare agli altri (D-130): con la nascita, se il
     * file e' gia' in remoto. */
    if (birth->len > 0U) {
        oid_to_hex(birth, hex);
        printf("    %-6s %s%s\n", msg(MSG_STATUS_FIELD_ID), e->id, hex);
    } else {
        printf("    %-6s %s\n", msg(MSG_STATUS_FIELD_ID), e->id);
    }
    printf("    %-6s ", msg(MSG_STATUS_FIELD_STATE));
    if (suspended != 0) {
        printf(msg(MSG_STATUS_SUSPENDED), state_name(st));
    } else if ((st == STATE_PENDING) && (e->pending_branch.len > 0U) &&
               !str_eq(&r->branch, str_cstr(&e->pending_branch))) {
        /* il commit di conferma si aspetta su quel branch (D-077) */
        printf(msg(MSG_STATUS_PENDING_ON), state_name(st),
               str_cstr(&e->pending_branch));
    } else {
        fputs(state_name(st), stdout);
    }
    putchar('\n');
}

/* --porcelain: righe file, name, branch, pending-on, head, tip, base
 * (D-119). Il path come in print_entry; vuoto se non c'e'. T si legge qui
 * se state_derive si e' fermato prima (file assente, voce non dichiarata):
 * la catena c'e' lo stesso. */
static void porc_entry(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *bt,
                       eState_t st, int suspended, const char *alt_path,
                       const StateInfo_t *si, const Oid_t *birth)
{
    const char *path = "";
    const char *b;
    Str_t name = STR_INIT;
    Oid_t tip = si->tip;
    Oid_t t = si->t;
    char hex[OID_HEX_SIZE];
    char hex2[OID_HEX_SIZE];

    if ((tip.len == 0U) && e->in_config && (e->id[0] != '\0')) {
        chain_ref(&name, e->id);
        if (git_batch_query(bt, str_cstr(&name), &tip) == GIT_OBJ_COMMIT) {
            oid_to_hex(&tip, hex);
            str_reset(&name);
            str_addf(&name, "%s:content", hex);
            if (git_batch_blob(bt, str_cstr(&name), &t) == 0) {
                t.len = 0U;
            }
        } else {
            tip.len = 0U;
        }
    }

    if (e->in_gitshared) {
        path = str_cstr(&e->path);
    } else if ((st == STATE_PENDING) && (e->pending_path.len > 0U)) {
        path = str_cstr(&e->pending_path);
    } else if (alt_path != NULL) {
        path = alt_path;
    } else {
        /* nessun path */
    }
    cmd_porc(s_eol, "file", e->id, "%s %s %s", state_keyword(st),
         (suspended != 0) ? "suspended" : "active", path);
    if (e->in_gitshared) {
        cmd_porc(s_eol, "name", e->id, "%s", str_cstr(&e->name));
    }
    if (birth->len > 0U) {
        oid_to_hex(birth, hex);
        cmd_porc(s_eol, "birth", e->id, "%s", hex); /* D-130 */
    }
    for (b = str_znext(&e->branches, NULL); b != NULL; b = str_znext(&e->branches, b)) {
        cmd_porc(s_eol, "branch", e->id, "%s", b);
    }
    if ((st == STATE_PENDING) && (e->pending_branch.len > 0U) &&
        !str_eq(&r->branch, str_cstr(&e->pending_branch))) {
        cmd_porc(s_eol, "pending-on", e->id, "%s", str_cstr(&e->pending_branch));
    }
    if (si->h.len > 0U) {
        oid_to_hex(&si->h, hex);
        cmd_porc(s_eol, "head", e->id, "%s", hex);
    }
    if ((tip.len > 0U) && (t.len > 0U)) {
        oid_to_hex(&tip, hex);
        oid_to_hex(&t, hex2);
        cmd_porc(s_eol, "tip", e->id, "%s %s", hex, hex2);
    }
    if ((st == STATE_DIVERGED) && (si->base.len > 0U)) {
        oid_to_hex(&si->base, hex);
        cmd_porc(s_eol, "base", e->id, "%s", hex);
    }
    /* --vectors: una riga per asse del vettore di T, nell'ordine del
     * vettore, con l'autore dichiarato di chi ha fondato l'asse. Solo se
     * chiesto: costa il lettore dei contenuti. */
    if ((s_vectors != 0) && (tip.len > 0U)) {
        Vec_t v = VEC_INIT;
        Str_t author = STR_INIT;
        size_t k;
        int has = 0;

        if ((vec_of(bt, &tip, &v, &has) == GS_OK) && (has != 0)) {
            for (k = 0U; k < v.n; k++) {
                cmd_axis_author(bt, &v.v[k].axis, &author);
                oid_to_hex(&v.v[k].axis, hex);
                cmd_porc(s_eol, "vector", e->id, "%s %lu %lu %s", hex, v.v[k].n,
                         v.v[k].at, str_cstr(&author));
            }
        }
        str_free(&author);
        vec_free(&v);
    }
    str_free(&name);
}

/*
 * --porcelain (D-119): creator, authority con il confronto e quando e'
 * stata vista (0 = mai), unreachable, succession (e succession-via),
 * creator-back. rel: il confronto calcolato da print_creator.
 */
/*
 * Distanza tra T e l'ultima versione vista, dai due vettori (D-142): quante
 * versioni ha T che l'altra non ha (ahead), e viceversa (behind). Solo per
 * mostrare: l'ultima versione vista puo' non essere verificata. 1 se i due
 * numeri ci sono e non contraddicono il confronto rel, che viene dal
 * grafo o da vettori verificati. Nessun processo in piu' del lettore.
 */
static int distance(GitBatch_t *b, const Oid_t *t, const Oid_t *seen, eMsgId_t rel,
                    unsigned long *ahead, unsigned long *behind)
{
    Vec_t vt = VEC_INIT;
    Vec_t vs = VEC_INIT;
    int ht = 0;
    int hs = 0;
    int ok = 0;

    *ahead = 0UL;
    *behind = 0UL;
    if (((rel == MSG_CREATOR_AHEAD) || (rel == MSG_CREATOR_BEHIND) ||
         (rel == MSG_CREATOR_DIVERGED)) &&
        (vec_of(b, t, &vt, &ht) == GS_OK) && (ht != 0) &&
        (vec_of(b, seen, &vs, &hs) == GS_OK) && (hs != 0)) {
        *ahead = vec_ahead(&vt, &vs, NULL);
        *behind = vec_ahead(&vs, &vt, NULL);
        ok = (rel == MSG_CREATOR_AHEAD)    ? ((*ahead > 0UL) && (*behind == 0UL))
             : (rel == MSG_CREATOR_BEHIND) ? ((*ahead == 0UL) && (*behind > 0UL))
                                           : ((*ahead > 0UL) && (*behind > 0UL));
    }
    vec_free(&vs);
    vec_free(&vt);
    return ok;
}

static void porc_creator(const SharedEntry_t *e, const Received_t *rv, eMsgId_t rel,
                         unsigned char fetched, const HeirVisit_t *visit, int back,
                         int dist, unsigned long ahead, unsigned long behind)
{
    const char *kw = (rel == MSG_CREATOR_SAME)      ? "same"
                     : (rel == MSG_CREATOR_AHEAD)    ? "ahead"
                     : (rel == MSG_CREATOR_BEHIND)   ? "behind"
                     : (rel == MSG_CREATOR_DIVERGED) ? "diverged"
                     : (rel == MSG_CREATOR_MISSING)  ? "missing"
                                                     : "unseen";
    unsigned long seen = ((rv->auth_tip.len > 0U) && (rel != MSG_CREATOR_MISSING))
                             ? e->seen_at
                             : 0UL;

    cmd_porc(s_eol, "creator", e->id, "%s", str_cstr(&rv->creator));
    cmd_porc(s_eol, "authority", e->id, "%s %lu %s", kw, seen, str_cstr(&rv->authority));
    if (dist != 0) {
        cmd_porc(s_eol, "distance", e->id, "%lu %lu", ahead, behind);
    }
    if (fetched == (unsigned char)REMOTE_UNREACHABLE) {
        cmd_porc(s_eol, "unreachable", e->id, "%s", str_cstr(&rv->authority));
    }
    if (fetched == (unsigned char)REMOTE_UNREACHABLE) {
        if (visit->kind == HEIR_VISIT_FOUND) {
            cmd_porc(s_eol, "succession", e->id, "found %u %s", visit->pos, str_cstr(&visit->to));
        } else if (visit->kind == HEIR_VISIT_OTHER) {
            cmd_porc(s_eol, "succession", e->id, "other 0 %s", str_cstr(&visit->to));
        } else if (visit->kind == HEIR_VISIT_CREATOR) {
            cmd_porc(s_eol, "succession", e->id, "creator 0 %s", str_cstr(&visit->where));
        } else {
            cmd_porc(s_eol, "succession", e->id, "none 0 ");
        }
        if ((visit->kind == HEIR_VISIT_FOUND) || (visit->kind == HEIR_VISIT_OTHER)) {
            cmd_porc(s_eol, "succession-via", e->id, "%s", str_cstr(&visit->where));
        }
        /* AB-07: quanti indirizzi della linea hanno risposto, su quanti */
        cmd_porc(s_eol, "succession-answer", e->id, "%u %u", visit->answered,
                 visit->line);
    }
    if (back != 0) {
        cmd_porc(s_eol, "creator-back", e->id, "%s", str_cstr(&rv->creator));
    }
}

/*
 * Riga "creator <url> (<rispetto al creatore>)" (D-110): T confrontata con
 * l'ultima versione vista. Un processo solo se le due sono diverse. Con un
 * sovrano (D-111) la riga "creator" dice solo l'URL e il confronto passa
 * alla riga "authority <url> (...)". fetched: esito di status --remote per
 * il file (CMD_NO_CREATOR = non chiesto).
 */
static void print_creator(const SharedEntry_t *e, GitBatch_t *b,
                          const Received_t *rv, unsigned char fetched,
                          const HeirVisit_t *visit, int back)
{
    const char *path = str_cstr(&e->path);
    const Oid_t *seen = &rv->auth_tip;
    Str_t ref = STR_INIT;
    char date[32];
    eMsgId_t rel;
    Oid_t t;
    unsigned long ahead = 0UL;
    unsigned long behind = 0UL;
    int dist;

    chain_ref(&ref, e->id);
    if (git_batch_query(b, str_cstr(&ref), &t) != GIT_OBJ_COMMIT) {
        t.len = 0U;
    }
    if (fetched == (unsigned char)REMOTE_MISSING) {
        rel = MSG_CREATOR_MISSING;
    } else if (seen->len == 0U) {
        rel = MSG_CREATOR_UNSEEN;
    } else if (oid_eq(seen, &t)) {
        rel = MSG_CREATOR_SAME;
    } else if ((t.len > 0U) && chain_is_ancestor(b, seen, &t)) {
        rel = MSG_CREATOR_AHEAD;
    } else if ((t.len > 0U) && chain_is_ancestor(b, &t, seen)) {
        rel = MSG_CREATOR_BEHIND;
    } else {
        rel = MSG_CREATOR_DIVERGED;
    }
    dist = distance(b, &t, seen, rel, &ahead, &behind);
    if (s_porc != 0) {
        porc_creator(e, rv, rel, fetched, visit, back, dist, ahead, behind);
        str_free(&ref);
        return;
    }
    if (rv->sovereign != 0) {
        printf("    %-6s %s\n", msg(MSG_STATUS_FIELD_CREATOR), str_cstr(&rv->creator));
    }
    printf("    %-6s %s (", msg((rv->sovereign != 0) ? MSG_STATUS_FIELD_AUTHORITY
                                                    : MSG_STATUS_FIELD_CREATOR),
           str_cstr(&rv->authority));
    /* Di quanto (D-142): "2 versions ahead: ...", "3 versions behind,
     * newer version ...", "2 versions ahead, 3 behind, diverged: ..." */
    if ((dist != 0) && (rel == MSG_CREATOR_AHEAD)) {
        printf(msg(MSG_CREATOR_DIST_AHEAD), ahead,
               msg((ahead == 1UL) ? MSG_COMPARE_VERSION : MSG_COMPARE_VERSIONS));
    } else if ((dist != 0) && (rel == MSG_CREATOR_BEHIND)) {
        printf(msg(MSG_CREATOR_DIST_BEHIND), behind,
               msg((behind == 1UL) ? MSG_COMPARE_VERSION : MSG_COMPARE_VERSIONS));
    } else if (dist != 0) {
        printf(msg(MSG_CREATOR_DIST_DIVERGED), ahead,
               msg((ahead == 1UL) ? MSG_COMPARE_VERSION : MSG_COMPARE_VERSIONS), behind);
    } else {
        /* senza numeri: come prima */
    }
    printf(msg(rel), auth_role(rv->sovereign));
    /* Quando e' stata vista (D-112, B-53): senza, "same version" dopo
     * giorni senza rete sembrerebbe un controllo appena fatto. */
    if ((seen->len > 0U) && (rel != MSG_CREATOR_MISSING) && (e->seen_at > 0UL)) {
        fputs(", ", stdout);
        printf(msg(MSG_CREATOR_SEEN), cmd_local_date(e->seen_at, date, sizeof date));
    }
    fputs(")\n", stdout);
    if (fetched == (unsigned char)REMOTE_UNREACHABLE) {
        printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
        printf(msg(MSG_STATUS_CREATOR_UNREACHABLE), auth_role(rv->sovereign),
               str_cstr(&rv->authority));
        putchar('\n');
    }
    /* Chi prende il posto dell'autorita' muta (D-114): si dice soltanto,
     * anche per un erede (D-134). */
    if (fetched == (unsigned char)REMOTE_UNREACHABLE) {
        printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
        if (visit->kind == HEIR_VISIT_FOUND) {
            printf(msg(MSG_STATUS_HEIR_FOUND), str_cstr(&visit->where), visit->pos,
                   str_cstr(&visit->to), str_cstr(&visit->to), path);
        } else if (visit->kind == HEIR_VISIT_OTHER) {
            printf(msg(MSG_STATUS_HEIR_OTHER), str_cstr(&visit->where),
                   str_cstr(&visit->to), str_cstr(&visit->to), path);
        } else if (visit->kind == HEIR_VISIT_CREATOR) {
            printf(msg(MSG_STATUS_CREATOR_BACK), str_cstr(&visit->where), path);
        } else if (visit->line == 0U) {
            printf(msg(MSG_STATUS_HEIRS_EMPTY), path, path);
        } else if (visit->answered == 0U) {
            printf(msg(MSG_STATUS_HEIRS_SILENT), visit->line, path, path);
        } else {
            printf(msg(MSG_STATUS_HEIRS_STILL), visit->answered, visit->line, path,
                   path);
        }
        putchar('\n');
    }
    if (fetched == (unsigned char)REMOTE_MISSING) {
        /* AB-07: l'autorita' risponde, ma il file non c'e' piu'. E' viva:
         * nessuna visita degli eredi (D-134). */
        printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
        printf(msg(MSG_STATUS_AUTH_NO_FILE), auth_role(rv->sovereign));
        putchar('\n');
    }
    if (back != 0) {
        printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
        printf(msg(MSG_STATUS_CREATOR_BACK), str_cstr(&rv->creator), path);
        putchar('\n');
    }
    str_free(&ref);
}

/* Riga "heirs" (D-114): gli eredi nell'ordine di successione, numerati,
 * dalla catena di T. Nessuna riga senza eredi. */
/*
 * --porcelain (D-127): i sovrani nell'ordine di insediamento e le coppie
 * (padre, erede) della voce heirs nell'ordine del blob, per chi disegna
 * l'albero della discendenza (git-shared-maps): la riga heir da' solo
 * l'ordine di successione. Un campo libero per riga: erede e padre di
 * una coppia sono due righe con lo stesso numero.
 */
static void porc_lineage(const SharedEntry_t *e, const Auth_t *a,
                         const Heirs_t *h)
{
    const char *p;
    const char *heir;
    unsigned k;

    for (k = 1U, p = str_znext(&a->sovereigns, NULL); p != NULL;
         k++, p = str_znext(&a->sovereigns, p)) {
        cmd_porc(s_eol, "sovereign", e->id, "%u %s", k, p);
    }
    for (k = 1U, p = str_znext(&h->pairs, NULL); p != NULL; k++) {
        heir = str_znext(&h->pairs, p);
        if (heir == NULL) {
            break;
        }
        cmd_porc(s_eol, "descent", e->id, "%u %s", k, heir);
        cmd_porc(s_eol, "descent-parent", e->id, "%u %s", k, p);
        p = str_znext(&h->pairs, heir);
    }
}

static void print_heirs(const SharedEntry_t *e, GitBatch_t *b)
{
    Auth_t a = AUTH_INIT;
    Heirs_t h = HEIRS_INIT;
    Str_t order = STR_INIT;
    Str_t ref = STR_INIT;
    const char *p;
    unsigned k = 1U;
    Oid_t t;

    chain_ref(&ref, e->id);
    if ((git_batch_query(b, str_cstr(&ref), &t) == GIT_OBJ_COMMIT) &&
        (heirs_of(b, &t, &a, NULL, &h) == GS_OK) && (h.n > 0U)) {
        heirs_order(&a, &h, &order);
    }
    for (p = str_znext(&order, NULL); p != NULL; p = str_znext(&order, p), k++) {
        if (s_porc != 0) {
            cmd_porc(s_eol, "heir", e->id, "%u %s", k, p);
        } else {
            printf("    %-6s %u %s\n", (k == 1U) ? msg(MSG_STATUS_FIELD_HEIRS) : "", k, p);
        }
    }
    if (s_porc != 0) {
        porc_lineage(e, &a, &h);
    }
    str_free(&ref);
    str_free(&order);
    heirs_free(&h);
    auth_free(&a);
}

/*
 * U-06: il path nuovo di un file rinominato e committato senza git shared
 * mv, in to ("" se non si ricava: cancellato, o il path di .gitshared non
 * c'e' mai stato). HEAD non ha il path, quindi l'ultimo commit che lo
 * tocca e' quello che lo ha tolto: le sue rinomine le trova git. Due
 * processi, solo per un file che manca da HEAD.
 */
static void find_moved(Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                       Str_t *to)
{
    const char *path = str_cstr(&e->path);
    const char *rev[] = { "-C", str_cstr(&r->top), "--literal-pathspecs",
                          "rev-list", "-1", "HEAD", "--", path, NULL };
    const char *diff[] = { "-C", str_cstr(&r->top), "diff-tree", "-r", "-M",
                           "--diff-filter=R", "--name-status", "-z",
                           "--no-commit-id", NULL, NULL };
    Str_t commit = STR_INIT;
    Str_t out = STR_INIT;
    Str_t name = STR_INIT;
    const char *p;
    const char *from;
    Oid_t oid;
    int code = 1;

    str_reset(to);
    if ((git_capture(rev, PROC_STDERR_NULL, &commit, &code) != GS_OK) ||
        (code != 0)) {
        goto exit;
    }
    str_trim_eol(&commit);
    if (commit.len == 0U) {
        goto exit;
    }
    diff[9] = str_cstr(&commit);
    if ((git_capture(diff, PROC_STDERR_NULL, &out, &code) != GS_OK) ||
        (code != 0)) {
        goto exit;
    }
    /* "R<somiglianza>" NUL <path di prima> NUL <path nuovo> NUL ... */
    p = str_znext(&out, NULL);
    while ((p != NULL) && (to->len == 0U)) {
        from = str_znext(&out, p);
        p = (from != NULL) ? str_znext(&out, from) : NULL;
        if (p != NULL) {
            if (strcmp(from, path) == 0) {
                str_add(to, p);
            }
            p = str_znext(&out, p);
        }
    }
    /* Vale se c'e' ancora, e non e' gia' un altro file shared. */
    if (to->len > 0U) {
        str_addf(&name, "HEAD:%s", str_cstr(to));
        if ((git_batch_blob(b, str_cstr(&name), &oid) == 0) ||
            (repo_find_path(r, str_cstr(to)) != NULL)) {
            str_reset(to);
        }
    }

exit:
    str_free(&name);
    str_free(&out);
    str_free(&commit);
}

/*
 * U-06: perche' il file e' incoerente e con quale comando se ne esce. Qui
 * le due cause che nessun altro messaggio dice: HEAD non ha il file, e
 * .gitshared non ha la voce. La catena assente, la nascita diversa e la
 * base che non vale le dicono le loro note.
 */
static void print_inconsistent(Repo_t *r, const SharedEntry_t *e,
                               GitBatch_t *b, const StateInfo_t *si)
{
    const char *path = str_cstr(&e->path);
    Str_t to = STR_INIT;
    int declared = 0;

    if (e->in_gitshared && (si->h.len > 0U)) {
        return;
    }
    if (e->in_gitshared) {
        find_moved(r, e, b, &to);
    } else if (repo_rev_declares(b, "HEAD", e->id, &declared) != GS_OK) {
        return; /* solo una nota in meno */
    } else {
        /* la voce manca: declared dice se l'ultimo commit ce l'ha */
    }
    if (s_porc != 0) {
        if (e->in_gitshared) {
            cmd_porc(s_eol, "missing", e->id, "%s", str_cstr(&to));
        } else {
            cmd_porc(s_eol, "undeclared", e->id, "%s",
                     (declared != 0) ? "head" : "none");
        }
    } else {
        printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
        if (!e->in_gitshared && (declared != 0)) {
            fputs(msg(MSG_STATUS_ENTRY_REMOVED), stdout);
        } else if (!e->in_gitshared) {
            printf(msg(MSG_STATUS_ENTRY_ORPHAN), e->id);
        } else if (to.len > 0U) {
            printf(msg(MSG_STATUS_MOVED), str_cstr(&to), path, str_cstr(&to));
        } else {
            printf(msg(MSG_STATUS_GONE), path, path);
        }
        putchar('\n');
    }
    str_free(&to);
}

/* La repo da cui questa e' stata clonata, se e' sulla stessa macchina: i
 * file che dichiara e le catene che ha. Letta al primo file scollegato. */
typedef struct {
    Str_t top;    /* radice; "" se non e' una cartella */
    Str_t chains; /* refs/shared/..., elenco compatto */
    Repo_t shared;
    unsigned loaded : 1U;
} Origin_t;

#define ORIGIN_INIT { STR_INIT, STR_INIT, REPO_INIT, 0U }

static void origin_free(Origin_t *o)
{
    str_free(&o->top);
    str_free(&o->chains);
    repo_close(&o->shared);
}

/* Due processi, una volta sola: l'URL di origin e le sue catene. */
static void origin_load(const Repo_t *r, Origin_t *o)
{
    const char *cfg[] = { "-C", str_cstr(&r->top), "config", "--get",
                          "remote.origin.url", NULL };
    const char *refs[] = { "-C", NULL, "for-each-ref", "--format=%(refname)",
                           "refs/shared/", NULL };
    Str_t out = STR_INIT;
    Str_t file = STR_INIT;
    char *line;
    char *nl;
    int code = 1;

    if (o->loaded != 0U) {
        return;
    }
    o->loaded = 1U;
    if ((git_capture(cfg, PROC_STDERR_NULL, &out, &code) != GS_OK) || (code != 0)) {
        goto exit;
    }
    str_trim_eol(&out);
    if (!path_is_absolute(str_cstr(&out)) || !sys_is_dir(str_cstr(&out))) {
        goto exit; /* un server: da qui non si sa che cosa c'e' */
    }
    str_addf(&file, "%s/.gitshared", str_cstr(&out));
    if (repo_load_gitshared(&o->shared, str_cstr(&file), 0, 0) != GS_OK) {
        goto exit;
    }
    str_add(&o->top, str_cstr(&out));
    refs[1] = str_cstr(&o->top);
    str_reset(&out);
    if ((git_capture(refs, PROC_STDERR_NULL, &out, &code) == GS_OK) &&
        (code == 0) && (out.len > 0U)) {
        for (line = out.buf; (nl = strchr(line, '\n')) != NULL; line = nl + 1) {
            *nl = '\0';
            str_addz(&o->chains, line);
        }
    }

exit:
    str_free(&file);
    str_free(&out);
}

/*
 * U-11: un file scollegato (un clone), con il comando che lo collega. Se
 * la repo clonata e' su questa macchina e ha il file collegato, e' il suo
 * file; se il file e' entrato in un remoto, il suo ID firmato (D-130), che
 * vale su ogni URL; se no resta da indicare un peer. Solo per chi legge:
 * --porcelain non da' consigli.
 */
static void print_unlinked(const Repo_t *r, const SharedEntry_t *e, Origin_t *o)
{
    const SharedEntry_t *there;
    const char *q;
    Str_t ref = STR_INIT;
    Str_t cmd = STR_INIT;

    origin_load(r, o);
    there = repo_find_id(&o->shared, e->id);
    chain_ref(&ref, e->id);
    printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
    if ((there != NULL) && there->valid && str_zhas(&o->chains, str_cstr(&ref))) {
        str_addf(&cmd, "%s/%s", str_cstr(&o->top), str_cstr(&there->path));
        q = (strchr(str_cstr(&cmd), ' ') != NULL) ? "\"" : "";
        str_reset(&ref);
        str_addf(&ref, "%s%s%s", q, str_cstr(&cmd), q);
        printf(msg(MSG_STATUS_LINK_LOCAL), str_cstr(&ref));
    } else if ((e->birth[0] != '\0') && !shared_birth_is_zero(e->birth)) {
        printf(msg(MSG_STATUS_LINK_URL), e->id, e->birth);
    } else {
        fputs(msg(MSG_STATUS_LINK_PEER), stdout);
    }
    putchar('\n');
    str_free(&cmd);
    str_free(&ref);
}

/*
 * B-59: la base del .gitshared del working tree non e' quella di HEAD (un
 * update non committato, poi rimandato a mano o tolto dallo staging).
 * Committare .gitshared porta in HEAD quella base: giusto se il file ha le
 * modifiche della versione, altrimenti publish annulla la versione nei
 * peer. Il file com'e' in HEAD e' il caso pericoloso; ha gia' il contenuto
 * della versione, o altro, la nota dice come confermare o rinunciare.
 * Dopo update in staging lo dice gia' lo stato (in attesa di commit), e
 * durante un'unione pure. Nessun processo se .gitshared e' quello di HEAD;
 * altrimenti due (la base di HEAD, l'oid del file).
 */
static void print_uncommitted_base(const Repo_t *r, const SharedEntry_t *e,
                                   GitBatch_t *b, eState_t st)
{
    const char *args[] = { "-C", str_cstr(&r->top), "hash-object", "--",
                           str_cstr(&e->path), NULL };
    char hb[GS_OID_HEX_MAX + 1U];
    char hpin[GS_OID_HEX_MAX + 1U];
    char ver[8];
    const char *kind = "other";
    Str_t name = STR_INIT;
    Str_t out = STR_INIT;
    Oid_t want;
    Oid_t vc;
    Oid_t hd;
    Oid_t wt;
    int code = 1;
    eMsgId_t id = MSG_STATUS_BASE_UNCOMMITTED;

    if ((st == STATE_TO_COMMIT) || (st == STATE_MERGING) || (st == STATE_PENDING) ||
        (st == STATE_UNLINKED) || !e->in_config || !e->in_gitshared || !e->valid ||
        !oid_from_hex(&want, e->base, strlen(e->base))) {
        return; /* none, zero, assente o non valida: lo dicono altri */
    }
    state_head_base(r, e, b, hb, hpin);
    if ((strcmp(hb, e->base) == 0) &&
        ((hpin[0] == '\0') == (e->base_pin[0] == '\0'))) {
        return;
    }
    str_addf(&name, "%s:content", e->base);
    if (git_batch_blob(b, str_cstr(&name), &vc) == 0) {
        goto exit; /* non e' una versione: lo dira' il commit (controllo 1) */
    }
    str_reset(&name);
    str_addf(&name, "HEAD:%s", str_cstr(&e->path));
    if (git_batch_blob(b, str_cstr(&name), &hd) == 0) {
        hd.len = 0U;
    }
    wt.len = 0U;
    if ((git_capture(args, PROC_STDERR_NULL, &out, &code) == GS_OK) && (code == 0)) {
        str_trim_eol(&out);
        if (!oid_from_hex(&wt, str_cstr(&out), out.len)) {
            wt.len = 0U;
        }
    }
    if ((wt.len > 0U) && oid_eq(&wt, &vc)) {
        kind = "version";
    } else if ((wt.len > 0U) && (hd.len > 0U) && oid_eq(&wt, &hd)) {
        kind = "head";
        id = MSG_STATUS_BASE_RESTORED;
    } else {
        /* modificato, o non letto: la nota generale */
    }
    if (s_porc != 0) {
        cmd_porc(s_eol, "uncommitted-base", e->id, "%s %s", e->base, kind);
    } else {
        memcpy(ver, e->base, sizeof ver - 1U);
        ver[sizeof ver - 1U] = '\0';
        printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
        printf(msg(id), ver, str_cstr(&e->path));
        putchar('\n');
    }

exit:
    str_free(&out);
    str_free(&name);
}

/* Il file e' stato portato apposta alla versione scritta in base (update
 * --to, D-160): perche' non e' all'ultima, e come tornarci. */
static void print_pinned(const SharedEntry_t *e, GitBatch_t *b)
{
    char ver[OID_HEX_SIZE];
    Oid_t v;

    if (s_porc != 0) {
        cmd_porc(s_eol, "pinned", e->id, "%s", e->base);
    } else if (oid_from_hex(&v, e->base, strlen(e->base))) {
        cmd_short_name(b, &v, ver);
        printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
        printf(msg(MSG_STATUS_PINNED), ver);
        putchar('\n');
    } else {
        /* non succede: con il segno la base e' un oid */
    }
}

/*
 * La nascita scritta in .gitshared ma non ancora committata (D-130): il
 * primo push l'ha messa solo in staging. Senza commit chi clona non la
 * trova. Nessun processo se .gitshared in HEAD e nell'index e' lo stesso;
 * altrimenti uno (la nascita di HEAD).
 */
static void print_birth_note(const SharedEntry_t *e, GitBatch_t *b)
{
    const char *args[] = { "config", "--blob", "HEAD:.gitshared", NULL, NULL };
    char hex[OID_HEX_SIZE];
    Oid_t n;
    Str_t key = STR_INIT;
    Str_t out = STR_INIT;
    Oid_t h;
    Oid_t i;
    int committed = 1;

    if (!e->in_gitshared || shared_birth_is_zero(e->birth)) {
        return;
    }
    /* Diversa da quella della catena locale: .gitshared alterato, o un
     * altro file con lo stesso UUID (D-130). */
    receive_family_birth(e, b, NULL, &n);
    chain_ref(&key, e->id);
    if ((git_batch_query(b, str_cstr(&key), &h) == GIT_OBJ_COMMIT) &&
        chain_has_creator(b, &h)) {
        receive_family_birth(e, b, &h, &n);
    }
    str_reset(&key);
    if ((n.len > 0U) && oid_from_hex(&i, e->birth, strlen(e->birth)) && !oid_eq(&n, &i)) {
        oid_to_hex(&n, hex);
        if (s_porc != 0) {
            cmd_porc(s_eol, "birth-mismatch", e->id, "%s %s", e->birth, hex);
        } else {
            printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
            printf(msg(MSG_STATUS_BIRTH_CHANGED), hex, e->birth);
            putchar('\n');
        }
        return;
    }
    if (!git_batch_blob(b, "HEAD:.gitshared", &h)) {
        committed = 0; /* .gitshared non ancora in HEAD */
    } else if (git_batch_blob(b, ":.gitshared", &i) && !oid_eq(&h, &i)) {
        str_addf(&key, "shared.%s.birth", str_cstr(&e->name));
        args[3] = str_cstr(&key);
        if (git_run(args, PROC_STDERR_NULL, &out) != GS_OK) {
            str_reset(&out);
        }
        str_trim_eol(&out);
        committed = !shared_birth_is_zero(str_cstr(&out));
    } else {
        /* uguale a HEAD: committata */
    }
    if (committed == 0) {
        if (s_porc != 0) {
            cmd_porc(s_eol, "birth-uncommitted", e->id, NULL);
        } else {
            printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
            fputs(msg(MSG_STATUS_BIRTH_UNCOMMITTED), stdout);
            putchar('\n');
        }
    }
    str_free(&out);
    str_free(&key);
}

/* Una versione ricevuta di un'altra famiglia: stesso UUID, un'altra
 * nascita (D-130). Non candidata. */
static void print_alien(const SharedEntry_t *e, const Received_t *rv)
{
    char hex[OID_HEX_SIZE];

    if (rv->alien_v.len == 0U) {
        return;
    }
    oid_to_hex(&rv->alien_v, hex);
    if (s_porc != 0) {
        cmd_porc(s_eol, "alien", e->id, "%s %s", hex, str_cstr(&rv->alien_from));
        return;
    }
    hex[10] = '\0'; /* abbreviato, come nei messaggi */
    printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
    printf(msg(MSG_STATUS_ALIEN), hex, str_cstr(&rv->alien_from));
    putchar('\n');
}

/* Una versione ricevuta con un vettore che non vale (D-142). Non
 * candidata. */
static void print_bad_vector(const SharedEntry_t *e, const Received_t *rv)
{
    char hex[OID_HEX_SIZE];

    if (rv->vector_v.len == 0U) {
        return;
    }
    oid_to_hex(&rv->vector_v, hex);
    if (s_porc != 0) {
        cmd_porc(s_eol, "bad-vector", e->id, "%s %s", hex, str_cstr(&rv->vector_from));
        return;
    }
    hex[10] = '\0'; /* abbreviato, come nei messaggi */
    printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
    printf(msg(MSG_STATUS_BAD_VECTOR), hex, str_cstr(&rv->vector_from));
    putchar('\n');
}

/* Una versione ricevuta che ripete una coordinata che T ha gia' in
 * un'altra versione (D-142): una repo copiata o una versione falsa. Non
 * candidata. */
static void print_dup_coord(const SharedEntry_t *e, GitBatch_t *b, const Received_t *rv)
{
    char hex[OID_HEX_SIZE];
    char ax[OID_HEX_SIZE];
    Str_t who = STR_INIT;

    if (rv->dup_v.len == 0U) {
        return;
    }
    oid_to_hex(&rv->dup_v, hex);
    if (s_porc != 0) {
        oid_to_hex(&rv->dup_axis, ax);
        cmd_porc(s_eol, "dup-coordinate", e->id, "%s %s %lu %s", hex, ax, rv->dup_n,
                 str_cstr(&rv->dup_from));
        return;
    }
    hex[10] = '\0'; /* abbreviato, come nei messaggi */
    cmd_axis_label(b, &rv->dup_axis, &who);
    printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
    printf(msg(MSG_STATUS_DUP_COORD), hex, str_cstr(&rv->dup_from), rv->dup_n,
           str_cstr(&who));
    putchar('\n');
    str_free(&who);
}

/* Una versione ricevuta non firmata da una chiave ammessa (D-133). Non
 * candidata. */
static void print_unsigned(const SharedEntry_t *e, const Received_t *rv)
{
    char hex[OID_HEX_SIZE];

    if (rv->unsigned_v.len == 0U) {
        return;
    }
    oid_to_hex(&rv->unsigned_v, hex);
    if (s_porc != 0) {
        cmd_porc(s_eol, "unsigned", e->id, "%s %s", hex, str_cstr(&rv->unsigned_from));
        return;
    }
    hex[10] = '\0'; /* abbreviato, come nei messaggi */
    printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
    printf(msg(MSG_STATUS_UNSIGNED), hex, str_cstr(&rv->unsigned_from));
    putchar('\n');
}

/* Una versione ricevuta che toglie o sostituisce un erede di T: non
 * candidata (D-134, S-02). */
static void print_heir_gone(const SharedEntry_t *e, const Received_t *rv)
{
    char hex[OID_HEX_SIZE];

    if (rv->heir_gone.len == 0U) {
        return;
    }
    oid_to_hex(&rv->heir_gone_v, hex);
    if (s_porc != 0) {
        cmd_porc(s_eol, "heir-gone", e->id, "%s %s", hex, str_cstr(&rv->heir_gone));
        return;
    }
    hex[10] = '\0'; /* abbreviato, come nei messaggi */
    printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
    printf(msg(MSG_STATUS_HEIR_GONE), hex, str_cstr(&rv->heir_gone));
    putchar('\n');
}

/* Parola chiave di --porcelain per lo stato di un peer (D-119). */
static const char *peer_keyword(eMsgId_t what)
{
    return (what == MSG_PEER_SAME)        ? "same"
           : (what == MSG_PEER_BEHIND)    ? "behind"
           : (what == MSG_PEER_NEWER)     ? "newer"
           : (what == MSG_PEER_NO_VERSION) ? "none"
           : (what == MSG_PEER_ANNOUNCED) ? "announced"
           : (what == MSG_PEER_LEFT)      ? "left"
           : (what == MSG_PEER_GONE)      ? "gone"
                                          : "unreachable";
}

/*
 * --peers (REQ-F-012, D-086): per ogni peer, se c'e', se condivide ancora
 * il file e com'e' la sua versione rispetto a T. Nessun fetch: si legge la
 * sua refs/shared/<id> e si confronta con la catena locale. Un peer
 * indietro che ha gia' l'avviso di T ricevera' da solo (D-099).
 */
/* Le versioni antenate di t, compresa t: un rev-list (D-139). */
static eGsErr_t ancestors_of(const Oid_t *t, OidList_t *out)
{
    const char *args[] = { "rev-list", NULL, NULL };
    char hex[OID_HEX_SIZE];
    Str_t line = STR_INIT;
    Proc_t p;
    Oid_t o;
    int code = 0;
    eGsErr_t err;

    out->n = 0U;
    oid_to_hex(t, hex);
    args[1] = hex;
    err = git_start(&p, args, PROC_STDERR_NULL);
    if (err == GS_OK) {
        while (proc_read(&p, '\n', &line) != 0) {
            if (oid_from_hex(&o, line.buf, line.len)) {
                oidlist_add(out, &o);
            }
        }
        err = proc_finish(&p, &code);
        if ((err == GS_OK) && (code != 0)) {
            err = GS_ERR_GIT;
        }
    }
    str_free(&line);
    return err;
}

static void print_peers(const SharedEntry_t *e, GitBatch_t *b)
{
    size_t n = str_zcount(&e->peers);
    uint8_t *state = xmalloc((n > 0U) ? n : 1U);
    Oid_t *tips = xmalloc(((n > 0U) ? n : 1U) * sizeof *tips);
    Str_t ref = STR_INIT;
    const char *p;
    char hex[OID_HEX_SIZE];
    OidList_t anc = OIDLIST_INIT; /* versioni antenate di T (D-139) */
    Oid_t t;
    Oid_t have;
    eMsgId_t what;
    size_t k;
    int need = 0;
    int anc_ok = 1;

    if (s_porc == 0) {
        printf("    %-6s ", msg(MSG_STATUS_FIELD_PEERS));
    }
    if (n == 0U) {
        if (s_porc == 0) {
            puts(msg(MSG_BRANCH_NONE));
        }
        goto exit;
    }
    /* D-139: i file dei peer letti in C, con git solo per chi non si legge
     * con sicurezza. */
    peers_check_read(e->id, &e->peers, state);
    peers_tips(e->id, &e->peers, tips);
    chain_ref(&ref, e->id);
    if (git_batch_query(b, str_cstr(&ref), &t) != GIT_OBJ_COMMIT) {
        t.len = 0U;
    }
    /* Indietro o piu' avanti: un solo rev-list delle versioni antenate di
     * T al posto di un merge-base per peer; solo se un peer ha una versione
     * diversa da T. */
    for (k = 0U; (k < n) && (need == 0); k++) {
        need = (state[k] == PEER_MEMBER) && (tips[k].len > 0U) && (t.len > 0U) &&
               !oid_eq(&tips[k], &t);
    }
    if ((need != 0) && (ancestors_of(&t, &anc) != GS_OK)) {
        anc.n = 0U;
        anc_ok = 0;
    }
    for (k = 0U, p = str_znext(&e->peers, NULL); p != NULL;
         k++, p = str_znext(&e->peers, p)) {
        if (state[k] == PEER_GONE) {
            what = MSG_PEER_GONE;
        } else if (state[k] == PEER_LEFT) {
            what = MSG_PEER_LEFT;
        } else if (state[k] == PEER_UNREACHABLE) {
            what = MSG_PEER_UNREACHABLE;
        } else if (tips[k].len == 0U) {
            what = MSG_PEER_NO_VERSION;
        } else if (oid_eq(&tips[k], &t)) {
            what = MSG_PEER_SAME;
        } else {
            /* Il peer ha una versione che qui non c'e', o che non discende
             * da quella del peer: serve update. Se e' un antenato di T, al
             * peer manca l'ultima versione: serve publish. */
            oid_to_hex(&tips[k], hex);
            if (anc_ok != 0) {
                what = ((t.len > 0U) && oidlist_has(&anc, &tips[k])) ? MSG_PEER_BEHIND
                                                                      : MSG_PEER_NEWER;
            } else {
                /* rev-list non e' andato: come prima, un merge-base */
                what = ((t.len > 0U) &&
                        (git_batch_query(b, hex, &have) == GIT_OBJ_COMMIT) &&
                        merge_is_ancestor(&tips[k], &t))
                           ? MSG_PEER_BEHIND
                           : MSG_PEER_NEWER;
            }
        }
        /* Avviso di T gia' scritto nel peer: ricevera' da solo (D-099). */
        if (((what == MSG_PEER_BEHIND) || (what == MSG_PEER_NO_VERSION)) &&
            (t.len > 0U) && inbox_has(p, e->id, &t)) {
            what = MSG_PEER_ANNOUNCED;
        }
        if (s_porc != 0) {
            cmd_porc(s_eol, "peer", e->id, "%s %s", peer_keyword(what), p);
            continue;
        }
        if (k > 0U) {
            printf("    %-6s ", "");
        }
        printf("%s: %s\n", p, msg(what));
    }

exit:
    oidlist_free(&anc);
    str_free(&ref);
    free(tips);
    free(state);
}

/*
 * --porcelain: cambi di autorita' da decidere (D-111, D-119), con la
 * versione che li porta. Niente autore e data (un git log a testa: chi
 * legge li chiede a git con l'oid) e niente comando per decidere.
 */
static void porc_auth_changes(const SharedEntry_t *e, const Received_t *rv)
{
    const AuthChange_t *c;
    const char *tab;
    char hex[OID_HEX_SIZE];
    size_t k;

    for (k = 0U; k < rv->nchanges; k++) {
        c = &rv->changes[k];
        if (c->rejected != 0U) {
            continue; /* gia' deciso */
        }
        oid_to_hex(&c->version, hex);
        cmd_porc(s_eol, "auth-change", e->id, "%s %s %s", hex,
             (c->by_authority != 0U) ? "authority"
             : (c->from.len > 0U)    ? "peer"
                                     : "unknown",
             str_cstr(&c->authority));
        if ((c->by_authority == 0U) && (c->from.len > 0U)) {
            cmd_porc(s_eol, "auth-change-from", e->id, "%s %s", hex, str_cstr(&c->from));
        }
        tab = strchr(str_cstr(&c->key), '\t');
        if ((c->creator != 0U) && (tab != NULL)) {
            cmd_porc(s_eol, "auth-change-creator", e->id, "%s %s", hex, tab + 1);
        }
    }
}

/* --porcelain: intestazione (D-119). mdir: la cartella dei mutex che
 * questa repo guarda, "" se non si ricava; serve a maps per riconoscere
 * repo che guardano cartelle diverse (D-148). */
static void porc_header(const Repo_t *r, const char *mdir)
{
    printf("# porcelain 1%c", s_eol);
    printf("# repo %s%c", str_cstr(&r->top), s_eol);
    if (r->branch.len > 0U) {
        printf("# branch %s%c", str_cstr(&r->branch), s_eol);
    } else {
        printf("# detached%c", s_eol);
    }
    if (mdir[0] != '\0') {
        printf("# mutex-dir %s%c", mdir, s_eol);
    }
}

int cmd_status(int argc, char **argv)
{
    Repo_t repo = REPO_INIT;
    GitBatch_t batch;
    BranchNames_t names = BRANCHNAMES_INIT;
    Str_t list = STR_INIT;
    Str_t elsewhere = STR_INIT; /* branch che dichiara il file (B-16) */
    Str_t alt_path = STR_INIT;
    Str_t chain = STR_INIT;      /* refs/shared/<id> (B-51) */
    Str_t mdir = STR_INIT;       /* cartella dei mutex (D-147) */
    Origin_t origin = ORIGIN_INIT; /* la repo clonata (U-11) */
    Oid_t tip;
    Str_t *urls = NULL;          /* --remote: creatori */
    unsigned char *sel = NULL;   /* --remote: file da chiedere */
    unsigned char *fetched = NULL; /* --remote: esito per file */
    HeirVisit_t *visits = NULL;  /* --remote: eredi di un'autorita' muta */
    int *back = NULL;            /* --remote: il creatore e' tornato */
    const SharedEntry_t *e;
    eState_t st;
    size_t i;
    size_t shown = 0U;
    int batch_open = 0;
    int found;
    int gone;
    int suspended;
    int with_peers = 0;
    int with_remote = 0;
    int no_receive = 0;
    int received;
    Received_t rv = RECEIVED_INIT;
    StateInfo_t si;
    Oid_t birth; /* D-130 */
    eBirth_t bstate;
    int rc = GS_EXIT_FATAL;
    eGsErr_t err;

    s_porc = 0;
    s_vectors = 0;
    s_eol = '\n';
    for (i = 1U; i < (size_t)argc; i++) {
        if (strcmp(argv[i], "--peers") == 0) {
            with_peers = 1;
        } else if (strcmp(argv[i], "--remote") == 0) {
            with_remote = 1;
        } else if (strcmp(argv[i], "--no-receive") == 0) {
            no_receive = 1;
        } else if ((strcmp(argv[i], "--porcelain") == 0) ||
                   (strcmp(argv[i], "--porcelain=1") == 0)) {
            s_porc = 1;
        } else if (strcmp(argv[i], "--vectors") == 0) {
            s_vectors = 1; /* righe "vector" di --porcelain */
        } else if (strcmp(argv[i], "-z") == 0) {
            s_porc = 1; /* come git status -z */
            s_eol = '\0';
        } else {
            if (argv[i][0] == '-') {
                msg_error(MSG_ERR_UNKNOWN_OPT, argv[i]);
            } else {
                msg_error(MSG_ERR_TOO_MANY_ARGS);
            }
            fputs(msg(MSG_USAGE_STATUS), stderr);
            rc = GS_EXIT_USAGE;
            goto exit;
        }
    }
    if (no_receive && with_remote) {
        msg_error(MSG_ERR_NO_RECEIVE_REMOTE);
        fputs(msg(MSG_USAGE_STATUS), stderr);
        rc = GS_EXIT_USAGE;
        goto exit;
    }
    err = repo_open(&repo);
    if (err != GS_OK) {
        msg_fatal((err == GS_ERR_NOT_REPO)  ? MSG_ERR_NOT_REPO
                  : (err == GS_ERR_FORMAT) ? cmd_gitshared_unreadable(&repo)
                                           : MSG_ERR_PROC,
                  "git");
        goto exit;
    }
    if (git_batch_open(&batch) != GS_OK) {
        msg_fatal(MSG_ERR_PROC, "git cat-file");
        goto exit;
    }
    batch_open = 1;
    rc = GS_EXIT_OK;
    (void)mutex_dir(&repo, &mdir); /* "" se non si ricava: solo la vista */
    if (no_receive) {
        /* niente da scrivere: attese e selfPath restano come sono */
    } else {
        if (cmd_complete(&repo, &batch, 1) != GS_OK) {
            msg_error(MSG_ERR_PENDING);
            rc = GS_EXIT_ERROR; /* si mostra comunque lo stato */
        }
        repo_check_self(&repo);
    }
    if (s_porc != 0) {
        porc_header(&repo, str_cstr(&mdir));
    }

    /* --remote (D-110): un fetch per creatore, poi un cat-file che veda le
     * ref e gli oggetti nuovi. Un creatore che non risponde e' una nota. */
    sel = xmalloc((repo.n > 0U) ? repo.n : 1U);
    fetched = xmalloc((repo.n > 0U) ? repo.n : 1U);
    urls = xmalloc(((repo.n > 0U) ? repo.n : 1U) * sizeof *urls);
    visits = xmalloc(((repo.n > 0U) ? repo.n : 1U) * sizeof *visits);
    back = xmalloc(((repo.n > 0U) ? repo.n : 1U) * sizeof *back);
    for (i = 0U; i < repo.n; i++) {
        e = &repo.v[i];
        str_init(&urls[i]);
        str_init(&visits[i].where);
        str_init(&visits[i].to);
        visits[i].kind = HEIR_VISIT_NONE;
        visits[i].pos = 0U;
        visits[i].line = 0U;
        visits[i].answered = 0U;
        back[i] = 0;
        fetched[i] = CMD_NO_CREATOR;
        sel[i] = (with_remote && e->in_config && e->valid &&
                  (e->pending == SHARED_PENDING_NONE) && (e->id[0] != '\0'))
                     ? 1U
                     : 0U;
    }
    if (with_remote) {
        cmd_fetch_creators(&repo, &batch, sel, fetched, urls, NULL);
        git_batch_close(&batch);
        batch_open = 0;
        if (git_batch_open(&batch) != GS_OK) {
            msg_fatal(MSG_ERR_PROC, "git cat-file");
            rc = GS_EXIT_FATAL;
            goto exit;
        }
        batch_open = 1;
        cmd_verify_fetched(&repo, &batch, fetched, urls); /* D-133 */
        /* Autorita' muta: gli eredi; sovrano che risponde: il creatore
         * (D-114). Un'autorita' che risponde senza il file e' viva: niente
         * visita (D-134, S-02). Ognuno riapre il cat-file. */
        for (i = 0U; i < repo.n; i++) {
            if ((sel[i] == 0U) || (urls[i].len == 0U)) {
                continue;
            }
            if (fetched[i] == (unsigned char)REMOTE_UNREACHABLE) {
                batch_open = cmd_heirs_visit(&repo, &repo.v[i], &batch, 0, &visits[i]);
            } else if (fetched[i] == (unsigned char)REMOTE_GOT) {
                batch_open = cmd_creator_back(&repo, &repo.v[i], &batch, &back[i]);
            } else {
                /* nessun creatore */
            }
            if (batch_open == 0) {
                rc = GS_EXIT_FATAL;
                goto exit;
            }
        }
    }

    for (i = 0U; i < repo.n; i++) {
        e = &repo.v[i];
        if (e->in_gitshared && !e->valid) {
            msg_warning(MSG_WARN_BAD_ENTRY, str_cstr(&e->name));
            if (s_porc != 0) {
                cmd_porc(s_eol, "invalid", e->id, "%s", str_cstr(&e->name));
            }
        } else if (e->in_gitshared || e->in_config) {
            /* Prima si riceve (D-099): lo stato e' quello giusto, non
             * "allineato" con una nota. Senza avvisi resta tutto locale.
             * Una catena assente la segnala lo stato. */
            received = e->in_config && (e->pending == SHARED_PENDING_NONE) &&
                       (e->id[0] != '\0') &&
                       ((no_receive ? receive_peek(&repo, e, &batch, &rv)
                                    : receive_entry(&repo, e, &batch, 0, &rv)) ==
                        GS_OK);
            if (state_derive(&repo, e, &batch, &st, &si) != GS_OK) {
                msg_fatal(MSG_ERR_PROC, "git");
                rc = GS_EXIT_FATAL;
                goto exit;
            }
            /* D-137: perche' la base scritta non vale */
            if (si.base_problem == BASE_MISSING) {
                msg_error(MSG_ERR_BASE_MISSING, str_cstr(&e->path));
            } else if (si.base_problem == BASE_NOT_VERSION) {
                msg_error(MSG_ERR_BASE_NOT_VERSION, str_cstr(&e->path));
            } else {
                /* base valida */
            }
            suspended =(state_is_derived(st) &&
                         !shared_is_active(e, str_cstr(&repo.branch))) ||
                        (st == STATE_ABSENT);
            found = 0;
            if ((st == STATE_ABSENT) &&
                (repo_declaring_branch(e->id, &batch, &elsewhere, &alt_path,
                                       &found) != GS_OK)) {
                found = 0; /* solo per i messaggi: senza, niente nota */
            }
            /* La nascita (D-130): da mostrare; diversa tra .gitshared e la
             * catena locale, il file e' incoerente (vince la catena). */
            bstate = cmd_birth(e, &batch, &birth);
            if (bstate == BIRTH_MISMATCH) {
                st = STATE_INCONSISTENT;
                suspended = 0;
            }
            if (bstate != BIRTH_KNOWN) {
                birth.len = 0U;
            }
            /* U-01: allineato, ma T e' un'unione o una versione ricevuta
             * che a un peer manca: resta da pubblicare. Solo qui: per gli
             * altri comandi il file e' allineato (publish annuncia T senza
             * creare una versione). */
            if ((st == STATE_ALIGNED) && (suspended == 0) &&
                ((received && (rv.to_announce != 0)) ||
                 receive_is_to_announce(e, &si.tip))) {
                st = STATE_TO_PUBLISH;
            }
            if (s_porc != 0) {
                porc_entry(&repo, e, &batch, st, suspended,
                           (found != 0) ? str_cstr(&alt_path) : NULL, &si, &birth);
            } else {
                if (shown > 0U) {
                    putchar('\n');
                }
                print_entry(&repo, e, st, suspended,
                            (found != 0) ? str_cstr(&alt_path) : NULL, &birth);
            }
            /* In remoto: da dove arrivano le versioni e com'e' T
             * rispetto al creatore (D-110). */
            if (received && (rv.creator.len > 0U)) {
                print_creator(e, &batch, &rv, fetched[i], &visits[i], back[i]);
                print_heirs(e, &batch);
                print_heir_gone(e, &rv);
            }
            print_birth_note(e, &batch);
            if (received) {
                print_alien(e, &rv);
                print_bad_vector(e, &rv);
                print_dup_coord(e, &batch, &rv);
                print_unsigned(e, &rv);
            }
            /* Cambi di autorita' da decidere (D-111): una riga, non uno
             * stato. */
            if (received && (s_porc != 0)) {
                porc_auth_changes(e, &rv);
            } else if (received) {
                cmd_print_auth_changes(e, &rv, 0);
            } else {
                /* niente ricevuto: nessun cambio */
            }
            /* Catena assente e non ricostruita (D-112, B-51): l'unica
             * uscita e' unlink, poi di nuovo link. */
            if (!received && e->in_config && e->in_gitshared &&
                (e->pending == SHARED_PENDING_NONE) && (st == STATE_INCONSISTENT)) {
                chain_ref(&chain, e->id);
                if (git_batch_query(&batch, str_cstr(&chain), &tip) != GIT_OBJ_COMMIT) {
                    if (s_porc != 0) {
                        cmd_porc(s_eol, "chain-missing", e->id, NULL);
                    } else {
                        printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
                        printf(msg(MSG_STATUS_CHAIN_MISSING), str_cstr(&e->path));
                        putchar('\n');
                    }
                }
            }
            if ((st == STATE_INCONSISTENT) && (bstate != BIRTH_MISMATCH)) {
                print_inconsistent(&repo, e, &batch, &si);
            }
            /* Non dichiarato qui: dove lo e' (B-16, D-095). */
            if ((found != 0) && (s_porc != 0)) {
                cmd_porc(s_eol, "elsewhere", e->id, "%s", str_cstr(&elsewhere));
            } else if (found != 0) {
                printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
                printf(msg(MSG_STATUS_ELSEWHERE), str_cstr(&elsewhere));
                putchar('\n');
            } else {
                /* dichiarato qui */
            }
            /* Rinomina di git shared mv non committata (D-101). */
            if ((st == STATE_PENDING) && (e->pending == SHARED_PENDING_NONE) &&
                (state_renamed(&batch, e, &alt_path, &found) == GS_OK) &&
                (found != 0)) {
                /* U-07: .gitshared cambiato a mano verso un file che non
                 * c'e': il commit lo renderebbe incoerente. */
                gone = !cmd_path_exists(&repo, &batch, str_cstr(&e->path));
                if (s_porc != 0) {
                    cmd_porc(s_eol, "renamed", e->id, "%s", str_cstr(&alt_path));
                    if (gone != 0) {
                        cmd_porc(s_eol, "no-file", e->id, NULL);
                    }
                } else {
                    printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
                    if (gone != 0) {
                        printf(msg(MSG_STATUS_RENAMED_GONE), str_cstr(&alt_path),
                               str_cstr(&e->path));
                    } else {
                        printf(msg(MSG_STATUS_RENAMED), str_cstr(&alt_path));
                    }
                    putchar('\n');
                }
            }
            /* U-09: in attesa, ma di che cosa: entra o esce? Su un altro
             * branch lo stato dice gia' dove si aspetta il commit. */
            if ((e->pending != SHARED_PENDING_NONE) && (s_porc != 0)) {
                cmd_porc(s_eol, "pending-op", e->id, "%s",
                         (e->pending == SHARED_PENDING_SET)    ? "set"
                         : (e->pending == SHARED_PENDING_LINK) ? "link"
                                                               : "unlink");
            } else if ((e->pending == SHARED_PENDING_UNLINK) && !e->in_gitshared &&
                       str_eq(&repo.branch, str_cstr(&e->pending_branch))) {
                printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
                puts(msg(MSG_STATUS_UNLINKING));
            } else if ((st == STATE_UNLINKED) && (s_porc == 0)) {
                print_unlinked(&repo, e, &origin);
            } else {
                /* niente da spiegare */
            }
            /* Tornato apposta a una versione precedente (D-160). */
            if ((e->base_pin[0] != '\0') &&
                ((st == STATE_TO_APPLY) || (st == STATE_DIVERGED))) {
                print_pinned(e, &batch);
            }
            /* Base nuova in .gitshared, non committata (B-59). */
            print_uncommitted_base(&repo, e, &batch, st);
            /* Sospeso perche' nessun suo branch esiste piu' (B-21). */
            if (suspended && shared_branches_gone(&names, e, &list)) {
                if (s_porc != 0) {
                    cmd_porc(s_eol, "branches-gone", e->id, NULL);
                } else {
                    printf("    %-6s ", msg(MSG_STATUS_FIELD_NOTE));
                    printf(msg(MSG_STATUS_BRANCHES_GONE), str_cstr(&list),
                           e->in_gitshared ? str_cstr(&e->path) : e->id);
                    putchar('\n');
                }
            }
            /* Avvisi rimasti: versione non arrivata (fetch fallito) o da
             * unire. Durante un'unione lo dice gia' lo stato. */
            if (received) {
                print_notes(e, &rv.missing, MSG_STATUS_ANNOUNCED, "announced");
                print_notes(e, &rv.strangers, MSG_STATUS_STRANGER, "stranger");
                if (st != STATE_MERGING) {
                    print_notes(e, &rv.to_merge, MSG_STATUS_TO_MERGE, "to-merge");
                }
            }
            if (e->in_config && e->valid) {
                print_mutex(&repo, e, str_cstr(&mdir));
            }
            /* Peer: per i file collegati e non in attesa di set o link. */
            if (with_peers && e->in_config && (e->pending != SHARED_PENDING_SET) &&
                (e->pending != SHARED_PENDING_LINK)) {
                print_peers(e, &batch);
            }
            shown++;
        } else {
            /* attesa appena scartata: niente da mostrare */
        }
    }
    if ((shown == 0U) && (s_porc == 0)) {
        puts(msg(MSG_STATUS_NONE));
    }

exit:
    if (batch_open != 0) {
        git_batch_close(&batch);
    }
    if (urls != NULL) {
        for (i = 0U; i < repo.n; i++) {
            str_free(&urls[i]);
            heirvisit_free(&visits[i]);
        }
    }
    free(back);
    free(visits);
    free(urls);
    free(fetched);
    free(sel);
    repo_close(&repo);
    branchnames_free(&names);
    origin_free(&origin);
    received_free(&rv);
    str_free(&alt_path);
    str_free(&chain);
    str_free(&elsewhere);
    str_free(&list);
    str_free(&mdir);
    return rc;
}

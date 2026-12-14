/*
 * receive.c - ricevere le versioni dei peer (D-015, D-092, D-099).
 */
#include "receive.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "auth.h"
#include "bounds.h"
#include "chain.h"
#include "fastpeer.h"
#include "heirs.h"
#include "inbox.h"
#include "mem.h"
#include "merge.h"
#include "msg.h"
#include "peers.h"
#include "remote.h"
#include "sha.h"
#include "signers.h"
#include "sys.h"

/* Toglie i cambi di autorita' registrati. */
static void changes_free(Received_t *rv)
{
    size_t k;

    for (k = 0U; k < rv->nchanges; k++) {
        str_free(&rv->changes[k].key);
        str_free(&rv->changes[k].authority);
        str_free(&rv->changes[k].from);
    }
    free(rv->changes);
    rv->changes = NULL;
    rv->nchanges = 0U;
}

void received_free(Received_t *rv)
{
    oidlist_free(&rv->heads);
    str_free(&rv->missing);
    str_free(&rv->strangers);
    str_free(&rv->to_merge);
    str_free(&rv->creator);
    str_free(&rv->authority);
    str_free(&rv->heir_gone);
    str_free(&rv->alien_from);
    str_free(&rv->vector_from);
    str_free(&rv->dup_from);
    str_free(&rv->unsigned_from);
    changes_free(rv);
}

void receive_family_birth(const SharedEntry_t *e, GitBatch_t *b, const Oid_t *t,
                          Oid_t *n)
{
    n->len = 0U;
    if ((e->birth_seen[0] != '\0') &&
        oid_from_hex(n, e->birth_seen, strlen(e->birth_seen))) {
        return;
    }
    n->len = 0U;
    if ((t != NULL) && (t->len > 0U) && chain_has_creator(b, t) &&
        (chain_birth(b, t, n) == GS_OK) && (n->len > 0U)) {
        return;
    }
    n->len = 0U;
    if (shared_birth_is_zero(e->birth) || !oid_from_hex(n, e->birth, strlen(e->birth))) {
        n->len = 0U;
    }
}

static void add_once(Str_t *list, const char *s)
{
    if (!str_zhas(list, s)) {
        str_addz(list, s);
    }
}

/* Oid di un commit presente nella repo: 1 se c'e'. */
static int have_commit(GitBatch_t *b, const Oid_t *oid)
{
    char hex[OID_HEX_SIZE];
    Oid_t got;

    oid_to_hex(oid, hex);
    return git_batch_query(b, hex, &got) == GIT_OBJ_COMMIT;
}

/* Versioni ottenute dal fetch, con la repo da cui vengono. */
typedef struct {
    OidList_t oids;
    Str_t src; /* elenco compatto, stesso ordine */
} Tips_t;

/* ---- Ricezione senza fetch ---------------------------------------------
 *
 * Un peer locale ha le versioni in una cartella che si legge: invece di un
 * git fetch (fetch, upload-pack, pack-objects, unpack-objects, rev-list:
 * 5 processi per file e per peer) la sua ultima versione si legge dai file
 * (peers_tips_read, D-139) e gli oggetti che mancano si copiano qui uno
 * alla volta, letti dal lettore dei contenuti (git_batch_read), che ha le
 * cartelle degli oggetti dei peer come alternate: un processo per comando,
 * qualunque sia il numero di file e di peer. E' il verso opposto di
 * update --peers (fastpeer.h, D-116), con le stesse funzioni.
 *
 * Si copia la storia della versione fino ai commit che la repo ha gia':
 * prima i genitori, poi blob e tree, per ultimo il commit, cosi' un commit
 * presente ha sempre tutto quello che gli serve, anche dopo
 * un'interruzione. Ogni oggetto entra solo se il suo nome e' l'hash del
 * contenuto, come con unpack-objects. Nessuna ref temporanea: la versione
 * e' gia' nota.
 *
 * Tutto quello che non torna (peer che si legge solo con git, cartella
 * degli oggetti altrove, un oggetto che manca o non torna, un commit con
 * piu' di due genitori, un submodule nel tree) lascia quel peer al fetch
 * di prima.
 */

#define COPY_TREE_DEPTH 16U
/* Lunghezza massima dell'elenco delle alternate: sotto il limite di una
 * variabile d'ambiente su Windows (32767 caratteri). */
#define COPY_ALT_MAX 24000U

/* 1 se oid e' il nome dell'oggetto: l'hash di "<tipo> <dimensione>\0" e
 * del contenuto. */
static int obj_named(const char *type, const Str_t *content, const Oid_t *oid)
{
    uint8_t got[GS_OID_RAW_MAX];
    Str_t hdr = STR_INIT;
    Sha_t c;
    int ok = 0;

    if ((oid->len == SHA1_LEN) || (oid->len == SHA256_LEN)) {
        str_addf(&hdr, "%s %lu", type, (unsigned long)content->len);
        sha_init(&c, oid->len);
        sha_update(&c, str_cstr(&hdr), hdr.len + 1U); /* con lo '\0' */
        sha_update(&c, str_cstr(content), content->len);
        sha_final(&c, got);
        ok = (memcmp(got, oid->raw, oid->len) == 0);
    }
    str_free(&hdr);
    return ok;
}

static int mode_is(const char *mode, const char *want)
{
    const size_t n = strlen(want);

    return (strncmp(mode, want, n) == 0) && (mode[n] == ' ');
}

/* 1 se la repo ha l'oggetto, del tipo dato. */
static int have_obj(GitBatch_t *b, const Oid_t *oid, eGitObj_t want)
{
    char hex[OID_HEX_SIZE];
    Oid_t got;

    oid_to_hex(oid, hex);
    return git_batch_query(b, hex, &got) == want;
}

/* Copia un tree che la repo non ha, con quello che contiene. */
static int copy_tree(GitBatch_t *b, const char *gd, const Oid_t *tree, unsigned depth)
{
    Str_t t = STR_INIT;
    Str_t blob = STR_INIT;
    const char *mode;
    const char *name;
    Oid_t oid;
    size_t pos = 0U;
    int r = 0;
    int ok;

    if (have_obj(b, tree, GIT_OBJ_TREE)) {
        return 1;
    }
    ok = (depth < COPY_TREE_DEPTH) && (git_batch_read(b, tree, &t) == GIT_OBJ_TREE) &&
         obj_named("tree", &t, tree);
    while (ok && ((r = fp_tree_next(&t, &pos, tree->len, &mode, &name, &oid)) == 1)) {
        if (mode_is(mode, "40000")) {
            ok = copy_tree(b, gd, &oid, depth + 1U);
        } else if (mode_is(mode, "160000")) {
            ok = 0; /* submodule: il commit non e' un oggetto di questa storia */
        } else if (!have_obj(b, &oid, GIT_OBJ_BLOB)) {
            ok = (git_batch_read(b, &oid, &blob) == GIT_OBJ_BLOB) &&
                 obj_named("blob", &blob, &oid) && fp_obj_write(gd, "blob", &oid, &blob);
        } else {
            /* il blob c'e' gia' */
        }
    }
    ok = ok && (r == 0) && fp_obj_write(gd, "tree", tree, &t);
    str_free(&blob);
    str_free(&t);
    return ok;
}

/* Un commit della storia che si sta copiando. */
typedef struct {
    Oid_t oid;
    Oid_t tree;
    Oid_t par[2];
    unsigned np;
    unsigned next; /* genitori gia' visitati */
    Str_t text;    /* il commit, da scrivere per ultimo */
} CopyNode_t;

/*
 * Copia nella repo la storia di tip che manca. *from_t = 1 se copiando si
 * arriva a T: allora tip discende da T, e non serve chiederlo a git.
 * 1 se alla fine la repo ha tip.
 */
static int copy_history(const Repo_t *r, GitBatch_t *b, const Oid_t *tip,
                        const Oid_t *t, int *from_t)
{
    const char *gd = str_cstr(&r->git_dir);
    CopyNode_t *st = NULL;
    OidList_t done = OIDLIST_INIT;
    CopyNode_t *nd;
    const Oid_t *p;
    size_t n = 0U;
    size_t cap = 0U;
    size_t seen = 1U;
    int push = 1;
    int ok = 1;
    Oid_t cur = *tip;

    *from_t = 0;
    while (ok && ((n > 0U) || (push != 0))) {
        if (push != 0) {
            /* un commit nuovo: si legge, i genitori vengono prima */
            if (n == cap) {
                cap = (cap > 0U) ? (2U * cap) : 8U;
                st = xrealloc(st, cap * sizeof *st);
            }
            nd = &st[n++];
            nd->oid = cur;
            nd->next = 0U;
            str_init(&nd->text);
            ok = (seen++ <= GS_SCAN_MAX) &&
                 (git_batch_read(b, &cur, &nd->text) == GIT_OBJ_COMMIT) &&
                 obj_named("commit", &nd->text, &cur) &&
                 fp_parse_commit(&nd->text, 2U * (size_t)cur.len, &nd->tree, nd->par,
                                 &nd->np);
            push = 0;
            continue;
        }
        nd = &st[n - 1U];
        if (nd->next < nd->np) {
            p = &nd->par[nd->next++];
            if (oid_eq(p, t)) {
                *from_t = 1;
            } else if (!oidlist_has(&done, p) && !have_obj(b, p, GIT_OBJ_COMMIT)) {
                cur = *p;
                push = 1;
            } else {
                /* la repo ce l'ha gia', con la sua storia */
            }
            continue;
        }
        ok = copy_tree(b, gd, &nd->tree, 0U) &&
             fp_obj_write(gd, "commit", &nd->oid, &nd->text);
        oidlist_add(&done, &nd->oid);
        str_free(&nd->text);
        n--;
    }
    while (n > 0U) {
        str_free(&st[--n].text);
    }
    free(st);
    oidlist_free(&done);
    return ok;
}

/*
 * 1 se qui si possono scrivere gli oggetti sciolti: la cartella .git ha la
 * sua cartella objects (non e' un worktree collegato) e git non ne usa
 * un'altra. Il lettore riceve le cartelle degli oggetti dei peer di tutti
 * i file, una volta sola.
 */
static int copy_ready(const Repo_t *r, GitBatch_t *b)
{
    Str_t dirs = STR_INIT;
    Str_t d = STR_INIT;
    const char *p;
    char *env;
    size_t i;
    size_t total = 0U;
    int ok;

    env = sys_getenv("GIT_OBJECT_DIRECTORY");
    ok = (env == NULL) && (r->git_dir.len > 0U) && !git_direct_off();
    free(env);
    if (ok) {
        str_addf(&d, "%s/objects", str_cstr(&r->git_dir));
        ok = sys_is_dir(str_cstr(&d));
    }
    if (ok && (b->alt.len == 0U)) {
        for (i = 0U; i < r->n; i++) {
            for (p = str_znext(&r->v[i].peers, NULL); p != NULL;
                 p = str_znext(&r->v[i].peers, p)) {
                str_reset(&d);
                str_addf(&d, "%s/.git/objects", p);
                if (!str_zhas(&dirs, str_cstr(&d)) &&
                    ((total + d.len + 1U) <= COPY_ALT_MAX) && sys_is_dir(str_cstr(&d))) {
                    str_addz(&dirs, str_cstr(&d));
                    total += d.len + 1U;
                }
            }
        }
        git_batch_alternates(b, &dirs);
    }
    str_free(&d);
    str_free(&dirs);
    return ok;
}

/*
 * Le versioni delle repo dell'elenco: copiate qui senza fetch dove si
 * puo', altrimenti con un fetch in refs/shared-incoming/<id>/<k>. Le
 * versioni ottenute vanno in cand e in tips, le ref temporanee dei fetch in
 * fetched; in desc quelle che si sa gia' che discendono da T.
 */
static void fetch_from(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                       const Str_t *from, const Oid_t *t, OidList_t *cand,
                       Tips_t *tips, Str_t *fetched, OidList_t *desc)
{
    size_t n = str_zcount(from);
    uint8_t *ok = xmalloc((n > 0U) ? n : 1U);
    uint8_t *got = xmalloc((n > 0U) ? n : 1U);
    Oid_t *in = xmalloc(((n > 0U) ? n : 1U) * sizeof *in);
    PeerTally_t tally = { 0U, 0U, 0U };
    Str_t incoming = STR_INIT;
    Str_t rest = STR_INIT; /* repo per cui serve il fetch */
    const char *src;
    size_t k;
    size_t j;
    int from_t;

    /* 1. Senza fetch. */
    memset(got, 0, (n > 0U) ? n : 1U);
    if (copy_ready(r, b)) {
        peers_tips_read(e->id, from, in);
        for (k = 0U; k < n; k++) {
            from_t = 0;
            if ((in[k].len > 0U) && (in[k].len == t->len) &&
                (oid_eq(&in[k], t) || have_commit(b, &in[k]) ||
                 copy_history(r, b, &in[k], t, &from_t))) {
                got[k] = 1U;
                if ((from_t != 0) && !oidlist_has(desc, &in[k])) {
                    oidlist_add(desc, &in[k]);
                }
            }
        }
    }

    /* 2. Il fetch, per le altre. */
    for (k = 0U, src = str_znext(from, NULL); k < n; k++, src = str_znext(from, src)) {
        if (got[k] == 0U) {
            str_addz(&rest, src);
        }
    }
    if (rest.len > 0U) {
        peers_fetch(str_cstr(&e->path), e->id, &rest, ok, &tally);
        for (k = 0U, j = 0U; k < n; k++) {
            if (got[k] != 0U) {
                continue;
            }
            if (ok[j] != 0U) {
                peers_incoming_ref(&incoming, e->id, (unsigned)j);
                str_addz(fetched, str_cstr(&incoming));
                if (git_batch_query(b, str_cstr(&incoming), &in[k]) == GIT_OBJ_COMMIT) {
                    got[k] = 1U;
                }
            }
            j++;
        }
    }

    /* 3. Le candidate, nell'ordine dell'elenco. */
    for (k = 0U, src = str_znext(from, NULL); k < n; k++, src = str_znext(from, src)) {
        if ((got[k] != 0U) && !oid_eq(&in[k], t)) {
            if (!oidlist_has(cand, &in[k])) {
                oidlist_add(cand, &in[k]);
            }
            oidlist_add(&tips->oids, &in[k]);
            str_addz(&tips->src, src);
        }
    }
    str_free(&rest);
    str_free(&incoming);
    free(in);
    free(got);
    free(ok);
}

/*
 * In remoto (D-110): l'ultima versione vista, refs/shared-authority/<id>,
 * va tra le candidate come la versione di un peer, con l'URL su cui e'
 * stata vista come provenienza: se e' da unire, remember ne fa un avviso.
 * Nessuna rete: la ref la aggiornano push, pull e status --remote. E' una
 * versione del file, quindi e' candidata comunque; come confronto con
 * l'autorita' di T (auth_tip) vale solo se e' stata vista su di lei
 * (D-112). *seen = la ref, len = 0 se non c'e'.
 */
static void from_authority(const SharedEntry_t *e, GitBatch_t *b, const Oid_t *t,
                           OidList_t *cand, Tips_t *tips, Received_t *rv,
                           Oid_t *seen)
{
    Str_t ref = STR_INIT;

    remote_seen_ref(&ref, e->id);
    if (git_batch_query(b, str_cstr(&ref), seen) == GIT_OBJ_COMMIT) {
        if ((e->seen_url.len > 0U) &&
            remote_same(str_cstr(&e->seen_url), str_cstr(&rv->authority))) {
            rv->auth_tip = *seen;
        }
        if (!oid_eq(seen, t)) {
            if (!oidlist_has(cand, seen)) {
                oidlist_add(cand, seen);
            }
            oidlist_add(&tips->oids, seen);
            str_addz(&tips->src, (e->seen_url.len > 0U) ? str_cstr(&e->seen_url)
                                                        : str_cstr(&rv->authority));
        }
    } else {
        seen->len = 0U;
    }
    str_free(&ref);
}

/*
 * Una versione da unire arrivata senza avviso (update --scan, o la punta di
 * una repo annunciante piu' nuova della versione annunciata) diventa un
 * avviso della repo stessa: la ricordano i comandi successivi, che non
 * fanno il fetch da tutti.
 */
static void remember(const Repo_t *r, const SharedEntry_t *e,
                     const Inbox_t *in, const Tips_t *tips, const OidList_t *held,
                     const Oid_t *seen, Received_t *rv)
{
    const OidList_t *list[2];
    const Oid_t *v;
    const char *src;
    size_t h;
    size_t k;
    unsigned w;

    list[0] = &rv->heads;
    list[1] = held; /* cambi di autorita' da decidere (D-111) */
    for (w = 0U; w < 2U; w++) {
        for (h = 0U; h < list[w]->n; h++) {
            v = &list[w]->v[h];
            if (oidlist_has(&in->oids, v) || ((w == 1U) && oid_eq(v, seen))) {
                continue; /* ha gia' il suo avviso, o la sua ref */
            }
            for (k = 0U, src = str_znext(&tips->src, NULL); k < tips->oids.n;
                 k++, src = str_znext(&tips->src, src)) {
                if (oid_eq(&tips->oids.v[k], v)) {
                    (void)inbox_add(str_cstr(&r->top), e->id, v, src);
                    if (w == 0U) {
                        add_once(&rv->to_merge, src);
                    }
                    break;
                }
            }
        }
    }
}

/* ---- Cambi di autorita' (D-111, REQ-F-030) ------------------------------ */

int receive_auth_listed(const Str_t *keys, const Auth_t *a)
{
    const char *k;

    for (k = str_znext(keys, NULL); k != NULL; k = str_znext(keys, k)) {
        if (auth_key_matches(a, k)) {
            return 1;
        }
    }
    return 0;
}

int receive_auth_accepted(const SharedEntry_t *e, GitBatch_t *b, const Oid_t *v)
{
    Auth_t a = AUTH_INIT;
    int ok = 0;

    if ((v != NULL) && (e->auth_accepted.len > 0U) && (auth_of(b, v, &a, NULL) == GS_OK)) {
        ok = receive_auth_listed(&e->auth_accepted, &a);
    }
    auth_free(&a);
    return ok;
}

/* Che cosa serve sapere di T per giudicare le versioni ricevute. */
typedef struct {
    const SharedEntry_t *e;
    GitBatch_t *b;
    Oid_t t;
    AuthBlobs_t tb; /* voci di T */
    Auth_t ta;      /* voci di T lette (se valide: t_valid) */
    int t_valid;
    Oid_t seen;     /* refs/shared-authority/<id>; len = 0 se non c'e' */
    Oid_t birth;    /* nascita della famiglia (D-130); len = 0 se nessuna */
    int t_family;   /* 1 se T ha "creator": e' della famiglia */
    Str_t hit;      /* valori di authorityAccepted che valgono per una
                     * versione ricevuta */
    const OidList_t *desc; /* versioni che si sa gia' che discendono da T
                            * (copiate senza fetch arrivando a T) */
    Oid_t unsig;    /* shared.<id>.unsigned, se T non la contiene gia';
                     * len = 0 se nessuna (D-133) */
    int unsig_loaded;
} Decide_t;

/* Esito per una versione ricevuta. */
typedef enum {
    CAND_KEEP = 0, /* candidata */
    CAND_DROP,     /* non candidata: voci non valide */
    CAND_REJECTED, /* non candidata: autorita' rifiutata */
    CAND_HEIRS,    /* non candidata: toglie un erede di T (D-134) */
    CAND_ALIEN,    /* non candidata: un'altra famiglia (D-130) */
    CAND_UNSIGNED, /* non candidata: non firmata da una chiave ammessa
                    * (D-133) */
    CAND_HOLD      /* da decidere: al suo posto *repl (len = 0: nessuna) */
} eCand_t;

static void decide_init(Decide_t *d, const SharedEntry_t *e, GitBatch_t *b,
                        const Oid_t *t, const Oid_t *seen, const OidList_t *desc)
{
    Auth_t empty = AUTH_INIT;

    d->e = e;
    d->b = b;
    d->desc = desc;
    d->t = *t;
    vec_trust(t); /* la punta della catena locale: gia' verificata (D-142) */
    d->ta = empty;
    auth_blobs(b, t, &d->tb);
    /* Voci di T non valide: come senza creatore (D-107). */
    d->t_valid = (auth_read(b, &d->tb, &d->ta) == GS_OK);
    d->seen = *seen;
    str_init(&d->hit);
    /* D-130: la nascita si legge solo se serve, cioe' se arriva qualcosa
     * che non discende da T o che T non contiene (family_ok). */
    d->birth.len = 0U;
    d->t_family = -1;
    d->unsig.len = 0U;
    d->unsig_loaded = 0;
}

/* Per chi non riceve: nessuna discendenza gia' nota. */
static const OidList_t no_desc = OIDLIST_INIT;

/* 1 se la versione c discende da T: senza processi se la copia l'ha gia'
 * visto. */
static int descends(const Decide_t *d, const Oid_t *c)
{
    return oidlist_has(d->desc, c) || chain_is_ancestor(d->b, &d->t, c);
}

/* La nascita e T della famiglia, al primo bisogno. */
static void family_load(Decide_t *d)
{
    if (d->t_family < 0) {
        d->t_family = chain_has_creator(d->b, &d->t);
        receive_family_birth(d->e, d->b, &d->t, &d->birth);
    }
}

/*
 * 1 se la versione c, che T non contiene, e' della famiglia del file
 * (D-130). Discende da T, che e' della famiglia: basta il tratto nuovo.
 * Altrimenti la storia intera. Senza nascita (file solo locale, o T senza
 * "creator" e .gitshared a zero) ogni versione va bene: la prima con
 * "creator" e' la nascita dell'autorita'.
 */
static int family_ok(Decide_t *d, const Oid_t *c)
{
    family_load(d);
    if (d->birth.len == 0U) {
        return 1;
    }
    if ((d->t_family != 0) && descends(d, c)) {
        return chain_family_range(d->b, &d->t, c);
    }
    return chain_family(d->b, c, &d->birth);
}

/*
 * 1 se la versione c contiene la versione non firmata vista sull'autorita'
 * (D-133). Nessun processo se non ce n'e' (il caso di sempre); altrimenti
 * un merge-base per T, una volta, e uno per versione ricevuta.
 */
static int tainted(Decide_t *d, const Oid_t *c)
{
    const SharedEntry_t *e = d->e;

    if (e->unsigned_v[0] == '\0') {
        return 0;
    }
    if (d->unsig_loaded == 0) {
        d->unsig_loaded = 1;
        /* T la contiene: l'utente l'ha accettata, e' storia fidata */
        if (!oid_from_hex(&d->unsig, e->unsigned_v, strlen(e->unsigned_v)) ||
            chain_is_ancestor(d->b, &d->unsig, &d->t)) {
            d->unsig.len = 0U;
        }
    }
    return (d->unsig.len > 0U) &&
           (oid_eq(&d->unsig, c) || chain_is_ancestor(d->b, &d->unsig, c));
}

static void decide_free(Decide_t *d)
{
    auth_free(&d->ta);
    str_free(&d->hit);
}

/* 1 se la versione v ha l'autorita' ref (voci refb, lette in refa). */
static int same_auth(Decide_t *d, const Oid_t *v, const AuthBlobs_t *refb,
                     const Auth_t *refa)
{
    AuthBlobs_t vb;
    Auth_t va = AUTH_INIT;
    int same;

    auth_blobs(d->b, v, &vb);
    if (auth_blobs_eq(&vb, refb)) {
        return 1;
    }
    same = (auth_read(d->b, &vb, &va) == GS_OK) && auth_same(&va, refa);
    auth_free(&va);
    return same;
}

/*
 * L'ultima versione tra base (esclusa) e c che non cambia l'autorita':
 * la prima, in ordine topologico, di rev-list --ancestry-path base..c con
 * l'autorita' di T o, per una versione da unire, della versione comune
 * (D-111, B5). base->len = 0: nessuna versione comune. repl->len = 0 se
 * non c'e'.
 */
static eGsErr_t find_stop(Decide_t *d, const Oid_t *base, const Oid_t *c,
                          const AuthBlobs_t *bb, const Auth_t *ba, Oid_t *repl)
{
    const char *args[] = { "rev-list", "--topo-order", "--ancestry-path", NULL,
                           NULL };
    char hc[OID_HEX_SIZE];
    char hb[OID_HEX_SIZE];
    char max[32];
    Str_t range = STR_INIT;
    Str_t out = STR_INIT;
    const char *line;
    const char *nl;
    Oid_t v;
    eGsErr_t err;

    repl->len = 0U;
    oid_to_hex(c, hc);
    if (base->len > 0U) {
        oid_to_hex(base, hb);
        str_addf(&range, "%s..%s", hb, hc);
    } else {
        /* nessuna versione comune: la storia di c, al piu' GS_SCAN_MAX
         * versioni (B-SA5); oltre, nessuna versione al suo posto */
        (void)snprintf(max, sizeof max, "--max-count=%u", GS_SCAN_MAX);
        args[2] = max;
        args[3] = hc;
    }
    if (base->len > 0U) {
        args[3] = str_cstr(&range);
    }
    err = git_run(args, 0U, &out);
    for (line = str_cstr(&out); (err == GS_OK) && (*line != '\0') && (repl->len == 0U);
         line = (*nl == '\n') ? (nl + 1) : nl) {
        nl = strchr(line, '\n');
        nl = (nl != NULL) ? nl : (line + strlen(line));
        if (!oid_from_hex(&v, line, (size_t)(nl - line)) || oid_eq(&v, c)) {
            continue;
        }
        if ((d->t_valid && same_auth(d, &v, &d->tb, &d->ta)) ||
            ((bb != NULL) && same_auth(d, &v, bb, ba))) {
            *repl = v;
        }
    }
    str_free(&out);
    str_free(&range);
    return err;
}

/*
 * Eredi solo in crescita (D-134, S-02): 1 se c, che discende da T e ha la
 * stessa autorita', toglie o sostituisce un erede di T; il primo in gone.
 * Nessun comando lo fa: gli eredi escono solo con il loro sovrano, in una
 * versione che cambia l'autorita'. Una versione che diverge si unisce, e
 * l'unione delle liste (heirs_union) non toglie nessuno. Un processo
 * (merge-base) solo se la voce heirs e' diversa da quella di T.
 */
static int heirs_gone(Decide_t *d, const Oid_t *c, const AuthBlobs_t *cb,
                      const Auth_t *ca, Str_t *gone)
{
    Signers_t st = SIGNERS_INIT;
    Signers_t sc = SIGNERS_INIT;
    Str_t except = STR_INIT;
    size_t k;
    int res;

    if (!d->t_valid || (d->tb.heirs.len == 0U) || oid_eq(&cb->heirs, &d->tb.heirs) ||
        !descends(d, c)) {
        return 0;
    }
    /* D-133: in un file firmato un erede esce insieme alla sua chiave (la
     * ratifica negata, signers remove); la firma di quella versione la
     * verifica chi l'ha scaricata. */
    if ((d->tb.signers.len > 0U) && (cb->signers.len > 0U) &&
        !oid_eq(&d->tb.signers, &cb->signers) &&
        (signers_read(d->b, &d->tb.signers, &st) == GS_OK) &&
        (signers_read(d->b, &cb->signers, &sc) == GS_OK)) {
        for (k = 0U; k < st.n; k++) {
            if ((st.v[k].url.len > 0U) && !signers_has_url(&sc, str_cstr(&st.v[k].url))) {
                str_addz(&except, str_cstr(&st.v[k].url));
            }
        }
    }
    res = heirs_removed_except(d->b, &d->tb.heirs, &d->ta, &cb->heirs, ca, &except, gone);
    str_free(&except);
    signers_free(&sc);
    signers_free(&st);
    return res;
}

/*
 * Giudica la versione ricevuta c (REQ-F-030). Conta l'autorita' che
 * porterebbe a T: la sua se discende da T; se diverge, quella
 * dell'unione a 3 vie, che resta di T se c ha quella della versione
 * comune. In ca le voci di c, in *with_creator se cambia il creatore.
 */
static eCand_t judge(Decide_t *d, const Oid_t *c, Auth_t *ca, int *with_creator,
                     Oid_t *repl, Str_t *gone, int *accepted)
{
    const SharedEntry_t *e = d->e;
    AuthBlobs_t cb;
    AuthBlobs_t bb;
    Auth_t ba = AUTH_INIT;
    Oid_t mb;
    const char *k;
    int anc;
    int base_ok = 0;
    eCand_t res = CAND_KEEP;

    *with_creator = 0;
    *accepted = 0; /* 1: un cambio di autorita' che l'utente ha accettato */
    repl->len = 0U;
    mb.len = 0U;
    auth_blobs(d->b, c, &cb);
    if (auth_blobs_eq(&cb, &d->tb)) {
        /* il caso comune: nessun processo, salvo eredi diversi */
        return heirs_gone(d, c, &cb, &d->ta, gone) ? CAND_HEIRS : CAND_KEEP;
    }
    if (auth_read(d->b, &cb, ca) != GS_OK) {
        return CAND_DROP; /* voci non valide: non candidata (D-107) */
    }
    /* Il primo creatore non si sceglie: e' la nascita dell'autorita'. */
    if (!d->t_valid || (d->ta.creator.len == 0U)) {
        return CAND_KEEP;
    }
    if (auth_same(&d->ta, ca)) {
        return heirs_gone(d, c, &cb, ca, gone) ? CAND_HEIRS : CAND_KEEP;
    }
    anc = descends(d, c);
    if (!anc) {
        if (merge_base(&d->t, c, &mb) != GS_OK) {
            mb.len = 0U;
        }
        auth_blobs(d->b, (mb.len > 0U) ? &mb : NULL, &bb);
        base_ok = (auth_read(d->b, &bb, &ba) == GS_OK);
        if (base_ok && auth_same(&ba, ca)) {
            goto exit; /* rimasta all'autorita' comune: resta quella di T */
        }
    }
    *with_creator = !auth_creator_same(&d->ta, ca);
    if (*with_creator != 0) {
        /* D-130: un altro creatore ha un'altra nascita, quindi e' un altro
         * file con lo stesso UUID (anche la gara del primo push tra due
         * peer locali): non si unisce mai. */
        res = CAND_ALIEN;
        goto exit;
    }
    if (receive_auth_listed(&e->auth_rejected, ca)) {
        res = CAND_REJECTED;
    } else if (receive_auth_listed(&e->auth_accepted, ca)) {
        *accepted = 1;
        for (k = str_znext(&e->auth_accepted, NULL); k != NULL;
             k = str_znext(&e->auth_accepted, k)) {
            if (auth_key_matches(ca, k) && !str_zhas(&d->hit, k)) {
                str_addz(&d->hit, k);
            }
        }
    } else {
        res = CAND_HOLD;
        if (find_stop(d, anc ? &d->t : &mb, c, (!anc && base_ok) ? &bb : NULL, &ba,
                      repl) != GS_OK) {
            repl->len = 0U;
        }
    }

exit:
    auth_free(&ba);
    return res;
}

/* Registra un cambio da decidere: uno per autorita'. */
static void change_add(Received_t *rv, const Auth_t *ca, int with_creator,
                       const Oid_t *v, const char *from, int by_authority,
                       int rejected, int unsig)
{
    AuthChange_t *c;
    Str_t key = STR_INIT;
    size_t k;

    auth_key(ca, with_creator, &key);
    for (k = 0U; k < rv->nchanges; k++) {
        if (str_eq(&rv->changes[k].key, str_cstr(&key))) {
            str_free(&key);
            return;
        }
    }
    rv->changes = xrealloc(rv->changes, (rv->nchanges + 1U) * sizeof *rv->changes);
    c = &rv->changes[rv->nchanges++];
    c->key = key;
    str_init(&c->authority);
    str_add(&c->authority, auth_authority(ca));
    str_init(&c->from);
    str_add(&c->from, from);
    c->version = *v;
    c->creator = (with_creator != 0) ? 1U : 0U;
    c->by_authority = (by_authority != 0) ? 1U : 0U;
    c->rejected = (rejected != 0) ? 1U : 0U;
    c->unsig = (unsig != 0) ? 1U : 0U;
}

size_t receive_pending_changes(const Received_t *rv)
{
    size_t k;
    size_t n = 0U;

    for (k = 0U; k < rv->nchanges; k++) {
        if (rv->changes[k].rejected == 0U) {
            n++;
        }
    }
    return n;
}

/* Da dove viene la versione v: la repo del fetch o dell'avviso. */
static const char *source_of(const Oid_t *v, const Tips_t *tips, const Inbox_t *in)
{
    const char *src;
    size_t k;

    for (k = 0U, src = str_znext(&tips->src, NULL); k < tips->oids.n;
         k++, src = str_znext(&tips->src, src)) {
        if (oid_eq(&tips->oids.v[k], v)) {
            return src;
        }
    }
    for (k = 0U, src = str_znext(&in->from, NULL); k < in->oids.n;
         k++, src = str_znext(&in->from, src)) {
        if (oid_eq(&in->oids.v[k], v)) {
            return src;
        }
    }
    return "";
}

/* La prima versione di un'altra famiglia, per status (D-130). */
static void alien_note(Received_t *rv, const Oid_t *v, const char *from)
{
    if (rv->alien_v.len == 0U) {
        rv->alien_v = *v;
        str_reset(&rv->alien_from);
        str_add(&rv->alien_from, from);
    }
}

/* La prima versione con un vettore che non vale, o la prima che ripete una
 * coordinata, per status (D-142). */
static void vector_note(Received_t *rv, const Oid_t *v, const char *from,
                        eVecCheck_t why, const VecAxis_t *dup)
{
    if ((why == VEC_CHECK_DUP) && (rv->dup_v.len == 0U)) {
        rv->dup_v = *v;
        str_reset(&rv->dup_from);
        str_add(&rv->dup_from, from);
        rv->dup_axis = dup->axis;
        rv->dup_n = dup->n;
    } else if ((why != VEC_CHECK_DUP) && (rv->vector_v.len == 0U)) {
        rv->vector_v = *v;
        str_reset(&rv->vector_from);
        str_add(&rv->vector_from, from);
    } else {
        /* la prima basta */
    }
}

/*
 * Toglie dalle candidate le versioni che cambiano l'autorita' senza una
 * decisione (held, con la versione dove fermarsi al loro posto) e quelle
 * rifiutate o non valide (dropped).
 */
static void decide_filter(Decide_t *d, OidList_t *cand, const Tips_t *tips,
                          const Inbox_t *in, OidList_t *held, OidList_t *dropped,
                          Received_t *rv)
{
    OidList_t keep = OIDLIST_INIT;
    Auth_t ca = AUTH_INIT;
    Str_t gone = STR_INIT;
    Oid_t repl;
    size_t k;
    int accepted;
    int with_creator;
    int unsig;
    eCand_t res;
    eVecCheck_t why;
    VecAxis_t dup;

    for (k = 0U; k < cand->n; k++) {
        /* D-142: prima di ogni altra domanda il vettore della versione, e
         * di quelle nuove che porta con se', si verifica sui genitori. Da
         * qui le domande sulla storia si leggono dai vettori. */
        why = oid_eq(&cand->v[k], &d->t)
                  ? VEC_CHECK_OK
                  : vec_check(d->b, &d->t, &cand->v[k], 0, &dup);
        if (why != VEC_CHECK_OK) {
            oidlist_add(dropped, &cand->v[k]);
            vector_note(rv, &cand->v[k], source_of(&cand->v[k], tips, in), why, &dup);
            continue;
        }
        res = judge(d, &cand->v[k], &ca, &with_creator, &repl, &gone, &accepted);
        /* D-133: una versione non firmata da una chiave ammessa non e'
         * candidata, salvo un cambio di autorita' che l'utente ha accettato
         * (judge l'ha appena contato) o deve ancora decidere. */
        unsig = tainted(d, &cand->v[k]);
        if ((unsig != 0) && (res == CAND_KEEP) && (accepted == 0)) {
            res = CAND_UNSIGNED;
        }
        if ((unsig != 0) && (res == CAND_HOLD) && (repl.len > 0U) && tainted(d, &repl)) {
            repl.len = 0U; /* nemmeno la versione dove fermarsi vale */
        }
        if (res == CAND_KEEP) {
            if (!oidlist_has(&keep, &cand->v[k])) {
                oidlist_add(&keep, &cand->v[k]);
            }
        } else if (res == CAND_DROP) {
            oidlist_add(dropped, &cand->v[k]);
        } else if (res == CAND_ALIEN) {
            oidlist_add(dropped, &cand->v[k]);
            alien_note(rv, &cand->v[k], source_of(&cand->v[k], tips, in));
        } else if (res == CAND_UNSIGNED) {
            /* al suo posto l'ultima versione valida sotto di lei, se chi
             * ha verificato ne ha trovata una nuova: si giudica come le
             * altre, in coda */
            if (oid_from_hex(&repl, d->e->unsigned_good, strlen(d->e->unsigned_good)) &&
                !oid_eq(&repl, &d->t) && !oidlist_has(cand, &repl)) {
                oidlist_add(cand, &repl);
            }
            oidlist_add(dropped, &cand->v[k]);
            if (rv->unsigned_v.len == 0U) { /* la prima basta, per status */
                rv->unsigned_v = cand->v[k];
                str_reset(&rv->unsigned_from);
                str_add(&rv->unsigned_from, source_of(&cand->v[k], tips, in));
            }
        } else if (res == CAND_HEIRS) {
            oidlist_add(dropped, &cand->v[k]);
            if (rv->heir_gone.len == 0U) { /* la prima basta, per status */
                str_add(&rv->heir_gone, str_cstr(&gone));
                rv->heir_gone_v = cand->v[k];
            }
        } else if (res == CAND_REJECTED) {
            oidlist_add(dropped, &cand->v[k]);
            change_add(rv, &ca, with_creator, &cand->v[k],
                       source_of(&cand->v[k], tips, in),
                       (d->seen.len > 0U) && oid_eq(&cand->v[k], &d->seen), 1, unsig);
        } else {
            oidlist_add(held, &cand->v[k]);
            change_add(rv, &ca, with_creator, &cand->v[k],
                       source_of(&cand->v[k], tips, in),
                       (d->seen.len > 0U) && oid_eq(&cand->v[k], &d->seen), 0, unsig);
            if ((repl.len > 0U) && !oid_eq(&repl, &d->t) && !oidlist_has(&keep, &repl)) {
                oidlist_add(&keep, &repl);
            }
        }
    }
    cand->n = 0U;
    for (k = 0U; k < keep.n; k++) {
        oidlist_add(cand, &keep.v[k]);
    }
    auth_free(&ca);
    str_free(&gone);
    oidlist_free(&keep);
}

/* Versioni per comando di independent(): con oid di 64 cifre sono meno di
 * 17000 caratteri, sotto i 32767 della riga di comando di Windows. */
#define INDEP_CHUNK 256U

/*
 * merge-base --independent T C1 C2 ...: in out, una per riga, le versioni
 * che nessuna altra contiene. La riga di comando ha un limite (su Windows
 * 32767 caratteri, meno di 800 oid: un peer rimasto indietro di tante
 * versioni non riceveva piu'), quindi al piu' INDEP_CHUNK versioni per
 * comando: le rimaste di un comando entrano nel successivo con le
 * candidate che seguono. Il risultato e' quello di un comando solo: una
 * versione contenuta in un'altra e' contenuta anche in una delle rimaste.
 * Fino a INDEP_CHUNK - 1 candidate e' un comando, come prima.
 * GS_ERR_GIT anche se le rimaste da sole riempiono un comando: tante
 * versioni da unire insieme non si confrontano.
 */
static eGsErr_t independent(const Oid_t *t, const OidList_t *cand, Str_t *out)
{
    const char *args[INDEP_CHUNK + 3U];
    OidList_t keep = OIDLIST_INIT; /* le rimaste fin qui */
    Str_t argbuf = STR_INIT;       /* oid esadecimali degli argomenti */
    Str_t res = STR_INIT;
    const char *h;
    const char *nl;
    char hex[OID_HEX_SIZE];
    Oid_t in;
    size_t next = 0U;
    size_t na;
    size_t k;
    eGsErr_t err = GS_OK;

    oidlist_add(&keep, t);
    while ((err == GS_OK) && (next < cand->n)) {
        if (keep.n >= INDEP_CHUNK) {
            err = GS_ERR_GIT;
            break;
        }
        str_reset(&argbuf);
        for (k = 0U; k < keep.n; k++) {
            oid_to_hex(&keep.v[k], hex);
            str_addz(&argbuf, hex);
        }
        for (k = keep.n; (k < INDEP_CHUNK) && (next < cand->n); k++) {
            oid_to_hex(&cand->v[next], hex);
            str_addz(&argbuf, hex);
            next++;
        }
        na = 0U;
        args[na++] = "merge-base";
        args[na++] = "--independent";
        for (h = str_znext(&argbuf, NULL); h != NULL; h = str_znext(&argbuf, h)) {
            args[na++] = h;
        }
        args[na] = NULL;
        str_reset(&res);
        err = git_run(args, 0U, &res);
        keep.n = 0U;
        for (h = str_cstr(&res); (err == GS_OK) && (*h != '\0');
             h = (*nl == '\n') ? (nl + 1) : nl) {
            nl = strchr(h, '\n');
            nl = (nl != NULL) ? nl : (h + strlen(h));
            if (oid_from_hex(&in, h, (size_t)(nl - h))) {
                oidlist_add(&keep, &in);
            }
        }
    }
    str_reset(out);
    for (k = 0U; (err == GS_OK) && (k < keep.n); k++) {
        oid_to_hex(&keep.v[k], hex);
        str_addf(out, "%s%s", (k > 0U) ? "\n" : "", hex);
    }
    oidlist_free(&keep);
    str_free(&argbuf);
    str_free(&res);
    return err;
}

/*
 * Tra T e le candidate restano le versioni che nessuna altra contiene
 * (independent). Se T non e' tra queste, una la contiene e T avanza su
 * quella, in fast-forward: non per forza la prima, l'ordine e' quello di
 * arrivo (reportIdea B-47); si chiede a git per ogni rimasta tranne
 * l'ultima, che se nessun'altra la contiene e' lei. Le altre rimaste sono
 * da unire.
 */
static eGsErr_t advance(const SharedEntry_t *e, Decide_t *d, Oid_t *t,
                        const OidList_t *cand, const Tips_t *tips,
                        const Inbox_t *ins, OidList_t *dropped, Received_t *rv)
{
    OidList_t tops = OIDLIST_INIT;
    Str_t out = STR_INIT;
    Str_t ref = STR_INIT;
    const char *h;
    const char *nl;
    char hex[OID_HEX_SIZE];
    Oid_t in;
    size_t k;
    size_t pick;
    eGsErr_t err = GS_OK;
    eVecCheck_t why;
    VecAxis_t dup;

    if ((cand->n == 1U) && oidlist_has(d->desc, &cand->v[0])) {
        /* una sola candidata, che discende da T: resta lei, e git non
         * serve */
        oid_to_hex(&cand->v[0], hex);
        str_add(&out, hex);
    } else {
        err = independent(t, cand, &out);
    }
    if (err != GS_OK) {
        goto exit;
    }
    for (h = str_cstr(&out); *h != '\0'; h = (*nl == '\n') ? (nl + 1) : nl) {
        nl = strchr(h, '\n');
        nl = (nl != NULL) ? nl : (h + strlen(h));
        /* D-130: solo le versioni davvero nuove (che nessun'altra contiene)
         * si controllano; T e' della famiglia per ipotesi. */
        if (!oid_from_hex(&in, h, (size_t)(nl - h))) {
            in.len = 0U; /* riga non valida */
        } else if (!oid_eq(&in, t) &&
                   ((why = vec_check(d->b, t, &in, 1, &dup)) != VEC_CHECK_OK)) {
            /* D-142: qui la versione e' nuova di sicuro (nessun'altra la
             * contiene): se la sua coordinata e' gia' in T, e' di un'altra
             * versione, e non entra */
            oidlist_add(dropped, &in);
            vector_note(rv, &in, source_of(&in, tips, ins), why, &dup);
        } else if (oid_eq(&in, t) || family_ok(d, &in)) {
            oidlist_add(&tops, &in);
        } else if (in.len > 0U) {
            oidlist_add(dropped, &in);
            alien_note(rv, &in, source_of(&in, tips, ins));
        } else {
            /* riga non valida */
        }
    }
    if ((tops.n > 0U) && !oidlist_has(&tops, t)) {
        pick = tops.n;
        for (k = 0U; (k < tops.n) && (pick == tops.n); k++) {
            if (((k + 1U) == tops.n) || chain_is_ancestor(d->b, t, &tops.v[k])) {
                pick = k;
            }
        }
        chain_ref(&ref, e->id);
        err = git_batch_update_ref(d->b, str_cstr(&ref), &tops.v[pick], t,
                                   "git shared: receive");
        if (err != GS_OK) {
            goto exit;
        }
        rv->advanced = 1;
        *t = tops.v[pick];
    }
    for (k = 0U; k < tops.n; k++) {
        if (!oid_eq(&tops.v[k], t)) {
            oidlist_add(&rv->heads, &tops.v[k]);
        }
    }

exit:
    oidlist_free(&tops);
    str_free(&ref);
    str_free(&out);
    return err;
}

/*
 * Pulizia delle decisioni (D-111): authorityAccepted vale una volta, e si
 * toglie quando T ha quell'autorita' o nessuna versione ricevuta ce l'ha
 * piu'; authorityRejected si toglie quando T arriva comunque a
 * quell'autorita'. ta: le voci di T adesso (valid = 0: non lette).
 */
static void decide_cleanup(const Decide_t *d, const Auth_t *ta, int valid)
{
    const SharedEntry_t *e = d->e;
    const char *k;

    for (k = str_znext(&e->auth_accepted, NULL); k != NULL;
         k = str_znext(&e->auth_accepted, k)) {
        if ((valid && auth_key_matches(ta, k)) || !str_zhas(&d->hit, k)) {
            (void)repo_auth_drop(e->id, 1, k);
        }
    }
    for (k = str_znext(&e->auth_rejected, NULL); (k != NULL) && valid;
         k = str_znext(&e->auth_rejected, k)) {
        if (auth_key_matches(ta, k)) {
            (void)repo_auth_drop(e->id, 0, k);
        }
    }
}

/* Creatore, autorita' e ultima versione vista di T in rv. */
static void set_authority(const SharedEntry_t *e, GitBatch_t *b, const Oid_t *t,
                          const Oid_t *seen, Received_t *rv)
{
    Auth_t a = AUTH_INIT;

    str_reset(&rv->creator);
    str_reset(&rv->authority);
    rv->sovereign = 0;
    rv->auth_tip.len = 0U;
    if ((auth_of(b, t, &a, NULL) == GS_OK) && (a.creator.len > 0U)) {
        str_add(&rv->creator, str_cstr(&a.creator));
        str_add(&rv->authority, auth_authority(&a));
        rv->sovereign = (a.n > 0U) && !remote_same(auth_authority(&a), str_cstr(&a.creator));
        if ((seen->len > 0U) && (e->seen_url.len > 0U) &&
            remote_same(str_cstr(&e->seen_url), str_cstr(&rv->authority))) {
            rv->auth_tip = *seen;
        }
    }
    auth_free(&a);
}

/* 1 se la catena si puo' ricostruire dalla versione v (S-11): la sua
 * autorita' e' quella su cui la ref e' stata vista (senza seen_url, il
 * creatore), oppure un'autorita' accettata. */
static int restore_ok(const SharedEntry_t *e, GitBatch_t *b, const Oid_t *v)
{
    Auth_t a = AUTH_INIT;
    int ok = 0;

    if ((auth_of(b, v, &a, NULL) == GS_OK) && (a.creator.len > 0U)) {
        ok = remote_same_strict(auth_authority(&a), (e->seen_url.len > 0U)
                                                        ? str_cstr(&e->seen_url)
                                                        : str_cstr(&a.creator)) ||
             receive_auth_listed(&e->auth_accepted, &a);
    }
    auth_free(&a);
    return ok;
}

/*
 * S-11: refs/shared-authority/<id> si aggiorna a ogni fetch
 * dall'autorita', quindi puo' essere una versione che cambia l'autorita' e
 * aspetta una decisione (un passaggio di consegne, o un dirottamento).
 * Ricostruita cosi', T la prenderebbe senza accettazione. Si prende la
 * prima versione della sua storia, in ordine topologico, che va bene
 * (restore_ok): la stessa regola di judge, "T fino all'ultima versione con
 * l'autorita' di prima". 1 e la versione in *pick se c'e'.
 */
static int restore_pick(const SharedEntry_t *e, GitBatch_t *b, const Oid_t *tip,
                        Oid_t *pick)
{
    const char *args[] = { "rev-list", "--topo-order", NULL, NULL, NULL };
    char hex[OID_HEX_SIZE];
    char max[32];
    Str_t out = STR_INIT;
    const char *line;
    const char *nl;
    Oid_t v;
    int found = 0;

    if (restore_ok(e, b, tip)) {
        *pick = *tip;
        return 1;
    }
    oid_to_hex(tip, hex);
    (void)snprintf(max, sizeof max, "--max-count=%u", GS_SCAN_MAX);
    args[2] = max;
    args[3] = hex;
    if (git_run(args, 0U, &out) != GS_OK) {
        str_reset(&out);
    }
    for (line = str_cstr(&out); (*line != '\0') && (found == 0);
         line = (*nl == '\n') ? (nl + 1) : nl) {
        nl = strchr(line, '\n');
        nl = (nl != NULL) ? nl : (line + strlen(line));
        if (oid_from_hex(&v, line, (size_t)(nl - line)) && !oid_eq(&v, tip) &&
            restore_ok(e, b, &v)) {
            *pick = v;
            found = 1;
        }
    }
    str_free(&out);
    return found;
}

eGsErr_t receive_restore_chain(const SharedEntry_t *e, GitBatch_t *b, Oid_t *t)
{
    PeerTally_t tally = { 0U, 0U, 0U };
    size_t n = str_zcount(&e->peers);
    uint8_t *ok = xmalloc((n > 0U) ? n : 1U);
    const char *rp[] = { "rev-parse", "--verify", "-q", NULL, NULL };
    const char *p;
    Str_t ref = STR_INIT;
    Str_t src = STR_INIT;
    Str_t del = STR_INIT;
    Str_t out = STR_INIT;
    Oid_t tip;
    Oid_t seen;
    size_t k;
    int found = 0;
    eGsErr_t err = GS_ERR_GIT;

    /* 1. L'ultima versione vista in remoto: nessuna rete. Il suo tree dice
     * anche il creatore, quindi il prossimo pull sa dove andare. */
    remote_seen_ref(&ref, e->id);
    if ((git_batch_query(b, str_cstr(&ref), &seen) == GIT_OBJ_COMMIT) &&
        restore_pick(e, b, &seen, &tip)) {
        found = 1;
        if (e->seen_url.len > 0U) {
            str_add(&src, str_cstr(&e->seen_url));
        } else if ((remote_creator_url(b, &tip, &src) != GS_OK) ||
                   (src.len == 0U)) {
            str_reset(&src);
            str_add(&src, str_cstr(&ref));
        } else {
            /* URL del creatore */
        }
    }
    /* 2. I peer locali: il primo che ha la catena. */
    if ((found == 0) && (n > 0U)) {
        peers_fetch(str_cstr(&e->path), e->id, &e->peers, ok, &tally);
        for (k = 0U, p = str_znext(&e->peers, NULL); k < n;
             k++, p = str_znext(&e->peers, p)) {
            if (ok[k] == 0U) {
                continue;
            }
            peers_incoming_ref(&ref, e->id, (unsigned)k);
            str_addz(&del, str_cstr(&ref));
            rp[3] = str_cstr(&ref);
            if ((found == 0) && (git_run(rp, PROC_STDERR_NULL, &out) == GS_OK) &&
                oid_from_hex(&tip, out.buf, out.len)) {
                found = 1;
                str_add(&src, p);
            }
        }
    }
    if ((found != 0) && (vec_check(b, NULL, &tip, 0, NULL) != VEC_CHECK_OK)) {
        msg_error(MSG_ERR_BAD_VECTOR, str_cstr(&src), e->id); /* D-142 */
        found = 0;
    }
    if (found != 0) {
        chain_ref(&ref, e->id);
        err = git_update_ref(str_cstr(&ref), &tip, NULL, "git shared: chain restored");
    }
    if (del.len > 0U) {
        (void)git_delete_refs(&del);
    }
    if (err == GS_OK) {
        msg_warning(MSG_WARN_CHAIN_RESTORED, str_cstr(&e->path), str_cstr(&src));
        *t = tip;
        /* Il cat-file aperto ha gia' visto la ref mancare e non la
         * rileggerebbe: si riapre. */
        git_batch_close(b);
        err = git_batch_open(b);
    }
    str_free(&out);
    str_free(&del);
    str_free(&src);
    str_free(&ref);
    free(ok);
    return err;
}

/*
 * Eredi nuovi visibili (D-134, S-02): T e' avanzata su una versione che
 * aggiunge un erede. Lo dice il comando che l'ha fatta avanzare, una volta:
 * l'iscrizione non chiede niente a nessuno, ma si vede. Un processo solo se
 * la voce heirs e' cambiata.
 */
static void note_new_heir(const SharedEntry_t *e, Decide_t *d, const Oid_t *t)
{
    AuthBlobs_t nb;
    Auth_t na = AUTH_INIT;
    Str_t added = STR_INIT;

    auth_blobs(d->b, t, &nb);
    if ((nb.heirs.len > 0U) && !oid_eq(&nb.heirs, &d->tb.heirs) &&
        (auth_read(d->b, &nb, &na) == GS_OK) &&
        heirs_removed(d->b, &nb.heirs, &na, &d->tb.heirs, d->t_valid ? &d->ta : &na,
                      &added)) {
        msg_warning(MSG_WARN_NEW_HEIR, str_cstr(&e->path), str_cstr(&added));
    }
    str_free(&added);
    auth_free(&na);
}

/* 1 se a un peer manca t: non e' la sua ultima versione e non ne ha
 * l'avviso (U-01). Solo dai file: un peer che si legge solo con git vale
 * come senza. */
static int peer_lacks(const SharedEntry_t *e, const Oid_t *t)
{
    size_t n = str_zcount(&e->peers);
    Oid_t *tips = xmalloc(((n > 0U) ? n : 1U) * sizeof *tips);
    const char *p;
    size_t k;
    int lacks = 0;

    peers_tips_read(e->id, &e->peers, tips);
    for (k = 0U, p = str_znext(&e->peers, NULL); (p != NULL) && (lacks == 0);
         k++, p = str_znext(&e->peers, p)) {
        lacks = !((tips[k].len > 0U) && oid_eq(&tips[k], t)) &&
                !inbox_has(p, e->id, t);
    }
    free(tips);
    return lacks;
}

int receive_to_announce(const SharedEntry_t *e, const Oid_t *t)
{
    const char *args[] = { "config", NULL, NULL, NULL };
    char hex[OID_HEX_SIZE];
    Str_t key = STR_INIT;
    int done = 0;

    if ((e->peers.len > 0U) && peer_lacks(e, t)) {
        oid_to_hex(t, hex);
        str_addf(&key, "shared.%s.toAnnounce", e->id);
        args[1] = str_cstr(&key);
        args[2] = hex;
        done = (git_run(args, 0U, NULL) == GS_OK);
    }
    str_free(&key);
    return done;
}

int receive_is_to_announce(const SharedEntry_t *e, const Oid_t *t)
{
    char hex[OID_HEX_SIZE];

    if ((e->to_announce[0] == '\0') || (e->peers.len == 0U) || (t->len == 0U)) {
        return 0;
    }
    oid_to_hex(t, hex);
    return (strcmp(hex, e->to_announce) == 0) && peer_lacks(e, t);
}

void receive_announced(const SharedEntry_t *e)
{
    const char *args[] = { "config", "--unset-all", NULL, NULL };
    Str_t key = STR_INIT;

    str_addf(&key, "shared.%s.toAnnounce", e->id);
    args[2] = str_cstr(&key);
    (void)git_run(args, PROC_STDERR_NULL, NULL);
    str_free(&key);
}

/* Azzera rv per una nuova ricezione. */
static void received_reset(Received_t *rv)
{
    rv->advanced = 0;
    rv->to_announce = 0;
    rv->heads.n = 0U;
    rv->auth_tip.len = 0U;
    rv->sovereign = 0;
    str_reset(&rv->missing);
    str_reset(&rv->strangers);
    str_reset(&rv->to_merge);
    str_reset(&rv->creator);
    str_reset(&rv->authority);
    str_reset(&rv->heir_gone);
    rv->heir_gone_v.len = 0U;
    rv->alien_v.len = 0U;
    str_reset(&rv->alien_from);
    rv->vector_v.len = 0U;
    str_reset(&rv->vector_from);
    rv->dup_v.len = 0U;
    str_reset(&rv->dup_from);
    rv->dup_axis.len = 0U;
    rv->dup_n = 0UL;
    rv->unsigned_v.len = 0U;
    str_reset(&rv->unsigned_from);
    changes_free(rv);
}

eGsErr_t receive_entry(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                       int all, Received_t *rv)
{
    Inbox_t in = INBOX_INIT;
    Tips_t tips = { OIDLIST_INIT, STR_INIT };
    OidList_t cand = OIDLIST_INIT;
    OidList_t held = OIDLIST_INIT;    /* cambi di autorita' da decidere */
    OidList_t dropped = OIDLIST_INIT; /* autorita' rifiutate, voci non valide */
    Decide_t d;
    Auth_t ta = AUTH_INIT;
    Str_t from = STR_INIT;    /* repo da cui fare il fetch */
    Str_t fetched = STR_INIT; /* ref temporanee da cancellare */
    OidList_t desc = OIDLIST_INIT; /* ricevute che discendono da T */
    Str_t ref = STR_INIT;
    uint8_t *done = NULL;     /* avvisi gia' trattati */
    const char *who;
    Oid_t t;
    Oid_t seen;
    size_t k;
    int fetch_all = all;
    int decided = 0;
    eGsErr_t err = GS_OK;

    received_reset(rv);
    seen.len = 0U;
    chain_ref(&ref, e->id);
    if ((git_batch_query(b, str_cstr(&ref), &t) != GIT_OBJ_COMMIT) &&
        (receive_restore_chain(e, b, &t) != GS_OK)) {
        err = GS_ERR_GIT; /* B-51: nessuno ha la catena */
        goto exit;
    }
    inbox_read(r, e->id, &in);

    /* 0. In remoto, l'ultima versione vista (D-110). Senza la voce
     * "creator" nessun processo. */
    set_authority(e, b, &t, &seen, rv);
    if (rv->creator.len > 0U) {
        from_authority(e, b, &t, &cand, &tips, rv, &seen);
    }
    decide_init(&d, e, b, &t, &seen, &desc);
    decided = 1;
    if ((in.oids.n == 0U) && (all == 0) && (cand.n == 0U)) {
        goto cleanup; /* il caso comune: nessun processo */
    }
    done = xmalloc((in.oids.n > 0U) ? in.oids.n : 1U);
    memset(done, 0, (in.oids.n > 0U) ? in.oids.n : 1U);

    /* 1. Che cosa c'e' gia' e da dove manca il resto. */
    for (k = 0U, who = str_znext(&in.from, NULL); k < in.oids.n;
         k++, who = str_znext(&in.from, who)) {
        if (oid_eq(&in.oids.v[k], &t)) {
            inbox_drop(r, e->id, &in.oids.v[k]);
            done[k] = 1U;
        } else if (have_commit(b, &in.oids.v[k])) {
            if (!oidlist_has(&cand, &in.oids.v[k])) {
                oidlist_add(&cand, &in.oids.v[k]);
            }
        } else if (str_zhas(&e->peers, who)) {
            add_once(&from, who);
        } else if ((rv->authority.len > 0U) && str_eq(&rv->authority, who)) {
            /* versione dell'autorita' che qui manca: la porta pull */
        } else {
            fetch_all = 1; /* repo sconosciuta: da tutti i peer */
        }
    }

    /* 2. Fetch: un processo per repo, non per avviso. */
    if ((fetch_all != 0) && (e->peers.len > 0U)) {
        str_reset(&from);
        str_addn(&from, e->peers.buf, e->peers.len);
    }
    if (from.len > 0U) {
        fetch_from(r, e, b, &from, &t, &cand, &tips, &fetched, &desc);
        for (k = 0U; k < in.oids.n; k++) {
            if ((done[k] == 0U) && !oidlist_has(&cand, &in.oids.v[k]) &&
                !oid_eq(&in.oids.v[k], &t) && have_commit(b, &in.oids.v[k])) {
                oidlist_add(&cand, &in.oids.v[k]);
            }
        }
    }

    /* 3. Cambi di autorita' (D-111): prima si decide, poi si riceve. */
    decide_filter(&d, &cand, &tips, &in, &held, &dropped, rv);

    /* 4. T avanza; restano le versioni da unire. */
    if (cand.n > 0U) {
        err = advance(e, &d, &t, &cand, &tips, &in, &dropped, rv);
        if (err != GS_OK) {
            goto exit;
        }
    }
    remember(r, e, &in, &tips, &held, &seen, rv);

    /* 5. Avvisi: via quelli che T contiene e quelli rifiutati; restano
     * quelli da unire e da decidere. */
    for (k = 0U, who = str_znext(&in.from, NULL); k < in.oids.n;
         k++, who = str_znext(&in.from, who)) {
        if (done[k] != 0U) {
            /* gia' cancellato */
        } else if (!have_commit(b, &in.oids.v[k])) {
            if (str_zhas(&e->peers, who) ||
                ((rv->authority.len > 0U) && str_eq(&rv->authority, who))) {
                add_once(&rv->missing, who); /* fetch fallito: si riprova */
            } else {
                /* non e' un peer: entrare tra i peer e' una scelta
                 * dell'utente, l'avviso resta e status lo dice */
                add_once(&rv->strangers, who);
            }
        } else if (oidlist_has(&dropped, &in.oids.v[k])) {
            inbox_drop(r, e->id, &in.oids.v[k]); /* mai candidata */
        } else if (oidlist_has(&held, &in.oids.v[k])) {
            /* da decidere: la riga "authority" di status */
        } else if (oidlist_has(&rv->heads, &in.oids.v[k])) {
            add_once(&rv->to_merge, who);
        } else if (oid_eq(&in.oids.v[k], &t) ||
                   ((rv->heads.n == 0U) && (held.n == 0U)) ||
                   chain_is_ancestor(b, &in.oids.v[k], &t)) {
            /* senza versioni da unire ne' da decidere ogni candidata e'
             * in T */
            inbox_drop(r, e->id, &in.oids.v[k]);
        } else {
            add_once(&rv->to_merge, who); /* contenuta in una da unire */
        }
    }

    /* T e' avanzata, forse su una versione arrivata in remoto: creatore e
     * autorita' possono essere nuovi (lo mostra status). */
    if (rv->advanced) {
        set_authority(e, b, &t, &seen, rv);
        note_new_heir(e, &d, &t);
        /* U-01: arrivata dalla rete, o da un peer che non conosce gli
         * altri: a chi manca la porta publish */
        rv->to_announce = receive_to_announce(e, &t);
    }

cleanup:
    if ((e->auth_accepted.len > 0U) || (e->auth_rejected.len > 0U)) {
        decide_cleanup(&d, &ta, auth_of(b, &t, &ta, NULL) == GS_OK);
    }

exit:
    if (fetched.len > 0U) {
        /* Gli oggetti restano nella repo: servono alle unioni; un conflitto
         * li lega a refs/shared-merge/<id>. */
        (void)git_delete_refs(&fetched);
    }
    if (decided != 0) {
        decide_free(&d);
    }
    free(done);
    auth_free(&ta);
    oidlist_free(&desc);
    oidlist_free(&tips.oids);
    str_free(&tips.src);
    oidlist_free(&cand);
    oidlist_free(&held);
    oidlist_free(&dropped);
    inbox_free(&in);
    str_free(&ref);
    str_free(&fetched);
    str_free(&from);
    return err;
}

eGsErr_t receive_pending_auth(const Repo_t *r, const SharedEntry_t *e,
                              GitBatch_t *b, Received_t *rv)
{
    Inbox_t in = INBOX_INIT;
    Tips_t tips = { OIDLIST_INIT, STR_INIT };
    OidList_t cand = OIDLIST_INIT;
    OidList_t held = OIDLIST_INIT;
    OidList_t dropped = OIDLIST_INIT;
    Decide_t d;
    Str_t ref = STR_INIT;
    Oid_t t;
    Oid_t seen;
    size_t k;
    eGsErr_t err = GS_OK;

    received_reset(rv);
    seen.len = 0U;
    chain_ref(&ref, e->id);
    if (git_batch_query(b, str_cstr(&ref), &t) != GIT_OBJ_COMMIT) {
        err = GS_ERR_GIT;
        goto exit;
    }
    set_authority(e, b, &t, &seen, rv);
    if (rv->creator.len == 0U) {
        goto exit; /* senza creatore nessun cambio da decidere */
    }
    from_authority(e, b, &t, &cand, &tips, rv, &seen);
    inbox_read(r, e->id, &in);
    for (k = 0U; k < in.oids.n; k++) {
        if (!oid_eq(&in.oids.v[k], &t) && have_commit(b, &in.oids.v[k]) &&
            !oidlist_has(&cand, &in.oids.v[k])) {
            oidlist_add(&cand, &in.oids.v[k]);
        }
    }
    decide_init(&d, e, b, &t, &seen, &no_desc);
    decide_filter(&d, &cand, &tips, &in, &held, &dropped, rv);
    decide_free(&d);

exit:
    oidlist_free(&tips.oids);
    str_free(&tips.src);
    oidlist_free(&cand);
    oidlist_free(&held);
    oidlist_free(&dropped);
    inbox_free(&in);
    str_free(&ref);
    return err;
}

/* 1 se v e' la versione di un cambio di autorita' (da decidere o
 * rifiutato): la riga "auth-change" di status, non un avviso. */
static int is_auth_change(const Received_t *rv, const Oid_t *v)
{
    size_t i;
    int found = 0;

    for (i = 0U; (i < rv->nchanges) && (found == 0); i++) {
        found = oid_eq(&rv->changes[i].version, v);
    }
    return found;
}

eGsErr_t receive_peek(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                      Received_t *rv)
{
    Inbox_t in = INBOX_INIT;
    Str_t ref = STR_INIT;
    const char *who;
    Oid_t t;
    size_t k;
    int have;
    eGsErr_t err;

    /* Autorita' e cambi da decidere, senza scrivere nulla (come gli
     * hook). Senza catena GS_ERR_GIT: niente ricostruzione (B-51). */
    err = receive_pending_auth(r, e, b, rv);
    if (err != GS_OK) {
        goto exit;
    }
    chain_ref(&ref, e->id);
    if (git_batch_query(b, str_cstr(&ref), &t) != GIT_OBJ_COMMIT) {
        err = GS_ERR_GIT;
        goto exit;
    }
    inbox_read(r, e->id, &in);
    for (k = 0U, who = str_znext(&in.from, NULL); k < in.oids.n;
         k++, who = str_znext(&in.from, who)) {
        have = have_commit(b, &in.oids.v[k]);
        if (oid_eq(&in.oids.v[k], &t) || is_auth_change(rv, &in.oids.v[k])) {
            /* T stessa (l'avviso si cancellerebbe), o la riga auth-change */
        } else if (have && chain_is_ancestor(b, &t, &in.oids.v[k])) {
            add_once(&rv->missing, who); /* la ricezione farebbe avanzare T */
        } else if (have && chain_is_ancestor(b, &in.oids.v[k], &t)) {
            /* gia' contenuta in T */
        } else if (have) {
            add_once(&rv->to_merge, who);
        } else if (str_zhas(&e->peers, who) ||
                   ((rv->authority.len > 0U) && str_eq(&rv->authority, who))) {
            add_once(&rv->missing, who);
        } else {
            add_once(&rv->strangers, who);
        }
    }

exit:
    inbox_free(&in);
    str_free(&ref);
    return err;
}

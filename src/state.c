/*
 * state.c - derivazione dello stato e della base.
 *
 * La base B e' la versione da cui deriva il contenuto committato (D-137).
 * E' scritta nel campo base di .gitshared da link, update, pull e update
 * --peers, quindi ogni commit porta la sua; non si indovina piu' dalla
 * storia (D-065 superata: B-58, B-56, B-41, A-33). Dalla base scritta Br
 * (quella di HEAD; zero = la prima versione, "none" = nessuna):
 *   1. Br deve essere una versione della catena, se no il file e'
 *      incoerente;
 *   2. B avanza sulle versioni che discendono da B con il suo stesso
 *      contenuto (push, crown, eredi: cambiano solo l'autorita');
 *   3. B avanza sulle versioni proprie: discendono da B e la loro riga
 *      "From: <c>" (publish, e un'unione uguale a HEAD) dice un commit c antenato di HEAD;
 *   4. B avanza sulla versione che discende da B ed e' uguale al file;
 *   dopo la 3 e la 4 si ripete la 2.
 * Poi: file = B -> da applicare; file != B, B = T -> da pubblicare;
 * altrimenti divergente con base B.
 */
#include "state.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chain.h"
#include "mem.h"
#include "merge.h"
#include "msg.h"
#include "proc.h"

int state_is_derived(eState_t st)
{
    return (st == STATE_ALIGNED) || (st == STATE_TO_APPLY) ||
           (st == STATE_TO_PUBLISH) || (st == STATE_DIVERGED) ||
           (st == STATE_TO_COMMIT) || (st == STATE_MERGING);
}

const char *state_name(eState_t st)
{
    static const eMsgId_t names[] = {
        [STATE_ALIGNED] = MSG_STATE_ALIGNED,
        [STATE_TO_APPLY] = MSG_STATE_TO_APPLY,
        [STATE_TO_PUBLISH] = MSG_STATE_TO_PUBLISH,
        [STATE_DIVERGED] = MSG_STATE_DIVERGED,
        [STATE_TO_COMMIT] = MSG_STATE_TO_COMMIT,
        [STATE_MERGING] = MSG_STATE_MERGING,
        [STATE_PENDING] = MSG_STATE_PENDING,
        [STATE_UNLINKED] = MSG_STATE_UNLINKED,
        [STATE_INCONSISTENT] = MSG_STATE_INCONSISTENT,
        [STATE_ABSENT] = MSG_STATE_ABSENT,
    };

    return msg(names[st]);
}

const char *state_keyword(eState_t st)
{
    static const char *const words[] = {
        [STATE_ALIGNED] = "aligned",
        [STATE_TO_APPLY] = "to-apply",
        [STATE_TO_PUBLISH] = "to-publish",
        [STATE_DIVERGED] = "diverged",
        [STATE_TO_COMMIT] = "to-commit",
        [STATE_MERGING] = "merging",
        [STATE_PENDING] = "pending",
        [STATE_UNLINKED] = "unlinked",
        [STATE_INCONSISTENT] = "inconsistent",
        [STATE_ABSENT] = "absent",
    };

    return words[st];
}

/* Nuovo blob di una riga di `git log --raw`:
 * ":<modo> <modo> <oid vecchio> <oid nuovo> <stato>\t<path>". */
static int raw_new_blob(const char *line, Oid_t *oid)
{
    const char *f = line;
    const char *sp;
    unsigned i;
    int ok = (line[0] == ':');

    for (i = 0U; ok && (i < 3U); i++) {
        f = strchr(f, ' ');
        ok = (f != NULL);
        if (ok) {
            f++;
        }
    }
    if (ok) {
        sp = strchr(f, ' ');
        ok = (sp != NULL) && oid_from_hex(oid, f, (size_t)(sp - f));
    }
    return ok;
}

/*
 * Base nella catena (chain->v[0] = T, indici crescenti = piu' vecchie).
 * *found = 0 se nessuna versione compare nella storia del file.
 *
 * Un solo processo git log. Se la versione piu' recente che compare e' T,
 * la base e' T comunque: ci si ferma subito senza leggere il resto.
 *
 * La storia e' quella del path e dei path di prima delle rinomine fatte
 * con git shared mv (old_paths, D-101): nel commit della rinomina il file
 * nasce al path nuovo, e da solo la storia comincerebbe li'. I path sono
 * scritti in .gitshared, non indovinati per somiglianza come fa --follow.
 */
eGsErr_t state_find_base(const Repo_t *r, const char *path,
                         const Str_t *old_paths, const OidList_t *chain,
                         size_t *base, int *found)
{
    /* git log e' porcelain: ogni opzione che la configurazione dell'utente
     * puo' cambiare e' fissata qui (reportIdea B-32, D-094). --root contro
     * log.showRoot=false, --no-follow contro log.follow=true (seguirebbe le
     * rinomine anche con --no-renames), --diff-merges=off contro
     * log.diffMerges, --no-show-signature contro log.showSignature (un gpg
     * per commit). Provato con git 2.34 e 2.43. */
    static const char *const fixed[] = { "--literal-pathspecs", "-C", NULL,
                                         "log", "--format=", "--raw",
                                         "--no-abbrev", "--no-renames",
                                         "--root", "--no-follow",
                                         "--diff-merges=off",
                                         "--no-show-signature", "--" };
    const size_t nfixed = sizeof fixed / sizeof fixed[0];
    size_t nold = (old_paths != NULL) ? str_zcount(old_paths) : 0U;
    const char **args = xmalloc((nfixed + nold + 2U) * sizeof *args);
    const char *op;
    OidList_t occ = OIDLIST_INIT; /* blob-versione nella storia, dal recente */
    Str_t line = STR_INIT;
    Oid_t blob;
    Proc_t p;
    size_t j;
    size_t k;
    size_t seen = 0U;
    int have = 0;
    int t_first = 0;
    int hit;
    int code = 0;
    eGsErr_t err;

    for (j = 0U; j < nfixed; j++) {
        args[j] = fixed[j];
    }
    args[2] = str_cstr(&r->top);
    args[j++] = path; /* dopo "--" */
    for (op = (nold > 0U) ? str_znext(old_paths, NULL) : NULL; op != NULL;
         op = str_znext(old_paths, op)) {
        args[j++] = op;
    }
    args[j] = NULL;

    *found = 0;
    /* stderr scartato: chiudendo presto, git puo' lamentare la pipe chiusa */
    err = git_start(&p, args, PROC_STDERR_NULL);
    if (err != GS_OK) {
        goto exit;
    }
    while ((t_first == 0) && (proc_read(&p, '\n', &line) != 0)) {
        if (raw_new_blob(str_cstr(&line), &blob) && oidlist_has(chain, &blob)) {
            if ((occ.n == 0U) && oid_eq(&blob, &chain->v[0])) {
                t_first = 1; /* T e' la piu' recente: base = T */
            } else {
                oidlist_add(&occ, &blob);
            }
        }
    }
    (void)proc_finish(&p, &code); /* il codice non conta se si e' chiuso presto */

    if (t_first != 0) {
        have = 1;
    } else {
        /* Dalla piu' vecchia alla piu' recente (vedi intestazione). */
        for (j = occ.n; j > 0U; j--) {
            hit = 0;
            k = chain->n;
            while ((k > 0U) && (hit == 0)) {
                k--; /* versioni dalla piu' vecchia */
                hit = ((have == 0) || (k <= seen)) &&
                      oid_eq(&chain->v[k], &occ.v[j - 1U]);
            }
            if (hit != 0) {
                seen = k;
                have = 1;
            }
        }
    }
    *base = seen;
    *found = have;

exit:
    free((void *)args);
    oidlist_free(&occ);
    str_free(&line);
    return err;
}

/* ---- Base versionata (D-137) ------------------------------------------- */

/* Indice di o in l; l->n se non c'e'. */
static size_t idx_of(const OidList_t *l, const Oid_t *o)
{
    size_t k;

    for (k = 0U; k < l->n; k++) {
        if (oid_eq(&l->v[k], o)) {
            return k;
        }
    }
    return l->n;
}

/* desc[k] = 1 se la versione k discende da quella di indice from, o e' lei.
 * I genitori hanno indici piu' alti dei figli (chain_graph_ref): si va
 * dalla piu' vecchia alla piu' recente. pa/pb: indici dei genitori (n =
 * nessuno). */
static void mark_desc(size_t n, const size_t *pa, const size_t *pb, size_t from,
                      unsigned char *desc)
{
    size_t k;

    for (k = n; k > 0U; k--) {
        desc[k - 1U] = (unsigned char)(((k - 1U) == from) ||
                                       ((pa[k - 1U] < n) && (desc[pa[k - 1U]] != 0U)) ||
                                       ((pb[k - 1U] < n) && (desc[pb[k - 1U]] != 0U)));
    }
}

/* Regola 2: la versione piu' recente che discende da b con il suo stesso
 * contenuto (b stessa se nessuna). */
static size_t same_content(const OidList_t *blobs, size_t n, const size_t *pa,
                           const size_t *pb, size_t b, unsigned char *desc)
{
    size_t k;

    mark_desc(n, pa, pb, b, desc);
    for (k = 0U; k < b; k++) {
        if ((desc[k] != 0U) && oid_eq(&blobs->v[k], &blobs->v[b])) {
            return k;
        }
    }
    return b;
}

/* La base scritta nel .gitshared di HEAD, in out ("" se assente), e in pin
 * il segno di update --to ("" se non c'e', D-160). Se il
 * .gitshared letto dal working tree e' il blob di HEAD vale quella gia'
 * letta, senza processi; se no si legge da HEAD:.gitshared. L'index non
 * basta: dopo un update non committato e un git reset l'index e' quello di
 * HEAD e il working tree ha la base nuova (B-61). */
static void head_base(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                      char *out, char *pin)
{
    const char *args[] = { "config", "--blob", "HEAD:.gitshared", "--get",
                           NULL, NULL };
    Str_t key = STR_INIT;
    Str_t val = STR_INIT;
    Oid_t hd;
    int code = 1;

    if ((r->gitshared_wt.len > 0U) && git_batch_blob(b, "HEAD:.gitshared", &hd) &&
        oid_eq(&hd, &r->gitshared_wt)) {
        memcpy(out, e->base, strlen(e->base) + 1U);
        memcpy(pin, e->base_pin, strlen(e->base_pin) + 1U);
        goto exit;
    }
    out[0] = '\0';
    pin[0] = '\0';
    str_addf(&key, "shared.%s.base", str_cstr(&e->name));
    args[4] = str_cstr(&key);
    if ((git_capture(args, PROC_STDERR_NULL, &val, &code) == GS_OK) && (code == 0)) {
        str_trim_eol(&val);
        shared_base_parse(str_cstr(&val), out, pin);
    }

exit:
    str_free(&val);
    str_free(&key);
}

void state_head_base(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                     char *out, char *pin)
{
    head_base(r, e, b, out, pin);
}

/* Controllo 1 veloce: la base di HEAD c'e', e' leggibile e, se e' un oid
 * non zero, e' una versione (un commit con la voce "content"). */
static eBaseProblem_t base_quick_check(const Repo_t *r, const SharedEntry_t *e,
                                       GitBatch_t *b)
{
    char br[GS_OID_HEX_MAX + 1U];
    char pin[GS_OID_HEX_MAX + 1U];
    Str_t name = STR_INIT;
    Oid_t x;
    eBaseProblem_t p = BASE_OK;

    head_base(r, e, b, br, pin);
    if (br[0] == '\0') {
        p = BASE_MISSING;
    } else if (br[0] == '?') {
        p = BASE_NOT_VERSION;
    } else if ((strcmp(br, "none") == 0) || shared_birth_is_zero(br)) {
        /* nessuna base, o la prima versione */
    } else {
        str_addf(&name, "%s:content", br);
        if (git_batch_blob(b, str_cstr(&name), &x) == 0) {
            p = BASE_NOT_VERSION;
        }
    }
    str_free(&name);
    return p;
}

int state_base_with_file(const Repo_t *r, const SharedEntry_t *e,
                         const char *br)
{
    /* --pickaxe-all: senza, -S fa vedere solo i file in cui la stringa e'
     * cambiata, cioe' .gitshared, e il file non comparirebbe mai. -z: i
     * nomi senza virgolette (path non ASCII, core.quotePath). */
    static const char *const fixed[] = { "--literal-pathspecs", "log", "-1",
                                         "--format=", "-z", "--name-only",
                                         "--pickaxe-all" };
    const size_t nfixed = sizeof fixed / sizeof fixed[0];
    size_t nold = str_zcount(&e->old_paths);
    const char **args = xmalloc((nfixed + nold + 8U) * sizeof *args);
    Str_t pick = STR_INIT;
    Str_t out = STR_INIT;
    const char *op;
    const char *p;
    const char *z;
    size_t a = 0U;
    size_t i;
    size_t len;
    int code = 0;
    int ok = 0;

    if ((br[0] == '\0') || shared_birth_is_zero(br)) {
        free((void *)args);
        return 1; /* zero: la prima versione, scritta da set */
    }
    /* L'ultimo commit che ha cambiato il numero di righe con quell'oid in
     * .gitshared o nel file: quello che ha introdotto la base. Con
     * --name-only dice quali path ha toccato: il file, anche con un suo
     * path di prima di una rinomina (D-101). Con "base = " davanti: lo
     * stesso oid puo' stare anche nella nascita, e dopo "pinned" (D-160),
     * dove non e' la base. */
    str_addf(&pick, "-Sbase = %s", br);
    args[a++] = "-C";
    args[a++] = str_cstr(&r->top);
    for (i = 0U; i < nfixed; i++) {
        args[a++] = fixed[i];
    }
    args[a++] = str_cstr(&pick);
    args[a++] = "--";
    args[a++] = ".gitshared";
    args[a++] = str_cstr(&e->path);
    for (op = str_znext(&e->old_paths, NULL); op != NULL;
         op = str_znext(&e->old_paths, op)) {
        args[a++] = op;
    }
    args[a] = NULL;
    if ((git_capture(args, PROC_STDERR_NULL, &out, &code) == GS_OK) && (code == 0)) {
        /* nomi separati da '\0' */
        for (i = 0U; (i < out.len) && (ok == 0); i += len + 1U) {
            p = out.buf + i;
            z = memchr(p, '\0', out.len - i);
            len = (z != NULL) ? (size_t)(z - p) : (out.len - i);
            ok = (len > 0U) && (z != NULL) &&
                 ((strcmp(p, str_cstr(&e->path)) == 0) || str_zhas(&e->old_paths, p));
        }
    }
    free((void *)args);
    str_free(&out);
    str_free(&pick);
    return ok;
}

/* Antenati di HEAD controllati con il cat-file prima di lanciare
 * merge-base: il caso comune e' un publish fatto qualche commit fa. */
#define NEAR_ANCESTORS 8U

/* HEAD e i suoi primi NEAR_ANCESTORS antenati lungo i primi genitori,
 * chiesti al cat-file una volta sola per tutte le versioni candidate. */
typedef struct {
    Oid_t v[NEAR_ANCESTORS + 1U];
    unsigned n;
    int loaded;
} Near_t;

/* 1 se c e' HEAD o uno dei suoi primi NEAR_ANCESTORS antenati lungo i
 * primi genitori: nessun processo. 0 se non lo e' o non si sa. */
static int near_ancestor(GitBatch_t *b, Near_t *near, const Oid_t *c)
{
    char name[24];
    unsigned i;

    if (near->loaded == 0) {
        near->loaded = 1;
        near->n = 0U;
        for (i = 0U; i <= NEAR_ANCESTORS; i++) {
            (void)snprintf(name, sizeof name, "HEAD~%u", i);
            if (git_batch_query(b, name, &near->v[near->n]) != GIT_OBJ_COMMIT) {
                break;
            }
            near->n++;
        }
    }
    for (i = 0U; i < near->n; i++) {
        if (oid_eq(&near->v[i], c)) {
            return 1;
        }
    }
    return 0;
}

/* Oltre questo numero di versioni candidate un solo git log costa meno di
 * una lettura per versione. */
#define FROM_READ_MAX 256U

static int key_is_from(const char *p, size_t n)
{
    return (n == 4U) && ((p[0] == 'F') || (p[0] == 'f')) &&
           ((p[1] == 'R') || (p[1] == 'r')) && ((p[2] == 'O') || (p[2] == 'o')) &&
           ((p[3] == 'M') || (p[3] == 'm'));
}

/*
 * Il "From:" di un commit letto per intero, come lo darebbe
 * git log --format=%(trailers:key=From,valueonly,separator=%x2C): solo
 * nelle forme in cui la risposta di git e' certa. 1 = deciso (from->len 0:
 * nessuno, o un valore che non e' un oid), 0 = da chiedere a git.
 *
 * Certe: il messaggio di una versione, "shared: <nome>" e dopo una riga
 * vuota un ultimo paragrafo di sole righe "Chiave: valore" (chiave di
 * lettere, cifre e '-', subito seguita da ':'); un messaggio di un solo
 * paragrafo, che non ha trailer; un ultimo paragrafo dove nessuna riga
 * comincia con "from". Tutto il resto (intestazione encoding, ritorni
 * carrello, righe vuote in testa, "---", righe continuate) e' di git.
 */
static int from_of(const Str_t *commit, Oid_t *from)
{
    const char *p = str_cstr(commit);
    const char *end = p + commit->len;
    const char *body;
    const char *last;
    const char *line;
    const char *nl;
    const char *q;
    const char *val = NULL;
    size_t vlen = 0U;
    unsigned paragraphs = 1U;
    unsigned nfrom = 0U;
    int strict = 1;
    int maybe = 0;

    from->len = 0U;
    if ((memchr(p, '\0', commit->len) != NULL) || (memchr(p, '\r', commit->len) != NULL)) {
        return 0;
    }
    /* intestazioni, fino alla prima riga vuota */
    for (line = p; (line < end) && (*line != '\n'); line = nl + 1) {
        nl = memchr(line, '\n', (size_t)(end - line));
        if ((nl == NULL) || (strncmp(line, "encoding ", 9U) == 0)) {
            return 0;
        }
    }
    if (line >= end) {
        return 1; /* nessun messaggio */
    }
    body = line + 1;
    while ((end > body) && (end[-1] == '\n')) {
        end--; /* righe vuote in coda */
    }
    if ((body >= end) || (*body == '\n') || (*body == ' ') || (*body == '\t')) {
        return (body >= end) ? 1 : 0;
    }
    /* l'ultimo paragrafo: dopo l'ultima riga vuota (di soli spazi: git) */
    last = body;
    for (line = body; line < end; line = (nl < end) ? (nl + 1) : end) {
        nl = memchr(line, '\n', (size_t)(end - line));
        nl = (nl != NULL) ? nl : end;
        for (q = line; (q < nl) && ((*q == ' ') || (*q == '\t')); q++) {
            /* spazi */
        }
        if (q == nl) {
            if (nl != line) {
                return 0; /* riga di soli spazi: la decide git */
            }
            last = (nl < end) ? (nl + 1) : end;
            paragraphs++;
        }
        if ((nl - line >= 3) && (strncmp(line, "---", 3U) == 0)) {
            return 0;
        }
    }
    if (paragraphs < 2U) {
        return 1; /* il titolo non ha trailer */
    }
    for (line = last; line < end; line = (nl < end) ? (nl + 1) : end) {
        nl = memchr(line, '\n', (size_t)(end - line));
        nl = (nl != NULL) ? nl : end;
        for (q = line; (q < nl) && ((*q == ' ') || (*q == '\t')); q++) {
            /* spazi */
        }
        if (((size_t)(nl - q) >= 4U) && key_is_from(q, 4U)) {
            maybe = 1;
        }
        for (q = line; (q < nl) && (((*q >= 'A') && (*q <= 'Z')) ||
                                    ((*q >= 'a') && (*q <= 'z')) ||
                                    ((*q >= '0') && (*q <= '9')) || (*q == '-')); q++) {
            /* chiave */
        }
        if ((q == line) || (q == nl) || (*q != ':')) {
            strict = 0;
        } else if (key_is_from(line, (size_t)(q - line))) {
            nfrom++;
            for (q++; (q < nl) && ((*q == ' ') || (*q == '\t')); q++) {
                /* spazi dopo ':' */
            }
            val = q;
            vlen = (size_t)(nl - q);
            while ((vlen > 0U) && ((val[vlen - 1U] == ' ') || (val[vlen - 1U] == '\t'))) {
                vlen--;
            }
        } else {
            /* un'altra chiave */
        }
    }
    if (maybe == 0) {
        return 1; /* nessun From, trailer o no */
    }
    if (strict == 0) {
        return 0;
    }
    if ((nfrom != 1U) || !oid_from_hex(from, val, vlen)) {
        from->len = 0U; /* piu' di uno: git li unisce, e non e' un oid */
    }
    return 1;
}

/* read_from senza git log: i commit letti dal lettore dei contenuti, che
 * resta aperto per tutti i file. 0 se un messaggio lo deve leggere git. */
static int read_from_direct(GitBatch_t *b, const OidList_t *commits,
                            const unsigned char *cand, size_t n, OidList_t *from)
{
    Str_t text = STR_INIT;
    size_t k;
    size_t count = 0U;
    int ok = 1;

    for (k = 0U; k < n; k++) {
        count += (cand[k] != 0U) ? 1U : 0U;
    }
    ok = (count <= FROM_READ_MAX) && !git_direct_off();
    for (k = 0U; ok && (k < n); k++) {
        if (cand[k] != 0U) {
            ok = (git_batch_read(b, &commits->v[k], &text) == GIT_OBJ_COMMIT) &&
                 from_of(&text, &from->v[k]);
        }
    }
    str_free(&text);
    return ok;
}

/* Regola 3: il commit di origine ("From:") delle versioni candidate;
 * from->v[k] len 0 se la versione non ne ha. Dai commit letti in C; con un
 * solo git log se un messaggio non e' nella forma certa. */
static eGsErr_t read_from(GitBatch_t *b, const OidList_t *commits,
                          const unsigned char *cand, size_t n, OidList_t *from)
{
    static const char *const args[] = {
        "log", "--no-walk=unsorted", "--stdin",
        "--format=%H%x09%(trailers:key=From,valueonly,separator=%x2C)", NULL };
    char hex[OID_HEX_SIZE];
    Str_t line = STR_INIT;
    const char *tab;
    Proc_t p;
    Oid_t c;
    Oid_t f;
    size_t k;
    int code = 0;
    eGsErr_t err;

    from->n = 0U;
    f.len = 0U;
    for (k = 0U; k < n; k++) {
        oidlist_add(from, &f);
    }
    if (read_from_direct(b, commits, cand, n, from)) {
        err = GS_OK;
        goto exit;
    }
    for (k = 0U; k < n; k++) {
        from->v[k].len = 0U;
    }
    err = git_start(&p, args, PROC_STDIN_PIPE | PROC_STDERR_NULL);
    if (err != GS_OK) {
        goto exit;
    }
    for (k = 0U; k < n; k++) {
        if (cand[k] != 0U) {
            oid_to_hex(&commits->v[k], hex);
            (void)fprintf(p.in, "%s\n", hex);
        }
    }
    proc_close_in(&p);
    while (proc_read(&p, '\n', &line) != 0) {
        tab = strchr(str_cstr(&line), '\t');
        if ((tab != NULL) &&
            oid_from_hex(&c, str_cstr(&line), (size_t)(tab - str_cstr(&line))) &&
            oid_from_hex(&f, tab + 1, strlen(tab + 1))) {
            k = idx_of(commits, &c);
            if (k < n) {
                from->v[k] = f;
            }
        }
    }
    err = proc_finish(&p, &code);
    if ((err == GS_OK) && (code != 0)) {
        err = GS_ERR_GIT;
    }

exit:
    str_free(&line);
    return err;
}

eGsErr_t state_base(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                    const char *tip_hex, const Oid_t *h, OidList_t *blobs,
                    size_t *base, int *found, eBaseProblem_t *problem,
                    char *written)
{
    char br[GS_OID_HEX_MAX + 1U];
    char pin[GS_OID_HEX_MAX + 1U];
    char fhex[OID_HEX_SIZE];
    OidList_t commits = OIDLIST_INIT;
    OidList_t par1 = OIDLIST_INIT;
    OidList_t par2 = OIDLIST_INIT;
    OidList_t from = OIDLIST_INIT;
    unsigned char *desc = NULL;
    unsigned char *cand = NULL;
    size_t *pa = NULL;
    size_t *pb = NULL;
    size_t n;
    size_t k;
    size_t bi = 0U;
    size_t pi; /* la versione dopo "pinned" */
    Oid_t want;
    Oid_t head;
    Oid_t x;
    int have = 0;
    int any = 0;
    int from_rule = 0; /* 1 se la base viene dalla regola 3 o 4 */
    Near_t near;
    eGsErr_t err;

    if (written != NULL) {
        written[0] = '\0';
    }
    near.loaded = 0;
    near.n = 0U;
    *found = 0;
    *base = 0U;
    *problem = BASE_OK;
    err = chain_graph_ref(b, tip_hex, blobs, &commits, &par1, &par2);
    if ((err != GS_OK) || (blobs->n == 0U)) {
        goto exit;
    }
    n = blobs->n;
    pa = xmalloc(n * sizeof *pa);
    pb = xmalloc(n * sizeof *pb);
    desc = xmalloc(n);
    cand = xmalloc(n);
    for (k = 0U; k < n; k++) {
        pa[k] = (par1.v[k].len > 0U) ? idx_of(&commits, &par1.v[k]) : n;
        pb[k] = (par2.v[k].len > 0U) ? idx_of(&commits, &par2.v[k]) : n;
    }

    /* 1. La base scritta: una versione della catena. */
    head_base(r, e, b, br, pin);
    if (br[0] == '\0') {
        *problem = BASE_MISSING;
        goto exit;
    }
    if (strcmp(br, "none") == 0) {
        have = 0; /* nessuna base: ogni versione puo' diventarlo (3, 4) */
    } else if (shared_birth_is_zero(br)) {
        for (k = 0U; k < n; k++) {
            if (pa[k] == n) {
                bi = k; /* la radice: la versione senza genitori */
            }
        }
        have = 1;
    } else if (!oid_from_hex(&want, br, strlen(br)) ||
               ((bi = idx_of(&commits, &want)) == n)) {
        *problem = BASE_NOT_VERSION;
        goto exit;
    } else {
        have = 1;
    }

    /* 3. Le versioni proprie: From = un antenato di HEAD (o HEAD). Prima
     * della regola 2: se un peer torna al contenuto della base scritta, la 2
     * salterebbe oltre la versione pubblicata da qui, e il file sembrerebbe
     * una modifica da pubblicare (B-72). */
    if (git_batch_query(b, "HEAD", &head) != GIT_OBJ_COMMIT) {
        head.len = 0U;
    }
    if (have != 0) {
        mark_desc(n, pa, pb, bi, desc);
    }
    for (k = 0U; k < n; k++) {
        cand[k] = (unsigned char)(((have == 0) || ((k < bi) && (desc[k] != 0U))) ? 1U : 0U);
    }
    /* D-160: il file e' stato portato apposta a questa versione quando
     * l'ultima era pin. Le versioni pubblicate da qui fino a pin sono
     * quelle lasciate indietro; contano solo quelle nate dopo. Se pin non
     * e' della catena non si sa quali siano, e non ne conta nessuna. */
    if (pin[0] != '\0') {
        pi = oid_from_hex(&want, pin, strlen(pin)) ? idx_of(&commits, &want) : n;
        mark_desc(n, pa, pb, pi, desc);
        for (k = 0U; k < n; k++) {
            if ((k >= pi) || (pi == n) || (desc[k] == 0U)) {
                cand[k] = 0U;
            }
        }
    }
    for (k = 0U; k < n; k++) {
        any = any || (cand[k] != 0U);
    }
    if ((any != 0) && (head.len > 0U)) {
        err = read_from(b, &commits, cand, n, &from);
        if (err != GS_OK) {
            goto exit;
        }
        for (k = 0U; k < n; k++) {
            if ((cand[k] == 0U) || (from.v[k].len == 0U)) {
                continue;
            }
            oid_to_hex(&from.v[k], fhex);
            /* il commit deve esserci: quello di una versione nata in
             * un'altra repo non c'e', e si scarta con una domanda sola,
             * senza processi */
            if (oid_eq(&from.v[k], &head) ||
                ((git_batch_query(b, fhex, &x) == GIT_OBJ_COMMIT) &&
                 (near_ancestor(b, &near, &from.v[k]) ||
                  merge_is_ancestor(&from.v[k], &head)))) {
                bi = k;
                have = 1;
                from_rule = 1;
                break;
            }
        }
    }

    /* 2. Le versioni con lo stesso contenuto. Prima della regola 4: chi e'
     * rimasto alla base scritta e riscrive apposta un contenuto annullato ha
     * una modifica sua, non una versione vecchia. */
    if (have != 0) {
        bi = same_content(blobs, n, pa, pb, bi, desc);
    }

    /* 4. La versione uguale al file. */
    if ((h != NULL) && (h->len > 0U)) {
        if (have != 0) {
            mark_desc(n, pa, pb, bi, desc);
        }
        for (k = 0U; k < n; k++) {
            if (((have == 0) || ((k < bi) && (desc[k] != 0U))) &&
                oid_eq(&blobs->v[k], h)) {
                bi = k;
                have = 1;
                from_rule = 1;
                bi = same_content(blobs, n, pa, pb, bi, desc);
                break;
            }
        }
    }
    *base = bi;
    *found = have;
    /* La base finale e' quella scritta (regole 1-2): le regole 3 e 4
     * l'avrebbero cambiata con una versione dimostrata. */
    if ((written != NULL) && (have != 0) && (from_rule == 0)) {
        memcpy(written, br, strlen(br) + 1U);
    }

exit:
    free(pa);
    free(pb);
    free(desc);
    free(cand);
    oidlist_free(&from);
    oidlist_free(&par1);
    oidlist_free(&par2);
    oidlist_free(&commits);
    return err;
}

/*
 * Sezione locale senza dichiarazione nel .gitshared del working tree
 * (reportIdea B-16, D-095). Se HEAD la dichiara, .gitshared e' stato
 * toccato a mano: incoerente. Se no, e un altro branch locale la dichiara,
 * questo branch e' nato prima del set (o il set non vi e' mai arrivato):
 * qui il file non e' shared, ed e' come sospeso. Se nessun branch la
 * dichiara la sezione e' orfana: incoerente, si toglie con unlink <id>.
 * Costa un for-each-ref, solo in questo caso raro.
 */
static eGsErr_t undeclared_state(GitBatch_t *b, const char *id, eState_t *st)
{
    Str_t branch = STR_INIT;
    int declared = 0;
    int found = 0;
    eGsErr_t err = repo_rev_declares(b, "HEAD", id, &declared);

    *st = STATE_INCONSISTENT;
    if ((err == GS_OK) && (declared == 0)) {
        err = repo_declaring_branch(id, b, &branch, NULL, &found);
        if ((err == GS_OK) && (found != 0)) {
            *st = STATE_ABSENT;
        }
    }
    str_free(&branch);
    return err;
}

eGsErr_t state_renamed(GitBatch_t *b, const SharedEntry_t *e, Str_t *from,
                       int *found)
{
    Str_t path = STR_INIT;
    Str_t name = STR_INIT;
    Oid_t oid;
    int declared = 0;
    eGsErr_t err = repo_rev_path(b, "HEAD", e->id, &path, &declared);

    *found = 0;
    if ((err == GS_OK) && (declared != 0) && !str_eq(&path, str_cstr(&e->path))) {
        str_addf(&name, "HEAD:%s", str_cstr(&path));
        *found = git_batch_blob(b, str_cstr(&name), &oid);
    }
    if ((*found != 0) && (from != NULL)) {
        str_reset(from);
        str_add(from, str_cstr(&path));
    }
    str_free(&name);
    str_free(&path);
    return err;
}

eGsErr_t state_derive(const Repo_t *r, const SharedEntry_t *e, GitBatch_t *b,
                      eState_t *st, StateInfo_t *info)
{
    OidList_t chain = OIDLIST_INIT;
    Str_t name = STR_INIT;
    char hex[OID_HEX_SIZE];
    StateInfo_t si;
    Oid_t i;
    Oid_t k;
    size_t base = 0U;
    int found = 0;
    int unmerged = 0;
    eBaseProblem_t problem = BASE_OK;
    eGsErr_t err = GS_OK;

    si.h.len = 0U;
    si.t.len = 0U;
    si.tip.len = 0U;
    si.base.len = 0U;
    si.base_problem = BASE_OK;
    si.base_written[0] = '\0';

    if (e->pending != SHARED_PENDING_NONE) {
        *st = STATE_PENDING;
        goto exit;
    }
    if (!e->in_config) {
        *st = STATE_UNLINKED;
        goto exit;
    }
    *st = STATE_INCONSISTENT;
    if (!e->in_gitshared) {
        err = undeclared_state(b, e->id, st);
        goto exit;
    }
    str_addf(&name, "HEAD:%s", str_cstr(&e->path));
    if (git_batch_blob(b, str_cstr(&name), &si.h) == 0) {
        /* Rinomina di git shared mv non ancora committata: in attesa di
         * commit (D-101). Altrimenti file cancellato o rinominato senza
         * git shared mv: incoerente (REQ-F-020). */
        si.h.len = 0U;
        err = state_renamed(b, e, NULL, &found);
        if ((err == GS_OK) && (found != 0)) {
            *st = STATE_PENDING;
        }
        goto exit;
    }
    /* Prima il commit, poi il suo blob: T e il suo contenuto sono della
     * stessa versione anche se un peer invia mentre si legge (B-31). */
    chain_ref(&name, e->id);
    if (git_batch_query(b, str_cstr(&name), &si.tip) != GIT_OBJ_COMMIT) {
        si.tip.len = 0U;
        goto exit; /* catena assente */
    }
    oid_to_hex(&si.tip, hex);
    str_reset(&name);
    str_addf(&name, "%s:content", hex);
    if (git_batch_blob(b, str_cstr(&name), &si.t) == 0) {
        goto exit;
    }

    /* D-130: .gitshared dice una nascita diversa da quella della catena
     * locale (ricordata): vince la catena, il file e' incoerente. Un
     * confronto di stringhe. */
    if (!shared_birth_is_zero(e->birth) && (e->birth_seen[0] != '\0') &&
        (strcmp(e->birth, e->birth_seen) != 0)) {
        goto exit;
    }

    /* Unione in corso (D-078): conta solo se l'index la conferma. Scaduta
     * (abbandonata con git restore, o risoluzione gia' committata) si toglie
     * subito, da qualunque comando la veda: una modifica messa in staging
     * dopo non diventa la sua risoluzione (reportIdea B-48, D-092). Un
     * errore nel toglierla non cambia lo stato: ci riprova il prossimo. */
    merge_ref(&name, e->id);
    if (git_batch_query(b, str_cstr(&name), &k) == GIT_OBJ_COMMIT) {
        if (merge_is_live(b, str_cstr(&e->path), &si.h, &unmerged)) {
            *st = STATE_MERGING;
            goto exit;
        }
        (void)merge_drop(e->id);
    }

    /* D-137, controllo 1 senza leggere la catena: la base c'e', e se e' un
     * oid e' una versione (ha "content"). Una query al cat-file gia'
     * aperto, nessun processo. L'appartenenza alla catena di questo file si
     * controlla sotto, quando la catena si legge. */
    problem = base_quick_check(r, e, b);
    if (problem != BASE_OK) {
        si.base_problem = problem;
        goto exit; /* *st resta STATE_INCONSISTENT */
    }

    /* Caso comune: un confronto di oid, nessuna storia da leggere. */
    if (oid_eq(&si.h, &si.t)) {
        *st = STATE_ALIGNED;
        goto exit;
    }
    /* L'ultima versione e' gia' nell'index (update senza commit): resta
     * solo il commit (D-076). Una domanda in piu', solo se H != T. */
    str_reset(&name);
    str_addf(&name, ":%s", str_cstr(&e->path));
    if ((git_batch_blob(b, str_cstr(&name), &i) != 0) && oid_eq(&i, &si.t)) {
        *st = STATE_TO_COMMIT;
        goto exit;
    }

    /* C-26: la catena da T letta sopra (hex), non di nuovo dal nome della
     * ref: un peer che invia nel frattempo la sposterebbe. La base e'
     * quella scritta in .gitshared (D-137), non piu' cercata nella storia. */
    err = state_base(r, e, b, hex, &si.h, &chain, &base, &found, &problem,
                     si.base_written);
    if ((err != GS_OK) || (chain.n == 0U)) {
        goto exit;
    }
    if (problem != BASE_OK) {
        si.base_problem = problem; /* *st resta STATE_INCONSISTENT */
        goto exit;
    }
    if (found == 0) {
        *st = STATE_DIVERGED; /* nessuna base (caso D-029) */
    } else if (base == 0U) {
        *st = STATE_TO_PUBLISH;
    } else if (oid_eq(&si.h, &chain.v[base])) {
        *st = STATE_TO_APPLY;
    } else {
        *st = STATE_DIVERGED;
        si.base = chain.v[base];
    }

exit:
    if (info != NULL) {
        *info = si;
    }
    oidlist_free(&chain);
    str_free(&name);
    return err;
}

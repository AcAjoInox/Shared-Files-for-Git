/*
 * remote.c - la catena in remoto: il creatore.
 */
#include "remote.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "auth.h"
#include "bounds.h"
#include "chain.h"
#include "mem.h"
#include "msg.h"
#include "path.h"
#include "peers.h"
#include "sys.h"

static int url_is_path(const char *u);

/* s = p. */
static void str_set(Str_t *s, const char *p)
{
    str_reset(s);
    str_add(s, p);
}

/* 1 se gli n byte di s sono la parola w. */
static int span_is(const char *s, size_t n, const char *w)
{
    return (strlen(w) == n) && (strncmp(s, w, n) == 0);
}

/* Come span_is, senza distinzione di maiuscole; w e' in minuscolo. */
static int word_is(const char *s, size_t n, const char *w)
{
    size_t k = 0U;
    int same = (strlen(w) == n);

    while (same && (k < n)) {
        same = (tolower((unsigned char)s[k]) == (unsigned char)w[k]);
        k++;
    }
    return same;
}

/*
 * Le righe di un testo, una per chiamata: la riga che comincia in *pos va
 * in line e len ('\n' escluso) e *pos passa alla successiva. 0 alla fine
 * del testo.
 */
static int line_next(const char **pos, const char **line, size_t *len)
{
    int more = (**pos != '\0');

    if (more) {
        *line = *pos;
        *len = strcspn(*pos, "\n");
        *pos += *len;
        if (**pos == '\n') {
            (*pos)++;
        }
    }
    return more;
}

/*
 * Un URL che arriva dalla catena e' scritto da altri: non deve poter
 * diventare un'opzione di git ("--upload-pack=<comando>") ne' spezzare le
 * righe. Si rifiutano un trattino in testa, i caratteri di controllo e gli
 * URL troppo lunghi (REQ-NF-011). Si mostra all'utente, che decide
 * guardandolo (crown --accept): solo caratteri stampabili, e fuori
 * dall'ASCII solo in un path locale (S-07). Un URL di rete con una lettera
 * cirillica al posto di una latina, o un controllo bidi, sembrerebbe
 * quello vero; un nome di host non ASCII si scrive in punycode.
 */
int remote_url_ok(const char *url)
{
    size_t n = strlen(url);
    size_t k;
    size_t len;
    int ascii_only;
    int ok = 0;

    if ((n == 0U) || (n > GS_PATH_MAX) || (url[0] == '-')) {
        goto exit;
    }
    ascii_only = !url_is_path(url);
    for (k = 0U; k < n; k += len) {
        len = str_char_printable(url + k);
        if ((len == 0U) || ((len > 1U) && ascii_only)) {
            goto exit;
        }
    }
    ok = 1;

exit:
    return ok;
}

/* 1 se la variabile d'ambiente c'e' e non e' vuota. */
static int env_set(const char *name)
{
    char *v = sys_getenv(name);
    int set = (v != NULL) && (v[0] != '\0');

    free(v);
    return set;
}

/*
 * Nei comandi di rete git non chiede credenziali sul terminale (D-112,
 * P-07): la rete l'ha chiesta l'utente, ma lo stderr di git e' scartato e
 * una domanda invisibile bloccherebbe il comando. Senza permessi il push
 * e' un rifiuto. Le credenziali salvate (credential helper) valgono come
 * sempre. Una volta per processo.
 * S-10: nemmeno Git Credential Manager apre la sua finestra
 * (GCM_INTERACTIVE=never), e ssh non chiede nulla (BatchMode: nessuna
 * domanda sulla chiave dell'host, nessuna passphrase) e non aspetta piu' di
 * 15 secondi la connessione; ssh solo se l'utente non ha scelto un suo
 * comando (GIT_SSH_COMMAND, GIT_SSH, core.sshCommand).
 */
static void no_prompt(void)
{
    static const char *const args[] = { "config", "core.sshCommand", NULL };
    static int done = 0;
    Str_t out = STR_INIT;

    if (done == 0) {
        done = 1;
        (void)sys_setenv("GIT_TERMINAL_PROMPT", "0");
        (void)sys_setenv("GCM_INTERACTIVE", "never");
        if (!env_set("GIT_SSH_COMMAND") && !env_set("GIT_SSH") &&
            ((git_run(args, PROC_STDERR_NULL, &out) != GS_OK) || (out.len == 0U))) {
            (void)sys_setenv("GIT_SSH_COMMAND",
                             "ssh -o BatchMode=yes -o ConnectTimeout=15");
        }
        str_free(&out);
    }
}

/*
 * Opzioni -c di ogni comando di rete verso un URL (S-09), prima del nome
 * del comando: oggetti controllati da git prima di entrare nella repo
 * (transfer.fsckObjects), e un server che manda meno di 1000 byte al
 * secondo per 30 secondi interrompe il trasferimento http invece di
 * bloccare il comando per sempre.
 */
#define NET_OPTS_N 6U
static const char *const net_opts[NET_OPTS_N] = {
    "-c", "transfer.fsckObjects=true",
    "-c", "http.lowSpeedLimit=1000",
    "-c", "http.lowSpeedTime=30"
};

/* Copia le opzioni di rete in testa ad args; ritorna quante. */
static size_t add_net_opts(const char **args)
{
    size_t k;

    for (k = 0U; k < NET_OPTS_N; k++) {
        args[k] = net_opts[k];
    }
    return NET_OPTS_N;
}

/*
 * Testa di un fetch di catene: le opzioni di rete, poi un fetch che non
 * tocca tag, FETCH_HEAD, gc e sottomoduli. Ritorna quanti argomenti ha
 * scritto; in un vettore di FETCH_ARGS_N ne restano quattro, NULL compreso.
 */
#define FETCH_ARGS_N (NET_OPTS_N + 10U)
static size_t add_fetch_args(const char **args)
{
    static const char *const fetch[] = { "fetch", "-q", "--no-tags",
                                         "--no-write-fetch-head", "--no-auto-gc",
                                         "--no-recurse-submodules" };
    size_t na = add_net_opts(args);
    size_t k;

    for (k = 0U; k < (sizeof fetch / sizeof fetch[0]); k++) {
        args[na++] = fetch[k];
    }
    return na;
}

static int is_sep(char c)
{
    return (c == '/') || (c == '\\');
}

/* 1 se s contiene un separatore di path. */
static int has_sep(const char *s)
{
    return s[strcspn(s, "/\\")] != '\0';
}

/* Lettera di unita' Windows in testa: "C:" seguito da un separatore o
 * dalla fine. */
static int is_drive(const char *u)
{
    return isalpha((unsigned char)u[0]) && (u[1] == ':') &&
           ((u[2] == '\0') || is_sep(u[2]));
}

/*
 * 1 se l'URL e' un path locale, con la regola di git (connect.c): niente
 * "://" e nessun ":" prima del primo separatore, salvo una lettera di
 * unita'. "host:path" e "user@host:path" sono ssh.
 */
static int url_is_path(const char *u)
{
    const char *colon = strchr(u, ':');

    return (strstr(u, "://") == NULL) &&
           ((colon == NULL) || is_drive(u) ||
            (strcspn(u, "/\\") < (size_t)(colon - u)));
}

/* 1 se l'URL e' un path locale relativo. */
static int url_is_rel_path(const char *u)
{
    return url_is_path(u) && !path_is_absolute(u);
}

/* base + rel con "." e ".." risolti, mantenendo i separatori iniziali di
 * base ("/home/..." e "//server/share/..."), che path_join_norm toglie. */
static int join_abs(const char *base, const char *rel, Str_t *out)
{
    Str_t tmp = STR_INIT;
    size_t lead = 0U;
    int ok;

    while (is_sep(base[lead])) {
        lead++;
    }
    ok = path_join_norm(base, rel, &tmp);
    str_reset(out);
    while (lead > 0U) {
        str_addch(out, '/');
        lead--;
    }
    str_add(out, str_cstr(&tmp));
    str_free(&tmp);
    return ok;
}

/* Un path locale relativo in url diventa assoluto a partire da base; ogni
 * altro URL resta com'e'. 0 se il path non si puo' risolvere. */
static int url_make_abs(const char *base, Str_t *url)
{
    Str_t abs = STR_INIT;
    int ok = 1;

    if (url_is_rel_path(str_cstr(url))) {
        ok = join_abs(base, str_cstr(url), &abs);
        if (ok) {
            str_set(url, str_cstr(&abs));
        }
    }
    str_free(&abs);
    return ok;
}

/* L'ultima '@' tra from ed end (escluso), o NULL. L'ultima: una password
 * puo' contenere '@'. */
static const char *last_at(const char *from, const char *end)
{
    const char *at = NULL;
    const char *c;

    for (c = from; c < end; c++) {
        if (*c == '@') {
            at = c;
        }
    }
    return at;
}

/*
 * URL senza credenziali (S-01): in "schema://utente:password@host/..." si
 * toglie tutto lo userinfo, che per http(s) e' spesso un token; per ssh si
 * tiene l'utente (git@), che serve e non e' un segreto, e si toglie solo
 * ":password". La forma scp (utente@host:path) e i path restano come sono.
 * 1 se ha tolto qualcosa.
 */
static int url_public(const char *u, Str_t *out)
{
    const char *sep = strstr(u, "://");
    const char *auth = (sep != NULL) ? (sep + 3) : u;
    const char *at = (sep != NULL) ? last_at(auth, auth + strcspn(auth, "/?#")) : NULL;
    const char *cut;
    size_t slen = (sep != NULL) ? (size_t)(sep - u) : 0U;
    int removed = 0;

    str_reset(out);
    if (at == NULL) {
        str_add(out, u);
    } else if (span_is(u, slen, "ssh") || span_is(u, slen, "git+ssh") ||
               span_is(u, slen, "ssh+git")) {
        cut = memchr(auth, ':', (size_t)(at - auth));
        removed = (cut != NULL);
        str_addn(out, u, (size_t)(((cut != NULL) ? cut : at) - u));
        str_add(out, at);
    } else {
        str_addn(out, u, (size_t)(auth - u));
        str_add(out, at + 1);
        removed = 1;
    }
    return removed;
}

/* Credenziali tolte dall'URL di un remote: un avviso per remote e per
 * processo, senza l'URL (lo stamperebbe). */
static void warn_credentials(const char *name)
{
    static Str_t warned = STR_INIT;

    if (!str_zhas(&warned, name)) {
        str_addz(&warned, name);
        msg_warning(MSG_WARN_URL_CREDENTIALS, name);
    }
}

/* Primo valore di remote.<name>.url, come e' scritto nella configurazione
 * (il primo e' quello che git usa per il fetch). 1 se c'e'. */
static int config_url(const char *name, Str_t *url)
{
    const char *args[] = { "config", "--get-all", NULL, NULL };
    Str_t key = STR_INIT;

    str_reset(url);
    str_addf(&key, "remote.%s.url", name);
    args[2] = str_cstr(&key);
    if ((git_run(args, PROC_STDERR_NULL, url) == GS_OK) && (url->len > 0U)) {
        str_setlen(url, strcspn(url->buf, "\n"));
    } else {
        str_reset(url);
    }
    str_free(&key);
    return url->len > 0U;
}

eGsErr_t remote_url(const char *top, const char *name, Str_t *url)
{
    const char *args[] = { "remote", "get-url", "--", name, NULL };
    Str_t tmp = STR_INIT;
    eGsErr_t err;

    str_reset(url);
    err = git_run(args, PROC_STDERR_NULL, url);
    if (err != GS_OK) {
        goto exit;
    }
    /* AB-02: get-url espande url.<base>.insteadOf, una preferenza locale
     * (ssh al posto di https, un mirror interno) che nella catena varrebbe
     * per tutti. Si tiene l'URL configurato se e' completo (schema://, o un
     * path); un'abbreviazione (gh:luca/A) resta espansa. */
    if (config_url(name, &tmp) &&
        ((strstr(str_cstr(&tmp), "://") != NULL) || url_is_path(str_cstr(&tmp)))) {
        str_set(url, str_cstr(&tmp));
    }
    if (url_public(str_cstr(url), &tmp)) {
        warn_credentials(name);
        str_set(url, str_cstr(&tmp));
    }
    /* P-08: git risolve un path relativo dalla radice della repo */
    if (!url_make_abs(top, url) || !remote_url_ok(str_cstr(url))) {
        err = GS_ERR_FORMAT;
    }

exit:
    if (err != GS_OK) {
        str_reset(url);
    }
    str_free(&tmp);
    return err;
}

eGsErr_t remote_arg_url(const char *top, const char *cwd, const char *arg,
                        Str_t *url)
{
    Str_t pub = STR_INIT;
    eGsErr_t err = GS_OK;

    if (remote_url(top, arg, url) == GS_OK) {
        goto exit; /* un remote con quel nome */
    }
    err = GS_ERR_FORMAT;
    if (url_is_path(arg) && !has_sep(arg)) {
        goto exit; /* una parola: un remote che non c'e' ("./x" per una
                    * cartella) */
    }
    if (url_public(arg, &pub)) {
        /* scritto dall'utente con le credenziali: nella catena no (S-01) */
        msg_warning(MSG_WARN_URL_ARG_CREDENTIALS);
    }
    str_set(url, str_cstr(&pub));
    if (url_make_abs(cwd, url) && remote_url_ok(str_cstr(url))) {
        err = GS_OK;
    }

exit:
    if (err != GS_OK) {
        str_reset(url);
    }
    str_free(&pub);
    return err;
}

/* Toglie da key i "/" finali. */
static void trim_slashes(Str_t *key)
{
    while ((key->len > 1U) && (key->buf[key->len - 1U] == '/')) {
        str_setlen(key, key->len - 1U);
    }
}

/* Toglie da key i "/" finali e, se strip_git, un ".git" finale con i "/"
 * che lo precedono. */
static void trim_tail(Str_t *key, int strip_git)
{
    trim_slashes(key);
    if (strip_git && (key->len > 4U) &&
        (strcmp(key->buf + key->len - 4U, ".git") == 0)) {
        str_setlen(key, key->len - 4U);
        trim_slashes(key);
    }
}

/* Aggiunge a key gli n byte di s in minuscolo. */
static void add_lower(Str_t *key, const char *s, size_t n)
{
    size_t k;

    for (k = 0U; k < n; k++) {
        str_addch(key, (char)tolower((unsigned char)s[k]));
    }
}

/* Aggiunge p a key: separatori in '/', doppi ridotti a uno; minuscolo se
 * lower. */
static void add_path(Str_t *key, const char *p, int lower)
{
    for (; *p != '\0'; p++) {
        if (!is_sep(*p)) {
            str_addch(key, lower ? (char)tolower((unsigned char)*p) : *p);
        } else if ((key->len == 0U) || (key->buf[key->len - 1U] != '/')) {
            str_addch(key, '/');
        } else {
            /* un separatore doppio */
        }
    }
}

/* Le parti di un URL di rete: scheme://[utente@]host[:porta]/path oppure
 * [utente@]host:path (forma scp, scheme_len = 0). host con le [] di un
 * indirizzo IPv6. */
typedef struct {
    const char *scheme;
    size_t scheme_len;
    const char *user;
    size_t user_len;
    const char *host;
    size_t host_len;
    const char *port;
    size_t port_len;
    const char *path; /* URL: dal '/' dopo l'host; scp: dopo il ':' */
} UrlParts_t;

/* Forma scp: dove finisce [utente@]host, cioe' al primo ':' fuori dalle []
 * di un indirizzo IPv6, o alla fine di s. */
static const char *scp_host_end(const char *s)
{
    int bracket = 0;

    while ((*s != '\0') && ((*s != ':') || (bracket != 0))) {
        if (*s == '[') {
            bracket = 1;
        } else if (*s == ']') {
            bracket = 0;
        } else {
            /* parte dell'host */
        }
        s++;
    }
    return s;
}

static void url_parts(const char *u, UrlParts_t *p)
{
    const char *sep = strstr(u, "://");
    const char *auth = (sep != NULL) ? (sep + 3) : u;
    const char *end; /* fine di [utente@]host[:porta] */
    const char *at;
    const char *h;
    const char *hend;

    memset(p, 0, sizeof *p);
    p->scheme = u;
    if (sep != NULL) {
        p->scheme_len = (size_t)(sep - u);
        end = auth + strcspn(auth, "/");
        p->path = end;
    } else {
        end = scp_host_end(auth);
        p->path = (*end == ':') ? (end + 1) : end;
    }
    at = last_at(auth, end);
    h = auth;
    if (at != NULL) {
        p->user = auth;
        p->user_len = (size_t)(at - auth);
        h = at + 1;
    }
    /* L'host finisce dopo la ']' di un indirizzo IPv6 (B-SA1: la porta si
     * cerca dopo), altrimenti al ':' della porta, che la forma scp non ha. */
    hend = (*h == '[') ? memchr(h, ']', (size_t)(end - h)) : NULL;
    if (hend != NULL) {
        hend++;
    } else if (sep != NULL) {
        hend = memchr(h, ':', (size_t)(end - h));
    } else {
        /* scp: tutto host */
    }
    if (hend == NULL) {
        hend = end;
    }
    p->host = h;
    p->host_len = (size_t)(hend - h);
    if ((sep != NULL) && (hend < end) && (*hend == ':')) {
        p->port = hend + 1;
        p->port_len = (size_t)(end - (hend + 1));
    }
}

/*
 * Hosting noti, dove path e nome della repo non distinguono le maiuscole,
 * ".git" finale e utente non cambiano la repo, e https e ssh portano alla
 * stessa repo (S-06).
 */
static int host_known(const UrlParts_t *p)
{
    static const char *const known[] = { "github.com", "ssh.github.com",
                                         "gitlab.com", "bitbucket.org",
                                         "codeberg.org" };
    size_t k;
    int is_known = 0;

    for (k = 0U; (k < (sizeof known / sizeof known[0])) && !is_known; k++) {
        is_known = word_is(p->host, p->host_len, known[k]);
    }
    return is_known;
}

/* 1 se il trasporto e' ssh: anche la forma scp, git+ssh e ssh+git. */
static int scheme_is_ssh(const UrlParts_t *p)
{
    return (p->scheme_len == 0U) || word_is(p->scheme, p->scheme_len, "ssh") ||
           word_is(p->scheme, p->scheme_len, "git+ssh") ||
           word_is(p->scheme, p->scheme_len, "ssh+git");
}

/* 1 se la porta e' quella di default del trasporto (o non c'e'). */
static int port_default(const UrlParts_t *p)
{
    static const struct {
        const char *scheme;
        const char *port;
    } def[] = { { "ssh", "22" }, { "git+ssh", "22" }, { "ssh+git", "22" },
                { "https", "443" }, { "http", "80" }, { "git", "9418" } };
    size_t k;
    int is_def = (p->port_len == 0U);

    for (k = 0U; (k < (sizeof def / sizeof def[0])) && !is_def; k++) {
        is_def = word_is(p->scheme, p->scheme_len, def[k].scheme) &&
                 span_is(p->port, p->port_len, def[k].port);
    }
    return is_def;
}

/* Forma stretta di un URL di rete su un hosting non noto, dopo "net:". */
static void add_strict(Str_t *key, const UrlParts_t *p)
{
    int ssh = scheme_is_ssh(p);

    if (ssh) {
        str_add(key, "ssh");
    } else {
        add_lower(key, p->scheme, p->scheme_len);
    }
    str_add(key, "://");
    if (ssh && (p->user_len > 0U)) {
        str_addn(key, p->user, p->user_len);
        str_addch(key, '@');
    }
    add_lower(key, p->host, p->host_len);
    if (!port_default(p)) {
        str_addch(key, ':');
        str_addn(key, p->port, p->port_len);
    }
    str_addch(key, '/');
    if ((p->scheme_len == 0U) && (p->path[0] != '/') && (p->path[0] != '\0')) {
        str_add(key, "~/"); /* scp: relativo alla home */
    }
    add_path(key, p->path, 0);
    trim_tail(key, 0);
}

/* Path locali: su Windows il file system non distingue le maiuscole. */
#ifdef _WIN32
#define PATH_LOWER 1
#else
#define PATH_LOWER 0
#endif

/* Le forme normali di un URL. */
typedef enum {
    KEY_WIDE,   /* remote_same */
    KEY_STRICT, /* remote_same_strict */
    KEY_HOUSE   /* remote_same_house */
} eKey_t;

/*
 * Forma normale di un URL. Larga: host senza utente ne' porta, path in
 * minuscolo e senza ".git". Stretta: per gli hosting noti come la larga;
 * per gli altri restano il trasporto, l'utente di ssh, una porta che non
 * e' quella di default, maiuscole e ".git" del path, e un path scp
 * relativo resta relativo alla home ("/~/"). Casata: la larga senza
 * l'ultimo componente del path. I path locali sono uguali nella larga e
 * nella stretta.
 */
static void url_key(const char *u, Str_t *key, eKey_t kind)
{
    UrlParts_t p;
    const char *slash;

    str_reset(key);
    if (strncmp(u, "file://", 7U) == 0) {
        u += 7;
        if ((u[0] == '/') && is_drive(u + 1)) {
            u++; /* file:///C:/x */
        }
    }
    if (url_is_path(u)) {
        str_add(key, "path:");
        add_path(key, u, PATH_LOWER);
        trim_tail(key, 0);
    } else {
        url_parts(u, &p);
        str_add(key, "net:");
        if ((kind != KEY_STRICT) || host_known(&p)) {
            add_lower(key, p.host, p.host_len);
            str_addch(key, '/');
            add_path(key, p.path, 1);
            trim_tail(key, 1);
        } else {
            add_strict(key, &p);
        }
    }
    slash = (kind == KEY_HOUSE) ? strrchr(str_cstr(key), '/') : NULL;
    if (slash != NULL) {
        str_setlen(key, (size_t)(slash - key->buf));
    }
}

static int same_key(const char *a, const char *b, eKey_t kind)
{
    Str_t ka = STR_INIT;
    Str_t kb = STR_INIT;
    int same;

    url_key(a, &ka, kind);
    url_key(b, &kb, kind);
    same = str_eq(&ka, str_cstr(&kb));
    str_free(&kb);
    str_free(&ka);
    return same;
}

int remote_same(const char *a, const char *b)
{
    return same_key(a, b, KEY_WIDE);
}

int remote_same_strict(const char *a, const char *b)
{
    return same_key(a, b, KEY_STRICT);
}

int remote_same_house(const char *a, const char *b)
{
    return same_key(a, b, KEY_HOUSE);
}

/*
 * Scorre un elenco compatto di coppie nome, URL: la coppia dopo quella di
 * name e *value (name = NULL: la prima). Ritorna il nome e mette l'URL in
 * *value; NULL alla fine.
 */
static const char *pair_next(const Str_t *pairs, const char *name,
                             const char **value)
{
    const char *next = str_znext(pairs, (name != NULL) ? *value : NULL);

    *value = (next != NULL) ? str_znext(pairs, next) : NULL;
    return (*value != NULL) ? next : NULL;
}

/* 1 se l'elenco di coppie nome, URL ha gia' il nome. */
static int pair_has_name(const Str_t *pairs, const char *name)
{
    const char *n;
    const char *value;
    int found = 0;

    for (n = pair_next(pairs, NULL, &value); (n != NULL) && !found;
         n = pair_next(pairs, n, &value)) {
        found = (strcmp(n, name) == 0);
    }
    return found;
}

/* Radice della repo, chiesta a git una volta per processo e solo se serve.
 * NULL se non si trova. */
static const char *repo_top(void)
{
    static const char *const args[] = { "rev-parse", "--show-toplevel", NULL };
    static Str_t top = STR_INIT;
    static int state = 0;

    if (state == 0) {
        state = (git_run(args, PROC_STDERR_NULL, &top) == GS_OK) ? 1 : -1;
    }
    return (state > 0) ? str_cstr(&top) : NULL;
}

/*
 * Una riga "remote.<nome>.url <valore>" di git config (il nome puo'
 * contenere punti): aggiunge la coppia nome, URL a pairs. Di un remote con
 * piu' URL vale il primo.
 */
static void add_remote(Str_t *pairs, const char *line, size_t len)
{
    static const char frame[] = "remote..url"; /* "remote." + nome + ".url" */
    const char *sp = memchr(line, ' ', len);
    size_t klen = (sp != NULL) ? (size_t)(sp - line) : 0U;
    Str_t name = STR_INIT;
    Str_t value = STR_INIT;
    const char *top;

    if ((klen <= (sizeof frame - 1U)) || ((klen + 1U) >= len)) {
        goto exit;
    }
    str_addn(&name, line + 7, klen - (sizeof frame - 1U));
    str_addn(&value, sp + 1, len - (klen + 1U));
    if (pair_has_name(pairs, str_cstr(&name))) {
        goto exit;
    }
    if (url_is_rel_path(str_cstr(&value))) {
        top = repo_top();
        if ((top == NULL) || !url_make_abs(top, &value)) {
            goto exit;
        }
    }
    str_addz(pairs, str_cstr(&name));
    str_addz(pairs, str_cstr(&value));

exit:
    str_free(&value);
    str_free(&name);
}

/*
 * Remote configurati della repo: elenco compatto di coppie nome, URL (il
 * primo remote.<name>.url, un path relativo reso assoluto come in
 * remote_url). Letti una volta per processo, con un solo git config.
 */
static const Str_t *configured_remotes(void)
{
    static const char *const args[] = { "config", "--get-regexp",
                                        "^remote\\..*\\.url$", NULL };
    static Str_t pairs = STR_INIT;
    static int loaded = 0;
    Str_t out = STR_INIT;
    const char *pos;
    const char *line;
    size_t len;

    if (loaded == 0) {
        loaded = 1;
        if (git_run(args, PROC_STDERR_NULL, &out) != GS_OK) {
            str_reset(&out);
        }
        pos = str_cstr(&out);
        while (line_next(&pos, &line, &len)) {
            add_remote(&pairs, line, len);
        }
        str_free(&out);
    }
    return &pairs;
}

int remote_arg_is_repo(const char *cwd, const char *arg)
{
    Str_t tmp = STR_INIT;
    int is_repo;

    if (!url_is_path(arg)) {
        is_repo = 1; /* schema://..., utente@host:path */
    } else if (!has_sep(arg) && (arg[0] != '-') && config_url(arg, &tmp)) {
        is_repo = 1; /* il nome di un remote */
    } else if (path_is_absolute(arg)) {
        is_repo = sys_is_dir(arg);
    } else {
        is_repo = join_abs(cwd, arg, &tmp) && sys_is_dir(str_cstr(&tmp));
    }
    str_free(&tmp);
    return is_repo;
}

/*
 * Come si raggiunge url (AB-03): se e' l'URL di un remote configurato (in
 * forma normale, quindi anche senza le credenziali che remote_url toglie),
 * il nome di quel remote. Cosi' git usa il suo pushurl, insteadOf,
 * pushInsteadOf e le credenziali scritte nell'URL configurato, come in un
 * "git push <remote>". Altrimenti url stesso. Un nome che comincia con '-'
 * diventerebbe un'opzione: si usa l'URL.
 */
static const char *transport(const char *url)
{
    const Str_t *pairs = configured_remotes();
    const char *via = url;
    const char *name;
    const char *value;

    for (name = pair_next(pairs, NULL, &value); (name != NULL) && (via == url);
         name = pair_next(pairs, name, &value)) {
        if ((name[0] != '-') && remote_same(value, url)) {
            via = name;
        }
    }
    return via;
}

eGsErr_t remote_creator_url(GitBatch_t *b, const Oid_t *version, Str_t *url)
{
    Auth_t a = AUTH_INIT;
    AuthBlobs_t ab;
    eGsErr_t err;

    str_reset(url);
    auth_blobs(b, version, &ab);
    ab.sovereigns.len = 0U; /* solo il creatore */
    err = auth_read(b, &ab, &a);
    if (err == GS_OK) {
        str_add(url, str_cstr(&a.creator));
    }
    auth_free(&a);
    return err;
}

eGsErr_t remote_url_blob(const char *url, Oid_t *blob)
{
    static const char *const args[] = { "hash-object", "-w", "--stdin", NULL };
    Str_t out = STR_INIT;
    Proc_t p;
    int code = 0;
    eGsErr_t err = GS_ERR_FORMAT;

    if (!remote_url_ok(url)) {
        goto exit;
    }
    err = git_start(&p, args, PROC_STDIN_PIPE);
    if (err != GS_OK) {
        goto exit;
    }
    if (fprintf(p.in, "%s\n", url) < 0) {
        err = GS_ERR_GIT;
    }
    proc_close_in(&p);
    if (proc_collect(&p, &out, &code) != GS_OK) {
        err = GS_ERR_PROC;
    }
    str_trim_eol(&out);
    if ((err == GS_OK) && ((code != 0) || !oid_from_hex(blob, out.buf, out.len))) {
        err = GS_ERR_GIT;
    }

exit:
    str_free(&out);
    return err;
}

/*
 * Un fetch delle catene dell'elenco nelle ref dell'ultima versione vista,
 * con i refspec sullo stdin (fetch --stdin, git >= 2.29): nessun limite
 * della riga di comando. sel = NULL: tutti gli ID; altrimenti quelli con
 * sel[k] != 0. 1 se riesce.
 */
static int fetch_specs(const char *url, const Str_t *ids, const uint8_t *sel)
{
    const char *args[FETCH_ARGS_N];
    Str_t out = STR_INIT;
    Proc_t p;
    const char *id;
    size_t k;
    size_t na = add_fetch_args(args);
    int code = -1;
    int ok = 0;

    args[na++] = "--stdin";
    args[na++] = transport(url);
    args[na] = NULL;
    no_prompt();
    if (git_start(&p, args, PROC_STDIN_PIPE | PROC_STDERR_NULL) != GS_OK) {
        goto exit;
    }
    for (k = 0U, id = str_znext(ids, NULL); id != NULL;
         k++, id = str_znext(ids, id)) {
        if ((sel == NULL) || (sel[k] != 0U)) {
            (void)fprintf(p.in, "+refs/shared/%s:refs/shared-authority/%s\n",
                          id, id);
        }
    }
    proc_close_in(&p);
    ok = (proc_collect(&p, &out, &code) == GS_OK) && (code == 0);

exit:
    str_free(&out);
    return ok;
}

/*
 * Quali ID dell'elenco ha la repo remota: has[k] (ls-remote delle sole
 * refs/shared/). 0 se la repo non si raggiunge.
 */
static int remote_has(const char *url, const Str_t *ids, uint8_t *has)
{
    static const char prefix[] = "refs/shared/";
    const char *args[NET_OPTS_N + 4U];
    Str_t out = STR_INIT;
    const char *pos;
    const char *line;
    const char *tab;
    const char *name;
    const char *id;
    size_t len;
    size_t k;
    int ok;

    k = add_net_opts(args);
    args[k++] = "ls-remote";
    args[k++] = transport(url);
    args[k++] = "refs/shared/*";
    args[k] = NULL;
    for (k = 0U, id = str_znext(ids, NULL); id != NULL;
         k++, id = str_znext(ids, id)) {
        has[k] = 0U;
    }
    no_prompt();
    ok = (git_run(args, PROC_STDERR_NULL, &out) == GS_OK);
    /* Righe "<oid>\t<ref>": il pattern di ls-remote confronta la parte
     * finale del nome, quindi si cerca la ref esatta. */
    pos = str_cstr(&out);
    while (ok && line_next(&pos, &line, &len)) {
        tab = memchr(line, '\t', len);
        if ((tab != NULL) && (strncmp(tab + 1, prefix, sizeof prefix - 1U) == 0)) {
            name = tab + sizeof prefix; /* il nome dopo refs/shared/ */
            len -= (size_t)(name - line);
            for (k = 0U, id = str_znext(ids, NULL); id != NULL;
                 k++, id = str_znext(ids, id)) {
                if (span_is(name, len, id)) {
                    has[k] = 1U;
                }
            }
        }
    }
    str_free(&out);
    return ok;
}

int remote_reachable(const char *url)
{
    Str_t none = STR_INIT;
    uint8_t has = 0U;
    int ok;

    ok = remote_url_ok(url) && remote_has(url, &none, &has);
    str_free(&none);
    return ok;
}

void remote_fetch_seen(const char *url, const Str_t *ids, uint8_t *res)
{
    size_t n = str_zcount(ids);
    uint8_t *has = xmalloc((n > 0U) ? n : 1U);
    size_t k;
    int any = 0;

    for (k = 0U; k < n; k++) {
        res[k] = (uint8_t)REMOTE_UNREACHABLE;
    }
    if ((n == 0U) || !remote_url_ok(url)) {
        goto exit;
    }
    if (fetch_specs(url, ids, NULL)) {
        for (k = 0U; k < n; k++) {
            res[k] = (uint8_t)REMOTE_GOT;
        }
        goto exit;
    }
    /* Il fetch fallisce tutto se manca anche una sola ref: si chiede quali
     * ci sono e si riprova con quelle. */
    if (!remote_has(url, ids, has)) {
        goto exit;
    }
    for (k = 0U; k < n; k++) {
        if (has[k] == 0U) {
            res[k] = (uint8_t)REMOTE_MISSING;
        } else {
            any = 1;
        }
    }
    if ((any != 0) && fetch_specs(url, ids, has)) {
        for (k = 0U; k < n; k++) {
            if (has[k] != 0U) {
                res[k] = (uint8_t)REMOTE_GOT;
            }
        }
    }

exit:
    free(has);
}

/*
 * Esito di un push dalle righe di push --porcelain, una per ref:
 * "<flag>\t<da>:<a>\t<esito>", flag "!" se rifiutata. L'esito dice chi
 * l'ha rifiutata (A-28): "[rejected]" il client, perche' la repo ha una
 * versione che qui manca; "[remote rejected]" il server (permessi: la
 * versione resta qui, res non cambia). Nessuna riga: repo irraggiungibile.
 */
static void push_results(const char *text, const char *const *idv, size_t n,
                         uint8_t *res)
{
    Str_t row = STR_INIT;
    Str_t ref = STR_INIT;
    const char *pos = text;
    const char *line;
    size_t len;
    size_t k;

    while (line_next(&pos, &line, &len)) {
        str_reset(&row);
        str_addn(&row, line, len);
        for (k = 0U; k < n; k++) {
            str_reset(&ref);
            str_addf(&ref, ":refs/shared/%s\t", idv[k]);
            if (strstr(str_cstr(&row), str_cstr(&ref)) == NULL) {
                /* la riga di un'altra ref */
            } else if (line[0] != '!') {
                res[k] = (uint8_t)REMOTE_PUSH_OK;
            } else if (strstr(str_cstr(&row), "\t[rejected]") != NULL) {
                res[k] = (uint8_t)REMOTE_PUSH_NEWER;
            } else {
                /* [remote rejected] */
            }
        }
    }
    str_free(&ref);
    str_free(&row);
}

/* Un push di n versioni; idv[k] = ID della versione v[k]. */
static void push_chunk(const char *url, const char *const *idv, const Oid_t *v,
                       size_t n, uint8_t *res)
{
    /* --no-verify: non e' un push dell'utente, il suo pre-push non gira
     * (D-080). Senza "+": un push che non e' fast-forward lo rifiuta git. */
    const char **args = xmalloc((n + NET_OPTS_N + 5U) * sizeof *args);
    Str_t specs = STR_INIT;
    Str_t one = STR_INIT;
    Str_t out = STR_INIT;
    char hex[OID_HEX_SIZE];
    const char *s;
    size_t na;
    size_t k;
    int code = -1;

    for (k = 0U; k < n; k++) {
        res[k] = (uint8_t)REMOTE_PUSH_REFUSED;
    }
    if (!remote_url_ok(url)) {
        goto exit;
    }
    na = add_net_opts(args);
    args[na++] = "push";
    args[na++] = "--porcelain";
    args[na++] = "--no-verify";
    args[na++] = transport(url); /* AB-03 */
    for (k = 0U; k < n; k++) {
        oid_to_hex(&v[k], hex);
        str_reset(&one);
        str_addf(&one, "%s:refs/shared/%s", hex, idv[k]);
        str_addz(&specs, str_cstr(&one));
    }
    for (s = str_znext(&specs, NULL); s != NULL; s = str_znext(&specs, s)) {
        args[na++] = s;
    }
    args[na] = NULL;
    no_prompt();
    if (git_capture(args, PROC_STDERR_NULL, &out, &code) == GS_OK) {
        push_results(str_cstr(&out), idv, n, res);
    }

exit:
    free((void *)args);
    str_free(&out);
    str_free(&one);
    str_free(&specs);
}

void remote_push_many(const char *url, const Str_t *ids, const Oid_t *v,
                      uint8_t *res)
{
    const char *idv[REMOTE_PUSH_CHUNK];
    const char *id;
    size_t start = 0U; /* la prima versione del pezzo */
    size_t n = 0U;     /* quante nel pezzo */

    for (id = str_znext(ids, NULL); id != NULL; id = str_znext(ids, id)) {
        idv[n++] = id;
        if (n == REMOTE_PUSH_CHUNK) {
            push_chunk(url, idv, &v[start], n, &res[start]);
            start += n;
            n = 0U;
        }
    }
    if (n > 0U) {
        push_chunk(url, idv, &v[start], n, &res[start]);
    }
}

eRemotePush_t remote_push(const char *url, const char *id, const Oid_t *v)
{
    uint8_t res = (uint8_t)REMOTE_PUSH_REFUSED;

    push_chunk(url, &id, v, 1U, &res);
    return (eRemotePush_t)res;
}

void remote_seen_ref(Str_t *ref, const char *id)
{
    str_reset(ref);
    str_addf(ref, "refs/shared-authority/%s", id);
}

eGsErr_t remote_seen_write(const char *id, const char *url, Str_t *mem_url,
                           unsigned long *mem_at)
{
    const char *args[] = { "config", NULL, NULL, NULL };
    Str_t key = STR_INIT;
    Str_t value = STR_INIT;
    time_t now = time(NULL);
    unsigned long at = (now > (time_t)0) ? (unsigned long)now : 0UL;
    eGsErr_t err;

    str_addf(&key, "shared.%s.authoritySeen", id);
    str_addf(&value, "%lu %s", at, url);
    args[1] = str_cstr(&key);
    args[2] = str_cstr(&value);
    err = git_run(args, 0U, NULL);
    if ((err == GS_OK) && (mem_url != NULL)) {
        str_set(mem_url, url);
    }
    if ((err == GS_OK) && (mem_at != NULL)) {
        *mem_at = at;
    }
    str_free(&value);
    str_free(&key);
    return err;
}

int remote_seen_parse(const char *value, Str_t *url, unsigned long *at)
{
    char *end = NULL;
    unsigned long v;
    int ok = 0;

    str_reset(url);
    *at = 0UL;
    if (!isdigit((unsigned char)value[0])) {
        goto exit;
    }
    v = strtoul(value, &end, 10);
    if ((end != NULL) && (*end == ' ') && remote_url_ok(end + 1)) {
        str_add(url, end + 1);
        *at = v;
        ok = 1;
    }

exit:
    return ok;
}

/* 1 se il genitore numero n del commit e' want; want = NULL: se non c'e'. */
static int parent_is(GitBatch_t *b, const Oid_t *commit, int n, const Oid_t *want)
{
    char hex[OID_HEX_SIZE];
    Str_t name = STR_INIT;
    Oid_t oid;
    eGitObj_t kind;
    int is;

    oid_to_hex(commit, hex);
    str_addf(&name, "%s^%d", hex, n);
    kind = git_batch_query(b, str_cstr(&name), &oid);
    if (want == NULL) {
        is = (kind == GIT_OBJ_MISSING);
    } else {
        is = (kind == GIT_OBJ_COMMIT) && oid_eq(&oid, want);
    }
    str_free(&name);
    return is;
}

/* Il blob "content" di una versione. 1 se c'e'. */
static int content_blob(GitBatch_t *b, const Oid_t *version, Oid_t *blob)
{
    char hex[OID_HEX_SIZE];
    Str_t name = STR_INIT;
    int ok;

    oid_to_hex(version, hex);
    str_addf(&name, "%s:content", hex);
    ok = git_batch_blob(b, str_cstr(&name), blob);
    str_free(&name);
    return ok;
}

int remote_find_own(GitBatch_t *b, const char *url, const char *id,
                    const Oid_t *t, const Oid_t *p2, const AuthBlobs_t *auth,
                    Oid_t *v)
{
    const char *rp[] = { "rev-parse", "--verify", "-q", NULL, NULL };
    Str_t tmp = STR_INIT;
    Str_t del = STR_INIT;
    Str_t out = STR_INIT;
    AuthBlobs_t got;
    Oid_t tip;
    Oid_t theirs;
    Oid_t mine;
    int found = 0;

    /* Ref temporanea di questo processo, cancellata subito (B-SA3). */
    peers_tmp_ref(&tmp, id);
    if (remote_fetch(url, id, str_cstr(&tmp)) != GS_OK) {
        goto exit;
    }
    rp[3] = str_cstr(&tmp);
    if ((git_run(rp, PROC_STDERR_NULL, &out) != GS_OK) ||
        !oid_from_hex(&tip, out.buf, out.len)) {
        goto exit;
    }
    /* i genitori: T, e p2 se c'e' */
    if (!parent_is(b, &tip, 1, t) || !parent_is(b, &tip, 2, p2)) {
        goto exit;
    }
    /* lo stesso contenuto di T */
    if (!content_blob(b, &tip, &theirs) || !content_blob(b, t, &mine) ||
        !oid_eq(&theirs, &mine)) {
        goto exit;
    }
    /* le voci creator, sovereigns e heirs che questo push scriverebbe */
    auth_blobs(b, &tip, &got);
    if ((got.creator.len != 0U) && auth_blobs_eq_all(&got, auth)) {
        *v = tip;
        found = 1;
    }

exit:
    str_addz(&del, str_cstr(&tmp));
    (void)git_delete_refs(&del);
    str_free(&out);
    str_free(&del);
    str_free(&tmp);
    return found;
}

eGsErr_t remote_fetch(const char *url, const char *id, const char *ref)
{
    const char *args[FETCH_ARGS_N];
    Str_t spec = STR_INIT;
    size_t na = add_fetch_args(args);
    eGsErr_t err = GS_ERR_GIT;

    if (remote_url_ok(url)) {
        no_prompt();
        str_addf(&spec, "+refs/shared/%s:%s", id, ref);
        args[na++] = transport(url);
        args[na++] = str_cstr(&spec);
        args[na] = NULL;
        err = git_run(args, PROC_STDERR_NULL, NULL);
    }
    str_free(&spec);
    return err;
}

/*
 * group.c - la visita del gruppo di repo, comune a git-shared-maps (D-123)
 * e git-shared-live (D-149). Vedi group.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "group.h"
#include "mem.h"
#include "sys.h"

/* Forma normale per i confronti: '/', senza '/' finali, minuscole su
 * Windows (come i path dei peer in REQ-F-024). */
void map_norm_path(const char *p, Str_t *out)
{
    char c;

    str_reset(out);
    for (; *p != '\0'; p++) {
        c = (*p == '\\') ? '/' : *p;
#ifdef _WIN32
        if ((c >= 'A') && (c <= 'Z')) {
            c = (char)(c - 'A' + 'a');
        }
#endif
        str_addch(out, c);
    }
    while ((out->len > 1U) && (out->buf[out->len - 1U] == '/')) {
        str_setlen(out, out->len - 1U);
    }
}

MapRepo_t *map_add(Map_t *m, const char *via)
{
    static const PorcRepo_t empty = PORCREPO_INIT;
    MapRepo_t *r;

    m->v = xrealloc(m->v, (m->n + 1U) * sizeof *m->v);
    r = &m->v[m->n];
    m->n++;
    str_init(&r->via);
    str_init(&r->key);
    str_init(&r->top_key);
    str_init(&r->label);
    r->porc = empty;
    r->ok = 0;
    r->dup = 0;
    str_add(&r->via, via);
    map_norm_path(via, &r->key);
    return r;
}

void map_free(Map_t *m)
{
    size_t i;

    for (i = 0U; i < m->n; i++) {
        str_free(&m->v[i].via);
        str_free(&m->v[i].key);
        str_free(&m->v[i].top_key);
        str_free(&m->v[i].label);
        porc_free(&m->v[i].porc);
    }
    free(m->v);
    m->v = NULL;
    m->n = 0U;
}

/* La repo con quel path (in forma normale), o NULL. */
MapRepo_t *map_find(const Map_t *m, const char *path)
{
    Str_t k = STR_INIT;
    MapRepo_t *found = NULL;
    size_t i;

    map_norm_path(path, &k);
    for (i = 0U; (i < m->n) && (found == NULL); i++) {
        if (!m->v[i].dup && (str_eq(&m->v[i].key, str_cstr(&k)) ||
                             str_eq(&m->v[i].top_key, str_cstr(&k)))) {
            found = &m->v[i];
        }
    }
    str_free(&k);
    return found;
}

/* Da visitare: i peer che esistono come repo (non gone ne' unreachable). */
static int peer_worth_visit(const char *state)
{
    return (strcmp(state, "gone") != 0) && (strcmp(state, "unreachable") != 0);
}

/* I peer di r non ancora nella mappa, in coda. */
void map_discover(Map_t *m, size_t ri)
{
    const PorcFile_t *f;
    const char *st;
    const char *path;
    size_t i;

    for (i = 0U; i < m->v[ri].porc.n; i++) {
        f = &m->v[ri].porc.files[i];
        for (st = str_znext(&f->peer_state, NULL),
            path = str_znext(&f->peer_path, NULL);
             (st != NULL) && (path != NULL);
             st = str_znext(&f->peer_state, st),
            path = str_znext(&f->peer_path, path)) {
            if (!peer_worth_visit(st) || (map_find(m, path) != NULL)) {
                continue;
            }
            if (m->n >= MAPS_MAX_REPOS) {
                m->truncated = 1;
                continue;
            }
            (void)map_add(m, path);
        }
    }
}

/* Avvia status in una repo. dir = NULL: la cartella corrente. */
eGsErr_t map_status_start(const char *exe, const char *dir, unsigned flags,
                             Proc_t *p)
{
    const char *args[] = { exe, "status", "--porcelain", "-z", "--peers",
                           "--no-receive", "--vectors", NULL };
    eGsErr_t err = GS_ERR_SYS;

    if ((dir == NULL) || (sys_chdir(dir) == 0)) {
        err = proc_start(p, args, PROC_CLEAN_ENV | flags);
    }
    return err;
}

/* Legge l'uscita di status in r; il codice di uscita in *code. */
void map_status_finish(Proc_t *p, int started, MapRepo_t *r, int *code)
{
    Str_t out = STR_INIT;

    *code = GS_EXIT_FATAL;
    if (started && (proc_collect(p, &out, code) == GS_OK) &&
        porc_parse(out.buf, out.len, &r->porc)) {
        r->ok = 1;
        map_norm_path(str_cstr(&r->porc.top), &r->top_key);
    }
    str_free(&out);
}

/* Segna come doppione una repo gia' raggiunta da un altro path. */
static void mark_dup(Map_t *m, size_t ri)
{
    size_t i;

    for (i = 0U; (i < ri) && !m->v[ri].dup; i++) {
        if (!m->v[i].dup && m->v[i].ok &&
            str_eq(&m->v[i].top_key, str_cstr(&m->v[ri].top_key))) {
            m->v[ri].dup = 1;
        }
    }
}

/*
 * Visita: la repo corrente, poi un livello di peer alla volta. GS_OK se la
 * repo corrente ha risposto; *code e' il codice di status se non ha
 * risposto.
 */
eGsErr_t map_explore(Map_t *m, const char *exe, int follow, int *code)
{
    Proc_t procs[MAPS_PARALLEL];
    int started[MAPS_PARALLEL];
    size_t next;
    size_t end;
    size_t i;
    int c;
    eGsErr_t err = GS_ERR_GIT;

    /* La prima: errori di status a schermo, sono della repo dell'utente. */
    (void)map_add(m, "");
    started[0] = (map_status_start(exe, NULL, 0U, &procs[0]) == GS_OK);
    map_status_finish(&procs[0], started[0], &m->v[0], code);
    if (!m->v[0].ok) {
        goto exit;
    }
    str_reset(&m->v[0].via);
    str_add(&m->v[0].via, str_cstr(&m->v[0].porc.top));
    str_reset(&m->v[0].key);
    str_add(&m->v[0].key, str_cstr(&m->v[0].top_key));
    if (follow) {
        map_discover(m, 0U);
    }
    err = GS_OK;

    for (next = 1U; next < m->n; next = end) {
        end = ((m->n - next) > MAPS_PARALLEL) ? (next + MAPS_PARALLEL) : m->n;
        for (i = next; i < end; i++) {
            started[i - next] = (map_status_start(exe, str_cstr(&m->v[i].via),
                                              PROC_STDERR_NULL,
                                              &procs[i - next]) == GS_OK);
        }
        for (i = next; i < end; i++) {
            map_status_finish(&procs[i - next], started[i - next], &m->v[i], &c);
            if (m->v[i].ok) {
                mark_dup(m, i);
            }
        }
        for (i = next; i < end; i++) {
            if (m->v[i].ok && !m->v[i].dup) {
                map_discover(m, i);
            }
        }
    }

exit:
    return err;
}

/* git-shared accanto a questo eseguibile, se c'e'; altrimenti dal PATH. */
void map_core_exe(Str_t *exe)
{
    Str_t self = STR_INIT;
    FILE *f;
    size_t i;
    size_t cut = 0U;

    str_reset(exe);
    if (sys_self_exe(&self) == GS_OK) {
        for (i = 0U; i < self.len; i++) {
            if ((self.buf[i] == '/') || (self.buf[i] == '\\')) {
                cut = i + 1U;
            }
        }
        str_addn(exe, self.buf, cut);
        str_add(exe, "git-shared" EXE_SUFFIX);
        f = (cut > 0U) ? sys_fopen(str_cstr(exe), "rb") : NULL;
        if (f != NULL) {
            (void)fclose(f);
        } else {
            str_reset(exe);
        }
    }
    if (exe->len == 0U) {
        str_add(exe, "git-shared"); /* dal PATH */
    }
    str_free(&self);
}

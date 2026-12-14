/*
 * events.c - registro degli eventi di una repo (D-149, REQ-F-044).
 * Formato e regole in events.h.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "bounds.h"
#include "events.h"
#include "sys.h"

/*
 * Numero dell'ultimo evento del file `path`, letto dalle righe complete
 * negli ultimi GS_EVENT_LINE_MAX byte. 0 se il file non c'e' o non ha
 * righe che si leggono. *torn = 1 se il file finisce a meta' riga (una
 * scrittura interrotta): la riga dopo va su una riga sua.
 */
static unsigned long long last_number(const char *path, int *torn)
{
    char *buf;
    FILE *f;
    long size;
    long start;
    size_t got;
    size_t i;
    size_t line;
    unsigned long long n;
    unsigned long long last = 0ULL;
    int digits;

    *torn = 0;
    f = sys_fopen(path, "rb");
    if (f == NULL) {
        return 0ULL;
    }
    buf = malloc(GS_EVENT_LINE_MAX + 1U);
    if ((buf == NULL) || (fseek(f, 0L, SEEK_END) != 0)) {
        goto exit;
    }
    size = ftell(f);
    if (size <= 0L) {
        goto exit;
    }
    start = (size > (long)GS_EVENT_LINE_MAX) ? (size - (long)GS_EVENT_LINE_MAX) : 0L;
    if (fseek(f, start, SEEK_SET) != 0) {
        goto exit;
    }
    got = fread(buf, 1U, GS_EVENT_LINE_MAX, f);
    *torn = (got > 0U) && (buf[got - 1U] != '\n');
    /* da meta' riga: si comincia dalla riga dopo */
    i = 0U;
    if (start > 0L) {
        while ((i < got) && (buf[i] != '\n')) {
            i++;
        }
        i++;
    }
    /* righe complete: l'ultima che comincia con un numero */
    while (i < got) {
        line = i;
        while ((i < got) && (buf[i] != '\n')) {
            i++;
        }
        if (i >= got) {
            break; /* riga a meta' (scrittura interrotta) */
        }
        n = 0ULL;
        digits = 0;
        while ((line < i) && (buf[line] >= '0') && (buf[line] <= '9') &&
               (digits < 19)) {
            n = (n * 10ULL) + (unsigned long long)(buf[line] - '0');
            line++;
            digits++;
        }
        if ((digits > 0) && (line < i) && (buf[line] == ' ')) {
            last = n;
        }
        i++;
    }

exit:
    free(buf);
    (void)fclose(f);
    return last;
}

/* Aggiunge GIT_SHARED_ACTOR a out, "-" se manca o e' vuota. */
static void actor(Str_t *out)
{
    char *v = sys_getenv("GIT_SHARED_ACTOR");
    const size_t start = out->len;
    size_t i;
    char c;

    for (i = 0U; (v != NULL) && (v[i] != '\0') && (i < EVENTS_ACTOR_MAX); i++) {
        c = v[i];
        str_addch(out, ((c > ' ') && (c < 0x7F)) ? c : '_');
    }
    if (out->len == start) {
        str_addch(out, '-');
    }
    free(v);
}

void events_add(const char *top, const char *event, const char *id,
                const char *fmt, ...)
{
    Str_t dir = STR_INIT;
    Str_t path = STR_INIT;
    Str_t old = STR_INIT;
    Str_t fields = STR_INIT;
    Str_t line = STR_INIT;
    unsigned long long last;
    va_list ap;
    FILE *f;
    int torn = 0;
    int torn_old = 0;

    str_addf(&dir, "%s/.git", top);
    if (!sys_is_dir(str_cstr(&dir))) {
        goto exit; /* .git file (B-50): niente registro */
    }
    str_add(&dir, "/shared");
    (void)sys_mkdir(str_cstr(&dir));
    str_addf(&path, "%s/events", str_cstr(&dir));
    str_addf(&old, "%s/events.1", str_cstr(&dir));

    last = last_number(str_cstr(&path), &torn);
    if (last == 0ULL) {
        last = last_number(str_cstr(&old), &torn_old); /* appena passato */
    } else if ((last % GS_EVENTS_FILE_MAX) == 0ULL) {
        /* events e' pieno: diventa events.1 */
        if (sys_rename(str_cstr(&path), str_cstr(&old)) != 0) {
            goto exit;
        }
        torn = 0;
    } else {
        /* c'e' posto */
    }

    if (fmt != NULL) {
        va_start(ap, fmt);
        str_vaddf(&fields, fmt, ap);
        va_end(ap);
    }
    if (torn != 0) {
        str_addch(&line, '\n');
    }
    str_addf(&line, "%llu %llu %s %s ", last + 1ULL, sys_now_ms(), event, id);
    actor(&line);
    if (fields.len > 0U) {
        str_addch(&line, ' ');
        str_add_printable(&line, str_cstr(&fields));
    }
    str_addch(&line, '\n');
    if (line.len > GS_EVENT_LINE_MAX) {
        goto exit;
    }
    /* una sola scrittura: il buffer di stdio e' piu' grande della riga */
    f = sys_fopen(str_cstr(&path), "ab");
    if (f != NULL) {
        (void)setvbuf(f, NULL, _IOFBF, GS_EVENT_LINE_MAX);
        (void)fwrite(str_cstr(&line), 1U, line.len, f);
        (void)fclose(f);
    }

exit:
    str_free(&line);
    str_free(&fields);
    str_free(&old);
    str_free(&path);
    str_free(&dir);
}

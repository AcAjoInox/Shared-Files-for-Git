/*
 * out.c - stampa comune (out.h).
 */
#include "out.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"

/* Un'anomalia raccolta. */
typedef struct {
    Str_t head;
    Str_t text;
    Str_t hint; /* comando da lanciare, vuoto se non c'e' */
} Anomaly_t;

static Anomaly_t *s_anom = NULL;
static size_t s_nanom = 0U;
static int s_sections = 0;

size_t out_width(const char *s)
{
    size_t w = 0U;

    for (; *s != '\0'; s++) {
        if ((((unsigned char)*s) & 0xC0U) != 0x80U) {
            w++;
        }
    }
    return w;
}

void out_pad(size_t n)
{
    for (; n > 0U; n--) {
        putchar(' ');
    }
}

void out_cell(eTermColor_t c, const char *s, size_t w)
{
    size_t x = out_width(s);

    term_put(c, s);
    out_pad((w > x) ? (w - x) : 0U);
}

/* Il titolo di una sezione, senza a capo. */
static void section_title(const char *title)
{
    if (s_sections > 0) {
        putchar('\n');
    }
    s_sections++;
    term_put(TC_BOLD, title);
}

void out_section(const char *title, const char *fmt, ...)
{
    va_list ap;

    section_title(title);
    if (fmt[0] != '\0') {
        (void)fputs("  ", stdout);
        va_start(ap, fmt);
        (void)vprintf(fmt, ap);
        va_end(ap);
    }
    putchar('\n');
}

/* Toglie da text un comando finale "(git shared ...)" o
 * "(try git shared ...)" e lo mette in hint. */
static void split_hint(Str_t *text, Str_t *hint)
{
    const char *t = str_cstr(text);
    const char *open = strrchr(t, '(');
    const char *cmd;
    size_t cut;

    if ((open == NULL) || (open == t) || (open[-1] != ' ') ||
        (t[text->len - 1U] != ')')) {
        return;
    }
    cmd = open + 1;
    if (strncmp(cmd, "try ", 4U) == 0) {
        cmd += 4;
    }
    if (strncmp(cmd, "git shared ", 11U) != 0) {
        return;
    }
    str_addn(hint, open + 1, (size_t)((t + text->len - 1U) - (open + 1)));
    cut = (size_t)(open - t) - 1U;
    str_setlen(text, cut);
}

void out_anomaly(const char *head, const char *fmt, ...)
{
    Anomaly_t *a;
    va_list ap;

    s_anom = xrealloc(s_anom, (s_nanom + 1U) * sizeof *s_anom);
    a = &s_anom[s_nanom++];
    str_init(&a->head);
    str_init(&a->text);
    str_init(&a->hint);
    str_add(&a->head, head);
    va_start(ap, fmt);
    str_vaddf(&a->text, fmt, ap);
    va_end(ap);
    split_hint(&a->text, &a->hint);
}

void out_anomalies_print(void)
{
    size_t i;
    size_t k;
    int *done;

    if (s_nanom == 0U) {
        section_title("ANOMALIES");
        (void)fputs("  ", stdout);
        term_put(TC_GREEN, "none");
        putchar('\n');
        return;
    }
    out_section("ANOMALIES", "%u", (unsigned)s_nanom);
    done = xmalloc(s_nanom * sizeof *done);
    for (i = 0U; i < s_nanom; i++) {
        done[i] = 0;
    }
    /* per testa, nell'ordine in cui compaiono */
    for (i = 0U; i < s_nanom; i++) {
        if (done[i]) {
            continue;
        }
        putchar('\n');
        (void)fputs("  ", stdout);
        term_put(TC_RED, "!");
        putchar(' ');
        term_put(TC_BOLD, str_cstr(&s_anom[i].head));
        putchar('\n');
        for (k = i; k < s_nanom; k++) {
            if (done[k] || !str_eq(&s_anom[k].head, str_cstr(&s_anom[i].head))) {
                continue;
            }
            done[k] = 1;
            printf("    %s\n", str_cstr(&s_anom[k].text));
            if (s_anom[k].hint.len > 0U) {
                printf("      %s%s ", tc(TC_DIM), tg(TG_ARROW));
                printf("%s%s%s%s\n", tc(TC_RESET), tc(TC_CYAN),
                       str_cstr(&s_anom[k].hint), tc(TC_RESET));
            }
        }
    }
    free(done);
    for (i = 0U; i < s_nanom; i++) {
        str_free(&s_anom[i].head);
        str_free(&s_anom[i].text);
        str_free(&s_anom[i].hint);
    }
    free(s_anom);
    s_anom = NULL;
    s_nanom = 0U;
}

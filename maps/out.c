/*
 * out.c - stampa comune (out.h).
 */
#include "out.h"

#include <stdarg.h>
#include <stdio.h>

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

void out_anomaly(size_t *count, const char *head, const char *fmt, ...)
{
    va_list ap;

    if (*count == 0U) {
        puts("\nanomalies:");
    }
    (*count)++;
    printf("  %s: ", head);
    va_start(ap, fmt);
    (void)vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}

void out_anomalies_end(size_t count)
{
    if (count == 0U) {
        puts("\nno anomalies");
    }
}

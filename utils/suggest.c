/*
 * suggest.c - suggerimenti per un comando scritto male (vedi suggest.h).
 */
#include <string.h>

#include "suggest.h"

#define COST_EDIT  2U /* inserimento, cancellazione, scambio, sostituzione */
#define COST_NEAR  1U /* sostituzione con un tasto adiacente */

/* Righe della tastiera QWERTY, dall'alto. Sono sfalsate di mezzo tasto:
 * il tasto in colonna c di una riga sta sotto le colonne c e c+1 di quella
 * sopra ('a' sotto 'q' e 'w', 'z' sotto 'a' e 's'). */
static const char *const kb_rows[] = {
    "1234567890-",
    "qwertyuiop",
    "asdfghjkl",
    "zxcvbnm",
};
#define KB_ROWS (sizeof kb_rows / sizeof kb_rows[0])

static char lower(char c)
{
    return ((c >= 'A') && (c <= 'Z')) ? (char)(c - 'A' + 'a') : c;
}

/* Posizione di c sulla tastiera: 1 se c'e'. */
static int kb_pos(char c, size_t *row, size_t *col)
{
    size_t r;
    int found = 0;

    for (r = 0U; (r < KB_ROWS) && !found; r++) {
        const char *p = strchr(kb_rows[r], c);

        if ((c != '\0') && (p != NULL)) {
            *row = r;
            *col = (size_t)(p - kb_rows[r]);
            found = 1;
        }
    }
    return found;
}

/* 1 se a e b (minuscole, diverse) sono tasti adiacenti. */
static int kb_adjacent(char a, char b)
{
    size_t ra, ca, rb, cb;
    int adj = 0;

    if (kb_pos(a, &ra, &ca) && kb_pos(b, &rb, &cb)) {
        if (ra == rb) {
            adj = (ca + 1U == cb) || (cb + 1U == ca);
        } else if (ra + 1U == rb) { /* b nella riga sotto */
            adj = (ca == cb) || (ca == cb + 1U);
        } else if (rb + 1U == ra) { /* a nella riga sotto */
            adj = (cb == ca) || (cb == ca + 1U);
        } else {
            adj = 0;
        }
    }
    return adj;
}

static unsigned sub_cost(char a, char b)
{
    unsigned cost;

    if (lower(a) == lower(b)) {
        cost = 0U; /* anche maiuscola per minuscola (Caps Lock) */
    } else if (kb_adjacent(lower(a), lower(b))) {
        cost = COST_NEAR;
    } else {
        cost = COST_EDIT;
    }
    return cost;
}

static unsigned min2(unsigned x, unsigned y)
{
    return (x < y) ? x : y;
}

unsigned suggest_distance(const char *a, const char *b)
{
    /* Tre righe della matrice: i-2, i-1, i (serve i-2 per lo scambio). */
    static unsigned rows[3][SUGGEST_LEN_MAX + 1U];
    const size_t la = strlen(a);
    const size_t lb = strlen(b);
    unsigned *prev2 = rows[0];
    unsigned *prev = rows[1];
    unsigned *cur = rows[2];
    size_t i, j;

    if ((la > SUGGEST_LEN_MAX) || (lb > SUGGEST_LEN_MAX)) {
        return SUGGEST_FAR;
    }
    for (j = 0U; j <= lb; j++) {
        prev[j] = (unsigned)j * COST_EDIT;
    }
    for (i = 1U; i <= la; i++) {
        unsigned *t;

        cur[0] = (unsigned)i * COST_EDIT;
        for (j = 1U; j <= lb; j++) {
            unsigned d = min2(prev[j] + COST_EDIT, cur[j - 1U] + COST_EDIT);

            d = min2(d, prev[j - 1U] + sub_cost(a[i - 1U], b[j - 1U]));
            if ((i > 1U) && (j > 1U) &&
                (lower(a[i - 1U]) == lower(b[j - 2U])) &&
                (lower(a[i - 2U]) == lower(b[j - 1U])) &&
                (lower(a[i - 1U]) != lower(a[i - 2U]))) {
                d = min2(d, prev2[j - 2U] + COST_EDIT);
            }
            cur[j] = d;
        }
        t = prev2;
        prev2 = prev;
        prev = cur;
        cur = t;
    }
    return prev[lb];
}

size_t suggest_pick(const char *word, const char *const *names, size_t n,
                    size_t *out, size_t out_max)
{
    const size_t wlen = strlen(word);
    const unsigned limit = (unsigned)((2U * wlen) / 3U);
    unsigned best = SUGGEST_FAR;
    size_t nout = 0U;
    size_t prefix = n;
    size_t nprefix = 0U;
    size_t i;

    if ((wlen == 0U) || (out_max == 0U)) {
        return 0U;
    }
    /* Prefisso univoco: "stat" -> status. */
    for (i = 0U; i < n; i++) {
        if (strncmp(names[i], word, wlen) == 0) {
            prefix = i;
            nprefix++;
        }
    }
    if (nprefix == 1U) {
        out[0] = prefix;
        return 1U;
    }
    for (i = 0U; i < n; i++) {
        const unsigned d = suggest_distance(word, names[i]);

        if ((d <= limit) && (d <= best)) {
            if (d < best) {
                best = d;
                nout = 0U;
            }
            if (nout < out_max) {
                out[nout] = i;
                nout++;
            }
        }
    }
    return nout;
}

/*
 * vec.c - il vettore delle versioni per git-shared-maps (vec.h).
 */
#include "vec.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"

void mv_free(MapVec_t *v)
{
    size_t i;

    for (i = 0U; i < v->n; i++) {
        free(v->v[i].author);
    }
    free(v->v);
    v->v = NULL;
    v->n = 0U;
}

static MvAxis_t *mv_find(const MapVec_t *v, const char *axis)
{
    size_t i;

    for (i = 0U; i < v->n; i++) {
        if (strcmp(v->v[i].axis, axis) == 0) {
            return &v->v[i];
        }
    }
    return NULL;
}

int mv_add(MapVec_t *v, const char *axis, unsigned long n, unsigned long at,
           const char *author)
{
    size_t len = strlen(axis);
    MvAxis_t *a;

    if ((len == 0U) || (len > MV_AXIS_MAX) || (v->n >= MV_AXES_MAX) ||
        (strspn(axis, "0123456789abcdef") != len) || (mv_find(v, axis) != NULL)) {
        return 0;
    }
    v->v = xrealloc(v->v, (v->n + 1U) * sizeof *v->v);
    a = &v->v[v->n];
    v->n++;
    (void)memcpy(a->axis, axis, len + 1U);
    a->n = n;
    a->at = at;
    a->author = xstrdup((author != NULL) ? author : "");
    return 1;
}

unsigned long mv_get(const MapVec_t *v, const char *axis)
{
    const MvAxis_t *a = mv_find(v, axis);

    return (a != NULL) ? a->n : 0UL;
}

/* 1 se ogni componente di a e' al piu' quella di b. */
static int mv_le(const MapVec_t *a, const MapVec_t *b)
{
    size_t i;
    int le = 1;

    for (i = 0U; (le != 0) && (i < a->n); i++) {
        if (a->v[i].n > mv_get(b, a->v[i].axis)) {
            le = 0;
        }
    }
    return le;
}

eMvRel_t mv_cmp(const MapVec_t *a, const MapVec_t *b)
{
    int ab = mv_le(a, b);
    int ba = mv_le(b, a);
    eMvRel_t rel;

    if ((ab != 0) && (ba != 0)) {
        rel = MV_EQUAL;
    } else if (ab != 0) {
        rel = MV_BEFORE;
    } else if (ba != 0) {
        rel = MV_AFTER;
    } else {
        rel = MV_DIVERGED;
    }
    return rel;
}

void mv_join(MapVec_t *dst, const MapVec_t *src)
{
    size_t i;

    for (i = 0U; i < src->n; i++) {
        const MvAxis_t *s = &src->v[i];
        MvAxis_t *d = mv_find(dst, s->axis);

        if (d == NULL) {
            (void)mv_add(dst, s->axis, s->n, s->at, s->author);
        } else if ((s->n > d->n) || ((s->n == d->n) && (s->at > d->at))) {
            d->n = s->n;
            d->at = s->at;
        } else {
            /* dst e' gia' il massimo */
        }
    }
}

void mv_meet(MapVec_t *dst, const MapVec_t *src)
{
    size_t i;
    size_t kept = 0U;

    for (i = 0U; i < dst->n; i++) {
        MvAxis_t d = dst->v[i];
        const MvAxis_t *s = mv_find(src, d.axis);

        if (s != NULL) {
            if ((s->n < d.n) || ((s->n == d.n) && (s->at < d.at))) {
                d.n = s->n;
                d.at = s->at;
            }
            dst->v[kept] = d;
            kept++;
        } else {
            free(d.author);
        }
    }
    dst->n = kept;
}

unsigned long mv_ahead(const MapVec_t *a, const MapVec_t *b, MapVec_t *out)
{
    unsigned long sum = 0UL;
    size_t i;

    if (out != NULL) {
        mv_free(out);
    }
    for (i = 0U; i < a->n; i++) {
        unsigned long have = mv_get(b, a->v[i].axis);

        if (a->v[i].n > have) {
            unsigned long d = a->v[i].n - have;

            sum = (d > (ULONG_MAX - sum)) ? ULONG_MAX : (sum + d);
            if (out != NULL) {
                (void)mv_add(out, a->v[i].axis, d, a->v[i].at, a->v[i].author);
            }
        }
    }
    return sum;
}

unsigned long mv_total(const MapVec_t *v)
{
    unsigned long sum = 0UL;
    size_t i;

    for (i = 0U; i < v->n; i++) {
        sum = (v->v[i].n > (ULONG_MAX - sum)) ? ULONG_MAX : (sum + v->v[i].n);
    }
    return sum;
}

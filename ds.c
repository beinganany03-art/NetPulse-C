/* Core data structures: growable array (Samples), sorting, statistics. */
#include "netpulse.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

void samples_init(Samples *s) { s->v = NULL; s->n = s->cap = 0; }

/* Amortised O(1) push: capacity doubles. */
int samples_push(Samples *s, double x)
{
    if (s->n == s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 64;
        double *p = (double *)realloc(s->v, nc * sizeof *p);
        if (!p) return -1;
        s->v = p;
        s->cap = nc;
    }
    s->v[s->n++] = x;
    return 0;
}

void samples_free(Samples *s) { free(s->v); samples_init(s); }

/* Quicksort (median-of-3, recurse on smaller half) + one insertion pass. */
#define SWAP(a, b) do { double _t = (a); (a) = (b); (b) = _t; } while (0)

static void quick(double *a, long lo, long hi)
{
    while (hi - lo > 16) {
        long mid = lo + (hi - lo) / 2;
        if (a[mid] < a[lo]) SWAP(a[mid], a[lo]);
        if (a[hi]  < a[lo]) SWAP(a[hi],  a[lo]);
        if (a[hi]  < a[mid]) SWAP(a[hi], a[mid]);
        double p = a[mid];
        long i = lo, j = hi;
        while (i <= j) {
            while (a[i] < p) i++;
            while (a[j] > p) j--;
            if (i <= j) { SWAP(a[i], a[j]); i++; j--; }
        }
        if (j - lo < hi - i) { quick(a, lo, j); lo = i; }
        else                 { quick(a, i, hi); hi = j; }
    }
}

void sort_doubles(double *a, size_t n)
{
    if (n < 2) return;
    quick(a, 0, (long)n - 1);
    for (size_t i = 1; i < n; i++) {          /* data is nearly sorted now */
        double k = a[i];
        size_t j = i;
        while (j > 0 && a[j - 1] > k) { a[j] = a[j - 1]; j--; }
        a[j] = k;
    }
}

Stats samples_stats(const Samples *s)
{
    Stats st;
    memset(&st, 0, sizeof st);
    if (!s->n) return st;

    double *c = (double *)malloc(s->n * sizeof *c);
    if (!c) return st;
    memcpy(c, s->v, s->n * sizeof *c);
    sort_doubles(c, s->n);

    size_t n = s->n;
    double sum = 0;
    for (size_t i = 0; i < n; i++) sum += c[i];
    st.n = n;
    st.avg = sum / (double)n;
    st.min = c[0];
    st.max = c[n - 1];
    st.median = (n & 1) ? c[n / 2] : (c[n / 2 - 1] + c[n / 2]) / 2.0;
    size_t idx = (size_t)ceil(0.95 * (double)n);
    st.p95 = c[(idx ? idx : 1) - 1];
    double sq = 0;
    for (size_t i = 0; i < n; i++) { double d = c[i] - st.avg; sq += d * d; }
    st.stddev = sqrt(sq / (double)n);
    free(c);
    return st;
}

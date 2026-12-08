#include "series.h"

void series_push(Series *s, float x) {
    s->v[s->head] = x;
    s->head = (s->head + 1) % SERIES_CAP;
    if (s->count < SERIES_CAP) {
        s->count++;
    }
}

void series_clear(Series *s) {
    s->head = 0;
    s->count = 0;
}

size_t series_copy(const Series *s, float *out, size_t cap) {
    size_t n = s->count < cap ? s->count : cap;
    size_t start = (s->head + SERIES_CAP - n) % SERIES_CAP;
    for (size_t i = 0; i < n; i++) {
        out[i] = s->v[(start + i) % SERIES_CAP];
    }
    return n;
}

float series_last(const Series *s, float fallback) {
    if (s->count == 0) {
        return fallback;
    }
    return s->v[(s->head + SERIES_CAP - 1) % SERIES_CAP];
}

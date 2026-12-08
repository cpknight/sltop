#ifndef CP_SERIES_H
#define CP_SERIES_H

#include <stddef.h>
#include <stdint.h>

/* Fixed-size ring of recent samples, newest last. */
#define SERIES_CAP 600

typedef struct {
    float v[SERIES_CAP];
    uint32_t head;
    uint32_t count;
} Series;

void series_push(Series *s, float x);
void series_clear(Series *s);
size_t series_copy(const Series *s, float *out, size_t cap);
float series_last(const Series *s, float fallback);

#endif

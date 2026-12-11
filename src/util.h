#ifndef CP_UTIL_H
#define CP_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} Buf;

void buf_free(Buf *b);
void buf_clear(Buf *b);
bool buf_append(Buf *b, const void *p, size_t n);
bool buf_putc(Buf *b, uint8_t c);
bool buf_puts(Buf *b, const char *s);
bool buf_printf(Buf *b, const char *fmt, ...);

double mono_now(void);
void sleep_ms(int ms);

float clampf(float v, float lo, float hi);
double clampd(double v, double lo, double hi);

/* Smallest round axis maximum (1, 1.2, 1.5, 2, 2.5, 3, 4, 5, 6 or 8 x 10^k)
 * that is >= v. Returns 1 for v <= 0. */
float nice_ceil(float v);

void fmt_bps(char *out, size_t n, double bps);
void fmt_duration(char *out, size_t n, uint64_t seconds);
void fmt_copy(char *dst, size_t dstlen, const char *src);

#endif

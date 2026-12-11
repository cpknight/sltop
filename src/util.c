#include "util.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void buf_free(Buf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void buf_clear(Buf *b) {
    b->len = 0;
}

static bool buf_reserve(Buf *b, size_t extra) {
    size_t need = b->len + extra;
    if (need <= b->cap) {
        return true;
    }
    size_t cap = b->cap ? b->cap : 256;
    while (cap < need) {
        cap *= 2;
    }
    uint8_t *p = realloc(b->data, cap);
    if (!p) {
        return false;
    }
    b->data = p;
    b->cap = cap;
    return true;
}

bool buf_append(Buf *b, const void *p, size_t n) {
    if (n == 0) {
        return true;
    }
    if (!buf_reserve(b, n)) {
        return false;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
    return true;
}

bool buf_putc(Buf *b, uint8_t c) {
    return buf_append(b, &c, 1);
}

bool buf_puts(Buf *b, const char *s) {
    return buf_append(b, s, strlen(s));
}

bool buf_printf(Buf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0 || !buf_reserve(b, (size_t)need + 1)) {
        return false;
    }
    va_start(ap, fmt);
    vsnprintf((char *)b->data + b->len, (size_t)need + 1, fmt, ap);
    va_end(ap);
    b->len += (size_t)need;
    return true;
}

double mono_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void sleep_ms(int ms) {
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

float nice_ceil(float v) {
    if (!(v > 0.0f) || !isfinite(v)) {
        return 1.0f;
    }
    float mag = powf(10.0f, floorf(log10f(v)));
    static const float steps[] = {1.0f, 1.2f, 1.5f, 2.0f, 2.5f, 3.0f, 4.0f, 5.0f, 6.0f, 8.0f, 10.0f};
    for (size_t i = 0; i < sizeof steps / sizeof *steps; i++) {
        if (steps[i] * mag >= v * 0.9999f) {
            return steps[i] * mag;
        }
    }
    return 10.0f * mag;
}

void fmt_bps(char *out, size_t n, double bps) {
    if (bps < 0) {
        bps = 0;
    }
    if (bps < 1000.0) {
        snprintf(out, n, "%.0f bps", bps);
    } else if (bps < 1e6) {
        snprintf(out, n, "%.1f kbps", bps / 1e3);
    } else if (bps < 1e9) {
        snprintf(out, n, "%.1f Mbps", bps / 1e6);
    } else {
        snprintf(out, n, "%.2f Gbps", bps / 1e9);
    }
}

void fmt_duration(char *out, size_t n, uint64_t seconds) {
    uint64_t d = seconds / 86400;
    uint64_t h = (seconds % 86400) / 3600;
    uint64_t m = (seconds % 3600) / 60;
    uint64_t s = seconds % 60;
    if (d) {
        snprintf(out, n, "%llud %lluh %llum", (unsigned long long)d, (unsigned long long)h, (unsigned long long)m);
    } else if (h) {
        snprintf(out, n, "%lluh %llum", (unsigned long long)h, (unsigned long long)m);
    } else if (m) {
        snprintf(out, n, "%llum %llus", (unsigned long long)m, (unsigned long long)s);
    } else {
        snprintf(out, n, "%llus", (unsigned long long)s);
    }
}

void fmt_copy(char *dst, size_t dstlen, const char *src) {
    if (dstlen == 0) {
        return;
    }
    snprintf(dst, dstlen, "%s", src ? src : "");
}

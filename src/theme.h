#ifndef CP_THEME_H
#define CP_THEME_H

#include <stdint.h>

typedef struct {
    uint8_t r, g, b;
} Rgb;

typedef struct {
    const char *name;
    Rgb bg;
    Rgb panel;
    Rgb border;
    Rgb border_hot;
    Rgb text;
    Rgb muted;
    Rgb dim;
    Rgb accent;
    Rgb accent2;
    Rgb accent3;
    Rgb ok;
    Rgb warn;
    Rgb bad;
    Rgb info;
    Rgb ping[3];          /* good -> bad */
    Rgb spark[2];         /* low -> high */
    Rgb heat[6];          /* unobserved, blocked, weak, ok, good, clear */
} Theme;

#define THEME_COUNT 4
extern const Theme THEMES[THEME_COUNT];

Rgb rgb(uint8_t r, uint8_t g, uint8_t b);
Rgb rgb_mix(Rgb a, Rgb b, float t);
Rgb rgb_ramp(const Rgb *stops, int n, float t);

#endif

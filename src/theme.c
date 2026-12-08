#include "theme.h"

#include "util.h"

const Theme THEMES[THEME_COUNT] = {
    {
        /* btop-like default: quiet greys, one green accent, semantic colour
         * reserved for status, latency and the obstruction legend. */
        .name = "btop",
        .bg = {8, 10, 14},
        .panel = {13, 17, 23},
        .border = {43, 49, 57},
        .border_hot = {58, 68, 79},
        .text = {201, 209, 217},
        .muted = {125, 133, 143},
        .dim = {55, 62, 71},
        .accent = {63, 185, 80},
        .accent2 = {88, 166, 255},
        .accent3 = {210, 153, 34},
        .ok = {63, 185, 80},
        .warn = {210, 153, 34},
        .bad = {248, 81, 73},
        .info = {88, 166, 255},
        .ping = {{63, 185, 80}, {210, 153, 34}, {248, 81, 73}},
        .spark = {{31, 111, 235}, {63, 185, 80}},
        .heat = {{17, 22, 28}, {248, 81, 73}, {210, 153, 34}, {187, 187, 50}, {63, 185, 80}, {88, 166, 255}},
    },
    {
        .name = "starlink",
        .bg = {4, 6, 12},
        .panel = {9, 13, 24},
        .border = {35, 52, 86},
        .border_hot = {70, 150, 230},
        .text = {226, 234, 248},
        .muted = {120, 134, 160},
        .dim = {58, 70, 96},
        .accent = {64, 210, 255},
        .accent2 = {150, 120, 255},
        .accent3 = {255, 110, 200},
        .ok = {80, 255, 170},
        .warn = {255, 190, 60},
        .bad = {255, 80, 100},
        .info = {120, 180, 255},
        .ping = {{80, 255, 170}, {255, 200, 70}, {255, 80, 100}},
        .spark = {{60, 120, 255}, {64, 240, 255}},
        .heat = {{22, 28, 44}, {255, 60, 80}, {255, 150, 50}, {240, 220, 80}, {110, 235, 120}, {90, 220, 255}},
    },
    {
        .name = "aurora",
        .bg = {3, 8, 8},
        .panel = {8, 18, 18},
        .border = {24, 70, 64},
        .border_hot = {80, 230, 170},
        .text = {220, 245, 240},
        .muted = {110, 150, 140},
        .dim = {48, 80, 74},
        .accent = {80, 255, 180},
        .accent2 = {200, 120, 255},
        .accent3 = {255, 200, 100},
        .ok = {120, 255, 160},
        .warn = {255, 220, 90},
        .bad = {255, 90, 130},
        .info = {100, 200, 255},
        .ping = {{90, 255, 200}, {200, 255, 120}, {255, 120, 160}},
        .spark = {{40, 160, 200}, {120, 255, 200}},
        .heat = {{20, 34, 32}, {255, 70, 120}, {255, 160, 80}, {230, 240, 110}, {120, 250, 160}, {120, 240, 255}},
    },
    {
        .name = "ember",
        .bg = {10, 5, 4},
        .panel = {22, 11, 9},
        .border = {90, 44, 30},
        .border_hot = {255, 140, 60},
        .text = {250, 236, 226},
        .muted = {160, 120, 104},
        .dim = {96, 64, 52},
        .accent = {255, 150, 60},
        .accent2 = {255, 90, 120},
        .accent3 = {255, 210, 110},
        .ok = {140, 240, 120},
        .warn = {255, 190, 60},
        .bad = {255, 70, 80},
        .info = {255, 170, 110},
        .ping = {{140, 240, 120}, {255, 190, 60}, {255, 70, 80}},
        .spark = {{200, 60, 60}, {255, 180, 80}},
        .heat = {{34, 24, 20}, {255, 60, 70}, {255, 130, 50}, {255, 200, 80}, {190, 240, 110}, {255, 240, 170}},
    },
};

Rgb rgb(uint8_t r, uint8_t g, uint8_t b) {
    Rgb c = {r, g, b};
    return c;
}

Rgb rgb_mix(Rgb a, Rgb b, float t) {
    t = clampf(t, 0.0f, 1.0f);
    Rgb c = {
        (uint8_t)(a.r + (b.r - a.r) * t + 0.5f),
        (uint8_t)(a.g + (b.g - a.g) * t + 0.5f),
        (uint8_t)(a.b + (b.b - a.b) * t + 0.5f),
    };
    return c;
}

Rgb rgb_ramp(const Rgb *stops, int n, float t) {
    if (n <= 1) {
        return stops[0];
    }
    t = clampf(t, 0.0f, 1.0f) * (float)(n - 1);
    int i = (int)t;
    if (i >= n - 1) {
        return stops[n - 1];
    }
    return rgb_mix(stops[i], stops[i + 1], t - (float)i);
}


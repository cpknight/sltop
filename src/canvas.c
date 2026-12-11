#include "canvas.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define BRAILLE_BASE 0x2800u

static const uint8_t BRAILLE_BIT[2][4] = {
    {0x01, 0x02, 0x04, 0x40},
    {0x08, 0x10, 0x20, 0x80},
};

static const uint32_t SPARK_LEVELS = 8;

typedef struct {
    char c;
    int w;
    const char *rows[5];
} BigGlyph;

static const BigGlyph BIG_GLYPHS[] = {
    {'0', 3, {"###", "# #", "# #", "# #", "###"}},
    {'1', 3, {"## ", " # ", " # ", " # ", "###"}},
    {'2', 3, {"###", "  #", "###", "#  ", "###"}},
    {'3', 3, {"###", "  #", "###", "  #", "###"}},
    {'4', 3, {"# #", "# #", "###", "  #", "  #"}},
    {'5', 3, {"###", "#  ", "###", "  #", "###"}},
    {'6', 3, {"###", "#  ", "###", "# #", "###"}},
    {'7', 3, {"###", "  #", "  #", "  #", "  #"}},
    {'8', 3, {"###", "# #", "###", "# #", "###"}},
    {'9', 3, {"###", "# #", "###", "  #", "###"}},
    {'.', 1, {" ", " ", " ", " ", "#"}},
    {'-', 3, {"   ", "   ", "###", "   ", "   "}},
    {' ', 2, {"  ", "  ", "  ", "  ", "  "}},
};

static const BigGlyph *big_glyph(char c) {
    for (size_t i = 0; i < sizeof BIG_GLYPHS / sizeof *BIG_GLYPHS; i++) {
        if (BIG_GLYPHS[i].c == c) {
            return &BIG_GLYPHS[i];
        }
    }
    return &BIG_GLYPHS[12];
}

static size_t utf8_encode(uint32_t cp, char *o) {
    if (cp < 0x80) {
        o[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        o[0] = (char)(0xC0 | (cp >> 6));
        o[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (char)(0xE0 | (cp >> 12));
        o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (cp >> 18));
    o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* Decode one UTF-8 code point; returns bytes consumed (>=1). */
static size_t utf8_decode(const char *s, uint32_t *cp) {
    const unsigned char *u = (const unsigned char *)s;
    if (u[0] < 0x80) {
        *cp = u[0];
        return 1;
    }
    if ((u[0] & 0xE0) == 0xC0 && (u[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(u[0] & 0x1F) << 6) | (u[1] & 0x3F);
        return 2;
    }
    if ((u[0] & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(u[0] & 0x0F) << 12) | ((uint32_t)(u[1] & 0x3F) << 6) | (u[2] & 0x3F);
        return 3;
    }
    if ((u[0] & 0xF8) == 0xF0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80 && (u[3] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(u[0] & 0x07) << 18) | ((uint32_t)(u[1] & 0x3F) << 12) |
              ((uint32_t)(u[2] & 0x3F) << 6) | (u[3] & 0x3F);
        return 4;
    }
    *cp = '?';
    return 1;
}

bool cv_init(Canvas *c, int w, int h) {
    memset(c, 0, sizeof *c);
    c->w = w;
    c->h = h;
    size_t n = (size_t)w * (size_t)h;
    c->cur = calloc(n ? n : 1, sizeof(Cell));
    c->prev = calloc(n ? n : 1, sizeof(Cell));
    if (!c->cur || !c->prev) {
        cv_free(c);
        return false;
    }
    cv_invalidate(c);
    return true;
}

void cv_free(Canvas *c) {
    free(c->cur);
    free(c->prev);
    memset(c, 0, sizeof *c);
}

bool cv_resize(Canvas *c, int w, int h) {
    if (w == c->w && h == c->h) {
        return true;
    }
    cv_free(c);
    return cv_init(c, w, h);
}

void cv_clear(Canvas *c, Rgb bg) {
    size_t n = (size_t)c->w * (size_t)c->h;
    for (size_t i = 0; i < n; i++) {
        c->cur[i].cp = ' ';
        c->cur[i].fg = bg;
        c->cur[i].bg = bg;
        c->cur[i].attr = 0;
    }
}

void cv_invalidate(Canvas *c) {
    size_t n = (size_t)c->w * (size_t)c->h;
    for (size_t i = 0; i < n; i++) {
        c->prev[i].cp = 0xFFFFFFFFu;
    }
}

void cv_put(Canvas *c, int x, int y, uint32_t cp, Rgb fg, Rgb bg, uint8_t attr) {
    if (x < 0 || y < 0 || x >= c->w || y >= c->h) {
        return;
    }
    Cell *cell = &c->cur[(size_t)y * c->w + x];
    cell->cp = cp;
    cell->fg = fg;
    cell->bg = bg;
    cell->attr = attr;
}

void cv_fill(Canvas *c, Rect r, Rgb bg) {
    for (int y = r.y; y < r.y + r.h; y++) {
        for (int x = r.x; x < r.x + r.w; x++) {
            cv_put(c, x, y, ' ', bg, bg, 0);
        }
    }
}

int cv_text_width(const char *s) {
    int n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p & 0xC0) != 0x80) {
            n++;
        }
    }
    return n;
}

void cv_clip(char *dst, size_t cap, const char *src, int cols) {
    if (!cap) {
        return;
    }
    size_t i = 0;
    int n = 0;
    while (src[i] && n < cols) {
        uint32_t cp;
        size_t len = utf8_decode(src + i, &cp);
        if (i + len >= cap) {
            break;
        }
        i += len;
        n++;
    }
    memcpy(dst, src, i);
    dst[i] = '\0';
}

int cv_text(Canvas *c, int x, int y, const char *s, Rgb fg, Rgb bg, uint8_t attr) {
    int n = 0;
    while (*s) {
        uint32_t cp;
        s += utf8_decode(s, &cp);
        cv_put(c, x + n, y, cp, fg, bg, attr);
        n++;
    }
    return n;
}

int cv_textf(Canvas *c, int x, int y, Rgb fg, Rgb bg, uint8_t attr, const char *fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    return cv_text(c, x, y, tmp, fg, bg, attr);
}

int cv_text_wrap(Canvas *c, int x, int y, int width, int max_lines, const char *s, Rgb fg, Rgb bg) {
    if (width < 1 || max_lines < 1 || !s) {
        return 0;
    }
    int lines = 0;
    while (*s && lines < max_lines) {
        while (*s == ' ') {
            s++;
        }
        if (!*s) {
            break;
        }
        const char *start = s;
        const char *brk = NULL;
        int col = 0;
        const char *p = s;
        while (*p && col < width) {
            if (*p == ' ') {
                brk = p;
            }
            uint32_t cp;
            p += utf8_decode(p, &cp);
            col++;
        }
        const char *end = (!*p || *p == ' ' || !brk || brk <= start) ? p : brk;
        char tmp[256];
        size_t len = (size_t)(end - start);
        if (len > sizeof tmp - 1) {
            len = sizeof tmp - 1;
        }
        memcpy(tmp, start, len);
        tmp[len] = '\0';
        cv_text(c, x, y + lines, tmp, fg, bg, 0);
        lines++;
        s = end;
    }
    return lines;
}

void cv_hline(Canvas *c, int x, int y, int w, uint32_t cp, Rgb fg, Rgb bg) {
    for (int i = 0; i < w; i++) {
        cv_put(c, x + i, y, cp, fg, bg, 0);
    }
}

void cv_vline(Canvas *c, int x, int y, int h, uint32_t cp, Rgb fg, Rgb bg) {
    for (int i = 0; i < h; i++) {
        cv_put(c, x, y + i, cp, fg, bg, 0);
    }
}

void cv_box(Canvas *c, Rect r, Rgb border, Rgb bg, bool rounded) {
    if (r.w < 2 || r.h < 2) {
        return;
    }
    uint32_t tl = rounded ? 0x256D : 0x250C;
    uint32_t tr = rounded ? 0x256E : 0x2510;
    uint32_t bl = rounded ? 0x2570 : 0x2514;
    uint32_t br = rounded ? 0x256F : 0x2518;
    cv_fill(c, r, bg);
    cv_hline(c, r.x + 1, r.y, r.w - 2, 0x2500, border, bg);
    cv_hline(c, r.x + 1, r.y + r.h - 1, r.w - 2, 0x2500, border, bg);
    cv_vline(c, r.x, r.y + 1, r.h - 2, 0x2502, border, bg);
    cv_vline(c, r.x + r.w - 1, r.y + 1, r.h - 2, 0x2502, border, bg);
    cv_put(c, r.x, r.y, tl, border, bg, 0);
    cv_put(c, r.x + r.w - 1, r.y, tr, border, bg, 0);
    cv_put(c, r.x, r.y + r.h - 1, bl, border, bg, 0);
    cv_put(c, r.x + r.w - 1, r.y + r.h - 1, br, border, bg, 0);
}

void cv_gradient_text(Canvas *c, int x, int y, const char *s, const Rgb *stops, int nstops, Rgb bg, uint8_t attr) {
    int len = cv_text_width(s);
    int i = 0;
    while (*s) {
        uint32_t cp;
        s += utf8_decode(s, &cp);
        float t = len > 1 ? (float)i / (float)(len - 1) : 0.0f;
        cv_put(c, x + i, y, cp, rgb_ramp(stops, nstops, t), bg, attr);
        i++;
    }
}

int cv_big_width(const char *s) {
    int w = 0;
    for (const char *p = s; *p; p++) {
        w += big_glyph(*p)->w + 1;
    }
    return w > 0 ? w - 1 : 0;
}

void cv_big_text(Canvas *c, int x, int y, const char *s, Rgb fg, Rgb bg) {
    for (const char *p = s; *p; p++) {
        const BigGlyph *g = big_glyph(*p);
        for (int r = 0; r < 5; r++) {
            for (int col = 0; col < g->w; col++) {
                bool on = g->rows[r][col] == '#';
                cv_put(c, x + col, y + r, on ? 0x2588u : ' ', on ? fg : bg, bg, 0);
            }
        }
        x += g->w + 1;
    }
}

void cv_sparkline(Canvas *c, Rect r, const float *v, size_t n, float lo, float hi,
                  const Rgb *stops, int nstops, Rgb bg) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    float span = hi - lo;
    if (span <= 0.0f) {
        span = 1.0f;
    }
    /* Newest sample sits at the right edge; with fewer samples than columns
     * the trace grows in from the right instead of stretching. */
    size_t shown = n < (size_t)r.w ? n : (size_t)r.w;
    int first_col = r.w - (int)shown;
    for (int col = 0; col < r.w; col++) {
        float value = 0.0f;
        bool have = col >= first_col && shown > 0;
        if (have) {
            size_t k = (size_t)(col - first_col);
            size_t idx = shown > 1 ? (size_t)((double)k * (double)(shown - 1) / (double)(shown > 1 ? shown - 1 : 1)) : 0;
            size_t src = n - shown + idx;
            if (src >= n) {
                src = n - 1;
            }
            value = v[src];
        }
        float t = clampf((value - lo) / span, 0.0f, 1.0f);
        int total = have ? (int)(t * (float)r.h * (float)SPARK_LEVELS + 0.5f) : 0;
        Rgb fg = rgb_ramp(stops, nstops, t);
        for (int row = 0; row < r.h; row++) {
            int from_bottom = r.h - 1 - row;
            int cell = total - from_bottom * (int)SPARK_LEVELS;
            if (cell <= 0) {
                cv_put(c, r.x + col, r.y + row, ' ', bg, bg, 0);
            } else if (cell >= (int)SPARK_LEVELS) {
                cv_put(c, r.x + col, r.y + row, 0x2588u, fg, bg, 0);
            } else {
                cv_put(c, r.x + col, r.y + row, 0x2580u + (uint32_t)cell, fg, bg, 0);
            }
        }
    }
}

int graph_columns(GraphStyle style, int w) {
    return style == GRAPH_BRAILLE ? w * 2 : w;
}

void graph_resample(const float *v, size_t n, size_t span, int cols, Resample mode, float *out) {
    if (cols <= 0) {
        return;
    }
    if (span == 0) {
        span = 1;
    }
    if (n > span) {
        v += n - span;
        n = span;
    }
    /* Sample k sits at time slot span - n + k; column j covers slots
     * [j*span/cols, (j+1)*span/cols), widened to one slot when zoomed in. */
    size_t first = span - n;
    for (int j = 0; j < cols; j++) {
        size_t a = (size_t)((double)j * (double)span / (double)cols);
        size_t b = (size_t)((double)(j + 1) * (double)span / (double)cols);
        if (b <= a) {
            b = a + 1;
        }
        float acc = NAN;
        double sum = 0;
        int count = 0;
        for (size_t t = a; t < b && t < span; t++) {
            if (t < first) {
                continue;
            }
            float x = v[t - first];
            if (!isfinite(x)) {
                continue;
            }
            if (mode == RESAMPLE_MAX) {
                acc = isnan(acc) || x > acc ? x : acc;
            } else {
                sum += x;
            }
            count++;
        }
        if (mode == RESAMPLE_MEAN) {
            acc = count ? (float)(sum / count) : NAN;
        }
        out[j] = acc;
    }
}

/* Height in sub-cell units; any value above the baseline shows at least one. */
static int graph_units(float v, const GraphOpts *o, int units) {
    if (!isfinite(v) || v <= o->lo) {
        return 0;
    }
    float span = o->hi - o->lo;
    if (span <= 0) {
        return units;
    }
    int u = (int)lroundf((v - o->lo) / span * (float)units);
    if (u < 1) {
        u = 1;
    }
    return u > units ? units : u;
}

/* Colour for cell row `level` (0 = nearest the baseline) of `rows`. */
static Rgb graph_row_color(const GraphOpts *o, int level, int rows) {
    float val = o->lo + (o->hi - o->lo) * ((float)level + 0.5f) / (float)rows;
    float cspan = o->color_hi - o->color_lo;
    float t = cspan > 0 ? (val - o->color_lo) / cspan : 1.0f;
    return rgb_ramp(o->stops, o->nstops, t);
}

void cv_graph(Canvas *c, Rect r, const float *v, size_t n, size_t span, const GraphOpts *o) {
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    int cols = graph_columns(o->style, r.w);
    float *col = malloc(sizeof(float) * (size_t)cols);
    if (!col) {
        return;
    }
    graph_resample(v, n, span, cols, RESAMPLE_MAX, col);

    for (int cy = 0; cy < r.h; cy++) {
        /* `level` counts cell rows away from the baseline. */
        int level = o->down ? cy : r.h - 1 - cy;
        Rgb fg = graph_row_color(o, level, r.h);
        for (int cx = 0; cx < r.w; cx++) {
            int x = r.x + cx, y = r.y + cy;
            if (o->style == GRAPH_BRAILLE) {
                uint8_t bits = 0;
                for (int sub = 0; sub < 2; sub++) {
                    int filled = graph_units(col[cx * 2 + sub], o, r.h * 4) - level * 4;
                    if (filled > 4) {
                        filled = 4;
                    }
                    for (int d = 0; d < filled; d++) {
                        int dot_row = o->down ? d : 3 - d;
                        bits |= BRAILLE_BIT[sub][dot_row];
                    }
                }
                if (bits) {
                    cv_put(c, x, y, BRAILLE_BASE + bits, fg, o->bg, 0);
                } else {
                    cv_put(c, x, y, ' ', o->bg, o->bg, 0);
                }
            } else {
                int filled = graph_units(col[cx], o, r.h * 8) - level * 8;
                if (filled <= 0) {
                    cv_put(c, x, y, ' ', o->bg, o->bg, 0);
                } else if (filled >= 8) {
                    cv_put(c, x, y, 0x2588u, fg, o->bg, 0);
                } else if (!o->down) {
                    cv_put(c, x, y, 0x2580u + (uint32_t)filled, fg, o->bg, 0);
                } else {
                    /* No "upper n/8" glyphs exist: draw the empty lower part
                     * in the background colour over a filled cell. */
                    cv_put(c, x, y, 0x2580u + (uint32_t)(8 - filled), o->bg, fg, 0);
                }
            }
        }
    }
    free(col);
}

BrailleGrid *bg_new(int w, int h) {
    BrailleGrid *g = calloc(1, sizeof *g);
    if (!g) {
        return NULL;
    }
    g->w = w;
    g->h = h;
    g->bits = calloc((size_t)w * h, 1);
    g->colors = calloc((size_t)w * h, sizeof(Rgb));
    if (!g->bits || !g->colors) {
        bg_free(g);
        return NULL;
    }
    return g;
}

void bg_free(BrailleGrid *g) {
    if (!g) {
        return;
    }
    free(g->bits);
    free(g->colors);
    free(g);
}

void bg_set(BrailleGrid *g, int dx, int dy, Rgb color) {
    if (dx < 0 || dy < 0 || dx >= g->w * 2 || dy >= g->h * 4) {
        return;
    }
    int cx = dx / 2;
    int cy = dy / 4;
    size_t idx = (size_t)cy * g->w + cx;
    g->bits[idx] |= BRAILLE_BIT[dx % 2][dy % 4];
    g->colors[idx] = color;
}

void bg_line(BrailleGrid *g, int x0, int y0, int x1, int y1, Rgb color) {
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        bg_set(g, x0, y0, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void bg_draw(Canvas *c, Rect r, const BrailleGrid *g, Rgb bg) {
    for (int y = 0; y < g->h && y < r.h; y++) {
        for (int x = 0; x < g->w && x < r.w; x++) {
            size_t idx = (size_t)y * g->w + x;
            uint8_t bits = g->bits[idx];
            if (bits) {
                cv_put(c, r.x + x, r.y + y, BRAILLE_BASE + bits, g->colors[idx], bg, 0);
            } else {
                cv_put(c, r.x + x, r.y + y, ' ', bg, bg, 0);
            }
        }
    }
}

static int rgb_to_256(Rgb c) {
    int r = c.r, g = c.g, b = c.b;
    if (abs(r - g) < 10 && abs(g - b) < 10) {
        if (r < 8) return 16;
        if (r > 248) return 231;
        return 232 + (r - 8) * 24 / 248;
    }
    int ri = (r * 5 + 127) / 255;
    int gi = (g * 5 + 127) / 255;
    int bi = (b * 5 + 127) / 255;
    return 16 + 36 * ri + 6 * gi + bi;
}

static void emit_color(Buf *out, bool fg, Rgb c, bool truecolor) {
    if (truecolor) {
        buf_printf(out, "\x1b[%d;2;%d;%d;%dm", fg ? 38 : 48, c.r, c.g, c.b);
    } else {
        buf_printf(out, "\x1b[%d;5;%dm", fg ? 38 : 48, rgb_to_256(c));
    }
}

static bool cell_same(const Cell *a, const Cell *b) {
    return a->cp == b->cp && a->attr == b->attr &&
           a->fg.r == b->fg.r && a->fg.g == b->fg.g && a->fg.b == b->fg.b &&
           a->bg.r == b->bg.r && a->bg.g == b->bg.g && a->bg.b == b->bg.b;
}

void cv_flush_ansi(Canvas *c, Buf *out, bool truecolor) {
    int cx = -1, cy = -1;
    Cell state = {0};
    bool need_style = true;

    for (int y = 0; y < c->h; y++) {
        for (int x = 0; x < c->w; x++) {
            size_t i = (size_t)y * c->w + x;
            const Cell *n = &c->cur[i];
            if (cell_same(n, &c->prev[i])) {
                continue;
            }
            if (cx != x || cy != y) {
                buf_printf(out, "\x1b[%d;%dH", y + 1, x + 1);
            }
            if (need_style || n->attr != state.attr) {
                buf_puts(out, "\x1b[0m");
                if (n->attr & ATTR_BOLD) {
                    buf_puts(out, "\x1b[1m");
                }
                state.attr = n->attr;
                need_style = true;
            }
            if (need_style || n->fg.r != state.fg.r || n->fg.g != state.fg.g || n->fg.b != state.fg.b) {
                emit_color(out, true, n->fg, truecolor);
                state.fg = n->fg;
            }
            if (need_style || n->bg.r != state.bg.r || n->bg.g != state.bg.g || n->bg.b != state.bg.b) {
                emit_color(out, false, n->bg, truecolor);
                state.bg = n->bg;
            }
            need_style = false;
            char enc[4];
            size_t len = utf8_encode(n->cp, enc);
            buf_append(out, enc, len);
            cx = x + 1;
            cy = y;
        }
    }
    if (out->len) {
        buf_puts(out, "\x1b[0m");
    }
    memcpy(c->prev, c->cur, (size_t)c->w * c->h * sizeof(Cell));
}

void cv_dump_json(const Canvas *c, FILE *out) {
    fprintf(out, "{\"w\":%d,\"h\":%d,\"rows\":[", c->w, c->h);
    for (int y = 0; y < c->h; y++) {
        if (y) {
            fputc(',', out);
        }
        fputc('[', out);
        for (int x = 0; x < c->w; x++) {
            const Cell *cell = &c->cur[(size_t)y * c->w + x];
            fprintf(out, "%s[%u,%d,%d,%d,%d,%d,%d,%d]", x ? "," : "", cell->cp, cell->fg.r, cell->fg.g, cell->fg.b,
                    cell->bg.r, cell->bg.g, cell->bg.b, cell->attr);
        }
        fputc(']', out);
    }
    fprintf(out, "]}\n");
}

void cv_dump_text(const Canvas *c, FILE *out) {
    for (int y = 0; y < c->h; y++) {
        int last = c->w - 1;
        while (last >= 0 && c->cur[(size_t)y * c->w + last].cp == ' ') {
            last--;
        }
        for (int x = 0; x <= last; x++) {
            char enc[4];
            size_t len = utf8_encode(c->cur[(size_t)y * c->w + x].cp, enc);
            fwrite(enc, 1, len, out);
        }
        fputc('\n', out);
    }
}

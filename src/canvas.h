#ifndef CP_CANVAS_H
#define CP_CANVAS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "theme.h"
#include "util.h"

/* A character-cell framebuffer. Drawing functions write into `cur`;
 * cv_flush_ansi() emits only the cells that changed since the last flush. */

enum {
    ATTR_BOLD = 1,
};

typedef struct {
    uint32_t cp;
    Rgb fg;
    Rgb bg;
    uint8_t attr;
} Cell;

typedef struct {
    int x, y, w, h;
} Rect;

typedef struct {
    int w, h;
    Cell *cur;
    Cell *prev;
} Canvas;

typedef struct {
    int w, h;          /* in character cells */
    uint8_t *bits;     /* h*w braille bitmasks */
    Rgb *colors;       /* per-cell colour */
} BrailleGrid;

bool cv_init(Canvas *c, int w, int h);
void cv_free(Canvas *c);
bool cv_resize(Canvas *c, int w, int h);
void cv_clear(Canvas *c, Rgb bg);
void cv_invalidate(Canvas *c);

void cv_put(Canvas *c, int x, int y, uint32_t cp, Rgb fg, Rgb bg, uint8_t attr);
void cv_fill(Canvas *c, Rect r, Rgb bg);
int cv_text(Canvas *c, int x, int y, const char *s, Rgb fg, Rgb bg, uint8_t attr);
int cv_text_width(const char *s);
int cv_textf(Canvas *c, int x, int y, Rgb fg, Rgb bg, uint8_t attr, const char *fmt, ...);
int cv_text_wrap(Canvas *c, int x, int y, int width, int max_lines, const char *s, Rgb fg, Rgb bg);
void cv_hline(Canvas *c, int x, int y, int w, uint32_t cp, Rgb fg, Rgb bg);
void cv_vline(Canvas *c, int x, int y, int h, uint32_t cp, Rgb fg, Rgb bg);
void cv_box(Canvas *c, Rect r, Rgb border, Rgb bg, bool rounded);
void cv_gradient_text(Canvas *c, int x, int y, const char *s, const Rgb *stops, int nstops, Rgb bg, uint8_t attr);
void cv_big_text(Canvas *c, int x, int y, const char *s, Rgb fg, Rgb bg);
int cv_big_width(const char *s);

void cv_sparkline(Canvas *c, Rect r, const float *v, size_t n, float lo, float hi,
                  const Rgb *stops, int nstops, Rgb bg);

BrailleGrid *bg_new(int w, int h);
void bg_free(BrailleGrid *g);
void bg_set(BrailleGrid *g, int dx, int dy, Rgb color);
void bg_line(BrailleGrid *g, int x0, int y0, int x1, int y1, Rgb color);
void bg_draw(Canvas *c, Rect r, const BrailleGrid *g, Rgb bg);

void cv_flush_ansi(Canvas *c, Buf *out, bool truecolor);
void cv_dump_text(const Canvas *c, FILE *out);
void cv_dump_json(const Canvas *c, FILE *out);

#endif

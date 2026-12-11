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
/* Copy at most `cols` columns of UTF-8 text into dst. */
void cv_clip(char *dst, size_t cap, const char *src, int cols);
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

/* btop-style time-series graphs. Samples are oldest first; the newest sits at
 * the right edge and `span` samples fill the full width, so graphs with the
 * same span line up in time. Each column shows the bucket's maximum (or
 * mean), so a one-second spike never vanishes when 900 samples share 60
 * columns. Areas are filled solid from the baseline: no dithering. */
typedef enum {
    GRAPH_BRAILLE, /* 2 columns x 4 rows of resolution per cell */
    GRAPH_BLOCK,   /* 1 column x 8 rows per cell, eighth blocks */
    GRAPH_STYLE_COUNT,
} GraphStyle;

typedef enum {
    RESAMPLE_MAX,
    RESAMPLE_MEAN,
} Resample;

typedef struct {
    GraphStyle style;
    float lo, hi;            /* value range mapped onto the rect height */
    bool down;               /* grow from the top edge instead of the bottom */
    const Rgb *stops;        /* colour ramp, picked by the value each row stands for */
    int nstops;
    float color_lo, color_hi;
    Rgb bg;
} GraphOpts;

/* Columns of resolution a graph of `w` cells has in `style`. */
int graph_columns(GraphStyle style, int w);
/* Fill out[0..cols) with one value per column; NAN where no finite sample. */
void graph_resample(const float *v, size_t n, size_t span, int cols, Resample mode, float *out);
void cv_graph(Canvas *c, Rect r, const float *v, size_t n, size_t span, const GraphOpts *o);

BrailleGrid *bg_new(int w, int h);
void bg_free(BrailleGrid *g);
void bg_set(BrailleGrid *g, int dx, int dy, Rgb color);
void bg_line(BrailleGrid *g, int x0, int y0, int x1, int y1, Rgb color);
void bg_draw(Canvas *c, Rect r, const BrailleGrid *g, Rgb bg);

void cv_flush_ansi(Canvas *c, Buf *out, bool truecolor);
void cv_dump_text(const Canvas *c, FILE *out);
void cv_dump_json(const Canvas *c, FILE *out);

#endif

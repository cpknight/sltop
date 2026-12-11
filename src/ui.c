#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dish.h"
#include "term.h"
#include "util.h"

#define FLASH_SECONDS 2.5
#define SPAN 900      /* seconds shown by every time graph: the dish's 15 min */
#define GUTTER 5      /* y-axis label column inside graph panels */
#define LEFT_MIN 42
#define LEFT_MAX 50
#define SKY_INFO_W 17 /* text beside the sky map */

/* ---------- small helpers ---------- */

static const Theme *theme_of(const UiState *ui) {
    return &THEMES[ui->theme % THEME_COUNT];
}

static Rect rect(int x, int y, int w, int h) {
    Rect r = {x, y, w, h};
    return r;
}

/* btop-style frame: rounded corners, the title set into the top border
 * between ┐ and ┌. */
static void panel(Canvas *c, Rect r, const Theme *t, const char *title, bool hot) {
    Rgb border = hot ? t->border_hot : t->border;
    cv_box(c, r, border, t->panel, true);
    int tw = cv_text_width(title);
    if (title && r.w > tw + 6) {
        cv_put(c, r.x + 1, r.y, 0x2510u, border, t->panel, 0);
        cv_text(c, r.x + 2, r.y, title, t->text, t->panel, ATTR_BOLD);
        cv_put(c, r.x + 2 + tw, r.y, 0x250Cu, border, t->panel, 0);
    }
}

/* ┐text┌ in a top border, or ┘text└ in a bottom one, starting at x. */
static void border_label(Canvas *c, int x, int y, bool bottom, const char *s, Rgb col, uint8_t attr, const Theme *t) {
    cv_put(c, x, y, bottom ? 0x2518u : 0x2510u, t->border, t->panel, 0);
    x += 1 + cv_text(c, x + 1, y, s, col, t->panel, attr);
    cv_put(c, x, y, bottom ? 0x2514u : 0x250Cu, t->border, t->panel, 0);
}

/* Muted text after a panel's title, e.g. "LATENCY dish → PoP". */
static void panel_sub(Canvas *c, Rect r, const Theme *t, const char *title, const char *sub, const char *shorter,
                      int max_w) {
    int x = r.x + 4 + cv_text_width(title);
    const char *pick = sub;
    if (cv_text_width(pick) > max_w) {
        pick = shorter;
    }
    if (!pick || cv_text_width(pick) > max_w || x + cv_text_width(pick) + 3 >= r.x + r.w - 2) {
        return;
    }
    border_label(c, x, r.y, false, pick, t->muted, 0, t);
}

/* Text on the right of a panel's top border. Returns its x, or -1. */
static int panel_tag(Canvas *c, Rect r, const Theme *t, const char *s, Rgb col, uint8_t attr) {
    int w = cv_text_width(s);
    int x = r.x + r.w - 3 - w;
    if (x < r.x + 4) {
        return -1;
    }
    border_label(c, x - 1, r.y, false, s, col, attr, t);
    return x - 1;
}

static int kv(Canvas *c, int x, int y, int label_w, const char *label, const char *value, Rgb vcol, const Theme *t) {
    cv_text(c, x, y, label, t->muted, t->panel, 0);
    int lw = cv_text_width(label);
    if (label_w <= lw) {
        label_w = lw + 1;
    }
    return x + label_w + cv_text(c, x + label_w, y, value, vcol, t->panel, 0);
}

/* kv() that clips the value at `right`. */
static void kv_fit(Canvas *c, int x, int y, int label_w, int right, const char *label, const char *value, Rgb vcol,
                   const Theme *t) {
    int room = right - x - label_w;
    if (room < 2) {
        return;
    }
    char fit[96];
    cv_clip(fit, sizeof fit, value, room);
    kv(c, x, y, label_w, label, fit, vcol, t);
}

static void bar_gauge(Canvas *c, int x, int y, int w, float frac, const Theme *t, Rgb lo, Rgb hi) {
    frac = clampf(frac, 0.0f, 1.0f);
    int eighths = (int)(frac * (float)w * 8.0f + 0.5f);
    for (int i = 0; i < w; i++) {
        int cell = eighths - i * 8;
        Rgb col = rgb_mix(lo, hi, w > 1 ? (float)i / (float)(w - 1) : 1.0f);
        if (cell >= 8) {
            cv_put(c, x + i, y, 0x2588u, col, t->panel, 0);
        } else if (cell > 0) {
            cv_put(c, x + i, y, 0x2588u + (uint32_t)(8 - cell), col, t->panel, 0);
        } else {
            cv_put(c, x + i, y, 0x2500u, t->dim, t->panel, 0);
        }
    }
}

static void split_vertical(int total, const int *min, const int *weight, int n, int *out) {
    int msum = 0, wsum = 0;
    for (int i = 0; i < n; i++) {
        msum += min[i];
        wsum += weight[i];
    }
    int acc = 0;
    if (msum >= total) {
        for (int i = 0; i < n; i++) {
            out[i] = total * min[i] / (msum ? msum : 1);
            acc += out[i];
        }
    } else {
        int spare = total - msum;
        for (int i = 0; i < n; i++) {
            out[i] = min[i] + spare * weight[i] / (wsum ? wsum : 1);
            acc += out[i];
        }
    }
    out[n - 1] += total - acc;
}

static Rgb latency_color(const Theme *t, float ms) {
    if (!isfinite(ms)) {
        return t->bad;
    }
    return ms < 50.0f ? t->ok : (ms < 100.0f ? t->warn : t->bad);
}

static Rgb loss_color(const Theme *t, float frac) {
    /* Under 0.1% is noise on a satellite link; it shows as 0.0% anyway. */
    return frac < 0.001f ? t->ok : (frac < 0.02f ? t->warn : t->bad);
}

static void fmt_ms(char *out, size_t n, float ms) {
    if (!isfinite(ms)) {
        snprintf(out, n, "--");
    } else if (ms < 10.0f) {
        snprintf(out, n, "%.2f", ms);
    } else if (ms < 1000.0f) {
        snprintf(out, n, "%.1f", ms);
    } else {
        snprintf(out, n, "%.0f", ms);
    }
}

static void fmt_pct(char *out, size_t n, float frac) {
    float p = frac * 100.0f;
    if (!isfinite(p)) {
        snprintf(out, n, "--");
    } else if (p == 0.0f || p >= 10.0f) {
        snprintf(out, n, "%.0f%%", p);
    } else {
        snprintf(out, n, "%.1f%%", p);
    }
}

/* "12M", "500k", "2.5G": short enough for an axis label. */
static void fmt_rate_short(char *out, size_t n, double bps) {
    const char *unit = "";
    double v = bps;
    if (bps >= 1e9) {
        v = bps / 1e9;
        unit = "G";
    } else if (bps >= 1e6) {
        v = bps / 1e6;
        unit = "M";
    } else if (bps >= 1e3) {
        v = bps / 1e3;
        unit = "k";
    }
    if (v >= 10 || v == floor(v)) {
        snprintf(out, n, "%.0f%s", v, unit);
    } else {
        snprintf(out, n, "%.1f%s", v, unit);
    }
}

static void fmt_axis(char *out, size_t n, float v) {
    if (fabsf(v - roundf(v)) < 0.01f) {
        snprintf(out, n, "%.0f", v);
    } else {
        snprintf(out, n, "%.1f", v);
    }
}

typedef struct {
    int valid;
    int lost;
    float min, avg, p95, max;
} Stats;

static int cmp_float(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

static Stats stats_of(const float *v, size_t n) {
    Stats s = {0};
    s.min = s.avg = s.p95 = s.max = NAN;
    float *tmp = malloc(sizeof(float) * (n ? n : 1));
    if (!tmp) {
        return s;
    }
    double sum = 0;
    for (size_t i = 0; i < n; i++) {
        if (isfinite(v[i])) {
            tmp[s.valid++] = v[i];
            sum += v[i];
        } else {
            s.lost++;
        }
    }
    if (s.valid) {
        qsort(tmp, (size_t)s.valid, sizeof(float), cmp_float);
        s.min = tmp[0];
        s.max = tmp[s.valid - 1];
        s.avg = (float)(sum / s.valid);
        s.p95 = tmp[(int)((float)(s.valid - 1) * 0.95f + 0.5f)];
    }
    free(tmp);
    return s;
}

static float mean_of(const float *v, size_t n) {
    double sum = 0;
    int k = 0;
    for (size_t i = 0; i < n; i++) {
        if (isfinite(v[i])) {
            sum += v[i];
            k++;
        }
    }
    return k ? (float)(sum / k) : NAN;
}

/* ---------- verdict ---------- */

typedef struct {
    EventLevel level;
    char text[96];
} Verdict;

static const Hop *find_hop(const AppSnap *a, HopKind kind) {
    for (int i = 0; i < a->nhops; i++) {
        if (a->hops[i].kind == kind) {
            return &a->hops[i];
        }
    }
    return NULL;
}

static bool hop_down(const Hop *h) {
    return h && h->lost_run >= 3 && h->sent > h->lost;
}

static Verdict verdict_of(const AppSnap *a, float drop15) {
    Verdict v = {EV_OK, ""};
    const DishStatus *s = &a->status;
    if (a->discovering) {
        v.level = EV_INFO;
        snprintf(v.text, sizeof v.text, "looking for the dish");
    } else if (!a->have_status) {
        v.level = a->error[0] ? EV_BAD : EV_INFO;
        snprintf(v.text, sizeof v.text, a->error[0] ? "no answer from the dish API" : "waiting for the dish");
    } else if (!a->connected) {
        v.level = EV_BAD;
        snprintf(v.text, sizeof v.text, hop_down(find_hop(a, HOP_GATEWAY)) ? "LAN gateway not answering"
                                                                          : "lost contact with the dish");
    } else if (!dish_online(s)) {
        v.level = EV_BAD;
        snprintf(v.text, sizeof v.text, "dish offline: %s",
                 s->stowed ? "stowed" : (!s->snr_above_noise ? "no signal" : dish_disablement_name(s->disablement_code)));
    } else if (s->pop_ping_drop_rate >= 0.99f) {
        v.level = EV_BAD;
        snprintf(v.text, sizeof v.text, "Starlink outage: no PoP replies");
    } else if (a->net_enabled && a->inet_down) {
        v.level = EV_BAD;
        snprintf(v.text, sizeof v.text, "dish up, internet unreachable");
    } else if (hop_down(find_hop(a, HOP_GATEWAY))) {
        v.level = EV_WARN;
        snprintf(v.text, sizeof v.text, "LAN gateway not answering");
    } else if (s->obstruction.currently_obstructed) {
        v.level = EV_WARN;
        snprintf(v.text, sizeof v.text, "obstructed: expect brief drops");
    } else if (a->http.have && !a->http.last.ok) {
        v.level = EV_WARN;
        snprintf(v.text, sizeof v.text, "https check failing");
    } else if (isfinite(drop15) && drop15 > 0.01f) {
        char pct[16];
        fmt_pct(pct, sizeof pct, drop15);
        v.level = EV_WARN;
        snprintf(v.text, sizeof v.text, "%s PoP loss in 15 min", pct);
    } else if (s->pop_ping_latency_ms > 100.0f) {
        v.level = EV_WARN;
        snprintf(v.text, sizeof v.text, "high latency to PoP");
    } else {
        snprintf(v.text, sizeof v.text, a->net_enabled && a->net_rounds ? "all good: dish, PoP, internet"
                                                                        : "healthy");
    }
    return v;
}

static Rgb level_color(const Theme *t, EventLevel l) {
    switch (l) {
    case EV_OK: return t->ok;
    case EV_WARN: return t->warn;
    case EV_BAD: return t->bad;
    default: return t->info;
    }
}

/* ---------- header / footer ---------- */

static void draw_header(Canvas *c, const AppSnap *a, const Theme *t) {
    cv_fill(c, rect(0, 0, c->w, 1), t->bg);
    int x = 1 + cv_text(c, 1, 0, "sltop", t->accent, t->bg, ATTR_BOLD);

    const DeviceInfo *dev = a->have_status && a->status.device.hardware_version[0] ? &a->status.device : &a->device;
    char ident[200] = "";
    if (dev->hardware_version[0]) {
        char up[32] = "";
        if (a->have_status) {
            fmt_duration(up, sizeof up, a->status.uptime_s);
        }
        snprintf(ident, sizeof ident, "%s · %s%s%s", dev->hardware_version,
                 dev->software_version[0] ? dev->software_version : "?", up[0] ? " · up " : "", up);
    }

    time_t wall = time(NULL);
    struct tm tmv;
    localtime_r(&wall, &tmv);
    char clock[16];
    strftime(clock, sizeof clock, "%H:%M:%S", &tmv);

    const char *status;
    Rgb status_col;
    if (a->paused) {
        status = "paused";
        status_col = t->warn;
    } else if (a->discovering) {
        status = "searching";
        status_col = t->info;
    } else if (a->connected) {
        status = "live";
        status_col = t->ok;
    } else {
        status = "offline";
        status_col = t->bad;
    }
    int clock_x = c->w - 1 - cv_text_width(clock);
    cv_text(c, clock_x, 0, clock, t->muted, t->bg, 0);
    int status_x = clock_x - 2 - cv_text_width(status);
    cv_text(c, status_x, 0, status, status_col, t->bg, ATTR_BOLD);
    cv_put(c, status_x - 2, 0, 0x25CFu, status_col, t->bg, 0);
    if (ident[0] && x + 2 + cv_text_width(ident) < status_x - 3) {
        cv_text(c, x + 2, 0, ident, t->muted, t->bg, 0);
    }
}

static void draw_footer(Canvas *c, const AppSnap *a, UiState *ui, const Theme *t, double now) {
    int y = c->h - 1;
    cv_fill(c, rect(0, y, c->w, 1), t->bg);
    const char *keys[][2] = {{"q", "quit"},  {"r", "refresh"}, {"g", "graph"}, {"t", "theme"},
                             {"p", "pause"}, {"c", "clear"},   {"h", "help"}};
    int x = 1;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        x += cv_text(c, x, y, keys[i][0], t->accent, t->bg, ATTR_BOLD);
        x += cv_text(c, x + 1, y, keys[i][1], t->muted, t->bg, 0) + 3;
    }

    char msg[200];
    Rgb col = t->muted;
    if (now < ui->flash_until) {
        snprintf(msg, sizeof msg, "%s", ui->flash);
        col = t->accent;
    } else if (a->error[0] && !a->connected) {
        snprintf(msg, sizeof msg, "%s", a->error);
        col = t->bad;
    } else {
        snprintf(msg, sizeof msg, "%s", a->discovering ? "searching 192.168.x.x" : a->target);
    }
    int room = c->w - x - 3;
    if (room > 4) {
        char fit[200];
        cv_clip(fit, sizeof fit, msg, room);
        cv_text(c, c->w - 1 - cv_text_width(fit), y, fit, col, t->bg, 0);
    }
}

/* ---------- graph furniture ---------- */

/* Y labels in the gutter left of a graph: the top value and the midpoint. */
static void y_labels(Canvas *c, Rect g, float hi, bool down, const char *unit_top, const Theme *t) {
    char top[16], mid[16];
    fmt_axis(top, sizeof top, hi);
    fmt_axis(mid, sizeof mid, hi / 2.0f);
    int gx = g.x - GUTTER;
    int ty = down ? g.y + g.h - 1 : g.y;
    cv_textf(c, gx, ty, t->muted, t->panel, 0, "%*s", GUTTER - 1, top);
    if (g.h >= 4) {
        int my = down ? g.y + g.h / 2 : g.y + (g.h - 1) / 2;
        cv_textf(c, gx, my, t->dim, t->panel, 0, "%*s", GUTTER - 1, mid);
    }
    if (unit_top && g.h >= 3) {
        int uy = down ? ty - 1 : ty + 1;
        cv_textf(c, gx, uy, t->dim, t->panel, 0, "%*s", GUTTER - 1, unit_top);
    }
}

/* Minute marks in a panel's bottom border, aligned with the graph above. */
static void time_axis(Canvas *c, Rect panel_r, Rect g, const Theme *t) {
    int y = panel_r.y + panel_r.h - 1;
    static const int marks[] = {900, 600, 300, 0};
    static const char *labels[] = {"15m", "10m", "5m", "now"};
    for (int i = 0; i < 4; i++) {
        int x = g.x + g.w - (int)lroundf((float)g.w * (float)marks[i] / (float)SPAN);
        int w = cv_text_width(labels[i]) + 2;
        int lx = i == 0 ? x - 1 : (i == 3 ? x - w + 1 : x - w / 2);
        if (lx > panel_r.x && lx + w <= panel_r.x + panel_r.w - 1) {
            border_label(c, lx, y, true, labels[i], t->muted, 0, t);
        }
    }
}

/* One row of loss markers under a graph. NAN columns had no samples. */
static void loss_strip(Canvas *c, Rect g, int y, const float *loss, size_t n, const Theme *t) {
    float *col = malloc(sizeof(float) * (size_t)(g.w > 0 ? g.w : 1));
    if (!col) {
        return;
    }
    graph_resample(loss, n, SPAN, g.w, RESAMPLE_MEAN, col);
    for (int i = 0; i < g.w; i++) {
        float f = col[i];
        if (!isfinite(f)) {
            cv_put(c, g.x + i, y, ' ', t->panel, t->panel, 0);
        } else if (f <= 0.0f) {
            cv_put(c, g.x + i, y, 0x2500u, t->dim, t->panel, 0);
        } else if (f < 0.25f) {
            cv_put(c, g.x + i, y, 0x2582u, t->warn, t->panel, 0);
        } else if (f < 0.75f) {
            cv_put(c, g.x + i, y, 0x2584u, rgb_mix(t->warn, t->bad, 0.5f), t->panel, 0);
        } else {
            cv_put(c, g.x + i, y, 0x2588u, t->bad, t->panel, 0);
        }
    }
    free(col);
    cv_textf(c, g.x - GUTTER, y, t->dim, t->panel, 0, "%*s", GUTTER - 1, "loss");
}

/* A stats line; returns the x after the last item drawn. */
typedef struct {
    const char *label;
    char value[24];
    Rgb col;
} StatItem;

static int stat_line(Canvas *c, int x, int y, int limit, const StatItem *items, int n, const Theme *t) {
    for (int i = 0; i < n; i++) {
        int w = cv_text_width(items[i].label) + 1 + cv_text_width(items[i].value);
        if (x + w > limit) {
            break;
        }
        x += cv_text(c, x, y, items[i].label, t->muted, t->panel, 0) + 1;
        x += cv_text(c, x, y, items[i].value, items[i].col, t->panel, 0) + 2;
    }
    return x;
}

static void latency_stats(StatItem *it, const Stats *s, const Theme *t) {
    static const char *labels[] = {"min", "avg", "p95", "max"};
    float vals[] = {s->min, s->avg, s->p95, s->max};
    for (int i = 0; i < 4; i++) {
        it[i].label = labels[i];
        fmt_ms(it[i].value, sizeof it[i].value, vals[i]);
        it[i].col = latency_color(t, vals[i]);
    }
}

/* ---------- latency + internet graphs ---------- */

typedef struct {
    float pop[SPAN];
    size_t npop;
    float drop[SPAN];
    size_t ndrop;
    float inet[SPAN];
    size_t ninet;
    float inet_loss[SPAN];
    size_t ninet_loss;
    float ymax;
} LatencyData;

static void latency_data(const AppSnap *a, LatencyData *d) {
    d->npop = app_history_series(a, HIST_PING, d->pop, SPAN);
    d->ndrop = app_history_series(a, HIST_DROP, d->drop, SPAN);
    /* A fully dropped second has no meaningful latency. */
    for (size_t i = 0; i < d->npop && i < d->ndrop; i++) {
        size_t k = d->ndrop - d->npop + i;
        if (k < d->ndrop && d->drop[k] >= 0.99f) {
            d->pop[i] = NAN;
        }
    }
    d->ninet = series_copy(&a->inet, d->inet, SPAN);
    d->ninet_loss = series_copy(&a->inet_loss, d->inet_loss, SPAN);
    float top = 0;
    for (size_t i = 0; i < d->npop; i++) {
        if (isfinite(d->pop[i])) top = fmaxf(top, d->pop[i]);
    }
    for (size_t i = 0; i < d->ninet; i++) {
        if (isfinite(d->inet[i])) top = fmaxf(top, d->inet[i]);
    }
    d->ymax = nice_ceil(fmaxf(top * 1.05f, 40.0f));
}

static GraphOpts latency_opts(const UiState *ui, const Theme *t, float ymax) {
    GraphOpts o = {
        .style = ui->graph,
        .lo = 0,
        .hi = ymax,
        .stops = t->ping,
        .nstops = 3,
        .color_lo = 40.0f,
        .color_hi = 150.0f,
        .bg = t->panel,
    };
    return o;
}

/* Inner layout shared by the two latency panels. Returns false when too small. */
static bool graph_area(Rect r, int extra_rows, Rect *g) {
    *g = rect(r.x + 1 + GUTTER, r.y + 1, r.w - 2 - GUTTER - 1, r.h - 2 - extra_rows);
    return g->w >= 10 && g->h >= 2;
}

static void count_outages(const float *drop, size_t n, int *events, int *seconds) {
    *events = 0;
    *seconds = 0;
    bool in = false;
    for (size_t i = 0; i < n; i++) {
        bool out = drop[i] >= 0.99f;
        if (out) {
            (*seconds)++;
            if (!in) {
                (*events)++;
            }
        }
        in = out;
    }
}

static void draw_latency(Canvas *c, const AppSnap *a, const LatencyData *d, Rect r, const UiState *ui,
                         const Theme *t) {
    panel(c, r, t, "latency", false);
    panel_sub(c, r, t, "latency", "dish → PoP, as the dish reports it", "dish → PoP", r.w - 26);
    if (a->have_status) {
        char now[32];
        fmt_ms(now, sizeof now, a->status.pop_ping_latency_ms);
        strcat(now, " ms");
        panel_tag(c, r, t, now, latency_color(t, a->status.pop_ping_latency_ms), ATTR_BOLD);
    }
    Rect g;
    bool stats_row = r.h >= 8;
    if (!graph_area(r, 1 + stats_row, &g)) {
        return;
    }
    if (d->npop == 0) {
        cv_text(c, g.x, g.y, "waiting for the dish's ping history", t->muted, t->panel, 0);
        return;
    }
    GraphOpts o = latency_opts(ui, t, d->ymax);
    cv_graph(c, g, d->pop, d->npop, SPAN, &o);
    y_labels(c, g, d->ymax, false, "ms", t);
    loss_strip(c, g, g.y + g.h, d->drop, d->ndrop, t);
    time_axis(c, r, g, t);

    if (stats_row) {
        Stats s = stats_of(d->pop, d->npop);
        StatItem it[7];
        latency_stats(it, &s, t);
        float drop = mean_of(d->drop, d->ndrop);
        int events, secs;
        count_outages(d->drop, d->ndrop, &events, &secs);
        it[4].label = "loss";
        fmt_pct(it[4].value, sizeof it[4].value, drop);
        it[4].col = loss_color(t, drop);
        it[5].label = "outages";
        if (events) {
            snprintf(it[5].value, sizeof it[5].value, "%d (%ds)", events, secs);
        } else {
            snprintf(it[5].value, sizeof it[5].value, "0");
        }
        it[5].col = events ? t->bad : t->ok;
        stat_line(c, g.x, r.y + r.h - 2, r.x + r.w - 2, it, 6, t);
    }
}

static void internet_title(const AppSnap *a, char *out, size_t n) {
    out[0] = '\0';
    size_t used = 0;
    for (int i = 0; i < a->nhops; i++) {
        if (a->hops[i].kind != HOP_INTERNET) {
            continue;
        }
        int k = snprintf(out + used, n - used, "%s%s", used ? " · " : "best of ", a->hops[i].label);
        if (k < 0 || (size_t)k >= n - used) {
            break;
        }
        used += (size_t)k;
    }
}

static void draw_internet(Canvas *c, const AppSnap *a, const LatencyData *d, Rect r, const UiState *ui,
                          const Theme *t) {
    panel(c, r, t, "internet", a->inet_down);
    char title[96];
    internet_title(a, title, sizeof title);
    panel_sub(c, r, t, "internet", title, "from this computer", r.w - 26);
    float last = d->ninet ? d->inet[d->ninet - 1] : NAN;
    if (a->inet_down) {
        panel_tag(c, r, t, "unreachable", t->bad, ATTR_BOLD);
    } else if (d->ninet) {
        char now[32];
        fmt_ms(now, sizeof now, last);
        strcat(now, " ms");
        panel_tag(c, r, t, now, latency_color(t, last), ATTR_BOLD);
    }

    Rect g;
    bool stats_row = r.h >= 7;
    if (!graph_area(r, 1 + stats_row, &g)) {
        return;
    }
    if (!a->net_enabled) {
        cv_text(c, g.x, g.y, "internet checks are off (--offline)", t->muted, t->panel, 0);
        return;
    }
    if (d->ninet == 0) {
        cv_text(c, g.x, g.y, "probing...", t->muted, t->panel, 0);
        return;
    }
    GraphOpts o = latency_opts(ui, t, d->ymax);
    cv_graph(c, g, d->inet, d->ninet, SPAN, &o);
    y_labels(c, g, d->ymax, false, "ms", t);
    loss_strip(c, g, g.y + g.h, d->inet_loss, d->ninet_loss, t);
    time_axis(c, r, g, t);

    if (stats_row) {
        Stats s = stats_of(d->inet, d->ninet);
        StatItem it[6];
        latency_stats(it, &s, t);
        float loss = mean_of(d->inet_loss, d->ninet_loss);
        it[4].label = "loss";
        fmt_pct(it[4].value, sizeof it[4].value, loss);
        it[4].col = loss_color(t, loss);
        /* How much the internet adds beyond Starlink's own PoP, over the same
         * window. */
        size_t k = d->ninet < d->npop ? d->ninet : d->npop;
        float pop_avg = k ? mean_of(d->pop + d->npop - k, k) : NAN;
        float inet_avg = k ? mean_of(d->inet + d->ninet - k, k) : NAN;
        it[5].label = "vs PoP";
        if (isfinite(pop_avg) && isfinite(inet_avg)) {
            snprintf(it[5].value, sizeof it[5].value, "%+.1f", inet_avg - pop_avg);
        } else {
            snprintf(it[5].value, sizeof it[5].value, "--");
        }
        it[5].col = t->info;
        stat_line(c, g.x, r.y + r.h - 2, r.x + r.w - 2, it, 6, t);
    }
}

/* ---------- throughput ---------- */

static void draw_throughput(Canvas *c, const AppSnap *a, Rect r, const UiState *ui, const Theme *t) {
    panel(c, r, t, "throughput", false);
    if (a->have_status) {
        char dn[24], up[24], tag[64];
        fmt_bps(dn, sizeof dn, a->status.downlink_bps);
        fmt_bps(up, sizeof up, a->status.uplink_bps);
        snprintf(tag, sizeof tag, "↓ %s  ↑ %s", dn, up);
        panel_tag(c, r, t, tag, t->text, ATTR_BOLD);
    }
    bool stats_row = r.h >= 7;
    Rect g;
    if (!graph_area(r, stats_row, &g)) {
        return;
    }
    static float down[SPAN], up[SPAN];
    size_t nd = app_history_series(a, HIST_DOWN, down, SPAN);
    size_t nu = app_history_series(a, HIST_UP, up, SPAN);
    if (nd == 0) {
        cv_text(c, g.x, g.y, "waiting for the dish's history", t->muted, t->panel, 0);
        return;
    }
    float dpeak = 0, upeak = 0;
    for (size_t i = 0; i < nd; i++) dpeak = fmaxf(dpeak, down[i]);
    for (size_t i = 0; i < nu; i++) upeak = fmaxf(upeak, up[i]);
    float dmax = nice_ceil(fmaxf(dpeak, 1e5f));
    float umax = nice_ceil(fmaxf(upeak, 1e5f));

    int hd = (g.h + 1) / 2;
    int hu = g.h - hd;
    Rect gd = rect(g.x, g.y, g.w, hd);
    Rect gu = rect(g.x, g.y + hd, g.w, hu);
    Rgb dstops[2] = {rgb_mix(t->ok, t->panel, 0.45f), t->ok};
    Rgb ustops[2] = {rgb_mix(t->accent2, t->panel, 0.45f), t->accent2};
    GraphOpts od = {.style = ui->graph, .lo = 0, .hi = dmax, .stops = dstops, .nstops = 2,
                    .color_lo = 0, .color_hi = dmax, .bg = t->panel};
    GraphOpts ou = {.style = ui->graph, .lo = 0, .hi = umax, .down = true, .stops = ustops, .nstops = 2,
                    .color_lo = 0, .color_hi = umax, .bg = t->panel};
    cv_graph(c, gd, down, nd, SPAN, &od);
    if (hu > 0) {
        cv_graph(c, gu, up, nu, SPAN, &ou);
    }

    char lab[16];
    fmt_rate_short(lab, sizeof lab, dmax);
    cv_textf(c, g.x - GUTTER, gd.y, t->muted, t->panel, 0, "%*s", GUTTER - 1, lab);
    if (hd >= 2) {
        cv_textf(c, g.x - GUTTER, gd.y + hd - 1, t->ok, t->panel, 0, "%*s", GUTTER - 1, "↓");
    }
    if (hu >= 1) {
        fmt_rate_short(lab, sizeof lab, umax);
        cv_textf(c, g.x - GUTTER, gu.y + hu - 1, t->muted, t->panel, 0, "%*s", GUTTER - 1, lab);
    }
    if (hu >= 2) {
        cv_textf(c, g.x - GUTTER, gu.y, t->accent2, t->panel, 0, "%*s", GUTTER - 1, "↑");
    }
    time_axis(c, r, g, t);

    if (stats_row) {
        StatItem it[4];
        it[0].label = "↓ avg";
        fmt_bps(it[0].value, sizeof it[0].value, mean_of(down, nd));
        it[0].col = t->ok;
        it[1].label = "peak";
        fmt_bps(it[1].value, sizeof it[1].value, dpeak);
        it[1].col = t->ok;
        it[2].label = "↑ avg";
        fmt_bps(it[2].value, sizeof it[2].value, mean_of(up, nu));
        it[2].col = t->accent2;
        it[3].label = "peak";
        fmt_bps(it[3].value, sizeof it[3].value, upeak);
        it[3].col = t->accent2;
        stat_line(c, g.x, r.y + r.h - 2, r.x + r.w - 2, it, 4, t);
    }
}

/* ---------- left column ---------- */

static void draw_link(Canvas *c, const AppSnap *a, Rect r, float drop15, const Theme *t) {
    const DishStatus *s = &a->status;
    bool online = a->have_status && dish_online(s);
    panel(c, r, t, "link", false);
    const char *state = a->have_status ? (a->connected ? (online ? "online" : "offline") : "no contact")
                                       : (a->discovering ? "searching" : "no data");
    Rgb state_col = a->have_status && a->connected ? (online ? t->ok : t->bad) : t->info;
    panel_tag(c, r, t, state, state_col, ATTR_BOLD);

    Verdict v = verdict_of(a, drop15);
    int vy = r.y + r.h - 2;
    cv_put(c, r.x + 2, vy, 0x25CFu, level_color(t, v.level), t->panel, 0);
    char vt[96];
    cv_clip(vt, sizeof vt, v.text, r.w - 6);
    cv_text(c, r.x + 4, vy, vt, level_color(t, v.level), t->panel, 0);

    if (!a->have_status) {
        cv_text(c, r.x + 2, r.y + 2,
                a->discovering ? "looking for a dish on 192.168.x.x" : "waiting for the dish", t->muted, t->panel,
                0);
        if (a->error[0]) {
            cv_text_wrap(c, r.x + 2, r.y + 3, r.w - 4, 2, a->error, t->bad, t->panel);
        }
        return;
    }

    char ping[32];
    snprintf(ping, sizeof ping, "%.1f", s->pop_ping_latency_ms);
    Rgb ping_col = latency_color(t, s->pop_ping_latency_ms);
    cv_big_text(c, r.x + 2, r.y + 1, ping, ping_col, t->panel);
    int pw = cv_big_width(ping);
    cv_text(c, r.x + 3 + pw, r.y + 4, "ms", t->muted, t->panel, 0);
    cv_text(c, r.x + 3 + pw, r.y + 5, "PoP", t->dim, t->panel, 0);

    int cx = r.x + 2 + (pw > 13 ? pw : 13) + 5;
    int right = r.x + r.w - 2;
    if (right - cx < 14) {
        return;
    }
    int lw = 9;
    char buf[48];
    if (a->net_enabled) {
        float inet = a->net_rounds ? series_last(&a->inet, NAN) : NAN;
        if (a->net_rounds == 0) {
            snprintf(buf, sizeof buf, "...");
        } else if (isfinite(inet)) {
            fmt_ms(buf, sizeof buf, inet);
            strcat(buf, " ms");
        } else {
            snprintf(buf, sizeof buf, "no reply");
        }
        kv_fit(c, cx, r.y + 1, lw, right, "internet", buf, a->net_rounds ? latency_color(t, inet) : t->muted, t);
    } else {
        kv_fit(c, cx, r.y + 1, lw, right, "internet", "off", t->dim, t);
    }
    fmt_pct(buf, sizeof buf, drop15);
    kv_fit(c, cx, r.y + 2, lw, right, "loss 15m", buf, loss_color(t, drop15), t);
    cv_text(c, cx, r.y + 3, "signal", t->muted, t->panel, 0);
    int gw = right - cx - lw;
    if (gw > 10) {
        gw = 10;
    }
    bar_gauge(c, cx + lw, r.y + 3, gw, s->signal_quality, t, rgb_mix(t->ok, t->panel, 0.5f), t->ok);
    kv_fit(c, cx, r.y + 4, lw, right, "sky", s->obstruction.currently_obstructed ? "obstructed" : "clear",
           s->obstruction.currently_obstructed ? t->bad : t->ok, t);
    char dn[16], up[16];
    fmt_rate_short(dn, sizeof dn, s->downlink_bps);
    fmt_rate_short(up, sizeof up, s->uplink_bps);
    snprintf(buf, sizeof buf, "↓%s ↑%s", dn, up);
    kv_fit(c, cx, r.y + 5, lw, right, "now", buf, t->text, t);
}

/* A one-row trace of the last `w` seconds; lost probes show as ×. */
static void mini_trace(Canvas *c, int x, int y, int w, const float *v, size_t n, float hi, const Theme *t) {
    if (w <= 0) {
        return;
    }
    size_t shown = n < (size_t)w ? n : (size_t)w;
    int start = x + w - (int)shown;
    for (int i = 0; i < w - (int)shown; i++) {
        cv_put(c, x + i, y, ' ', t->panel, t->panel, 0);
    }
    for (size_t i = 0; i < shown; i++) {
        float val = v[n - shown + i];
        if (!isfinite(val)) {
            cv_put(c, start + (int)i, y, 0x00D7u, t->bad, t->panel, ATTR_BOLD);
            continue;
        }
        int level = (int)lroundf(clampf(val / hi, 0.0f, 1.0f) * 7.0f);
        cv_put(c, start + (int)i, y, 0x2581u + (uint32_t)level, latency_color(t, val), t->panel, 0);
    }
}

static int path_rows(const AppSnap *a) {
    int rows = 1; /* PoP */
    if (a->net_enabled) {
        rows += a->nhops > 0 ? a->nhops : 1;
        rows += a->http.enabled;
    }
    return rows;
}

static void path_row(Canvas *c, Rect r, int y, const char *name, float ms, float loss, const float *trace, size_t n,
                     float hi, const Theme *t) {
    int x = r.x + 2;
    char buf[24];
    cv_text(c, x, y, name, t->text, t->panel, 0);
    fmt_ms(buf, sizeof buf, ms);
    cv_textf(c, x + 9, y, isfinite(ms) ? latency_color(t, ms) : t->bad, t->panel, 0, "%6s", buf);
    cv_text(c, x + 16, y, "ms", t->dim, t->panel, 0);
    fmt_pct(buf, sizeof buf, loss);
    cv_textf(c, x + 19, y, isfinite(loss) ? loss_color(t, loss) : t->dim, t->panel, 0, "%5s", buf);
    int tx = x + 26;
    int tw = r.x + r.w - 2 - tx;
    if (tw >= 4 && trace) {
        mini_trace(c, tx, y, tw, trace, n, hi, t);
    }
}

static void draw_path(Canvas *c, const AppSnap *a, const LatencyData *d, Rect r, const Theme *t) {
    panel(c, r, t, "path", false);
    if (a->net_enabled) {
        panel_tag(c, r, t, probe_method_name(a->probe_method), t->dim, 0);
    }
    int y = r.y + 1;
    int max_y = r.y + r.h - 1;
    float hi = d->ymax;
    static float trace[SERIES_CAP];

    /* LAN hops come before the dish's own PoP figure, internet hosts after. */
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && y < max_y) {
            float drop = mean_of(d->drop, d->ndrop);
            path_row(c, r, y++, "PoP", a->have_status ? a->status.pop_ping_latency_ms : NAN, drop, d->pop, d->npop,
                     hi, t);
        }
        for (int i = 0; i < a->nhops && y < max_y; i++) {
            const Hop *h = &a->hops[i];
            if ((pass == 0) != (h->kind != HOP_INTERNET)) {
                continue;
            }
            size_t n = series_copy(&h->rtt, trace, SERIES_CAP);
            float loss = n ? (float)stats_of(trace, n).lost / (float)n : NAN;
            char name[32];
            cv_clip(name, sizeof name, h->label, 8);
            if (!h->resolved) {
                cv_text(c, r.x + 2, y, name, t->text, t->panel, 0);
                cv_text(c, r.x + 11, y, "unresolved", t->bad, t->panel, 0);
                y++;
                continue;
            }
            path_row(c, r, y++, name, n ? h->last_ms : NAN, loss, trace, n, hi, t);
        }
    }
    if (!a->net_enabled) {
        if (y < max_y) {
            cv_text(c, r.x + 2, y++, "probes off (--offline)", t->dim, t->panel, 0);
        }
        return;
    }
    if (a->http.enabled && y < max_y) {
        int x = r.x + 2;
        cv_text(c, x, y, "https", t->text, t->panel, 0);
        if (!a->http.have) {
            cv_text(c, x + 9, y, "checking...", t->muted, t->panel, 0);
        } else if (!a->http.last.ok) {
            char err[96];
            cv_clip(err, sizeof err, a->http.last.err, r.w - 13);
            cv_text(c, x + 9, y, err, t->bad, t->panel, 0);
        } else {
            const HttpCheck *h = &a->http.last;
            char buf[24];
            fmt_ms(buf, sizeof buf, h->total_ms);
            cv_textf(c, x + 9, y, latency_color(t, h->total_ms / 3.0f), t->panel, 0, "%6s", buf);
            cv_text(c, x + 16, y, "ms", t->dim, t->panel, 0);
            char detail[64];
            snprintf(detail, sizeof detail, "%ld dns %.0f tls %.0f", h->http_code, h->dns_ms, h->tls_ms);
            if (x + 19 + cv_text_width(detail) <= r.x + r.w - 2) {
                cv_text(c, x + 19, y, detail, t->muted, t->panel, 0);
            }
        }
    }
}

static void draw_dish(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    panel(c, r, t, "dish", false);
    if (!a->have_status) {
        cv_text(c, r.x + 2, r.y + 1, "no status yet", t->muted, t->panel, 0);
        return;
    }
    const DishStatus *s = &a->status;
    const Alignment *al = &s->alignment;
    int x = r.x + 2, y = r.y + 1, max_y = r.y + r.h - 1;
    int lw = 9;
    int right = r.x + r.w - 2;
    char buf[128];

    char missing[48];
    int ready = dish_ready_summary(&s->ready, missing, sizeof missing);
    if (y < max_y) {
        bool okay = s->disablement_code == 1;
        int ex = kv(c, x, y, lw, "state", okay ? "OK" : dish_disablement_name(s->disablement_code),
                    okay ? t->ok : t->bad, t);
        snprintf(buf, sizeof buf, "ready %d/6", ready);
        ex = cv_text(c, ex + 2, y, buf, ready == 6 || okay ? t->muted : t->warn, t->panel, 0) + ex + 2;
        if (ready < 6 && ex + 3 + cv_text_width(missing) <= right) {
            cv_textf(c, ex + 1, y, t->dim, t->panel, 0, "(%s)", missing);
        }
        y++;
    }

    char up[32];
    fmt_duration(up, sizeof up, s->uptime_s);
    if (y < max_y) {
        int ex = kv(c, x, y, lw, "uptime", up, t->text, t);
        snprintf(buf, sizeof buf, "eth %dM", s->eth_speed_mbps);
        if (ex + 2 + cv_text_width(buf) <= right) {
            cv_text(c, right - cv_text_width(buf), y, buf, s->eth_speed_mbps >= 1000 ? t->muted : t->warn, t->panel,
                    0);
        }
        y++;
    }

    snprintf(buf, sizeof buf, "%s · %s", dish_class_name(s->class_of_service), dish_mobility_name(s->mobility_class));
    for (char *p = buf; *p; p++) {
        if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
    }
    if (y < max_y) kv(c, x, y++, lw, "plan", buf, t->text, t);

    if (y < max_y) {
        snprintf(buf, sizeof buf, "%.1f° az %.1f° el %.1f°", al->tilt_angle_deg, s->boresight_azimuth_deg,
                 s->boresight_elevation_deg);
        kv(c, x, y++, lw, "tilt", buf, t->text, t);
    }
    if (y < max_y) {
        float daz = s->boresight_azimuth_deg - al->desired_azimuth_deg;
        float del = s->boresight_elevation_deg - al->desired_elevation_deg;
        snprintf(buf, sizeof buf, "%.1f° / %.1f°  Δ %+.1f %+.1f", al->desired_azimuth_deg, al->desired_elevation_deg,
                 daz, del);
        kv(c, x, y++, lw, "aim", buf, t->muted, t);
    }
    if (y < max_y) {
        snprintf(buf, sizeof buf, "%s ±%.2f°", dish_attitude_name(al->attitude_state), al->attitude_uncertainty_deg);
        kv(c, x, y++, lw, "attitude", buf, al->attitude_state == 2 ? t->ok : t->warn, t);
    }
    if (y < max_y) {
        snprintf(buf, sizeof buf, "%s · %u sats", s->gps.gps_valid ? "fix" : "no fix", s->gps.gps_sats);
        kv(c, x, y++, lw, "gps", buf, s->gps.gps_valid ? t->ok : t->bad, t);
    }
    if (y < max_y && (s->dl_restricted_reason > 1 || s->ul_restricted_reason > 1)) {
        snprintf(buf, sizeof buf, "↓ %s  ↑ %s",
                 s->dl_restricted_reason > 1 ? dish_restriction_name(s->dl_restricted_reason) : "none",
                 s->ul_restricted_reason > 1 ? dish_restriction_name(s->ul_restricted_reason) : "none");
        for (char *p = buf; *p; p++) {
            if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
            if (*p == '_') *p = ' ';
        }
        kv(c, x, y++, lw, "limits", buf, t->muted, t);
    }
    if (y < max_y) {
        snprintf(buf, sizeof buf, "%s", dish_update_name(s->software_update_state));
        for (char *p = buf; *p; p++) {
            if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
            if (*p == '_') *p = ' ';
        }
        kv(c, x, y++, lw, "update", buf, s->software_update_state > 1 ? t->info : t->muted, t);
    }
    if (y < max_y && a->have_location) {
        if (a->location.available) {
            snprintf(buf, sizeof buf, "%.5f, %.5f", a->location.latitude, a->location.longitude);
            kv(c, x, y++, lw, "location", buf, t->text, t);
        } else {
            char reason[96];
            dish_format_location_reason(&a->location, reason, sizeof reason);
            snprintf(buf, sizeof buf, "%s", reason);
            char fit[96];
            cv_clip(fit, sizeof fit, buf, r.w - 4 - lw);
            kv(c, x, y++, lw, "location", fit, t->dim, t);
        }
    }
}

/* Worst observed SNR in the source block under output pixel (px, py) of a
 * pw x ph grid, or -1 when none of it was observed. */
static float map_pixel(const ObstructionMap *m, int py, int ph, int px, int pw) {
    uint32_t r0 = (uint32_t)py * m->rows / (uint32_t)ph;
    uint32_t r1 = (uint32_t)(py + 1) * m->rows / (uint32_t)ph;
    uint32_t c0 = (uint32_t)px * m->cols / (uint32_t)pw;
    uint32_t c1 = (uint32_t)(px + 1) * m->cols / (uint32_t)pw;
    if (r1 <= r0) r1 = r0 + 1;
    if (c1 <= c0) c1 = c0 + 1;
    float worst = -1.0f;
    for (uint32_t r = r0; r < r1 && r < m->rows; r++) {
        for (uint32_t col = c0; col < c1 && col < m->cols; col++) {
            float v = m->snr[r * m->cols + col];
            if (v >= 0.0f && (worst < 0.0f || v < worst)) {
                worst = v;
            }
        }
    }
    return worst;
}

static Rgb heat_color(const Theme *t, float v) {
    if (v < 0.05f) return t->heat[1];
    if (v < 0.30f) return t->heat[2];
    if (v < 0.60f) return t->heat[3];
    if (v < 0.85f) return t->heat[4];
    return t->heat[5];
}

static void draw_sky(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    panel(c, r, t, "sky", false);
    const ObstructionMap *m = &a->obstruction;
    const ObstructionStats *s = &a->status.obstruction;
    if (a->have_status) {
        panel_tag(c, r, t, s->currently_obstructed ? "obstructed" : "clear",
                  s->currently_obstructed ? t->bad : t->ok, ATTR_BOLD);
    }
    if (!a->have_obstruction || !m->snr || m->rows == 0 || m->cols == 0) {
        cv_text(c, r.x + 2, r.y + 1, "no obstruction map yet (o)", t->muted, t->panel, 0);
        return;
    }

    /* One braille cell per pixel, so the map has the same dot texture as the
     * graphs. Cells are about twice as tall as wide, so the grid is twice as
     * many columns as rows to stay round. */
    const int info_w = SKY_INFO_W;
    int inner_h = r.h - 2;
    int rows = inner_h;
    int room = r.w - 4 - info_w - 1;
    if (rows * 2 > room) rows = room / 2;
    if (rows > (int)m->rows) rows = (int)m->rows;
    int side = rows * 2; /* columns */
    if (rows < 4) {
        return;
    }
    int ox = r.x + 2;
    int oy = r.y + 1 + (inner_h - rows) / 2;
    Rgb sky = rgb_mix(t->panel, t->dim, 0.8f);

    for (int cy = 0; cy < rows; cy++) {
        for (int cx = 0; cx < side; cx++) {
            float dx = ((float)cx + 0.5f) / (float)side * 2.0f - 1.0f;
            float dy = ((float)cy + 0.5f) / (float)rows * 2.0f - 1.0f;
            bool inside = dx * dx + dy * dy <= 1.0f;
            float v = map_pixel(m, cy, rows, cx, side);
            if (v >= 0.0f) {
                cv_put(c, ox + cx, oy + cy, 0x28FFu, heat_color(t, v), t->panel, 0);
            } else if (inside) {
                cv_put(c, ox + cx, oy + cy, 0x28FFu, sky, t->panel, 0);
            } else {
                cv_put(c, ox + cx, oy + cy, ' ', t->panel, t->panel, 0);
            }
        }
    }

    int lx = ox + side + 2;
    int y = r.y + 1;
    int max_y = r.y + r.h - 1;
    char buf[32];
    int lw = 9;
    fmt_pct(buf, sizeof buf, s->fraction_obstructed);
    if (s->fraction_obstructed > 0 && s->fraction_obstructed < 0.001f) {
        snprintf(buf, sizeof buf, "<0.1%%");
    }
    if (y < max_y) kv(c, lx, y++, lw, "blocked", buf, s->fraction_obstructed < 0.01f ? t->ok : t->warn, t);
    fmt_pct(buf, sizeof buf, obstruction_observed_fraction(m));
    if (y < max_y) kv(c, lx, y++, lw, "mapped", buf, t->text, t);
    if (y < max_y) kv(c, lx, y++, lw, "map", s->map_valid ? "valid" : "learning", s->map_valid ? t->ok : t->warn, t);
    if (y < max_y && s->avg_prolonged_duration_s > 0 && isfinite(s->avg_prolonged_duration_s)) {
        snprintf(buf, sizeof buf, "%.1fs", s->avg_prolonged_duration_s);
        kv(c, lx, y++, lw, "avg out", buf, t->warn, t);
    }
    if (y + 1 < max_y) {
        y++;
    }
    static const char *names[5] = {"blocked", "weak", "fair", "good", "clear"};
    for (int i = 4; i >= 0 && y < max_y; i--) {
        cv_put(c, lx, y, 0x28FFu, t->heat[i + 1], t->panel, 0);
        cv_text(c, lx + 2, y++, names[i], t->muted, t->panel, 0);
    }
}

/* ---------- events ---------- */

static void draw_events(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    bool hot = a->event_count && a->events[0].level == EV_BAD && time(NULL) - a->events[0].wall < 60;
    panel(c, r, t, "events", hot);
    int y = r.y + 1;
    int max_y = r.y + r.h - 1;
    if (a->event_count == 0) {
        cv_text(c, r.x + 2, y, "nothing yet", t->muted, t->panel, 0);
        return;
    }
    for (uint32_t i = 0; i < a->event_count && y < max_y; i++, y++) {
        const Event *e = &a->events[i];
        struct tm tmv;
        localtime_r(&e->wall, &tmv);
        char stamp[16];
        strftime(stamp, sizeof stamp, "%H:%M:%S", &tmv);
        cv_text(c, r.x + 2, y, stamp, t->dim, t->panel, 0);
        cv_put(c, r.x + 11, y, 0x25CFu, level_color(t, e->level), t->panel, 0);
        char fit[128];
        cv_clip(fit, sizeof fit, e->text, r.w - 16);
        cv_text(c, r.x + 13, y, fit, e->level == EV_INFO ? t->text : level_color(t, e->level), t->panel, 0);
    }
}

/* ---------- help ---------- */

static void draw_help(Canvas *c, const Theme *t) {
    int w = 58, h = 19;
    int x = (c->w - w) / 2, y = (c->h - h) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    Rect r = rect(x, y, w, h);
    cv_box(c, r, t->border_hot, t->panel, true);
    cv_put(c, x + 1, y, 0x2510u, t->border_hot, t->panel, 0);
    cv_text(c, x + 2, y, "help", t->text, t->panel, ATTR_BOLD);
    cv_put(c, x + 6, y, 0x250Cu, t->border_hot, t->panel, 0);
    const char *rows[][2] = {
        {"q", "quit"},
        {"r", "refresh everything now"},
        {"g", "graph style: braille / block"},
        {"t", "cycle colour theme"},
        {"p", "pause / resume polling"},
        {"c", "clear the latency graphs"},
        {"o", "fetch the obstruction map now"},
        {"l", "ask the dish for its location"},
        {"h", "toggle this help"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        cv_text(c, x + 4, y + 2 + (int)i, rows[i][0], t->accent, t->panel, ATTR_BOLD);
        cv_text(c, x + 8, y + 2 + (int)i, rows[i][1], t->text, t->panel, 0);
    }
    int ty = y + 3 + (int)(sizeof rows / sizeof rows[0]);
    cv_text_wrap(c, x + 4, ty, w - 8, 3,
                 "PoP ping is reported by the dish. path and internet are measured from this computer, "
                 "so they show what your devices actually get.",
                 t->muted, t->panel);
    cv_text(c, x + 4, y + h - 3, "Read-only: nothing here changes the dish.", t->muted, t->panel, 0);
    cv_text(c, x + 4, y + h - 2, "Esc or h closes this panel.", t->dim, t->panel, 0);
}

/* ---------- frame ---------- */

void ui_flash(UiState *ui, double now, const char *msg) {
    fmt_copy(ui->flash, sizeof ui->flash, msg);
    ui->flash_until = now + FLASH_SECONDS;
}

void ui_draw(Canvas *c, App *a, UiState *ui, double now) {
    const Theme *t = theme_of(ui);
    cv_clear(c, t->bg);

    if (c->w < UI_MIN_COLS || c->h < UI_MIN_ROWS) {
        char msg[64];
        snprintf(msg, sizeof msg, "terminal too small: need %d×%d", UI_MIN_COLS, UI_MIN_ROWS);
        cv_text(c, (c->w - cv_text_width(msg)) / 2, c->h / 2, msg, t->warn, t->bg, ATTR_BOLD);
        return;
    }

    AppSnap *snap = app_snapshot(a);
    if (!snap) {
        return;
    }
    static LatencyData d;
    latency_data(snap, &d);
    float drop15 = d.ndrop ? mean_of(d.drop, d.ndrop) : NAN;

    draw_header(c, snap, t);

    int body_y = 1;
    int body_h = c->h - 2;
    int left_w = c->w * 36 / 100;
    if (left_w < LEFT_MIN) left_w = LEFT_MIN;
    if (left_w > LEFT_MAX) left_w = LEFT_MAX;

    /* Left: LINK and PATH at their natural size; DISH and SKY share the rest,
     * and SKY drops out when it would be too small to read. */
    int link_h = 8;
    int path_h = path_rows(snap) + 2;
    int rest = body_h - link_h - path_h;
    int sky_h = 0, dish_h = rest;
    if (rest >= 7 + 9) {
        dish_h = rest * 48 / 100;
        if (dish_h < 7) dish_h = 7;
        if (dish_h > 12) dish_h = 12;
        sky_h = rest - dish_h;
        /* On tall terminals widen the column so the map can stay round
         * instead of floating in an empty panel. */
        int want_w = 4 + 2 * (sky_h - 2) + 1 + SKY_INFO_W;
        int cap_w = c->w * 42 / 100;
        if (want_w > left_w) {
            left_w = want_w < cap_w ? want_w : cap_w;
        }
        int side = left_w - 4 - 1 - SKY_INFO_W;
        if (side > 2 * (sky_h - 2)) side = 2 * (sky_h - 2);
        /* Give rows the map cannot use back to DISH, then drop them. */
        int spare = sky_h - (side / 2 + 2);
        if (spare > 0) {
            int to_dish = 12 - dish_h;
            if (to_dish > spare) to_dish = spare;
            if (to_dish > 0) {
                dish_h += to_dish;
                sky_h -= to_dish;
            }
        }
    }
    int right_w = c->w - left_w;
    int ly = body_y;
    draw_link(c, snap, rect(0, ly, left_w, link_h), drop15, t);
    ly += link_h;
    draw_path(c, snap, &d, rect(0, ly, left_w, path_h), t);
    ly += path_h;
    if (dish_h >= 3) {
        draw_dish(c, snap, rect(0, ly, left_w, dish_h), t);
        ly += dish_h;
    }
    if (sky_h) {
        draw_sky(c, snap, rect(0, ly, left_w, sky_h), t);
    }

    /* Right: three time-aligned graphs, then the event log. */
    bool inet = snap->net_enabled;
    int rmin[4] = {8, inet ? 7 : 0, 6, 3};
    int rweight[4] = {5, inet ? 4 : 0, 4, 2};
    int rh[4];
    split_vertical(body_h, rmin, rweight, 4, rh);
    if (rh[3] < 3) {
        rh[2] += rh[3];
        rh[3] = 0;
    }
    if (rh[3] > 12) {
        int extra = rh[3] - 12;
        rh[3] = 12;
        rh[0] += extra / 2;
        if (inet) {
            rh[1] += extra - extra / 2;
        } else {
            rh[2] += extra - extra / 2;
        }
    }
    int ry = body_y;
    draw_latency(c, snap, &d, rect(left_w, ry, right_w, rh[0]), ui, t);
    ry += rh[0];
    if (inet) {
        draw_internet(c, snap, &d, rect(left_w, ry, right_w, rh[1]), ui, t);
        ry += rh[1];
    }
    draw_throughput(c, snap, rect(left_w, ry, right_w, rh[2]), ui, t);
    ry += rh[2];
    if (rh[3]) {
        draw_events(c, snap, rect(left_w, ry, right_w, rh[3]), t);
    }

    draw_footer(c, snap, ui, t, now);
    app_snapshot_free(snap);
    free(snap);

    if (ui->help) {
        draw_help(c, t);
    }
}

bool ui_key(App *a, UiState *ui, int key, double now) {
    switch (key) {
    case 'q':
    case 'Q':
    case KEY_CTRL_C:
        return true;
    case 'r':
    case 'R':
        app_request_refresh(a);
        ui_flash(ui, now, "refreshing");
        break;
    case 'l':
    case 'L':
        app_request_location(a);
        ui_flash(ui, now, "asking for location");
        break;
    case 'o':
    case 'O':
        app_request_obstruction(a);
        ui_flash(ui, now, "fetching sky map");
        break;
    case 'p':
    case 'P':
        app_toggle_pause(a);
        ui_flash(ui, now, atomic_load(&a->paused) ? "paused" : "resumed");
        break;
    case 'c':
    case 'C':
        app_clear_ping(a);
        ui_flash(ui, now, "latency graphs cleared");
        break;
    case 'g':
    case 'G':
        ui->graph = (GraphStyle)((ui->graph + 1) % GRAPH_STYLE_COUNT);
        ui_flash(ui, now, ui->graph == GRAPH_BRAILLE ? "graph: braille" : "graph: block");
        break;
    case 't':
    case 'T':
        ui->theme = (ui->theme + 1) % THEME_COUNT;
        ui_flash(ui, now, THEMES[ui->theme].name);
        break;
    case 'h':
    case 'H':
    case '?':
        ui->help = !ui->help;
        break;
    case KEY_ESC:
        ui->help = false;
        break;
    default:
        break;
    }
    return false;
}

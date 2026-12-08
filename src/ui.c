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
#define SKY_BRAILLE_BASE 0x2800u

static const uint8_t SKY_BRAILLE_BITS[2][4] = {
    {0x01, 0x02, 0x04, 0x40},
    {0x08, 0x10, 0x20, 0x80},
};

static const Theme *theme_of(const UiState *ui) {
    return &THEMES[ui->theme % THEME_COUNT];
}

static void fit_label(char *dst, size_t cap, const char *src, int width) {
    int len = (int)strlen(src);
    if (len <= width) {
        snprintf(dst, cap, "%s", src);
    } else if (width > 3) {
        snprintf(dst, cap, "%.*s...", width - 3, src);
    } else {
        snprintf(dst, cap, "%.*s", width, src);
    }
}

static Rect rect(int x, int y, int w, int h) {
    Rect r = {x, y, w, h};
    return r;
}

static void panel(Canvas *c, Rect r, const Theme *t, const char *title, bool hot) {
    Rgb border = hot ? t->border_hot : t->border;
    cv_box(c, r, border, t->panel, false);
    int tw = cv_text_width(title);
    if (title && r.w > tw + 6) {
        cv_put(c, r.x + 1, r.y, ' ', border, t->panel, 0);
        cv_text(c, r.x + 2, r.y, title, t->muted, t->panel, 0);
        cv_put(c, r.x + 2 + tw, r.y, ' ', border, t->panel, 0);
    }
}

static int kv(Canvas *c, int x, int y, int label_w, const char *label, const char *value, Rgb vcol, const Theme *t) {
    int labellen = (int)strlen(label);
    if (label_w <= labellen) {
        label_w = labellen + 1;
    }
    cv_text(c, x, y, label, t->muted, t->panel, 0);
    cv_text(c, x + label_w, y, value, vcol, t->panel, 0);
    return x + label_w + cv_text_width(value);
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
            cv_put(c, x + i, y, 0x2580u + (uint32_t)cell, col, t->panel, 0);
        } else {
            cv_put(c, x + i, y, 0x2591u, t->dim, t->panel, 0);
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

static void draw_top(Canvas *c, const AppSnap *a, const Theme *t) {
    const DeviceInfo *dev = &a->device;
    if (a->have_status && a->status.device.id[0]) {
        dev = &a->status.device;
    }
    char ident[320] = "waiting for dish";
    const char *id = dev->id[0] ? dev->id : "dish";
    const char *hw = dev->hardware_version[0] ? dev->hardware_version : "?";
    const char *fw = dev->software_version[0] ? dev->software_version : "?";
    if (dev->id[0] || dev->hardware_version[0]) {
        snprintf(ident, sizeof ident, "%s  %s  %s", id, hw, fw);
    }
    const int brand_w = 8, status_room = 10, clock_w = 9;
    int room = c->w - brand_w - status_room - clock_w - 2;
    if (cv_text_width(ident) > room) {
        snprintf(ident, sizeof ident, "%s  %s", id, hw);
    }
    if (cv_text_width(ident) > room) {
        snprintf(ident, sizeof ident, "%s", id);
    }

    cv_fill(c, rect(0, 0, c->w, 1), t->bg);
    cv_text(c, 1, 0, "sltop", t->accent, t->bg, ATTR_BOLD);
    int ident_x = brand_w;
    if (cv_text_width(ident) <= room) {
        cv_text(c, ident_x, 0, ident, t->muted, t->bg, 0);
    }

    time_t wall = time(NULL);
    struct tm tmv;
    localtime_r(&wall, &tmv);
    char clock[16];
    strftime(clock, sizeof clock, "%H:%M:%S", &tmv);

    char status[48];
    Rgb status_col;
    if (a->paused) {
        snprintf(status, sizeof status, "paused");
        status_col = t->warn;
    } else if (a->discovering) {
        snprintf(status, sizeof status, "search");
        status_col = t->info;
    } else if (a->connected) {
        snprintf(status, sizeof status, "live");
        status_col = t->ok;
    } else {
        snprintf(status, sizeof status, "offline");
        status_col = t->bad;
    }

    int clock_x = c->w - 1 - cv_text_width(clock);
    cv_text(c, clock_x, 0, clock, t->muted, t->bg, 0);
    int status_x = clock_x - 2 - cv_text_width(status);
    cv_text(c, status_x, 0, status, status_col, t->bg, ATTR_BOLD);
}

static float *ping_series(const AppSnap *a, int *out_n) {
    *out_n = 0;
    if (!a->have_history || a->history.count_ping == 0) {
        return NULL;
    }
    size_t total = a->history.count_ping;
    uint64_t fresh = a->history.current >= a->clear_ping_at ? a->history.current - a->clear_ping_at : 0;
    size_t n = fresh > total ? total : (size_t)fresh;
    if (n == 0) {
        return NULL;
    }
    float *out = malloc(sizeof(float) * n);
    if (!out) {
        return NULL;
    }
    size_t oldest = (size_t)(a->history.current % total);
    for (size_t i = 0; i < n; i++) {
        size_t src = (oldest + total - n + i) % total;
        out[i] = a->history.ping_ms[src];
    }
    *out_n = (int)n;
    return out;
}

static void draw_connection(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    const DishStatus *s = &a->status;
    bool online = a->have_status && dish_online(s);
    panel(c, r, t, "CONNECTION", online);

    const char *state = a->have_status ? (online ? "ONLINE" : "OFFLINE")
                                       : (a->discovering ? "SEARCHING" : "NO DATA");
    Rgb state_col = a->have_status ? (online ? t->ok : t->bad) : t->info;
    cv_text(c, r.x + r.w - 3 - cv_text_width(state), r.y, state, state_col, t->panel, ATTR_BOLD);

    if (!a->have_status) {
        cv_text(c, r.x + 2, r.y + 2,
                a->discovering ? "looking for a dish on 192.168.x.x"
                               : "waiting for the dish",
                t->muted, t->panel, 0);
        if (a->error[0]) {
            cv_text_wrap(c, r.x + 2, r.y + 4, r.w - 4, 3, a->error, t->bad, t->panel);
        }
        return;
    }

    char ping[32];
    snprintf(ping, sizeof ping, "%.1f", s->pop_ping_latency_ms);
    Rgb ping_col = s->pop_ping_latency_ms < 50.0f ? t->ok : (s->pop_ping_latency_ms < 100.0f ? t->warn : t->bad);
    /* 5-row glyphs occupy y+1 .. y+5. Nothing else draws on those rows
     * under the digits. */
    cv_big_text(c, r.x + 2, r.y + 1, ping, ping_col, t->panel);
    int pw = cv_big_width(ping);
    cv_text(c, r.x + 2 + pw + 1, r.y + 3, "ms", t->muted, t->panel, 0);

    int cx = r.x + 2 + pw + 5;
    int cw = r.x + r.w - cx - 2;
    if (cw >= 14) {
        char drop[24];
        snprintf(drop, sizeof drop, "%.2f%%", s->pop_ping_drop_rate * 100.0f);
        int gauge_w = cw - 8;
        if (gauge_w > 12) {
            gauge_w = 12;
        }
        if (gauge_w < 4) {
            gauge_w = 4;
        }
        kv(c, cx, r.y + 1, 7, "drop", drop, s->pop_ping_drop_rate > 0 ? t->warn : t->ok, t);
        cv_text(c, cx, r.y + 2, "signal", t->muted, t->panel, 0);
        bar_gauge(c, cx + 7, r.y + 2, gauge_w, s->signal_quality, t, t->spark[0], t->spark[1]);
        kv(c, cx, r.y + 3, 7, "sky", s->obstruction.currently_obstructed ? "blocked" : "clear",
           s->obstruction.currently_obstructed ? t->bad : t->ok, t);
        kv(c, cx, r.y + 4, 7, "snr", s->snr_above_noise ? "ok" : "low", s->snr_above_noise ? t->ok : t->bad, t);
    }

    int row = r.y + 6;
    int half = (r.w - 4) / 2;
    char buf[64];

    fmt_bps(buf, sizeof buf, s->downlink_bps);
    kv(c, r.x + 2, row, 5, "down", buf, t->ok, t);
    fmt_bps(buf, sizeof buf, s->uplink_bps);
    kv(c, r.x + 2 + half, row, 4, "up", buf, t->warn, t);

    char dur[32];
    fmt_duration(dur, sizeof dur, s->uptime_s);
    kv(c, r.x + 2, row + 1, 5, "time", dur, t->text, t);
    snprintf(buf, sizeof buf, "%d Mbps", s->eth_speed_mbps);
    kv(c, r.x + 2 + half, row + 1, 4, "eth", buf, t->text, t);

    char class_name[16], mobility[16], update_state[16], code[16];
    fit_label(class_name, sizeof class_name, dish_class_name(s->class_of_service), 12);
    fit_label(mobility, sizeof mobility, dish_mobility_name(s->mobility_class), 10);
    fit_label(update_state, sizeof update_state, dish_update_short_name(s->software_update_state), 13);
    fit_label(code, sizeof code, dish_disablement_name(s->disablement_code), 12);
    kv(c, r.x + 2, row + 2, 5, "class", class_name, t->text, t);
    kv(c, r.x + 2 + half, row + 2, 4, "mob", mobility, t->text, t);

    kv(c, r.x + 2, row + 3, 5, "fw", update_state, s->software_update_state > 1 ? t->warn : t->muted, t);
    kv(c, r.x + 2 + half, row + 3, 5, "code", code, s->disablement_code == 1 ? t->ok : t->warn, t);

    int chip_y = row + 4;
    if (chip_y < r.y + r.h - 1) {
        const char *names[6] = {"cady", "scp", "l1l2", "xphy", "aap", "rf"};
        bool oks[6] = {s->ready.cady, s->ready.scp, s->ready.l1l2, s->ready.xphy, s->ready.aap, s->ready.rf};
        int x = r.x + 2;
        for (int i = 0; i < 6 && x + (int)strlen(names[i]) < r.x + r.w - 2; i++) {
            x += cv_text(c, x, chip_y, names[i], oks[i] ? t->ok : t->dim, t->panel, 0);
            x += 1;
        }
    }
}

static void draw_tilt(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    panel(c, r, t, "TILT", false);
    if (!a->have_status) {
        cv_text(c, r.x + 2, r.y + 1, "no alignment data yet", t->muted, t->panel, 0);
        return;
    }
    const DishStatus *s = &a->status;
    const Alignment *al = &s->alignment;
    char buf[64];
    int lw = 8;

    snprintf(buf, sizeof buf, "%.2f°", al->tilt_angle_deg);
    kv(c, r.x + 2, r.y + 1, lw, "tilt", buf, t->warn, t);
    int gauge_w = r.w - 12;
    if (gauge_w > 18) {
        gauge_w = 18;
    }
    if (gauge_w >= 4) {
        bar_gauge(c, r.x + 2, r.y + 2, gauge_w, al->tilt_angle_deg / 60.0f, t, t->ok, t->warn);
    }

    snprintf(buf, sizeof buf, "%.2f°", s->boresight_azimuth_deg);
    kv(c, r.x + 2, r.y + 3, lw, "az", buf, t->text, t);
    snprintf(buf, sizeof buf, "%.2f°", s->boresight_elevation_deg);
    kv(c, r.x + 2, r.y + 4, lw, "el", buf, t->text, t);

    snprintf(buf, sizeof buf, "%.1f° / %.1f°", al->desired_azimuth_deg, al->desired_elevation_deg);
    kv(c, r.x + 2, r.y + 5, lw, "want", buf, t->muted, t);
    snprintf(buf, sizeof buf, "%+.1f  %+.1f", s->boresight_azimuth_deg - al->desired_azimuth_deg,
             s->boresight_elevation_deg - al->desired_elevation_deg);
    kv(c, r.x + 2, r.y + 6, lw, "delta", buf, t->accent3, t);

    bool converged = al->attitude_state == 2;
    snprintf(buf, sizeof buf, "%s  ±%.2f°", dish_attitude_name(al->attitude_state), al->attitude_uncertainty_deg);
    kv(c, r.x + 2, r.y + 7, lw, "att", buf, converged ? t->ok : t->warn, t);
    if (r.y + 8 < r.y + r.h - 1) {
        kv(c, r.x + 2, r.y + 8, lw, "act",
           al->has_actuators == 1 ? dish_actuator_name(al->actuator_state) : "manual", t->muted, t);
    }
}

static void draw_location(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    panel(c, r, t, "INSTALLATION", false);
    int inner = r.w - 4;
    if (inner < 8) {
        inner = 8;
    }
    if (!a->have_location) {
        cv_text(c, r.x + 2, r.y + 1, "asking the dish …", t->muted, t->panel, 0);
    } else if (a->location.available) {
        const Location *loc = &a->location;
        char buf[96];
        snprintf(buf, sizeof buf, "%.6f°", loc->latitude);
        kv(c, r.x + 2, r.y + 1, 8, "lat", buf, t->text, t);
        snprintf(buf, sizeof buf, "%.6f°", loc->longitude);
        kv(c, r.x + 2, r.y + 2, 8, "lon", buf, t->text, t);
        snprintf(buf, sizeof buf, "%.1f m  ±%.1f m", loc->altitude_m, loc->sigma_m);
        kv(c, r.x + 2, r.y + 3, 8, "alt", buf, t->text, t);
        kv(c, r.x + 2, r.y + 4, 8, "source",
           loc->from_diagnostics ? "diagnostics" : dish_position_source_name(loc->source), t->accent, t);
    } else {
        char reason[160];
        dish_format_location_reason(&a->location, reason, sizeof reason);
        kv(c, r.x + 2, r.y + 1, 8, "coords", "not shared", t->warn, t);
        cv_text(c, r.x + 2, r.y + 2, "reason", t->muted, t->panel, 0);
        cv_text_wrap(c, r.x + 10, r.y + 2, inner - 8, 2, reason, t->muted, t->panel);
    }

    if (a->have_status) {
        const GpsStats *g = &a->status.gps;
        char buf[96];
        snprintf(buf, sizeof buf, "%s  %u sats  %s", g->gps_valid ? "fix" : "no fix", g->gps_sats,
                 dish_attitude_name(g->pnt_state));
        kv(c, r.x + 2, r.y + r.h - 3, 8, "gps", buf, g->gps_valid ? t->ok : t->bad, t);
        snprintf(buf, sizeof buf, "%.3f%%  map %s", a->status.obstruction.fraction_obstructed * 100.0f,
                 a->status.obstruction.map_valid ? "valid" : "pending");
        kv(c, r.x + 2, r.y + r.h - 2, 8, "obstruct", buf,
           a->status.obstruction.fraction_obstructed < 0.01f ? t->ok : t->warn, t);
    }
}

static void draw_alerts(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    bool any = false;
    for (int i = 0; i < ALERT_COUNT; i++) {
        any |= a->have_status && a->status.alerts[i];
    }
    panel(c, r, t, "ALERTS", any);
    if (!a->have_status) {
        cv_text(c, r.x + 2, r.y + 1, "no status yet", t->muted, t->panel, 0);
        return;
    }
    int y = r.y + 1;
    int max_y = r.y + r.h - 1;
    if (!any) {
        cv_text(c, r.x + 2, y, "all clear", t->ok, t->panel, 0);
        y++;
    }
    for (int i = 0; i < ALERT_COUNT && y < max_y; i++) {
        if (!a->status.alerts[i]) {
            continue;
        }
        cv_text(c, r.x + 2, y, "▲", t->bad, t->panel, 0);
        cv_text(c, r.x + 4, y, ALERT_DEFS[i].label, t->bad, t->panel, 0);
        y++;
    }
    if (a->status.snr_persistently_low && y < max_y) {
        cv_text(c, r.x + 2, y++, "▲ signal persistently low", t->warn, t->panel, 0);
    }
    if (a->status.dl_restricted_reason > 1 && y < max_y) {
        char buf[64];
        snprintf(buf, sizeof buf, "↓ %s", dish_restriction_name(a->status.dl_restricted_reason));
        cv_text(c, r.x + 2, y++, buf, t->warn, t->panel, 0);
    }
    if (a->status.ul_restricted_reason > 1 && y < max_y) {
        char buf[64];
        snprintf(buf, sizeof buf, "↑ %s", dish_restriction_name(a->status.ul_restricted_reason));
        cv_text(c, r.x + 2, y++, buf, t->warn, t->panel, 0);
    }
    if (a->status.software_update_state > 1 && y < max_y) {
        char buf[64];
        snprintf(buf, sizeof buf, "update  %s", dish_update_name(a->status.software_update_state));
        cv_text(c, r.x + 2, y, buf, t->info, t->panel, 0);
    }
}

static void plot_series(Canvas *c, Rect r, const float *v, int n, float ymax, const Theme *t) {
    BrailleGrid *g = bg_new(r.w, r.h);
    if (!g) {
        return;
    }
    int dw = r.w * 2;
    int dh = r.h * 4;
    for (int gy = 1; gy <= 3; gy++) {
        int yy = dh * gy / 4;
        for (int dx = 0; dx < dw; dx += 4) {
            bg_set(g, dx, yy, t->dim);
        }
    }
    int prev_y = -1;
    for (int dx = 0; dx < dw; dx++) {
        float pos = n > 1 ? (float)dx * (float)(n - 1) / (float)(dw - 1) : 0.0f;
        int i0 = (int)pos;
        float frac = pos - (float)i0;
        float v0 = v[i0 < n ? i0 : n - 1];
        float v1 = v[(i0 + 1) < n ? i0 + 1 : n - 1];
        float val = v0 + (v1 - v0) * frac;
        float norm = clampf(val / ymax, 0.0f, 1.0f);
        int y = (int)lroundf((1.0f - norm) * (float)(dh - 1));
        Rgb col = rgb_ramp(t->ping, 3, norm);
        Rgb fill = rgb_mix(col, t->panel, 0.78f);
        for (int dy = y + 1; dy < dh; dy += 2) {
            bg_set(g, dx, dy, fill);
        }
        if (prev_y >= 0) {
            int lo = prev_y < y ? prev_y : y;
            int hi = prev_y < y ? y : prev_y;
            for (int dy = lo; dy <= hi; dy++) {
                bg_set(g, dx, dy, col);
            }
        }
        bg_set(g, dx, y, col);
        prev_y = y;
    }
    bg_draw(c, r, g, t->panel);
    bg_free(g);
}

static void draw_ping(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    panel(c, r, t, "PING  15m", false);

    int n = 0;
    float *series = ping_series(a, &n);
    Rect plot = rect(r.x + 1, r.y + 1, r.w - 2, r.h - 3);
    if (!series || plot.h < 3) {
        cv_text(c, r.x + 2, r.y + 2, "waiting for samples", t->muted, t->panel, 0);
        free(series);
        return;
    }

    float shown_max = 0;
    float lo = series[0], hi = series[0], sum = 0;
    int valid = 0;
    for (int i = 0; i < n; i++) {
        float v = series[i];
        if (!isfinite(v)) {
            continue;
        }
        shown_max = fmaxf(shown_max, v);
        lo = fminf(lo, v);
        hi = fmaxf(hi, v);
        sum += v;
        valid++;
    }
    float ymax = fmaxf(40.0f, shown_max * 1.1f);
    plot_series(c, plot, series, n, ymax, t);
    cv_textf(c, r.x + r.w - 8, r.y + 1, t->dim, t->panel, 0, "%4.0fms", ymax);

    if (valid) {
        float *sorted = malloc(sizeof(float) * (size_t)valid);
        int k = 0;
        for (int i = 0; sorted && i < n; i++) {
            if (isfinite(series[i])) {
                sorted[k++] = series[i];
            }
        }
        for (int i = 1; i < k; i++) {
            float x = sorted[i];
            int j = i - 1;
            while (j >= 0 && sorted[j] > x) {
                sorted[j + 1] = sorted[j];
                j--;
            }
            sorted[j + 1] = x;
        }
        float p95 = sorted ? sorted[(int)((valid - 1) * 0.95f)] : hi;
        free(sorted);

        int x = r.x + 2;
        int y = r.y + r.h - 2;
        int limit = r.x + r.w - 2;
        char item[48];
        struct {
            const char *fmt;
            float v;
            Rgb col;
            uint8_t attr;
        } stats[] = {
            {"now %.1f", a->status.pop_ping_latency_ms, t->text, ATTR_BOLD},
            {"min %.1f", lo, t->ok, 0},
            {"avg %.1f", sum / (float)valid, t->warn, 0},
            {"p95 %.1f", p95, t->accent3, 0},
            {"max %.1f", hi, t->bad, 0},
            {"drop %.2f%%", a->status.pop_ping_drop_rate * 100.0f, t->accent2, 0},
        };
        for (size_t i = 0; i < sizeof stats / sizeof stats[0]; i++) {
            snprintf(item, sizeof item, stats[i].fmt, stats[i].v);
            int w = cv_text_width(item);
            if (x + w > limit) {
                break;
            }
            cv_text(c, x, y, item, stats[i].col, t->panel, stats[i].attr);
            x += w + 2;
        }
        snprintf(item, sizeof item, "n=%d", valid);
        if (x + (int)strlen(item) <= limit) {
            cv_text(c, x, y, item, t->muted, t->panel, 0);
        }
    }
    free(series);
}

static void rate_parts(double bps, char *num, size_t nn, char *unit, size_t nu) {
    if (bps < 0) bps = 0;
    if (bps < 1e3) {
        snprintf(num, nn, "%.0f", bps);
        snprintf(unit, nu, "bps");
    } else if (bps < 1e6) {
        snprintf(num, nn, "%.1f", bps / 1e3);
        snprintf(unit, nu, "kbps");
    } else if (bps < 1e9) {
        snprintf(num, nn, "%.1f", bps / 1e6);
        snprintf(unit, nu, "Mbps");
    } else {
        snprintf(num, nn, "%.2f", bps / 1e9);
        snprintf(unit, nu, "Gbps");
    }
}

static void draw_rate_row(Canvas *c, Rect row, const char *arrow, double bps, double peak_bps, const float *series,
                          size_t n, Rgb col, const Theme *t) {
    char num[24], unit[12], peak_num[24], peak_unit[12];
    rate_parts(bps, num, sizeof num, unit, sizeof unit);
    rate_parts(peak_bps, peak_num, sizeof peak_num, peak_unit, sizeof peak_unit);
    char rate_text[80];
    snprintf(rate_text, sizeof rate_text, "%s %s %s", arrow, num, unit);
    int x = cv_text(c, row.x, row.y, rate_text, col, t->panel, ATTR_BOLD);
    char peak_text[96];
    snprintf(peak_text, sizeof peak_text, "  peak %s %s", peak_num, peak_unit);
    cv_text(c, row.x + x, row.y, peak_text, t->muted, t->panel, 0);
    if (row.h > 1) {
        cv_sparkline(c, rect(row.x, row.y + 1, row.w, row.h - 1), series, n, 0.0f, (float)peak_bps, t->spark, 2,
                     t->panel);
    }
}

static void draw_throughput(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    panel(c, r, t, "THROUGHPUT", false);
    float down[SERIES_CAP], up[SERIES_CAP];
    size_t nd = series_copy(&a->down, down, SERIES_CAP);
    size_t nu = series_copy(&a->up, up, SERIES_CAP);
    float dpeak = 1e4f, upeak = 1e4f;
    for (size_t i = 0; i < nd; i++) dpeak = fmaxf(dpeak, down[i]);
    for (size_t i = 0; i < nu; i++) upeak = fmaxf(upeak, up[i]);
    if (r.w < 20 || r.h < 4) {
        return;
    }
    int inner = r.h - 2;
    int dh = (inner + 1) / 2;
    draw_rate_row(c, rect(r.x + 2, r.y + 1, r.w - 4, dh), "dn", series_last(&a->down, 0.0f), dpeak, down, nd, t->ok, t);
    draw_rate_row(c, rect(r.x + 2, r.y + 1 + dh, r.w - 4, inner - dh), "up", series_last(&a->up, 0.0f), upeak, up, nu,
                  t->warn, t);
}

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
    if (v < 0.0f) return t->heat[0];
    if (v < 0.05f) return t->heat[1];
    if (v < 0.30f) return t->heat[2];
    if (v < 0.60f) return t->heat[3];
    if (v < 0.85f) return t->heat[4];
    return t->heat[5];
}

static void draw_sky(Canvas *c, const AppSnap *a, Rect r, const Theme *t) {
    panel(c, r, t, "SKY MAP", false);
    const ObstructionMap *m = &a->obstruction;
    if (!a->have_obstruction || !m->snr || m->rows == 0 || m->cols == 0) {
        cv_text(c, r.x + 2, r.y + 1, "no obstruction data yet  (o)", t->muted, t->panel, 0);
        return;
    }

    int inner_h = r.h - 2;
    int inner_w = r.w - 4;
    int legend_w = r.w < 60 ? 12 : 26;

    int dot_side = 4 * inner_h;
    int dot_room = 2 * (inner_w - legend_w);
    if (dot_side > dot_room) {
        dot_side = dot_room;
    }
    int source_side = (int)(m->rows < m->cols ? m->rows : m->cols);
    if (dot_side > source_side * 2) {
        dot_side = source_side * 2;
    }
    dot_side &= ~1;
    if (dot_side < 8) {
        return;
    }
    int map_w = dot_side / 2;
    int map_h = (dot_side + 3) / 4;
    int ox = r.x + 2;
    int oy = r.y + 1 + (inner_h - map_h) / 2;

    for (int cy = 0; cy < map_h; cy++) {
        for (int cx = 0; cx < map_w; cx++) {
            uint8_t bits = 0;
            float worst = -1.0f;
            for (int dy = 0; dy < 4; dy++) {
                for (int dx = 0; dx < 2; dx++) {
                    int px = cx * 2 + dx;
                    int py = cy * 4 + dy;
                    if (px >= dot_side || py >= dot_side) {
                        continue;
                    }
                    float v = map_pixel(m, py, dot_side, px, dot_side);
                    if (v >= 0.0f) {
                        bits |= SKY_BRAILLE_BITS[dx][dy];
                        if (worst < 0.0f || v < worst) {
                            worst = v;
                        }
                    }
                }
            }
            if (bits) {
                cv_put(c, ox + cx, oy + cy, SKY_BRAILLE_BASE + bits, heat_color(t, worst), t->panel, 0);
            } else {
                cv_put(c, ox + cx, oy + cy, ' ', t->panel, t->panel, 0);
            }
        }
    }

    int lx = ox + map_w + 3;
    int ly = r.y + 1;
    const char *names[6] = {"none", "blocked", "weak", "ok", "good", "clear"};
    for (int i = 0; i < 6; i++) {
        cv_text(c, lx, ly + i, "·", t->heat[i], t->panel, ATTR_BOLD);
        cv_text(c, lx + 2, ly + i, names[i], t->muted, t->panel, 0);
    }

    const ObstructionStats *s = &a->status.obstruction;
    int sx = lx + 12;
    if (r.x + r.w - sx < 20) {
        return;
    }
    cv_textf(c, sx, ly, t->text, t->panel, 0, "obstructed  %.3f%%", s->fraction_obstructed * 100.0f);
    cv_textf(c, sx, ly + 1, t->muted, t->panel, 0, "patches     %u", s->patches_valid);
    cv_textf(c, sx, ly + 2, t->muted, t->panel, 0, "valid       %.1f h", s->valid_s / 3600.0f);
    cv_textf(c, sx, ly + 3, s->map_valid ? t->ok : t->warn, t->panel, 0, "map         %s",
             s->map_valid ? "valid" : "pending");
    cv_textf(c, sx, ly + 4, s->currently_obstructed ? t->bad : t->ok, t->panel, 0, "now         %s",
             s->currently_obstructed ? "blocked" : "clear");
}

static void draw_help(Canvas *c, const Theme *t) {
    int w = 52, h = 15;
    int x = (c->w - w) / 2, y = (c->h - h) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    Rect r = rect(x, y, w, h);
    cv_box(c, r, t->border, t->panel, false);
    cv_text(c, x + 2, y, " keys ", t->muted, t->panel, 0);
    const char *rows[][2] = {
        {"q", "quit"},
        {"r", "refresh everything now"},
        {"l", "ask the dish for its location"},
        {"o", "fetch the obstruction map"},
        {"p", "pause / resume polling"},
        {"c", "clear the ping graph"},
        {"t", "cycle colour theme"},
        {"h", "toggle this help"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        cv_textf(c, x + 4, y + 2 + (int)i, t->accent, t->panel, ATTR_BOLD, "%s", rows[i][0]);
        cv_text(c, x + 8, y + 2 + (int)i, rows[i][1], t->text, t->panel, 0);
    }
    cv_text(c, x + 4, y + 11, "Read-only: nothing here changes the dish.", t->muted, t->panel, 0);
    cv_text(c, x + 4, y + 12, "Esc or h closes this panel.", t->muted, t->panel, 0);
}

static void draw_footer(Canvas *c, const AppSnap *a, UiState *ui, const Theme *t, double now) {
    int y = c->h - 1;
    cv_fill(c, rect(0, y, c->w, 1), t->bg);
    const char *keys[][2] = {{"q", "quit"}, {"r", "refresh"}, {"l", "loc"}, {"o", "map"},
                             {"p", "pause"}, {"c", "clear"}, {"t", "theme"}, {"h", "help"}};
    int x = 1;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        x += cv_text(c, x, y, keys[i][0], t->accent, t->bg, 0);
        x += cv_text(c, x + 1, y, keys[i][1], t->dim, t->bg, 0) + 2;
    }

    char msg[200];
    Rgb col = t->muted;
    if (now < ui->flash_until) {
        snprintf(msg, sizeof msg, "%s", ui->flash);
        col = t->accent;
    } else if (a->error[0] && !a->connected) {
        snprintf(msg, sizeof msg, "%s", a->error);
        col = t->bad;
    } else if (a->have_status) {
        snprintf(msg, sizeof msg, "%s  ·  %llu", a->target, (unsigned long long)a->polls_ok);
    } else {
        snprintf(msg, sizeof msg, "%s", a->discovering ? "searching …" : a->target);
    }
    int mx = c->w - cv_text_width(msg) - 2;
    if (mx > x + 2) {
        cv_text(c, mx, y, msg, col, t->bg, 0);
    }
}

void ui_flash(UiState *ui, double now, const char *msg) {
    fmt_copy(ui->flash, sizeof ui->flash, msg);
    ui->flash_until = now + FLASH_SECONDS;
}

void ui_draw(Canvas *c, App *a, UiState *ui, double now) {
    const Theme *t = theme_of(ui);
    cv_clear(c, t->bg);

    if (c->w < UI_MIN_COLS || c->h < UI_MIN_ROWS) {
        const char *msg = "terminal too small: need 80×32";
        cv_text(c, (c->w - (int)strlen(msg)) / 2, c->h / 2, msg, t->warn, t->bg, ATTR_BOLD);
        return;
    }

    AppSnap snap;
    app_snapshot(a, &snap);

    draw_top(c, &snap, t);

    int body_y = 1;
    int body_h = c->h - 2;
    int left_w = c->w * 38 / 100;
    if (left_w < 40) left_w = 40;
    if (left_w > 52) left_w = 52;
    int right_w = c->w - left_w;

    bool tall = body_h >= 32;
    int lmin[4] = {12, 10, 7, 3};
    int lweight[4] = {4, 3, 2, 1};
    int lh[4];
    split_vertical(body_h, lmin, lweight, tall ? 4 : 3, lh);
    if (!tall) {
        lh[2] = 0;
        int spare[3] = {12, 10, 3};
        split_vertical(body_h, spare, lweight, 3, lh);
    }
    int ly = body_y;
    draw_connection(c, &snap, rect(0, ly, left_w, lh[0]), t);
    ly += lh[0];
    draw_tilt(c, &snap, rect(0, ly, left_w, lh[1]), t);
    ly += lh[1];
    if (tall) {
        draw_location(c, &snap, rect(0, ly, left_w, lh[2]), t);
        ly += lh[2];
    }
    draw_alerts(c, &snap, rect(0, ly, left_w, lh[tall ? 3 : 2]), t);

    int rmin[3] = {tall ? 10 : 9, 6, 8};
    int rweight[3] = {5, 2, 4};
    int rh[3];
    split_vertical(body_h, rmin, rweight, 3, rh);
    int ry = body_y;
    draw_ping(c, &snap, rect(left_w, ry, right_w, rh[0]), t);
    ry += rh[0];
    draw_throughput(c, &snap, rect(left_w, ry, right_w, rh[1]), t);
    ry += rh[1];
    draw_sky(c, &snap, rect(left_w, ry, right_w, rh[2]), t);

    draw_footer(c, &snap, ui, t, now);
    app_snapshot_free(&snap);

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
        ui_flash(ui, now, "ping graph cleared");
        break;
    case 't':
    case 'T':
        ui->theme = (ui->theme + 1) % THEME_COUNT;
        ui_flash(ui, now, THEMES[ui->theme].name);
        break;
    case 'h':
    case 'H':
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

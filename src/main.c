/* sltop: a terminal dashboard for the Starlink dish's gRPC API. */

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "canvas.h"
#include "term.h"
#include "ui.h"
#include "util.h"

#define VERSION "0.3.0"
#define FRAME_SECONDS (1.0 / 30.0)

typedef struct {
    const char *target;
    TransportKind transport;
    int timeout_ms;
    const char *log_path;
    const char *theme;
    bool dump;
    bool force_256;
    bool snap_json;
    int snap_w, snap_h;
} Options;

static void usage(FILE *out) {
    fprintf(out,
            "usage: sltop [options]\n"
            "\n"
            "  --target HOST[:PORT]     dish address (default: discover on 192.168.x.x)\n"
            "  --transport grpc|grpc-web\n"
            "                           native gRPC on :9200 (default) or gRPC-web on :9201\n"
            "  --theme btop|starlink|aurora|ember\n"
            "  --timeout MS             per-request timeout (default 3000)\n"
            "  --log FILE               append diagnostics to FILE\n"
            "  --dump                   print decoded values once and exit\n"
            "  --snapshot WxH           render one frame as plain text and exit\n"
            "  --json                   with --snapshot, emit cell colours as JSON\n"
            "  --256                    use 256-colour output instead of truecolour\n"
            "  --version, --help\n"
            "\n"
            "keys: q quit · r refresh · l location · o obstruction · p pause · c clear ping · t theme · h help\n");
}

static const char *value_of(int argc, char **argv, int *i, const char *name) {
    size_t n = strlen(name);
    if (strncmp(argv[*i], name, n) == 0 && argv[*i][n] == '=') {
        return argv[*i] + n + 1;
    }
    if (strcmp(argv[*i], name) == 0 && *i + 1 < argc) {
        return argv[++(*i)];
    }
    return NULL;
}

static int theme_index(const char *name) {
    for (int i = 0; i < THEME_COUNT; i++) {
        if (strcmp(THEMES[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static bool parse_args(int argc, char **argv, Options *o) {
    for (int i = 1; i < argc; i++) {
        const char *v;
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(stdout);
            exit(0);
        } else if (strcmp(argv[i], "--version") == 0) {
            printf("sltop %s\n", VERSION);
            exit(0);
        } else if (strcmp(argv[i], "--dump") == 0) {
            o->dump = true;
        } else if (strcmp(argv[i], "--256") == 0) {
            o->force_256 = true;
        } else if (strcmp(argv[i], "--json") == 0) {
            o->snap_json = true;
        } else if ((v = value_of(argc, argv, &i, "--target"))) {
            o->target = v;
        } else if ((v = value_of(argc, argv, &i, "--transport"))) {
            if (strcmp(v, "grpc") == 0) {
                o->transport = TRANSPORT_GRPC;
            } else if (strcmp(v, "grpc-web") == 0) {
                o->transport = TRANSPORT_GRPC_WEB;
            } else {
                fprintf(stderr, "unknown transport: %s\n", v);
                return false;
            }
        } else if ((v = value_of(argc, argv, &i, "--theme"))) {
            if (theme_index(v) < 0) {
                fprintf(stderr, "unknown theme: %s (btop, starlink, aurora, ember)\n", v);
                return false;
            }
            o->theme = v;
        } else if ((v = value_of(argc, argv, &i, "--timeout"))) {
            o->timeout_ms = atoi(v);
            if (o->timeout_ms <= 0) {
                fprintf(stderr, "bad timeout: %s\n", v);
                return false;
            }
        } else if ((v = value_of(argc, argv, &i, "--log"))) {
            o->log_path = v;
        } else if ((v = value_of(argc, argv, &i, "--snapshot"))) {
            if (sscanf(v, "%dx%d", &o->snap_w, &o->snap_h) != 2 || o->snap_w < 1 || o->snap_h < 1) {
                fprintf(stderr, "bad snapshot size (want WxH): %s\n", v);
                return false;
            }
        } else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            usage(stderr);
            return false;
        }
    }
    return true;
}

static bool truecolor_terminal(bool force_256) {
    if (force_256) {
        return false;
    }
    const char *ct = getenv("COLORTERM");
    return ct && (strstr(ct, "truecolor") || strstr(ct, "24bit"));
}

static bool data_ready(App *a, bool need_all) {
    app_lock(a);
    bool ok = a->have_status && a->have_history;
    if (need_all) {
        ok = ok && a->have_obstruction && a->have_location;
    }
    app_unlock(a);
    return ok;
}

static void print_dump(App *a) {
    app_lock(a);
    const DishStatus *s = &a->status;
    printf("target=%s\n", a->target);
    printf("device_id=%s\n", s->device.id);
    printf("hardware_version=%s\n", s->device.hardware_version);
    printf("software_version=%s\n", s->device.software_version);
    printf("online=%d\n", dish_online(s) ? 1 : 0);
    printf("disablement_code=%s\n", dish_disablement_name(s->disablement_code));
    printf("ping_ms=%.4f\n", s->pop_ping_latency_ms);
    printf("drop_rate=%.6f\n", s->pop_ping_drop_rate);
    printf("downlink_bps=%.3f\n", s->downlink_bps);
    printf("uplink_bps=%.3f\n", s->uplink_bps);
    printf("boresight_azimuth_deg=%.4f\n", s->boresight_azimuth_deg);
    printf("boresight_elevation_deg=%.4f\n", s->boresight_elevation_deg);
    printf("tilt_angle_deg=%.4f\n", s->alignment.tilt_angle_deg);
    printf("attitude_state=%s\n", dish_attitude_name(s->alignment.attitude_state));
    printf("signal_quality=%.4f\n", s->signal_quality);
    printf("uptime_s=%llu\n", (unsigned long long)s->uptime_s);
    printf("eth_speed_mbps=%d\n", s->eth_speed_mbps);
    printf("fraction_obstructed=%.6f\n", s->obstruction.fraction_obstructed);
    printf("patches_valid=%u\n", s->obstruction.patches_valid);
    printf("gps_sats=%u\n", s->gps.gps_sats);
    printf("connected_routers=%u\n", s->connected_routers);
    int alerts = 0;
    for (int i = 0; i < ALERT_COUNT; i++) alerts += s->alerts[i];
    printf("alert_count=%d\n", alerts);
    printf("history_current=%llu\n", (unsigned long long)(a->history ? a->history->current : 0));
    printf("history_samples=%u\n", a->history ? a->history->count_ping : 0);
    printf("history_last_ping_ms=%.4f\n",
           a->history && a->history->count_ping ? a->history->ping_ms[a->history->count_ping - 1] : 0.0f);
    printf("obstruction_rows=%u\n", a->obstruction.rows);
    printf("obstruction_cols=%u\n", a->obstruction.cols);
    printf("obstruction_observed=%.6f\n", obstruction_observed_fraction(&a->obstruction));
    printf("location_available=%d\n", a->location.available ? 1 : 0);
    if (a->location.available) {
        printf("location_lat=%.6f\n", a->location.latitude);
        printf("location_lon=%.6f\n", a->location.longitude);
        printf("location_alt_m=%.3f\n", a->location.altitude_m);
    } else {
        printf("location_reason=%s\n", a->location.reason);
    }
    app_unlock(a);
}

static int run_dump(const AppOptions *ao) {
    App a;
    if (!app_start(&a, ao)) {
        fprintf(stderr, "could not start poller\n");
        return 1;
    }
    double deadline = mono_now() + 15.0;
    while (!data_ready(&a, true) && mono_now() < deadline) {
        sleep_ms(50);
    }
    if (!data_ready(&a, true)) {
        app_lock(&a);
        fprintf(stderr, "no complete reply from %s: %s\n", a.target, a.error[0] ? a.error : "timed out");
        app_unlock(&a);
        app_stop(&a);
        return 2;
    }
    print_dump(&a);
    app_stop(&a);
    return 0;
}

static int run_snapshot(const AppOptions *ao, int w, int h, bool json) {
    App a;
    if (!app_start(&a, ao)) {
        fprintf(stderr, "could not start poller\n");
        return 1;
    }
    double deadline = mono_now() + 15.0;
    while (!data_ready(&a, true) && mono_now() < deadline) {
        sleep_ms(50);
    }
    Canvas cv;
    if (!cv_init(&cv, w, h)) {
        app_stop(&a);
        return 1;
    }
    UiState ui = {0};
    ui_draw(&cv, &a, &ui, mono_now());
    if (json) {
        cv_dump_json(&cv, stdout);
    } else {
        cv_dump_text(&cv, stdout);
    }
    cv_free(&cv);
    app_stop(&a);
    return 0;
}

static int run_tui(const AppOptions *ao, const Options *o) {
    App a;
    if (!app_start(&a, ao)) {
        fprintf(stderr, "could not start poller\n");
        return 1;
    }
    if (!term_init()) {
        fprintf(stderr, "sltop needs an interactive terminal (try --snapshot 120x40)\n");
        app_stop(&a);
        return 1;
    }

    UiState ui = {0};
    if (o->theme) {
        int idx = theme_index(o->theme);
        if (idx >= 0) {
            ui.theme = idx;
        }
    }

    bool truecolor = truecolor_terminal(o->force_256);
    int cols, rows;
    term_size(&cols, &rows);
    Canvas cv;
    if (!cv_init(&cv, cols, rows)) {
        term_restore();
        app_stop(&a);
        return 1;
    }

    Buf out = {0};
    double next_frame = 0;
    bool quit = false;
    while (!quit) {
        if (term_take_quit_signal()) {
            break;
        }
        if (term_take_resize()) {
            term_size(&cols, &rows);
            cv_resize(&cv, cols, rows);
            cv_invalidate(&cv);
        }

        int key = term_read_key(10);
        if (key > 0) {
            quit = ui_key(&a, &ui, key, mono_now());
            if (quit) {
                break;
            }
        }

        double now = mono_now();
        if (now >= next_frame) {
            ui_draw(&cv, &a, &ui, now);
            buf_clear(&out);
            buf_puts(&out, "\x1b[H");
            cv_flush_ansi(&cv, &out, truecolor);
            term_write(out.data, out.len);
            next_frame = now + FRAME_SECONDS;
        }
    }

    buf_free(&out);
    cv_free(&cv);
    term_restore();
    app_stop(&a);
    return 0;
}

int main(int argc, char **argv) {
    Options o = {
        .transport = TRANSPORT_GRPC,
        .timeout_ms = 3000,
    };
    if (!parse_args(argc, argv, &o)) {
        return 2;
    }

    AppOptions ao = {
        .target = o.target,
        .transport = o.transport,
        .timeout_ms = o.timeout_ms,
        .log_path = o.log_path,
    };

    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        fprintf(stderr, "libcurl init failed\n");
        return 1;
    }

    int rc;
    if (o.dump) {
        rc = run_dump(&ao);
    } else if (o.snap_w) {
        rc = run_snapshot(&ao, o.snap_w, o.snap_h, o.snap_json);
    } else {
        rc = run_tui(&ao, &o);
    }
    curl_global_cleanup();
    return rc;
}

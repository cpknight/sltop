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

#define VERSION "0.4.0"
#define DEFAULT_CHECK_URL "https://cp.cloudflare.com/generate_204"
#define FRAME_SECONDS (1.0 / 30.0)

typedef struct {
    const char *target;
    TransportKind transport;
    int timeout_ms;
    const char *log_path;
    const char *record_path;
    const char *theme;
    const char *check_url;
    const char *probes[APP_MAX_PROBES];
    int nprobes;
    bool offline;
    GraphStyle graph;
    double wait_s;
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
            "  --timeout MS             per-request timeout (default 3000)\n"
            "\n"
            "internet checks (measured from this computer):\n"
            "  --probe HOST             echo-probe HOST each second; repeat for up to %d\n"
            "                           (default: 1.1.1.1 and 8.8.8.8, plus your gateway and the dish)\n"
            "  --check-url URL|off      HTTPS check every 15 s (default %s)\n"
            "  --offline                talk to the dish only: no probes, no HTTPS check\n"
            "\n"
            "display and output:\n"
            "  --theme btop|starlink|aurora|ember\n"
            "  --graph braille|block    graph style (default braille)\n"
            "  --256                    use 256-colour output instead of truecolour\n"
            "  --record FILE            append one CSV row per second to FILE\n"
            "  --log FILE               append diagnostics and events to FILE\n"
            "  --dump                   print decoded values once and exit\n"
            "  --snapshot WxH           render one frame as plain text and exit\n"
            "  --json                   with --snapshot, emit cell colours as JSON\n"
            "  --wait SECONDS           with --snapshot/--dump, collect for this long first\n"
            "  --version, --help\n"
            "\n"
            "keys: q quit · r refresh · g graph · t theme · p pause · c clear · o map · l location · h help\n",
            APP_MAX_PROBES, DEFAULT_CHECK_URL);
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
        } else if (strcmp(argv[i], "--offline") == 0) {
            o->offline = true;
        } else if ((v = value_of(argc, argv, &i, "--probe"))) {
            if (o->nprobes >= APP_MAX_PROBES) {
                fprintf(stderr, "at most %d --probe hosts\n", APP_MAX_PROBES);
                return false;
            }
            o->probes[o->nprobes++] = v;
        } else if ((v = value_of(argc, argv, &i, "--check-url"))) {
            o->check_url = strcmp(v, "off") == 0 || strcmp(v, "none") == 0 ? "" : v;
        } else if ((v = value_of(argc, argv, &i, "--record"))) {
            o->record_path = v;
        } else if ((v = value_of(argc, argv, &i, "--graph"))) {
            if (strcmp(v, "braille") == 0) {
                o->graph = GRAPH_BRAILLE;
            } else if (strcmp(v, "block") == 0) {
                o->graph = GRAPH_BLOCK;
            } else {
                fprintf(stderr, "unknown graph style: %s (braille, block)\n", v);
                return false;
            }
        } else if ((v = value_of(argc, argv, &i, "--wait"))) {
            o->wait_s = atof(v);
            if (o->wait_s < 0 || o->wait_s > 3600) {
                fprintf(stderr, "bad wait: %s\n", v);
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
        if (a->net_enabled) {
            ok = ok && a->net_rounds >= 3;
        }
        if (a->http.enabled) {
            ok = ok && a->http.have;
        }
    }
    app_unlock(a);
    return ok;
}

/* Wait for a complete picture, and at least `extra` seconds. */
static bool wait_ready(App *a, double extra) {
    double start = mono_now();
    double deadline = start + 15.0 + extra;
    while (mono_now() < deadline) {
        if (data_ready(a, true) && mono_now() - start >= extra) {
            return true;
        }
        sleep_ms(50);
    }
    return data_ready(a, true);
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
    char missing[64];
    printf("ready_flags=%d\n", dish_ready_summary(&s->ready, missing, sizeof missing));
    printf("ready_missing=%s\n", missing);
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
    printf("probe_method=%s\n", a->net_enabled ? probe_method_name(a->probe_method) : "off");
    for (int i = 0; i < a->nhops; i++) {
        const Hop *h = &a->hops[i];
        char key[32];
        snprintf(key, sizeof key, "%s", h->kind == HOP_GATEWAY ? "gateway" : (h->kind == HOP_DISH ? "dish" : h->label));
        for (char *p = key; *p; p++) {
            if (*p == '.' || *p == '-' || *p == ':') *p = '_';
        }
        printf("probe_%s_host=%s\n", key, h->host);
        printf("probe_%s_ms=%.3f\n", key, h->last_ms);
        printf("probe_%s_loss=%.4f\n", key, h->sent ? (double)h->lost / h->sent : 0.0);
    }
    if (a->http.have) {
        printf("https_ok=%d\n", a->http.last.ok ? 1 : 0);
        printf("https_code=%ld\n", a->http.last.http_code);
        printf("https_total_ms=%.1f\n", a->http.last.total_ms);
        printf("https_dns_ms=%.1f\n", a->http.last.dns_ms);
        printf("https_connect_ms=%.1f\n", a->http.last.connect_ms);
        printf("https_tls_ms=%.1f\n", a->http.last.tls_ms);
        if (!a->http.last.ok) {
            printf("https_error=%s\n", a->http.last.err);
        }
    }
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

static int run_dump(const AppOptions *ao, double wait_s) {
    App a;
    if (!app_start(&a, ao)) {
        fprintf(stderr, "could not start poller\n");
        return 1;
    }
    if (!wait_ready(&a, wait_s)) {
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

static int run_snapshot(const AppOptions *ao, const Options *o) {
    int w = o->snap_w, h = o->snap_h;
    App a;
    if (!app_start(&a, ao)) {
        fprintf(stderr, "could not start poller\n");
        return 1;
    }
    wait_ready(&a, o->wait_s);
    Canvas cv;
    if (!cv_init(&cv, w, h)) {
        app_stop(&a);
        return 1;
    }
    UiState ui = {0};
    ui.graph = o->graph;
    if (o->theme) {
        ui.theme = theme_index(o->theme);
    }
    ui_draw(&cv, &a, &ui, mono_now());
    if (o->snap_json) {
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
    ui.graph = o->graph;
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
        .record_path = o.record_path,
        .offline = o.offline,
        .check_url = o.check_url ? o.check_url : DEFAULT_CHECK_URL,
    };
    if (o.nprobes) {
        for (int i = 0; i < o.nprobes; i++) {
            ao.probes[i] = o.probes[i];
        }
        ao.nprobes = o.nprobes;
    } else {
        ao.probes[0] = "1.1.1.1";
        ao.probes[1] = "8.8.8.8";
        ao.nprobes = 2;
    }

    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        fprintf(stderr, "libcurl init failed\n");
        return 1;
    }

    int rc;
    if (o.dump) {
        rc = run_dump(&ao, o.wait_s);
    } else if (o.snap_w) {
        rc = run_snapshot(&ao, &o);
    } else {
        rc = run_tui(&ao, &o);
    }
    curl_global_cleanup();
    return rc;
}

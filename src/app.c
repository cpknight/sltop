#include "app.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "discover.h"
#include "util.h"

#define STATUS_PERIOD 1.0
#define HISTORY_PERIOD 2.0
#define OBSTRUCTION_PERIOD 10.0
#define LOCATION_PERIOD 30.0
#define DISCOVERY_PROBE_MS 2500
#define TICK_MS 40

static void log_line(App *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void log_line(App *a, const char *fmt, ...) {
    if (!a->log) {
        return;
    }
    time_t now = time(NULL);
    char stamp[32];
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", &tmv);
    fprintf(a->log, "%s ", stamp);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(a->log, fmt, ap);
    va_end(ap);
    fputc('\n', a->log);
    fflush(a->log);
}

static void set_error(App *a, const char *err) {
    app_lock(a);
    a->connected = false;
    fmt_copy(a->error, sizeof a->error, err);
    a->polls_failed++;
    app_unlock(a);
}

static void poll_status(App *a, Transport *tp) {
    Buf req = {0}, resp = {0};
    char err[200] = {0};
    DishStatus s;
    bool ok = dish_build_request(RPC_STATUS, 0, &req) && transport_call(tp, &req, &resp, err, sizeof err) &&
              dish_decode_status(resp.data, resp.len, &s);
    if (!ok) {
        if (!err[0]) {
            snprintf(err, sizeof err, "malformed status response");
        }
        log_line(a, "status failed: %s", err);
        set_error(a, err);
    } else {
        app_lock(a);
        a->status = s;
        a->have_status = true;
        a->connected = true;
        a->error[0] = '\0';
        a->polls_ok++;
        a->status_at = mono_now();
        a->last_ok_at = a->status_at;
        series_push(&a->ping, s.pop_ping_latency_ms);
        series_push(&a->down, s.downlink_bps);
        series_push(&a->up, s.uplink_bps);
        series_push(&a->drop, s.pop_ping_drop_rate);
        app_unlock(a);
    }
    buf_free(&req);
    buf_free(&resp);
}

static void poll_history(App *a, Transport *tp) {
    Buf req = {0}, resp = {0};
    char err[200] = {0};
    DishHistory *h = malloc(sizeof *h);
    bool ok = h && dish_build_request(RPC_HISTORY, 0, &req) &&
              transport_call(tp, &req, &resp, err, sizeof err) &&
              dish_decode_history(resp.data, resp.len, h);
    if (ok) {
        app_lock(a);
        free(a->history);
        a->history = h;
        a->have_history = true;
        app_unlock(a);
    } else {
        log_line(a, "history failed: %s", err[0] ? err : "decode");
        free(h);
    }
    buf_free(&req);
    buf_free(&resp);
}

static void poll_obstruction(App *a, Transport *tp) {
    Buf req = {0}, resp = {0};
    char err[200] = {0};
    ObstructionMap m = {0};
    bool ok = dish_build_request(RPC_OBSTRUCTION, 0, &req) &&
              transport_call(tp, &req, &resp, err, sizeof err) &&
              dish_decode_obstruction(resp.data, resp.len, &m);
    if (ok) {
        app_lock(a);
        obstruction_map_free(&a->obstruction);
        a->obstruction = m;
        a->have_obstruction = true;
        app_unlock(a);
    } else {
        log_line(a, "obstruction failed: %s", err[0] ? err : "decode");
        obstruction_map_free(&m);
    }
    buf_free(&req);
    buf_free(&resp);
}

static bool call_location(Transport *tp, int source, Location *loc, char *err, size_t errlen) {
    Buf req = {0}, resp = {0};
    memset(loc, 0, sizeof *loc);
    err[0] = '\0';
    bool ok = dish_build_request(RPC_LOCATION, source, &req) &&
              transport_call(tp, &req, &resp, err, errlen) &&
              dish_decode_location(resp.data, resp.len, loc);
    buf_free(&req);
    buf_free(&resp);
    return ok && loc->available;
}

static void poll_location(App *a, Transport *tp) {
    char err[200] = {0};
    Location loc = {0};

    /* AUTO, then GPS, then STARLINK. Consumer firmware often refuses all of
     * these with PERMISSION_DENIED; that is policy, not a bug we can write
     * around. Diagnostics is a last read-only fallback. */
    static const int sources[] = {0, 4, 5};
    bool got = false;
    for (size_t i = 0; i < sizeof sources / sizeof *sources; i++) {
        if (call_location(tp, sources[i], &loc, err, sizeof err)) {
            got = true;
            break;
        }
    }

    if (!got) {
        loc.available = false;
        fmt_copy(loc.reason, sizeof loc.reason, err[0] ? err : "unavailable");

        Buf req = {0}, resp = {0};
        Location diag = {0};
        if (dish_build_request(RPC_DIAGNOSTICS, 0, &req) && transport_call(tp, &req, &resp, err, sizeof err) &&
            dish_decode_diagnostics_location(resp.data, resp.len, &diag)) {
            loc = diag;
        }
        buf_free(&req);
        buf_free(&resp);
    }

    app_lock(a);
    a->location = loc;
    a->have_location = true;
    app_unlock(a);
}

static void poll_device(App *a, Transport *tp) {
    Buf req = {0}, resp = {0};
    char err[200] = {0};
    DeviceInfo info;
    if (dish_build_request(RPC_DEVICE_INFO, 0, &req) && transport_call(tp, &req, &resp, err, sizeof err) &&
        dish_decode_device_info(resp.data, resp.len, &info)) {
        app_lock(a);
        a->device = info;
        a->have_device = true;
        app_unlock(a);
    }
    buf_free(&req);
    buf_free(&resp);
}

static void *poller_main(void *arg) {
    App *a = arg;
    char target[80] = "";

    app_lock(a);
    a->discovering = true;
    app_unlock(a);

    discover_target(a->opt.target, target, sizeof target, DISCOVERY_PROBE_MS, &a->stop);

    if (atomic_load(&a->stop)) {
        app_lock(a);
        a->discovering = false;
        app_unlock(a);
        return NULL;
    }

    if (a->opt.transport == TRANSPORT_GRPC_WEB) {
        char host[64];
        int port = 0;
        const char *colon = strrchr(target, ':');
        if (colon) {
            port = atoi(colon + 1);
        }
        transport_split_host(target, host, sizeof host);
        if (port <= 0 || port == 9200) {
            port = 9201;
        }
        snprintf(target, sizeof target, "%s:%d", host, port);
    }

    app_lock(a);
    fmt_copy(a->target, sizeof a->target, target);
    a->discovering = false;
    a->discovered = true;
    a->started_at = mono_now();
    app_unlock(a);
    log_line(a, "target %s", target);

    if (atomic_load(&a->stop)) {
        return NULL;
    }

    Transport *tp = transport_new(a->opt.transport, target, a->opt.timeout_ms);
    if (!tp) {
        set_error(a, "could not create transport");
        return NULL;
    }
    poll_device(a, tp);

    double next_status = 0, next_history = 0, next_obstruction = 0, next_location = 0;
    while (!atomic_load(&a->stop)) {
        double now = mono_now();
        if (atomic_exchange(&a->want_refresh, false)) {
            next_status = next_history = next_obstruction = next_location = 0;
        }
        if (atomic_exchange(&a->want_location, false)) {
            poll_location(a, tp);
            next_location = now + LOCATION_PERIOD;
        }
        if (atomic_exchange(&a->want_obstruction, false)) {
            poll_obstruction(a, tp);
            next_obstruction = now + OBSTRUCTION_PERIOD;
        }

        if (!atomic_load(&a->paused)) {
            if (now >= next_status) {
                poll_status(a, tp);
                next_status = mono_now() + STATUS_PERIOD;
            }
            if (now >= next_history) {
                poll_history(a, tp);
                next_history = mono_now() + HISTORY_PERIOD;
            }
            if (now >= next_obstruction) {
                poll_obstruction(a, tp);
                next_obstruction = mono_now() + OBSTRUCTION_PERIOD;
            }
            if (now >= next_location) {
                poll_location(a, tp);
                next_location = mono_now() + LOCATION_PERIOD;
            }
        }
        sleep_ms(TICK_MS);
    }
    transport_free(tp);
    return NULL;
}

bool app_start(App *a, const AppOptions *opt) {
    memset(a, 0, sizeof *a);
    a->opt = *opt;
    atomic_init(&a->stop, false);
    atomic_init(&a->paused, false);
    atomic_init(&a->want_refresh, false);
    atomic_init(&a->want_location, false);
    atomic_init(&a->want_obstruction, false);
    if (pthread_mutex_init(&a->mu, NULL) != 0) {
        return false;
    }
    if (opt->log_path) {
        a->log = fopen(opt->log_path, "a");
    }
    if (pthread_create(&a->thread, NULL, poller_main, a) != 0) {
        if (a->log) {
            fclose(a->log);
        }
        pthread_mutex_destroy(&a->mu);
        return false;
    }
    a->started = true;
    return true;
}

void app_stop(App *a) {
    if (!a->started) {
        return;
    }
    atomic_store(&a->stop, true);
    pthread_join(a->thread, NULL);
    a->started = false;
    free(a->history);
    a->history = NULL;
    obstruction_map_free(&a->obstruction);
    if (a->log) {
        fclose(a->log);
        a->log = NULL;
    }
    pthread_mutex_destroy(&a->mu);
}

void app_lock(App *a) {
    pthread_mutex_lock(&a->mu);
}

void app_unlock(App *a) {
    pthread_mutex_unlock(&a->mu);
}

void app_snapshot(App *a, AppSnap *s) {
    memset(s, 0, sizeof *s);
    app_lock(a);
    fmt_copy(s->target, sizeof s->target, a->target);
    s->discovering = a->discovering;
    s->discovered = a->discovered;
    s->connected = a->connected;
    s->paused = atomic_load(&a->paused);
    s->have_device = a->have_device;
    s->device = a->device;
    s->have_status = a->have_status;
    s->status = a->status;
    s->have_location = a->have_location;
    s->location = a->location;
    s->ping = a->ping;
    s->down = a->down;
    s->up = a->up;
    s->drop = a->drop;
    s->clear_ping_at = a->clear_ping_at;
    fmt_copy(s->error, sizeof s->error, a->error);
    s->polls_ok = a->polls_ok;
    if (a->have_history && a->history) {
        s->history = *a->history;
        s->have_history = true;
    }
    if (a->have_obstruction && a->obstruction.snr && a->obstruction.count) {
        size_t n = (size_t)a->obstruction.count;
        float *dup = malloc(n * sizeof(float));
        if (dup) {
            memcpy(dup, a->obstruction.snr, n * sizeof(float));
            s->obstruction = a->obstruction;
            s->obstruction.snr = dup;
            s->have_obstruction = true;
        }
    }
    app_unlock(a);
}

void app_snapshot_free(AppSnap *s) {
    obstruction_map_free(&s->obstruction);
}

void app_request_refresh(App *a) {
    atomic_store(&a->want_refresh, true);
}

void app_request_location(App *a) {
    atomic_store(&a->want_location, true);
}

void app_request_obstruction(App *a) {
    atomic_store(&a->want_obstruction, true);
}

void app_toggle_pause(App *a) {
    atomic_store(&a->paused, !atomic_load(&a->paused));
}

void app_clear_ping(App *a) {
    app_lock(a);
    a->clear_ping_at = a->history ? a->history->current : 0;
    series_clear(&a->ping);
    app_unlock(a);
}

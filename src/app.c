#include "app.h"

#include <arpa/inet.h>
#include <math.h>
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
#define PROBE_PERIOD 1.0
#define PROBE_TIMEOUT_MS 900
#define HTTP_PERIOD 15.0
#define HTTP_TIMEOUT_MS 5000
#define RESOLVE_RETRY 30.0
#define LOSS_EVENT_RUN 3 /* consecutive lost probes before an event */
#define DISCOVERY_PROBE_MS 2500
#define TICK_MS 40

static void log_line(App *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void log_vline(App *a, const char *fmt, va_list ap) {
    if (!a->log) {
        return;
    }
    time_t now = time(NULL);
    char stamp[32];
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", &tmv);
    fprintf(a->log, "%s ", stamp);
    vfprintf(a->log, fmt, ap);
    fputc('\n', a->log);
    fflush(a->log);
}

static void log_line(App *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vline(a, fmt, ap);
    va_end(ap);
}

/* Caller holds mu. */
static void event_locked(App *a, EventLevel level, const char *fmt, va_list ap) {
    Event *e = &a->events[a->event_head];
    e->wall = time(NULL);
    e->level = level;
    va_list copy;
    va_copy(copy, ap);
    vsnprintf(e->text, sizeof e->text, fmt, ap);
    log_vline(a, fmt, copy);
    va_end(copy);
    a->event_head = (a->event_head + 1) % EVENT_CAP;
    if (a->event_count < EVENT_CAP) {
        a->event_count++;
    }
}

static void event_l(App *a, EventLevel level, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

static void event_l(App *a, EventLevel level, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    event_locked(a, level, fmt, ap);
    va_end(ap);
}

void app_event(App *a, EventLevel level, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    app_lock(a);
    event_locked(a, level, fmt, ap);
    app_unlock(a);
    va_end(ap);
}

static void fmt_secs(char *out, size_t n, double s) {
    if (s < 0) {
        s = 0;
    }
    if (s < 90) {
        snprintf(out, n, "%.0fs", s);
    } else {
        fmt_duration(out, n, (uint64_t)s);
    }
}

/* ---------- dish poller ---------- */

static const Hop *hop_of_kind(const App *a, HopKind kind) {
    for (int i = 0; i < a->nhops; i++) {
        if (a->hops[i].kind == kind) {
            return &a->hops[i];
        }
    }
    return NULL;
}

static void csv_num(FILE *f, float v, const char *fmt) {
    fputc(',', f);
    if (isfinite(v)) {
        fprintf(f, fmt, v);
    }
}

/* Caller holds mu. One row per status poll. */
static void record_row(App *a, bool ok) {
    if (!a->record) {
        return;
    }
    time_t now = time(NULL);
    struct tm tmv;
    char stamp[32];
    localtime_r(&now, &tmv);
    strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%S%z", &tmv);
    const DishStatus *s = &a->status;
    fprintf(a->record, "%s,%d", stamp, ok && dish_online(s) ? 1 : 0);
    if (ok) {
        csv_num(a->record, s->pop_ping_latency_ms, "%.2f");
        csv_num(a->record, s->pop_ping_drop_rate, "%.4f");
        csv_num(a->record, s->downlink_bps, "%.0f");
        csv_num(a->record, s->uplink_bps, "%.0f");
        fprintf(a->record, ",%d", s->obstruction.currently_obstructed ? 1 : 0);
    } else {
        fputs(",,,,,", a->record);
    }
    const Hop *gw = hop_of_kind(a, HOP_GATEWAY);
    const Hop *dish = hop_of_kind(a, HOP_DISH);
    csv_num(a->record, gw ? gw->last_ms : NAN, "%.2f");
    csv_num(a->record, dish ? dish->last_ms : NAN, "%.2f");
    csv_num(a->record, a->net_rounds ? series_last(&a->inet, NAN) : NAN, "%.2f");
    csv_num(a->record, a->net_rounds ? series_last(&a->inet_loss, NAN) : NAN, "%.2f");
    csv_num(a->record, a->http.have && a->http.last.ok ? a->http.last.total_ms : NAN, "%.1f");
    fputc('\n', a->record);
    fflush(a->record);
}

static const char *offline_reason(const DishStatus *s) {
    if (s->stowed) {
        return "stowed";
    }
    if (s->disablement_code != 1) {
        return dish_disablement_name(s->disablement_code);
    }
    if (!s->snr_above_noise) {
        return "no signal";
    }
    return "unknown";
}

/* Caller holds mu. Compare the new status with the previous one and log what
 * changed. */
static void status_events(App *a, const DishStatus *s, double now) {
    bool online = dish_online(s);
    char dur[32];
    if (!a->prev_valid) {
        if (online) {
            event_l(a, EV_OK, "dish online");
        } else {
            event_l(a, EV_BAD, "dish offline: %s", offline_reason(s));
        }
        for (int i = 0; i < ALERT_COUNT; i++) {
            if (s->alerts[i]) {
                event_l(a, EV_WARN, "alert: %s", ALERT_DEFS[i].label);
            }
        }
        if (s->pop_ping_drop_rate >= 0.99f) {
            a->outage_since = now;
        }
        if (s->obstruction.currently_obstructed) {
            a->obstructed_since = now;
        }
        return;
    }
    const DishStatus *p = &a->prev;
    if (online != dish_online(p)) {
        if (online) {
            event_l(a, EV_OK, "dish back online");
        } else {
            event_l(a, EV_BAD, "dish offline: %s", offline_reason(s));
        }
    }
    if (s->uptime_s + 5 < p->uptime_s) {
        event_l(a, EV_WARN, "dish rebooted");
    }
    for (int i = 0; i < ALERT_COUNT; i++) {
        if (s->alerts[i] && !p->alerts[i]) {
            event_l(a, EV_WARN, "alert: %s", ALERT_DEFS[i].label);
        } else if (!s->alerts[i] && p->alerts[i]) {
            event_l(a, EV_OK, "cleared: %s", ALERT_DEFS[i].label);
        }
    }
    bool out = s->pop_ping_drop_rate >= 0.99f;
    if (out && a->outage_since == 0) {
        a->outage_since = now;
        event_l(a, EV_BAD, "outage: dish lost its PoP");
    } else if (!out && a->outage_since != 0) {
        fmt_secs(dur, sizeof dur, now - a->outage_since);
        event_l(a, EV_OK, "outage over after %s", dur);
        a->outage_since = 0;
    }
    bool obs = s->obstruction.currently_obstructed;
    if (obs && a->obstructed_since == 0) {
        a->obstructed_since = now;
        event_l(a, EV_WARN, "obstructed");
    } else if (!obs && a->obstructed_since != 0) {
        fmt_secs(dur, sizeof dur, now - a->obstructed_since);
        event_l(a, EV_INFO, "clear sky after %s obstructed", dur);
        a->obstructed_since = 0;
    }
    if (s->software_update_state != p->software_update_state) {
        event_l(a, EV_INFO, "firmware update: %s", dish_update_name(s->software_update_state));
    }
    if (s->snr_persistently_low && !p->snr_persistently_low) {
        event_l(a, EV_WARN, "signal persistently low");
    }
}

static void set_error(App *a, const char *err) {
    app_lock(a);
    if (!a->lost_contact) {
        if (a->polls_ok > 0) {
            event_l(a, EV_BAD, "lost contact with dish: %s", err);
        } else {
            event_l(a, EV_BAD, "no answer from dish: %s", err);
        }
        a->lost_contact = true;
    }
    a->connected = false;
    fmt_copy(a->error, sizeof a->error, err);
    a->polls_failed++;
    record_row(a, false);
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
        double now = mono_now();
        app_lock(a);
        if (a->lost_contact && a->polls_ok > 0) {
            event_l(a, EV_OK, "dish API reachable again");
        }
        a->lost_contact = false;
        status_events(a, &s, now);
        a->prev = s;
        a->prev_valid = true;
        a->status = s;
        a->have_status = true;
        a->connected = true;
        a->error[0] = '\0';
        a->polls_ok++;
        a->status_at = now;
        a->last_ok_at = now;
        record_row(a, true);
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
        event_l(a, EV_INFO, "dish %s, firmware %s", info.hardware_version[0] ? info.hardware_version : "?",
                info.software_version[0] ? info.software_version : "?");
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

    bool found = discover_target(a->opt.target, target, sizeof target, DISCOVERY_PROBE_MS, &a->stop);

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
    if (a->opt.target) {
        event_l(a, EV_INFO, "using dish at %s", target);
    } else if (found) {
        event_l(a, EV_INFO, "found dish at %s", target);
    } else {
        event_l(a, EV_WARN, "no dish found; trying %s", target);
    }
    app_unlock(a);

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

/* ---------- independent probes ---------- */

static uint16_t default_tcp_port(uint32_t ip) {
    /* Public resolvers answer on 53; most other hosts at least refuse 443. */
    static const char *resolvers[] = {"1.1.1.1", "1.0.0.1", "8.8.8.8", "8.8.4.4", "9.9.9.9"};
    for (size_t i = 0; i < sizeof resolvers / sizeof *resolvers; i++) {
        struct in_addr x;
        inet_pton(AF_INET, resolvers[i], &x);
        if (x.s_addr == ip) {
            return 53;
        }
    }
    return 443;
}

static void hop_init(Hop *h, HopKind kind, const char *label, const char *host) {
    memset(h, 0, sizeof *h);
    h->kind = kind;
    h->last_ms = NAN;
    fmt_copy(h->label, sizeof h->label, label);
    fmt_copy(h->host, sizeof h->host, host);
}

/* Caller holds mu. Keep hops ordered gateway, dish, internet. */
static void insert_hop(App *a, const Hop *h) {
    if (a->nhops >= APP_MAX_HOPS) {
        return;
    }
    int at = a->nhops;
    for (int i = 0; i < a->nhops; i++) {
        if (a->hops[i].kind > h->kind) {
            at = i;
            break;
        }
    }
    memmove(&a->hops[at + 1], &a->hops[at], (size_t)(a->nhops - at) * sizeof(Hop));
    a->hops[at] = *h;
    a->nhops++;
}

static void add_dish_hop(App *a, const char *target) {
    char host[64];
    transport_split_host(target, host, sizeof host);
    int port = 9200;
    const char *colon = strrchr(target, ':');
    if (colon) {
        port = atoi(colon + 1);
    }
    uint32_t ip;
    if (!probe_resolve(host, &ip)) {
        return;
    }
    if ((ntohl(ip) >> 24) == 127) {
        return; /* a local mock or tunnel: nothing worth timing */
    }
    app_lock(a);
    const Hop *gw = hop_of_kind(a, HOP_GATEWAY);
    if (!gw || gw->addr.ip != ip) {
        Hop h;
        hop_init(&h, HOP_DISH, "dish", host);
        h.addr.ip = ip;
        h.addr.tcp_port = (uint16_t)(port > 0 ? port : 9200);
        h.resolved = true;
        insert_hop(a, &h);
    }
    app_unlock(a);
}

/* Caller holds mu. */
static void hop_record(App *a, Hop *h, float ms) {
    h->sent++;
    h->last_ms = ms;
    series_push(&h->rtt, ms);
    if (!isnan(ms)) {
        if (h->lost_run >= LOSS_EVENT_RUN && h->kind != HOP_INTERNET) {
            event_l(a, EV_OK, "%s answering again", h->label);
        }
        h->lost_run = 0;
        return;
    }
    h->lost++;
    h->lost_run++;
    /* Only complain about hosts that have answered before: some routers and
     * dishes never answer echo requests at all. */
    if (h->lost_run == LOSS_EVENT_RUN && h->sent > h->lost && h->kind != HOP_INTERNET) {
        event_l(a, EV_WARN, "%s %s not answering", h->label, h->host);
    }
}

static void *net_main(void *arg) {
    App *a = arg;
    Pinger *p = pinger_new();
    if (!p) {
        return NULL;
    }
    ProbeMethod method = pinger_method(p);

    uint32_t gw_ip = 0;
    app_lock(a);
    a->probe_method = method;
    if (method == PROBE_TCP) {
        event_l(a, EV_WARN, "ICMP not permitted; timing TCP connects instead");
    }
    if (probe_default_gateway(&gw_ip)) {
        char ip[INET_ADDRSTRLEN];
        struct in_addr x = {.s_addr = gw_ip};
        inet_ntop(AF_INET, &x, ip, sizeof ip);
        Hop h;
        hop_init(&h, HOP_GATEWAY, "gateway", ip);
        h.addr.ip = gw_ip;
        h.addr.tcp_port = 53;
        h.resolved = true;
        insert_hop(a, &h);
    }
    for (int i = 0; i < a->opt.nprobes; i++) {
        Hop h;
        hop_init(&h, HOP_INTERNET, a->opt.probes[i], a->opt.probes[i]);
        insert_hop(a, &h);
    }
    app_unlock(a);

    bool dish_added = false;
    double next_resolve = 0;
    double next_round = mono_now();
    while (!atomic_load(&a->stop)) {
        double now = mono_now();
        if (now < next_round) {
            sleep_ms(20);
            continue;
        }
        next_round += PROBE_PERIOD;
        if (next_round < now) {
            next_round = now + PROBE_PERIOD;
        }

        if (!dish_added) {
            char target[80] = "";
            app_lock(a);
            bool ready = a->discovered;
            fmt_copy(target, sizeof target, a->target);
            app_unlock(a);
            if (ready) {
                add_dish_hop(a, target);
                dish_added = true;
            }
        }

        if (now >= next_resolve) {
            next_resolve = now + RESOLVE_RETRY;
            for (int i = 0; i < APP_MAX_HOPS; i++) {
                char host[64];
                app_lock(a);
                bool need = i < a->nhops && !a->hops[i].resolved;
                if (need) {
                    fmt_copy(host, sizeof host, a->hops[i].host);
                }
                app_unlock(a);
                uint32_t ip;
                if (need && probe_resolve(host, &ip)) {
                    app_lock(a);
                    for (int k = 0; k < a->nhops; k++) {
                        if (!a->hops[k].resolved && strcmp(a->hops[k].host, host) == 0) {
                            a->hops[k].addr.ip = ip;
                            a->hops[k].addr.tcp_port = default_tcp_port(ip);
                            a->hops[k].resolved = true;
                        }
                    }
                    app_unlock(a);
                }
            }
        }

        if (atomic_load(&a->paused)) {
            continue;
        }

        ProbeAddr addrs[APP_MAX_HOPS];
        int which[APP_MAX_HOPS];
        int n = 0;
        app_lock(a);
        for (int i = 0; i < a->nhops; i++) {
            if (a->hops[i].resolved) {
                addrs[n] = a->hops[i].addr;
                which[n++] = i;
            }
        }
        app_unlock(a);

        float rtt[APP_MAX_HOPS];
        pinger_round(p, addrs, n, PROBE_TIMEOUT_MS, rtt);

        app_lock(a);
        float best = NAN;
        int inet_n = 0, inet_lost = 0;
        for (int k = 0; k < n; k++) {
            Hop *h = &a->hops[which[k]];
            hop_record(a, h, rtt[k]);
            if (h->kind == HOP_INTERNET) {
                inet_n++;
                if (isnan(rtt[k])) {
                    inet_lost++;
                } else if (isnan(best) || rtt[k] < best) {
                    best = rtt[k];
                }
            }
        }
        /* Unresolved internet hosts count as unreachable too: DNS is part of
         * "the internet works". */
        for (int i = 0; i < a->nhops; i++) {
            if (a->hops[i].kind == HOP_INTERNET && !a->hops[i].resolved) {
                inet_n++;
                inet_lost++;
            }
        }
        if (inet_n > 0) {
            series_push(&a->inet, best);
            series_push(&a->inet_loss, (float)inet_lost / (float)inet_n);
            double t = mono_now();
            if (inet_lost == inet_n) {
                if (a->inet_lost_run++ == 0) {
                    a->inet_down_since = t;
                }
                if (a->inet_lost_run == LOSS_EVENT_RUN) {
                    event_l(a, EV_BAD, "internet unreachable from here");
                }
            } else {
                if (a->inet_lost_run >= LOSS_EVENT_RUN) {
                    char dur[32];
                    fmt_secs(dur, sizeof dur, t - a->inet_down_since);
                    event_l(a, EV_OK, "internet back after %s", dur);
                }
                a->inet_lost_run = 0;
                a->inet_down_since = 0;
            }
        }
        a->net_rounds++;
        app_unlock(a);
    }
    pinger_free(p);
    return NULL;
}

static void *http_main(void *arg) {
    App *a = arg;
    double next = mono_now() + 0.5;
    while (!atomic_load(&a->stop)) {
        if (mono_now() < next || atomic_load(&a->paused)) {
            sleep_ms(50);
            continue;
        }
        HttpCheck r;
        http_check(a->http.url, HTTP_TIMEOUT_MS, &a->stop, &r);
        if (atomic_load(&a->stop)) {
            break;
        }
        app_lock(a);
        bool was_ok = !a->http.have || a->http.last.ok;
        a->http.last = r;
        a->http.have = true;
        a->http.runs++;
        if (!r.ok) {
            a->http.failures++;
            if (was_ok) {
                event_l(a, EV_WARN, "https check failed: %s", r.err);
            }
        } else if (!was_ok) {
            event_l(a, EV_OK, "https check passing again");
        }
        app_unlock(a);
        next = mono_now() + HTTP_PERIOD;
    }
    return NULL;
}

/* ---------- lifecycle ---------- */

static void open_record(App *a) {
    if (!a->opt.record_path) {
        return;
    }
    a->record = fopen(a->opt.record_path, "a");
    if (!a->record) {
        return;
    }
    fseek(a->record, 0, SEEK_END);
    if (ftell(a->record) == 0) {
        fputs("time,online,pop_ping_ms,pop_drop,down_bps,up_bps,obstructed,gateway_ms,dish_ms,internet_ms,"
              "internet_loss,https_ms\n",
              a->record);
        fflush(a->record);
    }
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
    open_record(a);
    if (pthread_create(&a->thread, NULL, poller_main, a) != 0) {
        if (a->log) {
            fclose(a->log);
        }
        if (a->record) {
            fclose(a->record);
        }
        pthread_mutex_destroy(&a->mu);
        return false;
    }
    a->started = true;
    if (!opt->offline) {
        a->net_enabled = true;
        a->net_started = pthread_create(&a->net_thread, NULL, net_main, a) == 0;
        if (opt->check_url && opt->check_url[0]) {
            a->http.enabled = true;
            fmt_copy(a->http.url, sizeof a->http.url, opt->check_url);
            a->http_started = pthread_create(&a->http_thread, NULL, http_main, a) == 0;
        }
    }
    return true;
}

void app_stop(App *a) {
    if (!a->started) {
        return;
    }
    atomic_store(&a->stop, true);
    pthread_join(a->thread, NULL);
    if (a->net_started) {
        pthread_join(a->net_thread, NULL);
    }
    if (a->http_started) {
        pthread_join(a->http_thread, NULL);
    }
    a->started = false;
    free(a->history);
    a->history = NULL;
    obstruction_map_free(&a->obstruction);
    if (a->log) {
        fclose(a->log);
        a->log = NULL;
    }
    if (a->record) {
        fclose(a->record);
        a->record = NULL;
    }
    pthread_mutex_destroy(&a->mu);
}

void app_lock(App *a) {
    pthread_mutex_lock(&a->mu);
}

void app_unlock(App *a) {
    pthread_mutex_unlock(&a->mu);
}

AppSnap *app_snapshot(App *a) {
    AppSnap *s = calloc(1, sizeof *s);
    if (!s) {
        return NULL;
    }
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
    s->net_enabled = a->net_enabled;
    s->probe_method = a->probe_method;
    s->nhops = a->nhops;
    memcpy(s->hops, a->hops, sizeof(Hop) * (size_t)a->nhops);
    s->inet = a->inet;
    s->inet_loss = a->inet_loss;
    s->net_rounds = a->net_rounds;
    s->inet_down = a->inet_lost_run >= LOSS_EVENT_RUN;
    s->http = a->http;
    s->event_count = a->event_count;
    for (uint32_t i = 0; i < a->event_count; i++) {
        s->events[i] = a->events[(a->event_head + EVENT_CAP - 1 - i) % EVENT_CAP];
    }
    app_unlock(a);
    return s;
}

void app_snapshot_free(AppSnap *s) {
    if (s) {
        obstruction_map_free(&s->obstruction);
    }
}

size_t app_history_series(const AppSnap *s, HistKind kind, float *out, size_t cap) {
    if (!s->have_history) {
        return 0;
    }
    const DishHistory *h = &s->history;
    const float *src;
    size_t total;
    switch (kind) {
    case HIST_PING: src = h->ping_ms; total = h->count_ping; break;
    case HIST_DROP: src = h->drop_rate; total = h->count_drop; break;
    case HIST_DOWN: src = h->down_bps; total = h->count_down; break;
    case HIST_UP: src = h->up_bps; total = h->count_up; break;
    default: return 0;
    }
    if (total == 0) {
        return 0;
    }
    /* The arrays are rings indexed by current % total; only the latest
     * `current` samples exist on a freshly booted dish. */
    uint64_t avail = h->current < total ? h->current : total;
    if (kind == HIST_PING || kind == HIST_DROP) {
        uint64_t fresh = h->current >= s->clear_ping_at ? h->current - s->clear_ping_at : 0;
        if (fresh < avail) {
            avail = fresh;
        }
    }
    size_t n = (size_t)avail < cap ? (size_t)avail : cap;
    size_t oldest = (size_t)(h->current % total);
    for (size_t i = 0; i < n; i++) {
        out[i] = src[(oldest + total - n + i) % total];
    }
    return n;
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
    series_clear(&a->inet);
    series_clear(&a->inet_loss);
    for (int i = 0; i < a->nhops; i++) {
        series_clear(&a->hops[i].rtt);
    }
    app_unlock(a);
}

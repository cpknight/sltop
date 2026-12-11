#ifndef CP_APP_H
#define CP_APP_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>

#include "dish.h"
#include "probe.h"
#include "series.h"
#include "transport.h"

/* Shared state between the UI thread and the worker threads. The dish poller,
 * the echo prober and the HTTPS checker own all network I/O; the UI only reads
 * the fields below under `mu`, through app_snapshot(). */

#define APP_MAX_PROBES 4 /* user/default internet targets */
#define APP_MAX_HOPS (APP_MAX_PROBES + 2)
#define EVENT_CAP 64

typedef struct {
    const char *target;      /* explicit host[:port], or NULL to discover */
    TransportKind transport;
    int timeout_ms;
    const char *log_path;
    const char *record_path; /* CSV, one row per second */
    bool offline;            /* no probes beyond the dish API */
    const char *check_url;   /* HTTPS check, NULL to skip */
    const char *probes[APP_MAX_PROBES];
    int nprobes;
} AppOptions;

typedef enum {
    HOP_GATEWAY,
    HOP_DISH,
    HOP_INTERNET,
} HopKind;

typedef struct {
    HopKind kind;
    char label[24];
    char host[64];
    ProbeAddr addr;
    bool resolved;
    float last_ms;       /* NAN: lost */
    Series rtt;          /* one sample per second, NAN for a lost probe */
    uint32_t sent;
    uint32_t lost;
    uint32_t lost_run;   /* consecutive losses */
} Hop;

typedef enum {
    EV_INFO,
    EV_OK,
    EV_WARN,
    EV_BAD,
} EventLevel;

typedef struct {
    time_t wall;
    EventLevel level;
    char text[96];
} Event;

typedef struct {
    bool enabled;
    char url[160];
    bool have;
    HttpCheck last;
    uint32_t runs;
    uint32_t failures;
} HttpState;

typedef struct {
    AppOptions opt;
    pthread_t thread;
    pthread_t net_thread;
    pthread_t http_thread;
    pthread_mutex_t mu;
    bool started;
    bool net_started;
    bool http_started;

    atomic_bool stop;
    atomic_bool paused;
    atomic_bool want_refresh;
    atomic_bool want_location;
    atomic_bool want_obstruction;

    /* guarded by mu */
    char target[80];
    bool discovering;
    bool discovered;
    bool connected;
    bool have_device;
    DeviceInfo device;
    bool have_status;
    DishStatus status;
    double status_at;
    DishHistory *history;
    bool have_history;
    ObstructionMap obstruction;
    bool have_obstruction;
    Location location;
    bool have_location;
    uint64_t clear_ping_at;
    char error[200];
    uint64_t polls_ok;
    uint64_t polls_failed;
    double started_at;
    double last_ok_at;
    FILE *log;
    FILE *record;

    /* independent checks */
    bool net_enabled;
    ProbeMethod probe_method;
    Hop hops[APP_MAX_HOPS];
    int nhops;
    Series inet;         /* best internet RTT each second, NAN when all lost */
    Series inet_loss;    /* fraction of internet hops lost each second */
    uint32_t net_rounds;
    double inet_down_since; /* 0 while the internet answers */
    uint32_t inet_lost_run; /* consecutive rounds with no internet reply */
    HttpState http;

    Event events[EVENT_CAP];
    uint32_t event_head;
    uint32_t event_count;

    /* edge detection for events (poller thread only) */
    bool prev_valid;
    DishStatus prev;
    double outage_since;
    double obstructed_since;
    bool lost_contact;
} App;

/* Point-in-time copy for drawing. History is inlined; obstruction.snr is owned
 * by the snapshot and must be released with app_snapshot_free(). */
typedef struct {
    char target[80];
    bool discovering;
    bool discovered;
    bool connected;
    bool paused;
    bool have_device;
    DeviceInfo device;
    bool have_status;
    DishStatus status;
    bool have_history;
    DishHistory history;
    bool have_obstruction;
    ObstructionMap obstruction;
    bool have_location;
    Location location;
    uint64_t clear_ping_at;
    char error[200];
    uint64_t polls_ok;

    bool net_enabled;
    ProbeMethod probe_method;
    Hop hops[APP_MAX_HOPS];
    int nhops;
    Series inet;
    Series inet_loss;
    uint32_t net_rounds;
    bool inet_down;
    HttpState http;

    Event events[EVENT_CAP];
    uint32_t event_count; /* events[0] is the newest */
} AppSnap;

bool app_start(App *a, const AppOptions *opt);
void app_stop(App *a);

void app_lock(App *a);
void app_unlock(App *a);

/* Allocates; release with app_snapshot_free() and free(). */
AppSnap *app_snapshot(App *a);
void app_snapshot_free(AppSnap *s);

void app_event(App *a, EventLevel level, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

void app_request_refresh(App *a);
void app_request_location(App *a);
void app_request_obstruction(App *a);
void app_toggle_pause(App *a);
void app_clear_ping(App *a);

/* Ordered (oldest first) copy of one dish history series, honouring the
 * ping-clear point. Returns the sample count. */
typedef enum {
    HIST_PING,
    HIST_DROP,
    HIST_DOWN,
    HIST_UP,
} HistKind;
size_t app_history_series(const AppSnap *s, HistKind kind, float *out, size_t cap);

#endif

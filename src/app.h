#ifndef CP_APP_H
#define CP_APP_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>

#include "dish.h"
#include "series.h"
#include "transport.h"

/* Shared state between the UI thread and the poller thread. The poller owns
 * all network I/O; the UI only reads the fields below under `mu`. */

typedef struct {
    const char *target;      /* explicit host[:port], or NULL to discover */
    TransportKind transport;
    int timeout_ms;
    const char *log_path;
} AppOptions;

typedef struct {
    AppOptions opt;
    pthread_t thread;
    pthread_mutex_t mu;
    bool started;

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
    Series ping;
    Series down;
    Series up;
    Series drop;
    uint64_t clear_ping_at;
    char error[200];
    uint64_t polls_ok;
    uint64_t polls_failed;
    double started_at;
    double last_ok_at;
    FILE *log;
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
    Series ping;
    Series down;
    Series up;
    Series drop;
    uint64_t clear_ping_at;
    char error[200];
    uint64_t polls_ok;
} AppSnap;

bool app_start(App *a, const AppOptions *opt);
void app_stop(App *a);

void app_lock(App *a);
void app_unlock(App *a);

void app_snapshot(App *a, AppSnap *s);
void app_snapshot_free(AppSnap *s);

void app_request_refresh(App *a);
void app_request_location(App *a);
void app_request_obstruction(App *a);
void app_toggle_pause(App *a);
void app_clear_ping(App *a);

#endif

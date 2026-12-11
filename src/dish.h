#ifndef CP_DISH_H
#define CP_DISH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "util.h"

/* Plain-C views of the dish's protobuf responses. Mirrors the dataclasses in
 * the Python connection_pulse.models module. */

#define DISH_STR 80
#define HISTORY_CAP 1024
#define OBSTRUCTION_CAP (512 * 512)
#define ALERT_COUNT 19

typedef enum {
    RPC_DEVICE_INFO,
    RPC_STATUS,
    RPC_HISTORY,
    RPC_OBSTRUCTION,
    RPC_LOCATION,
    RPC_DIAGNOSTICS,
} RpcKind;

typedef struct {
    char id[DISH_STR];
    char hardware_version[DISH_STR];
    char software_version[DISH_STR];
    char country_code[8];
    char build_id[DISH_STR];
    int32_t utc_offset_s;
    int32_t bootcount;
    bool is_dev;
} DeviceInfo;

typedef struct {
    bool currently_obstructed;
    float fraction_obstructed;
    float time_obstructed;
    float valid_s;
    uint32_t patches_valid;
    bool map_valid;
    float avg_prolonged_duration_s;
    float avg_prolonged_interval_s;
} ObstructionStats;

typedef struct {
    int has_actuators;
    int actuator_state;
    int attitude_state;
    float tilt_angle_deg;
    float boresight_azimuth_deg;
    float boresight_elevation_deg;
    float desired_azimuth_deg;
    float desired_elevation_deg;
    float attitude_uncertainty_deg;
} Alignment;

typedef struct {
    bool gps_valid;
    uint32_t gps_sats;
    bool inhibit_gps;
    int pnt_state;
    bool no_sats_after_ttff;
} GpsStats;

typedef struct {
    bool cady, scp, l1l2, xphy, aap, rf;
} ReadyStates;

typedef struct {
    float q_scalar, q_x, q_y, q_z;
} Quaternion;

typedef struct {
    DeviceInfo device;
    uint64_t uptime_s;
    float pop_ping_drop_rate;
    float pop_ping_latency_ms;
    float downlink_bps;
    float uplink_bps;
    float boresight_azimuth_deg;
    float boresight_elevation_deg;
    int32_t eth_speed_mbps;
    bool snr_above_noise;
    bool snr_persistently_low;
    bool stowed;
    float signal_quality;
    int class_of_service;
    int software_update_state;
    int disablement_code;
    int dl_restricted_reason;
    int ul_restricted_reason;
    int mobility_class;
    int nat_flag;
    int has_actuators;
    ObstructionStats obstruction;
    Alignment alignment;
    GpsStats gps;
    ReadyStates ready;
    Quaternion quaternion;
    bool alerts[ALERT_COUNT];
    uint32_t connected_routers;
} DishStatus;

typedef struct {
    uint64_t current;
    uint32_t count_ping, count_drop, count_down, count_up;
    float ping_ms[HISTORY_CAP];
    float drop_rate[HISTORY_CAP];
    float down_bps[HISTORY_CAP];
    float up_bps[HISTORY_CAP];
} DishHistory;

typedef struct {
    uint32_t rows;
    uint32_t cols;
    float min_elevation_deg;
    float max_theta_deg;
    int reference_frame;
    uint32_t count;
    float *snr; /* rows*cols; -1 == unobserved */
} ObstructionMap;

typedef struct {
    bool available;
    bool from_diagnostics;
    double latitude;
    double longitude;
    double altitude_m;
    double sigma_m;
    int source;
    double horizontal_speed_mps;
    double vertical_speed_mps;
    char reason[160];
} Location;

typedef struct {
    const char *key;
    const char *label;
    uint32_t field;
} AlertDef;

extern const AlertDef ALERT_DEFS[ALERT_COUNT];

bool dish_build_request(RpcKind kind, int location_source, Buf *out);
uint32_t dish_response_field(RpcKind kind);

/* Each decoder takes the Response message bytes returned by the transport. */
bool dish_decode_device_info(const uint8_t *resp, size_t n, DeviceInfo *out);
bool dish_decode_status(const uint8_t *resp, size_t n, DishStatus *out);
bool dish_decode_history(const uint8_t *resp, size_t n, DishHistory *out);
bool dish_decode_obstruction(const uint8_t *resp, size_t n, ObstructionMap *out);
bool dish_decode_location(const uint8_t *resp, size_t n, Location *out);
bool dish_decode_diagnostics_location(const uint8_t *resp, size_t n, Location *out);
void dish_format_location_reason(const Location *loc, char *out, size_t n);

void obstruction_map_free(ObstructionMap *m);

bool dish_online(const DishStatus *s);
/* Comma-separated names of the ready flags that are off; returns how many are on. */
int dish_ready_summary(const ReadyStates *r, char *missing, size_t n);
float obstruction_observed_fraction(const ObstructionMap *m);

const char *dish_disablement_name(int v);
const char *dish_class_name(int v);
const char *dish_update_name(int v);
const char *dish_update_short_name(int v);
const char *dish_restriction_name(int v);
const char *dish_mobility_name(int v);
const char *dish_nat_name(int v);
const char *dish_attitude_name(int v);
const char *dish_actuator_name(int v);
const char *dish_position_source_name(int v);

#endif

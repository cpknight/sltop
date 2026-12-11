#include "dish.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pb.h"

/* Field numbers from the SpaceX.API.Device messages in spacex_api/device. */
enum {
    REQ_GET_DEVICE_INFO = 1008,
    REQ_GET_STATUS = 1004,
    REQ_GET_HISTORY = 1007,
    REQ_GET_LOCATION = 1017,
    REQ_DISH_GET_OBSTRUCTION_MAP = 2008,
    REQ_GET_DIAGNOSTICS = 6000,

    RESP_GET_DEVICE_INFO = 1004,
    RESP_GET_LOCATION = 1017,
    RESP_DISH_GET_STATUS = 2004,
    RESP_DISH_GET_HISTORY = 2006,
    RESP_DISH_GET_OBSTRUCTION_MAP = 2008,
    RESP_DISH_GET_DIAGNOSTICS = 6001,
};

const AlertDef ALERT_DEFS[ALERT_COUNT] = {
    {"no_ethernet_link", "No Ethernet link", 23},
    {"slow_ethernet_speeds", "Slow Ethernet", 6},
    {"slow_ethernet_speeds_100", "Ethernet at 100Mbps", 18},
    {"motors_stuck", "Motors stuck", 1},
    {"mast_not_near_vertical", "Mast not near vertical", 5},
    {"unexpected_location", "Unexpected location", 4},
    {"install_pending", "Installation pending", 8},
    {"is_heating", "Heating", 9},
    {"is_power_save_idle", "Power-save idle", 11},
    {"thermal_throttle", "Thermal throttle", 3},
    {"thermal_shutdown", "Thermal shutdown", 2},
    {"power_supply_thermal_throttle", "PSU thermal throttle", 10},
    {"dbf_telem_stale", "Telemetry stale", 14},
    {"low_motor_current", "Low motor current", 16},
    {"lower_signal_than_predicted", "Lower signal than predicted", 17},
    {"obstruction_map_reset", "Obstruction map reset", 19},
    {"dish_water_detected", "Water detected (dish)", 20},
    {"router_water_detected", "Water detected (router)", 21},
    {"upsu_router_port_slow", "UPSU router port slow", 22},
};

bool dish_build_request(RpcKind kind, int location_source, Buf *out) {
    uint32_t field = 0;
    switch (kind) {
    case RPC_DEVICE_INFO: field = REQ_GET_DEVICE_INFO; break;
    case RPC_STATUS: field = REQ_GET_STATUS; break;
    case RPC_HISTORY: field = REQ_GET_HISTORY; break;
    case RPC_OBSTRUCTION: field = REQ_DISH_GET_OBSTRUCTION_MAP; break;
    case RPC_LOCATION: field = REQ_GET_LOCATION; break;
    case RPC_DIAGNOSTICS: field = REQ_GET_DIAGNOSTICS; break;
    default: return false;
    }
    buf_clear(out);
    if (kind == RPC_LOCATION && location_source != 0) {
        Buf inner = {0};
        pb_put_varint_field(&inner, 1, (uint64_t)location_source);
        pb_put_message_field(out, field, &inner);
        buf_free(&inner);
    } else {
        pb_put_message_field(out, field, NULL);
    }
    return true;
}

uint32_t dish_response_field(RpcKind kind) {
    switch (kind) {
    case RPC_DEVICE_INFO: return RESP_GET_DEVICE_INFO;
    case RPC_STATUS: return RESP_DISH_GET_STATUS;
    case RPC_HISTORY: return RESP_DISH_GET_HISTORY;
    case RPC_OBSTRUCTION: return RESP_DISH_GET_OBSTRUCTION_MAP;
    case RPC_LOCATION: return RESP_GET_LOCATION;
    case RPC_DIAGNOSTICS: return RESP_DISH_GET_DIAGNOSTICS;
    }
    return 0;
}

/* Find the length-delimited payload of `field` in a Response envelope. */
static bool find_message(const uint8_t *data, size_t n, uint32_t field, const uint8_t **out, size_t *len) {
    PbReader r;
    PbField f;
    pb_reader_init(&r, data, n);
    while (pb_next(&r, &f)) {
        if (f.field == field && f.wire == PB_LEN) {
            *out = f.data;
            *len = f.len;
            return true;
        }
    }
    return false;
}

static void copy_str(char *dst, size_t cap, const PbField *f) {
    if (f->wire != PB_LEN) {
        dst[0] = '\0';
        return;
    }
    size_t n = f->len < cap - 1 ? f->len : cap - 1;
    memcpy(dst, f->data, n);
    dst[n] = '\0';
}

static float sane_f(float v, float fallback) {
    return isfinite(v) ? v : fallback;
}

static double sane_d(double v, double fallback) {
    return isfinite(v) ? v : fallback;
}

static void decode_device_info_fields(const uint8_t *data, size_t n, DeviceInfo *d) {
    PbReader r;
    PbField f;
    pb_reader_init(&r, data, n);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: copy_str(d->id, sizeof d->id, &f); break;
        case 2: copy_str(d->hardware_version, sizeof d->hardware_version, &f); break;
        case 3: copy_str(d->software_version, sizeof d->software_version, &f); break;
        case 4: copy_str(d->country_code, sizeof d->country_code, &f); break;
        case 5: d->utc_offset_s = (int32_t)pb_as_int(&f); break;
        case 7: d->is_dev = f.value != 0; break;
        case 8: d->bootcount = (int32_t)pb_as_int(&f); break;
        case 15: copy_str(d->build_id, sizeof d->build_id, &f); break;
        default: break;
        }
    }
}

bool dish_decode_device_info(const uint8_t *resp, size_t n, DeviceInfo *out) {
    const uint8_t *p;
    size_t len;
    memset(out, 0, sizeof *out);
    if (!find_message(resp, n, RESP_GET_DEVICE_INFO, &p, &len)) {
        return false;
    }
    /* GetDeviceInfoResponse { device_info = 1 } */
    const uint8_t *di;
    size_t dl;
    if (!find_message(p, len, 1, &di, &dl)) {
        return false;
    }
    decode_device_info_fields(di, dl, out);
    return true;
}

static void decode_obstruction_stats(const uint8_t *data, size_t n, ObstructionStats *s) {
    PbReader r;
    PbField f;
    pb_reader_init(&r, data, n);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 5: s->currently_obstructed = f.value != 0; break;
        case 1: s->fraction_obstructed = sane_f(pb_as_float(&f), 0); break;
        case 9: s->time_obstructed = sane_f(pb_as_float(&f), 0); break;
        case 4: s->valid_s = sane_f(pb_as_float(&f), 0); break;
        case 10: s->patches_valid = (uint32_t)f.value; break;
        case 11: s->map_valid = f.value != 0; break;
        case 6: s->avg_prolonged_duration_s = sane_f(pb_as_float(&f), 0); break;
        case 7: s->avg_prolonged_interval_s = sane_f(pb_as_float(&f), 0); break;
        default: break;
        }
    }
}

static void decode_alignment(const uint8_t *data, size_t n, Alignment *a) {
    PbReader r;
    PbField f;
    pb_reader_init(&r, data, n);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: a->has_actuators = (int)f.value; break;
        case 2: a->actuator_state = (int)f.value; break;
        case 3: a->tilt_angle_deg = sane_f(pb_as_float(&f), 0); break;
        case 4: a->boresight_azimuth_deg = sane_f(pb_as_float(&f), 0); break;
        case 5: a->boresight_elevation_deg = sane_f(pb_as_float(&f), 0); break;
        case 8: a->desired_azimuth_deg = sane_f(pb_as_float(&f), 0); break;
        case 9: a->desired_elevation_deg = sane_f(pb_as_float(&f), 0); break;
        case 6: a->attitude_state = (int)f.value; break;
        case 7: a->attitude_uncertainty_deg = sane_f(pb_as_float(&f), 0); break;
        default: break;
        }
    }
}

static void decode_gps(const uint8_t *data, size_t n, GpsStats *g) {
    PbReader r;
    PbField f;
    pb_reader_init(&r, data, n);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: g->gps_valid = f.value != 0; break;
        case 2: g->gps_sats = (uint32_t)f.value; break;
        case 3: g->no_sats_after_ttff = f.value != 0; break;
        case 4: g->inhibit_gps = f.value != 0; break;
        case 5: g->pnt_state = (int)f.value; break;
        default: break;
        }
    }
}

static void decode_ready(const uint8_t *data, size_t n, ReadyStates *rs) {
    PbReader r;
    PbField f;
    pb_reader_init(&r, data, n);
    while (pb_next(&r, &f)) {
        bool on = f.value != 0;
        switch (f.field) {
        case 1: rs->cady = on; break;
        case 2: rs->scp = on; break;
        case 3: rs->l1l2 = on; break;
        case 4: rs->xphy = on; break;
        case 5: rs->aap = on; break;
        case 6: rs->rf = on; break;
        default: break;
        }
    }
}

static void decode_quaternion(const uint8_t *data, size_t n, Quaternion *q) {
    PbReader r;
    PbField f;
    pb_reader_init(&r, data, n);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: q->q_scalar = sane_f(pb_as_float(&f), 1.0f); break;
        case 2: q->q_x = sane_f(pb_as_float(&f), 0); break;
        case 3: q->q_y = sane_f(pb_as_float(&f), 0); break;
        case 4: q->q_z = sane_f(pb_as_float(&f), 0); break;
        default: break;
        }
    }
}

static void decode_alerts(const uint8_t *data, size_t n, bool *alerts) {
    PbReader r;
    PbField f;
    pb_reader_init(&r, data, n);
    while (pb_next(&r, &f)) {
        if (f.wire != PB_VARINT || f.value == 0) {
            continue;
        }
        for (int i = 0; i < ALERT_COUNT; i++) {
            if (ALERT_DEFS[i].field == f.field) {
                alerts[i] = true;
            }
        }
    }
}

bool dish_decode_status(const uint8_t *resp, size_t n, DishStatus *out) {
    const uint8_t *p;
    size_t len;
    memset(out, 0, sizeof *out);
    if (!find_message(resp, n, RESP_DISH_GET_STATUS, &p, &len)) {
        return false;
    }

    PbReader r;
    PbField f;
    pb_reader_init(&r, p, len);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: {
            /* device_info */
            decode_device_info_fields(f.data, f.len, &out->device);
            break;
        }
        case 2: {
            /* device_state { uptime_s = 1 } */
            PbReader sr;
            PbField sf;
            pb_reader_init(&sr, f.data, f.len);
            while (pb_next(&sr, &sf)) {
                if (sf.field == 1) {
                    out->uptime_s = sf.value;
                }
            }
            break;
        }
        case 1003: out->pop_ping_drop_rate = sane_f(pb_as_float(&f), 0); break;
        case 1004: decode_obstruction_stats(f.data, f.len, &out->obstruction); break;
        case 1005: decode_alerts(f.data, f.len, out->alerts); break;
        case 1007: out->downlink_bps = sane_f(pb_as_float(&f), 0); break;
        case 1008: out->uplink_bps = sane_f(pb_as_float(&f), 0); break;
        case 1009: out->pop_ping_latency_ms = sane_f(pb_as_float(&f), 0); break;
        case 1010: out->stowed = f.value != 0; break;
        case 1011: out->boresight_azimuth_deg = sane_f(pb_as_float(&f), 0); break;
        case 1012: out->boresight_elevation_deg = sane_f(pb_as_float(&f), 0); break;
        case 1015: decode_gps(f.data, f.len, &out->gps); break;
        case 1016: out->eth_speed_mbps = (int32_t)pb_as_int(&f); break;
        case 1017: out->mobility_class = (int)f.value; break;
        case 1018: out->snr_above_noise = f.value != 0; break;
        case 1019: decode_ready(f.data, f.len, &out->ready); break;
        case 1020: out->class_of_service = (int)f.value; break;
        case 1021: out->software_update_state = (int)f.value; break;
        case 1022: out->snr_persistently_low = f.value != 0; break;
        case 1023: out->has_actuators = (int)f.value; break;
        case 1024: out->disablement_code = (int)f.value; break;
        case 1027: decode_alignment(f.data, f.len, &out->alignment); break;
        case 1040: out->connected_routers++; break;
        case 1044: out->dl_restricted_reason = (int)f.value; break;
        case 1045: out->ul_restricted_reason = (int)f.value; break;
        case 1049: decode_quaternion(f.data, f.len, &out->quaternion); break;
        case 1053: out->nat_flag = (int)f.value; break;
        case 1057: out->signal_quality = sane_f(pb_as_float(&f), 0); break;
        default: break;
        }
    }
    return !r.bad;
}

bool dish_decode_history(const uint8_t *resp, size_t n, DishHistory *out) {
    const uint8_t *p;
    size_t len;
    memset(out, 0, sizeof *out);
    if (!find_message(resp, n, RESP_DISH_GET_HISTORY, &p, &len)) {
        return false;
    }
    PbReader r;
    PbField f;
    pb_reader_init(&r, p, len);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: out->current = f.value; break;
        case 1001: out->count_drop = (uint32_t)pb_read_floats(&f, out->drop_rate, HISTORY_CAP, out->count_drop); break;
        case 1002: out->count_ping = (uint32_t)pb_read_floats(&f, out->ping_ms, HISTORY_CAP, out->count_ping); break;
        case 1003: out->count_down = (uint32_t)pb_read_floats(&f, out->down_bps, HISTORY_CAP, out->count_down); break;
        case 1004: out->count_up = (uint32_t)pb_read_floats(&f, out->up_bps, HISTORY_CAP, out->count_up); break;
        default: break;
        }
    }
    return !r.bad;
}

void obstruction_map_free(ObstructionMap *m) {
    free(m->snr);
    memset(m, 0, sizeof *m);
}

bool dish_decode_obstruction(const uint8_t *resp, size_t n, ObstructionMap *out) {
    const uint8_t *p;
    size_t len;
    memset(out, 0, sizeof *out);
    if (!find_message(resp, n, RESP_DISH_GET_OBSTRUCTION_MAP, &p, &len)) {
        return false;
    }
    PbReader r;
    PbField f;
    pb_reader_init(&r, p, len);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: out->rows = (uint32_t)f.value; break;
        case 2: out->cols = (uint32_t)f.value; break;
        case 4: out->min_elevation_deg = sane_f(pb_as_float(&f), 0); break;
        case 5: out->max_theta_deg = sane_f(pb_as_float(&f), 0); break;
        case 6: out->reference_frame = (int)f.value; break;
        default: break;
        }
    }
    if (r.bad) {
        return false;
    }

    size_t want = (size_t)out->rows * out->cols;
    if (want == 0 || want > OBSTRUCTION_CAP) {
        return false;
    }
    out->snr = malloc(want * sizeof(float));
    if (!out->snr) {
        return false;
    }

    /* Repeated snr values: packed or one-per-tag, capped at the grid size. */
    size_t count = 0;
    pb_reader_init(&r, p, len);
    while (pb_next(&r, &f)) {
        if (f.field == 3) {
            count = pb_read_floats(&f, out->snr, want, count);
        }
    }
    for (size_t i = count; i < want; i++) {
        out->snr[i] = -1.0f;
    }
    out->count = (uint32_t)want;
    return !r.bad;
}

static void decode_lla(const uint8_t *data, size_t n, Location *loc) {
    PbReader r;
    PbField f;
    pb_reader_init(&r, data, n);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: loc->latitude = sane_d(pb_as_double(&f), 0); break;
        case 2: loc->longitude = sane_d(pb_as_double(&f), 0); break;
        case 3: loc->altitude_m = sane_d(pb_as_double(&f), 0); break;
        default: break;
        }
    }
}

bool dish_decode_location(const uint8_t *resp, size_t n, Location *out) {
    const uint8_t *p;
    size_t len;
    memset(out, 0, sizeof *out);
    if (!find_message(resp, n, RESP_GET_LOCATION, &p, &len)) {
        return false;
    }
    bool have_lla = false;
    PbReader r;
    PbField f;
    pb_reader_init(&r, p, len);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: decode_lla(f.data, f.len, out); have_lla = true; break;
        case 3: out->source = (int)f.value; break;
        case 4: out->sigma_m = sane_d(pb_as_double(&f), 0); break;
        case 5: out->horizontal_speed_mps = sane_d(pb_as_double(&f), 0); break;
        case 6: out->vertical_speed_mps = sane_d(pb_as_double(&f), 0); break;
        default: break;
        }
    }
    if (r.bad || !have_lla || (out->latitude == 0.0 && out->longitude == 0.0)) {
        out->available = false;
        fmt_copy(out->reason, sizeof out->reason, "no coordinates in response");
        return false;
    }
    out->available = true;
    return true;
}

void dish_format_location_reason(const Location *loc, char *out, size_t n) {
    const char *r = loc && loc->reason[0] ? loc->reason : "";
    if (strstr(r, "PERMISSION_DENIED") || strstr(r, "policy") || strstr(r, "Disabled")) {
        fmt_copy(out, n, "blocked by dish policy");
    } else if (!r[0] || strcmp(r, "unavailable") == 0) {
        fmt_copy(out, n, "not reported");
    } else {
        fmt_copy(out, n, r);
    }
}

bool dish_decode_diagnostics_location(const uint8_t *resp, size_t n, Location *out) {
    const uint8_t *p;
    size_t len;
    memset(out, 0, sizeof *out);
    if (!find_message(resp, n, RESP_DISH_GET_DIAGNOSTICS, &p, &len)) {
        return false;
    }
    const uint8_t *loc;
    size_t ll;
    if (!find_message(p, len, 8, &loc, &ll)) {
        return false;
    }
    bool enabled = false;
    double lat = 0, lon = 0, alt = 0, sigma = 0;
    PbReader r;
    PbField f;
    pb_reader_init(&r, loc, ll);
    while (pb_next(&r, &f)) {
        switch (f.field) {
        case 1: enabled = f.value != 0; break;
        case 2: lat = sane_d(pb_as_double(&f), 0); break;
        case 3: lon = sane_d(pb_as_double(&f), 0); break;
        case 4: alt = sane_d(pb_as_double(&f), 0); break;
        case 6: sigma = sane_d(pb_as_double(&f), 0); break;
        default: break;
        }
    }
    if (!enabled || (lat == 0 && lon == 0 && alt == 0)) {
        return false;
    }
    out->available = true;
    out->from_diagnostics = true;
    out->latitude = lat;
    out->longitude = lon;
    out->altitude_m = alt;
    out->sigma_m = sigma;
    return true;
}

bool dish_online(const DishStatus *s) {
    return s->disablement_code == 1 && s->snr_above_noise && !s->stowed;
}

int dish_ready_summary(const ReadyStates *r, char *missing, size_t n) {
    const char *names[6] = {"cady", "scp", "l1l2", "xphy", "aap", "rf"};
    bool on[6] = {r->cady, r->scp, r->l1l2, r->xphy, r->aap, r->rf};
    int count = 0;
    size_t used = 0;
    if (n) {
        missing[0] = '\0';
    }
    for (int i = 0; i < 6; i++) {
        if (on[i]) {
            count++;
        } else if (n > used) {
            int k = snprintf(missing + used, n - used, "%s%s", used ? "," : "", names[i]);
            if (k > 0) {
                used += (size_t)k < n - used ? (size_t)k : n - used - 1;
            }
        }
    }
    return count;
}

float obstruction_observed_fraction(const ObstructionMap *m) {
    if (!m->snr || m->count == 0) {
        return 0;
    }
    size_t seen = 0;
    for (uint32_t i = 0; i < m->count; i++) {
        seen += m->snr[i] >= 0.0f;
    }
    return (float)seen / (float)m->count;
}

const char *dish_disablement_name(int v) {
    switch (v) {
    case 1: return "OKAY";
    case 2: return "NO_ACTIVE_ACCOUNT";
    case 3: return "TOO_FAR_FROM_SERVICE_ADDRESS";
    case 4: return "IN_OCEAN";
    case 6: return "BLOCKED_COUNTRY";
    case 7: return "DATA_OVERAGE_SANDBOX_POLICY";
    case 8: return "CELL_IS_DISABLED";
    case 10: return "ROAM_RESTRICTED";
    case 11: return "UNKNOWN_LOCATION";
    case 12: return "ACCOUNT_DISABLED";
    case 13: return "UNSUPPORTED_VERSION";
    case 14: return "MOVING_TOO_FAST_FOR_POLICY";
    case 15: return "UNDER_AVIATION_FLYOVER_LIMITS";
    case 16: return "BLOCKED_AREA";
    case 17: return "OUTSIDE_HOME_REGION";
    default: return "UNKNOWN_STATE";
    }
}

const char *dish_class_name(int v) {
    switch (v) {
    case 1: return "CONSUMER";
    case 2: return "BUSINESS";
    case 3: return "BUSINESS_PLUS";
    case 4: return "COMMERCIAL_AVIATION";
    default: return "UNKNOWN";
    }
}

const char *dish_update_name(int v) {
    switch (v) {
    case 1: return "IDLE";
    case 2: return "FETCHING";
    case 3: return "PRE_CHECK";
    case 4: return "WRITING";
    case 5: return "POST_CHECK";
    case 6: return "REBOOT_REQUIRED";
    case 7: return "DISABLED";
    case 8: return "FAULTED";
    default: return "UNKNOWN";
    }
}

const char *dish_update_short_name(int v) {
    switch (v) {
    case 1: return "IDLE";
    case 2: return "FETCH";
    case 3: return "PRE-CHECK";
    case 4: return "WRITING";
    case 5: return "POST-CHECK";
    case 6: return "REBOOT";
    case 7: return "DISABLED";
    case 8: return "FAULTED";
    default: return "UNKNOWN";
    }
}

const char *dish_restriction_name(int v) {
    switch (v) {
    case 1: return "NO_LIMIT";
    case 2: return "POLICY_LIMIT";
    case 3: return "USER_CUSTOM_LIMIT";
    case 5: return "OVERAGE_LIMIT";
    case 6: return "LOW_SPEED_POLICY_LIMIT";
    default: return "UNKNOWN";
    }
}

const char *dish_mobility_name(int v) {
    switch (v) {
    case 0: return "STATIONARY";
    case 1: return "NOMADIC";
    case 2: return "MOBILE";
    default: return "UNKNOWN";
    }
}

const char *dish_nat_name(int v) {
    switch (v) {
    case 1: return "NAT_DISABLED";
    case 2: return "NAT_ENABLED";
    default: return "NAT_UNKNOWN";
    }
}

const char *dish_attitude_name(int v) {
    switch (v) {
    case 0: return "RESET";
    case 1: return "UNCONVERGED";
    case 2: return "CONVERGED";
    case 3: return "FAULTED";
    case 4: return "INVALID";
    default: return "?";
    }
}

const char *dish_actuator_name(int v) {
    switch (v) {
    case 0: return "idle";
    case 1: return "full tilt";
    case 2: return "rotate";
    case 3: return "tilt";
    case 4: return "unwrap +";
    case 5: return "unwrap -";
    case 6: return "tilt to stowed";
    case 7: return "faulted";
    case 8: return "waiting for static";
    case 9: return "drive to mobile";
    case 10: return "mobile wait";
    default: return "?";
    }
}

const char *dish_position_source_name(int v) {
    switch (v) {
    case 0: return "AUTO";
    case 1: return "NONE";
    case 2: return "UT_INFO";
    case 3: return "EXTERNAL";
    case 4: return "GPS";
    case 5: return "STARLINK";
    case 6: return "GNC_FUSED";
    case 7: return "GNC_BAD_SAT";
    case 8: return "GNC_GPS";
    case 9: return "GNC_PNT";
    case 10: return "GNC_STATIC";
    default: return "?";
    }
}

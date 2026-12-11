/* Unit tests for the wire codec, request encoding, decoders and helpers.
 * The end-to-end check against a live (mock) dish lives in smoke_test.sh. */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>

#include "app.h"
#include "canvas.h"
#include "dish.h"
#include "pb.h"
#include "probe.h"
#include "series.h"
#include "util.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        checks++;                                                              \
        if (!(cond)) {                                                         \
            failures++;                                                        \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                      \
    } while (0)

static void put_f32(Buf *b, uint32_t field, float v) {
    uint32_t bits;
    memcpy(&bits, &v, 4);
    pb_put_tag(b, field, PB_FIXED32);
    buf_append(b, &bits, 4);
}

static void put_f64(Buf *b, uint32_t field, double v) {
    uint64_t bits;
    memcpy(&bits, &v, 8);
    pb_put_tag(b, field, PB_FIXED64);
    buf_append(b, &bits, 8);
}

static void test_varint_and_fields(void) {
    const uint8_t msg[] = {0x08, 0x96, 0x01, 0x12, 0x02, 'h', 'i'};
    PbReader r;
    PbField f;
    pb_reader_init(&r, msg, sizeof msg);
    CHECK(pb_next(&r, &f));
    CHECK(f.field == 1 && f.wire == PB_VARINT && f.value == 150);
    CHECK(pb_next(&r, &f));
    CHECK(f.field == 2 && f.wire == PB_LEN && f.len == 2 && memcmp(f.data, "hi", 2) == 0);
    CHECK(!pb_next(&r, &f));
    CHECK(!r.bad);
}

static void test_truncated_is_bad(void) {
    const uint8_t msg[] = {0x12, 0x05, 'h'};
    PbReader r;
    PbField f;
    pb_reader_init(&r, msg, sizeof msg);
    CHECK(!pb_next(&r, &f));
    CHECK(r.bad);
}

static void test_floats_and_packed(void) {
    Buf packed_msg = {0};
    float packed[3] = {0.25f, 0.5f, 0.75f};
    pb_put_tag(&packed_msg, 9, PB_LEN);
    buf_putc(&packed_msg, 12);
    buf_append(&packed_msg, packed, 12);

    PbReader r;
    PbField f;
    pb_reader_init(&r, packed_msg.data, packed_msg.len);
    CHECK(pb_next(&r, &f));
    float out[8];
    size_t n = pb_read_floats(&f, out, 8, 0);
    CHECK(n == 3);
    CHECK(fabsf(out[1] - 0.5f) < 1e-6f);

    Buf scalars = {0};
    put_f32(&scalars, 3, 1.5f);
    put_f64(&scalars, 4, -74.006);
    pb_reader_init(&r, scalars.data, scalars.len);
    CHECK(pb_next(&r, &f));
    CHECK(fabsf(pb_as_float(&f) - 1.5f) < 1e-6f);
    CHECK(pb_next(&r, &f));
    CHECK(fabs(pb_as_double(&f) + 74.006) < 1e-9);
    buf_free(&scalars);
    buf_free(&packed_msg);
}

static void test_request_encoding(void) {
    Buf req = {0};

    CHECK(dish_build_request(RPC_STATUS, 0, &req));
    const uint8_t status[] = {0xE2, 0x3E, 0x00};
    CHECK(req.len == sizeof status && memcmp(req.data, status, sizeof status) == 0);

    CHECK(dish_build_request(RPC_LOCATION, 4, &req));
    const uint8_t loc[] = {0xCA, 0x3F, 0x02, 0x08, 0x04};
    CHECK(req.len == sizeof loc && memcmp(req.data, loc, sizeof loc) == 0);

    CHECK(dish_build_request(RPC_LOCATION, 0, &req));
    CHECK(req.len == 3);

    CHECK(dish_response_field(RPC_STATUS) == 2004);
    CHECK(dish_response_field(RPC_DIAGNOSTICS) == 6001);
    buf_free(&req);
}

static void test_status_decode(void) {
    Buf inner = {0};
    Buf device = {0};
    /* DeviceInfo { id = "ut-test", hardware_version = "rev4" } */
    pb_put_tag(&device, 1, PB_LEN);
    buf_putc(&device, 7);
    buf_puts(&device, "ut-test");
    pb_put_tag(&device, 2, PB_LEN);
    buf_putc(&device, 4);
    buf_puts(&device, "rev4");
    pb_put_message_field(&inner, 1, &device);
    put_f32(&inner, 1009, 23.5f);
    put_f32(&inner, 1003, 0.02f);
    put_f32(&inner, 1007, 1.6e8f);
    pb_put_varint_field(&inner, 1024, 1);
    pb_put_varint_field(&inner, 1018, 1);
    pb_put_varint_field(&inner, 1016, 1000);
    put_f32(&inner, 1057, 0.82f);

    Buf alerts = {0};
    pb_put_varint_field(&alerts, 3, 1); /* thermal_throttle */
    pb_put_message_field(&inner, 1005, &alerts);

    Buf align = {0};
    put_f32(&align, 3, 14.79f);
    put_f32(&align, 7, 0.37f);
    pb_put_varint_field(&align, 6, 2);
    pb_put_message_field(&inner, 1027, &align);

    Buf resp = {0};
    pb_put_message_field(&resp, 2004, &inner);

    DishStatus s;
    CHECK(dish_decode_status(resp.data, resp.len, &s));
    CHECK(strcmp(s.device.id, "ut-test") == 0);
    CHECK(strcmp(s.device.hardware_version, "rev4") == 0);
    CHECK(fabsf(s.pop_ping_latency_ms - 23.5f) < 1e-4f);
    CHECK(fabsf(s.downlink_bps - 1.6e8f) < 1.0f);
    CHECK(s.disablement_code == 1);
    CHECK(dish_online(&s));
    CHECK(s.eth_speed_mbps == 1000);
    CHECK(fabsf(s.signal_quality - 0.82f) < 1e-5f);
    CHECK(fabsf(s.alignment.tilt_angle_deg - 14.79f) < 1e-4f);
    CHECK(s.alignment.attitude_state == 2);
    CHECK(s.alerts[9]); /* thermal_throttle is index 9 in ALERT_DEFS */
    CHECK(!s.alerts[0]);

    buf_free(&inner);
    buf_free(&device);
    buf_free(&alerts);
    buf_free(&align);
    buf_free(&resp);
}

static void test_history_and_obstruction(void) {
    Buf hist = {0};
    pb_put_varint_field(&hist, 1, 7);
    Buf ping = {0};
    float vals[3] = {10.0f, 20.0f, 30.0f};
    pb_put_tag(&hist, 1002, PB_LEN);
    buf_putc(&hist, 12);
    buf_append(&hist, vals, 12);

    Buf resp = {0};
    pb_put_message_field(&resp, 2006, &hist);
    DishHistory h;
    CHECK(dish_decode_history(resp.data, resp.len, &h));
    CHECK(h.current == 7);
    CHECK(h.count_ping == 3);
    CHECK(fabsf(h.ping_ms[2] - 30.0f) < 1e-6f);

    Buf om = {0};
    pb_put_varint_field(&om, 1, 2);
    pb_put_varint_field(&om, 2, 2);
    pb_put_tag(&om, 3, PB_LEN);
    float snr[4] = {0.1f, -1.0f, 0.9f, 0.5f};
    buf_putc(&om, 16);
    buf_append(&om, snr, 16);
    Buf oresp = {0};
    pb_put_message_field(&oresp, 2008, &om);

    ObstructionMap m = {0};
    CHECK(dish_decode_obstruction(oresp.data, oresp.len, &m));
    CHECK(m.rows == 2 && m.cols == 2 && m.count == 4);
    CHECK(fabsf(m.snr[2] - 0.9f) < 1e-6f);
    CHECK(fabsf(obstruction_observed_fraction(&m) - 0.75f) < 1e-6f);
    obstruction_map_free(&m);

    buf_free(&hist);
    buf_free(&ping);
    buf_free(&resp);
    buf_free(&om);
    buf_free(&oresp);
}

static void test_location_decode(void) {
    Buf lla = {0};
    pb_put_tag(&lla, 1, PB_FIXED64);
    double lat = 40.7128, lon = -74.0060;
    buf_append(&lla, &lat, 8);
    pb_put_tag(&lla, 2, PB_FIXED64);
    buf_append(&lla, &lon, 8);

    Buf loc = {0};
    pb_put_message_field(&loc, 1, &lla);
    pb_put_varint_field(&loc, 3, 4);

    Buf resp = {0};
    pb_put_message_field(&resp, 1017, &loc);

    Location out;
    CHECK(dish_decode_location(resp.data, resp.len, &out));
    CHECK(out.available);
    CHECK(fabs(out.latitude - 40.7128) < 1e-9);
    CHECK(fabs(out.longitude + 74.006) < 1e-9);
    CHECK(out.source == 4);

    buf_free(&lla);
    buf_free(&loc);
    buf_free(&resp);

    Buf empty_lla = {0};
    double z = 0;
    pb_put_tag(&empty_lla, 1, PB_FIXED64);
    buf_append(&empty_lla, &z, 8);
    pb_put_tag(&empty_lla, 2, PB_FIXED64);
    buf_append(&empty_lla, &z, 8);
    Buf empty_loc = {0};
    pb_put_message_field(&empty_loc, 1, &empty_lla);
    Buf empty_resp = {0};
    pb_put_message_field(&empty_resp, 1017, &empty_loc);
    Location none;
    CHECK(!dish_decode_location(empty_resp.data, empty_resp.len, &none));
    CHECK(!none.available);

    Location denied = {0};
    fmt_copy(denied.reason, sizeof denied.reason, "PERMISSION_DENIED: Disabled due to policy");
    char friendly[80];
    dish_format_location_reason(&denied, friendly, sizeof friendly);
    CHECK(strcmp(friendly, "blocked by dish policy") == 0);

    buf_free(&empty_lla);
    buf_free(&empty_loc);
    buf_free(&empty_resp);
}

static void test_series_ring(void) {
    Series s = {0};
    for (int i = 0; i < SERIES_CAP + 50; i++) {
        series_push(&s, (float)i);
    }
    float out[SERIES_CAP];
    size_t n = series_copy(&s, out, SERIES_CAP);
    CHECK(n == SERIES_CAP);
    CHECK(out[0] == 50.0f);
    CHECK(out[SERIES_CAP - 1] == (float)(SERIES_CAP + 49));
    CHECK(series_last(&s, -1.0f) == (float)(SERIES_CAP + 49));
    series_clear(&s);
    CHECK(series_last(&s, -1.0f) == -1.0f);
}

static void test_formatting(void) {
    char buf[64];
    fmt_bps(buf, sizeof buf, 1.6e8);
    CHECK(strcmp(buf, "160.0 Mbps") == 0);
    fmt_bps(buf, sizeof buf, 512);
    CHECK(strcmp(buf, "512 bps") == 0);
    fmt_duration(buf, sizeof buf, 93784);
    CHECK(strcmp(buf, "1d 2h 3m") == 0);
    fmt_duration(buf, sizeof buf, 42);
    CHECK(strcmp(buf, "42s") == 0);
}

static void test_canvas_flush_is_incremental(void) {
    Canvas c;
    CHECK(cv_init(&c, 10, 2));
    cv_clear(&c, rgb(0, 0, 0));
    cv_text(&c, 0, 0, "hello", rgb(255, 255, 255), rgb(0, 0, 0), 0);
    Buf out = {0};
    cv_flush_ansi(&c, &out, true);
    CHECK(out.len > 0);
    buf_clear(&out);
    cv_flush_ansi(&c, &out, true);
    CHECK(out.len == 0);
    buf_free(&out);
    cv_free(&c);
}

static void test_nice_ceil(void) {
    CHECK(nice_ceil(40.0f) == 40.0f);
    CHECK(nice_ceil(41.0f) == 50.0f);
    CHECK(fabsf(nice_ceil(103.0f) - 120.0f) < 1e-3f);
    CHECK(nice_ceil(151.0f) == 200.0f);
    CHECK(nice_ceil(1.6e8f) == 2.0e8f);
    CHECK(nice_ceil(0.0f) == 1.0f);
    CHECK(nice_ceil(NAN) == 1.0f);
}

static void test_graph_resample(void) {
    /* 6 samples over a span of 6 into 3 columns: each column is a pair. */
    float v[6] = {1, 5, 2, 2, 9, 3};
    float out[3];
    graph_resample(v, 6, 6, 3, RESAMPLE_MAX, out);
    CHECK(out[0] == 5 && out[1] == 2 && out[2] == 9);
    graph_resample(v, 6, 6, 3, RESAMPLE_MEAN, out);
    CHECK(out[0] == 3 && out[1] == 2 && out[2] == 6);

    /* Fewer samples than the span: the left columns are empty. */
    float few[2] = {4, 7};
    float o4[4];
    graph_resample(few, 2, 8, 4, RESAMPLE_MAX, o4);
    CHECK(isnan(o4[0]) && isnan(o4[1]) && isnan(o4[2]) && o4[3] == 7);

    /* A lost sample (NAN) does not hide its neighbour; an all-lost bucket is NAN. */
    float lost[4] = {NAN, 3, NAN, NAN};
    float o2[2];
    graph_resample(lost, 4, 4, 2, RESAMPLE_MAX, o2);
    CHECK(o2[0] == 3 && isnan(o2[1]));

    /* More columns than samples: each sample fills its own column(s). */
    float two[2] = {1, 2};
    float o6[4];
    graph_resample(two, 2, 2, 4, RESAMPLE_MAX, o6);
    CHECK(o6[0] == 1 && o6[1] == 1 && o6[2] == 2 && o6[3] == 2);

    /* A single spike survives heavy downsampling. */
    float many[900];
    for (int i = 0; i < 900; i++) many[i] = 20.0f;
    many[451] = 300.0f;
    float o30[30];
    graph_resample(many, 900, 900, 30, RESAMPLE_MAX, o30);
    float top = 0;
    for (int i = 0; i < 30; i++) top = fmaxf(top, o30[i]);
    CHECK(top == 300.0f);
}

static void test_graph_draw(void) {
    Canvas c;
    CHECK(cv_init(&c, 2, 2));
    Rgb stops[2] = {{0, 255, 0}, {255, 0, 0}};
    GraphOpts o = {.style = GRAPH_BLOCK, .lo = 0, .hi = 16, .stops = stops, .nstops = 2,
                   .color_lo = 0, .color_hi = 16, .bg = {0, 0, 0}};
    float v[2] = {16, 4}; /* full height; a quarter (4 of 16 eighths) */
    cv_graph(&c, (Rect){0, 0, 2, 2}, v, 2, 2, &o);
    CHECK(c.cur[0].cp == 0x2588u && c.cur[2].cp == 0x2588u); /* column 0 full */
    CHECK(c.cur[1].cp == ' ');                               /* column 1, top row empty */
    CHECK(c.cur[3].cp == 0x2584u);                           /* lower half block */

    /* Growing downward: a quarter-height bar is the top half of the top cell. */
    o.down = true;
    cv_graph(&c, (Rect){0, 0, 2, 2}, v, 2, 2, &o);
    CHECK(c.cur[1].cp == 0x2584u);
    CHECK(c.cur[1].fg.g == 0 && c.cur[1].bg.g > 100); /* fill colour sits behind the empty part */
    CHECK(c.cur[3].cp == ' ');

    /* Braille: two values per cell, solid from the bottom. */
    o.down = false;
    o.style = GRAPH_BRAILLE;
    o.hi = 8;
    float b[4] = {8, 2, 0, 0};
    cv_graph(&c, (Rect){0, 0, 2, 2}, b, 4, 4, &o);
    CHECK(c.cur[0].cp == 0x2800u + 0x47u);                   /* left column, top cell: all 4 dots */
    CHECK(c.cur[2].cp == 0x2800u + (0x47u | 0xA0u));         /* bottom: left full, right 2 dots */
    CHECK(c.cur[1].cp == ' ' && c.cur[3].cp == ' ');
    cv_free(&c);
}

static void test_clip_utf8(void) {
    char out[32];
    cv_clip(out, sizeof out, "↓433k ↑160k", 8);
    CHECK(strcmp(out, "↓433k ↑1") == 0);
    CHECK(cv_text_width(out) == 8);
    cv_clip(out, 4, "abcdef", 10);
    CHECK(strcmp(out, "abc") == 0);
    cv_clip(out, 5, "↓↓↓", 3); /* only one 3-byte glyph fits with the NUL */
    CHECK(strcmp(out, "↓") == 0);
}

static void test_probe_helpers(void) {
    /* Echo request header with zero checksum field. */
    uint8_t pkt[8] = {8, 0, 0, 0, 0x12, 0x34, 0x00, 0x01};
    uint16_t sum = probe_checksum(pkt, sizeof pkt);
    memcpy(pkt + 2, &sum, 2);
    CHECK(probe_checksum(pkt, sizeof pkt) == 0); /* a valid packet sums to zero */

    const char *route =
        "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"
        "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t600\t00000000\t0\t0\t0\n"
        "eth0\t00000000\t0164A8C0\t0003\t0\t0\t100\t00000000\t0\t0\t0\n"
        "eth0\t0064A8C0\t00000000\t0001\t0\t0\t100\t00FFFFFF\t0\t0\t0\n";
    uint32_t ip = 0;
    CHECK(probe_parse_route(route, &ip));
    CHECK(ip == 0x0164A8C0u); /* 192.168.100.1, lowest metric wins */
    CHECK(!probe_parse_route("Iface\tDestination\n", &ip));

    uint32_t lo;
    CHECK(probe_resolve("127.0.0.1", &lo));
    CHECK(lo == htonl(0x7F000001u));
}

static void test_ready_summary(void) {
    ReadyStates r = {.cady = false, .scp = true, .l1l2 = true, .xphy = true, .aap = false, .rf = true};
    char missing[32];
    CHECK(dish_ready_summary(&r, missing, sizeof missing) == 4);
    CHECK(strcmp(missing, "cady,aap") == 0);
}

static void test_history_order(void) {
    static AppSnap s;
    memset(&s, 0, sizeof s);
    s.have_history = true;
    s.history.count_ping = 4;
    s.history.current = 6; /* ring slots: 6%4=2 is the oldest */
    float ring[4] = {4, 5, 2, 3};
    memcpy(s.history.ping_ms, ring, sizeof ring);
    float out[8];
    size_t n = app_history_series(&s, HIST_PING, out, 8);
    CHECK(n == 4);
    CHECK(out[0] == 2 && out[1] == 3 && out[2] == 4 && out[3] == 5);

    s.clear_ping_at = 4; /* only the last two samples are newer than a clear */
    n = app_history_series(&s, HIST_PING, out, 8);
    CHECK(n == 2 && out[0] == 4 && out[1] == 5);

    s.history.current = 2; /* a freshly booted dish has fewer samples than slots */
    s.clear_ping_at = 0;
    n = app_history_series(&s, HIST_PING, out, 8);
    CHECK(n == 2);
}

int main(void) {
    test_varint_and_fields();
    test_truncated_is_bad();
    test_floats_and_packed();
    test_request_encoding();
    test_status_decode();
    test_history_and_obstruction();
    test_location_decode();
    test_series_ring();
    test_formatting();
    test_canvas_flush_is_incremental();
    test_nice_ceil();
    test_graph_resample();
    test_graph_draw();
    test_clip_utf8();
    test_probe_helpers();
    test_ready_summary();
    test_history_order();

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}

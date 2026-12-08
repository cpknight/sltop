#include "transport.h"

#include <ctype.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SERVICE_PATH "/SpaceX.API.Device.Device/Handle"
#define NATIVE_PORT 9200
#define WEB_PORT 9201
#define FRAME_TRAILER 0x80

struct Transport {
    TransportKind kind;
    char host[128];
    int port;
    int timeout_ms;
    CURL *curl;
};

typedef struct {
    Buf *body;
    char grpc_status[16];
    char grpc_message[256];
} CallCtx;

static const char *STATUS_NAMES[] = {
    "OK", "CANCELLED", "UNKNOWN", "INVALID_ARGUMENT", "DEADLINE_EXCEEDED",
    "NOT_FOUND", "ALREADY_EXISTS", "PERMISSION_DENIED", "RESOURCE_EXHAUSTED",
    "FAILED_PRECONDITION", "ABORTED", "OUT_OF_RANGE", "UNIMPLEMENTED",
    "INTERNAL", "UNAVAILABLE", "DATA_LOSS", "UNAUTHENTICATED",
};

void transport_split_host(const char *target, char *host, size_t hostlen) {
    const char *s = target;
    const char *scheme = strstr(s, "://");
    if (scheme) {
        s = scheme + 3;
    }
    size_t n = strcspn(s, ":/");
    if (n >= hostlen) {
        n = hostlen - 1;
    }
    memcpy(host, s, n);
    host[n] = '\0';
}

Transport *transport_new(TransportKind kind, const char *target, int timeout_ms) {
    Transport *t = calloc(1, sizeof *t);
    if (!t) {
        return NULL;
    }
    t->kind = kind;
    t->timeout_ms = timeout_ms;
    transport_split_host(target, t->host, sizeof t->host);
    const char *colon = strrchr(target, ':');
    const char *slash = strstr(target, "://");
    bool has_port = colon && (!slash || colon > slash + 2) && colon[1] >= '0' && colon[1] <= '9';
    if (has_port) {
        t->port = atoi(colon + 1);
    } else {
        t->port = (kind == TRANSPORT_GRPC_WEB) ? WEB_PORT : NATIVE_PORT;
    }
    if (t->port <= 0) {
        t->port = (kind == TRANSPORT_GRPC_WEB) ? WEB_PORT : NATIVE_PORT;
    }
    t->curl = curl_easy_init();
    if (!t->curl) {
        free(t);
        return NULL;
    }
    return t;
}

void transport_free(Transport *t) {
    if (!t) {
        return;
    }
    if (t->curl) {
        curl_easy_cleanup(t->curl);
    }
    free(t);
}

static size_t on_body(char *ptr, size_t size, size_t nmemb, void *userdata) {
    CallCtx *ctx = userdata;
    size_t n = size * nmemb;
    return buf_append(ctx->body, ptr, n) ? n : 0;
}

static void copy_trimmed(char *dst, size_t cap, const char *src, size_t n) {
    while (n && isspace((unsigned char)*src)) {
        src++;
        n--;
    }
    while (n && isspace((unsigned char)src[n - 1])) {
        n--;
    }
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool header_is(const char *line, size_t n, const char *name) {
    size_t k = strlen(name);
    return n > k && strncasecmp(line, name, k) == 0 && line[k] == ':';
}

static size_t on_header(char *buffer, size_t size, size_t nitems, void *userdata) {
    CallCtx *ctx = userdata;
    size_t n = size * nitems;
    /* HTTP/2 trailers (grpc-status) also arrive through this callback. */
    if (header_is(buffer, n, "grpc-status")) {
        copy_trimmed(ctx->grpc_status, sizeof ctx->grpc_status, buffer + 12, n - 12);
    } else if (header_is(buffer, n, "grpc-message")) {
        copy_trimmed(ctx->grpc_message, sizeof ctx->grpc_message, buffer + 13, n - 13);
    }
    return n;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void percent_decode(char *s) {
    char *w = s;
    for (char *r = s; *r; r++) {
        if (r[0] == '%' && hexval(r[1]) >= 0 && hexval(r[2]) >= 0) {
            *w++ = (char)(hexval(r[1]) * 16 + hexval(r[2]));
            r += 2;
        } else {
            *w++ = *r;
        }
    }
    *w = '\0';
}

static const char *b64_alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static bool b64_encode(const uint8_t *in, size_t n, Buf *out) {
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n) v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        char q[4] = {
            b64_alphabet[(v >> 18) & 63],
            b64_alphabet[(v >> 12) & 63],
            i + 1 < n ? b64_alphabet[(v >> 6) & 63] : '=',
            i + 2 < n ? b64_alphabet[v & 63] : '=',
        };
        if (!buf_append(out, q, 4)) {
            return false;
        }
    }
    return true;
}

static int b64_value(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

/* The dish encodes each gRPC frame as its own base64 group, so '=' padding can
 * appear mid-body: it closes the group and the bit accumulator starts over. */
static bool b64_decode(const uint8_t *in, size_t n, Buf *out) {
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        int c = in[i];
        if (c == '=') {
            acc = 0;
            bits = 0;
            continue;
        }
        if (isspace(c)) {
            continue;
        }
        int v = b64_value(c);
        if (v < 0) {
            return false;
        }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            uint8_t byte = (uint8_t)((acc >> bits) & 0xff);
            if (!buf_putc(out, byte)) {
                return false;
            }
        }
    }
    return true;
}

static void parse_trailer_block(CallCtx *ctx, const uint8_t *p, size_t n) {
    size_t start = 0;
    for (size_t j = 0; j <= n; j++) {
        if (j != n && p[j] != '\n') {
            continue;
        }
        size_t len = j - start;
        char line[512];
        if (len >= sizeof line) {
            len = sizeof line - 1;
        }
        memcpy(line, p + start, len);
        line[len] = '\0';
        size_t line_len = strlen(line);
        if (line_len >= 12 && strncasecmp(line, "grpc-status:", 12) == 0) {
            copy_trimmed(ctx->grpc_status, sizeof ctx->grpc_status, line + 12, line_len - 12);
        } else if (line_len >= 13 && strncasecmp(line, "grpc-message:", 13) == 0) {
            copy_trimmed(ctx->grpc_message, sizeof ctx->grpc_message, line + 13, line_len - 13);
        }
        start = j + 1;
    }
}

/* Walk gRPC length-prefixed frames. The first data frame becomes `msg`;
 * trailer frames (grpc-web) carry grpc-status as text. */
static bool unframe(CallCtx *ctx, const uint8_t *data, size_t n, Buf *msg, bool *got_msg, char *err, size_t errlen) {
    size_t i = 0;
    *got_msg = false;
    while (i + 5 <= n) {
        uint8_t flag = data[i];
        uint32_t len = ((uint32_t)data[i + 1] << 24) | ((uint32_t)data[i + 2] << 16) |
                       ((uint32_t)data[i + 3] << 8) | data[i + 4];
        i += 5;
        if (len > n - i) {
            snprintf(err, errlen, "UNKNOWN: truncated gRPC frame");
            return false;
        }
        const uint8_t *payload = data + i;
        i += len;
        if (flag & FRAME_TRAILER) {
            parse_trailer_block(ctx, payload, len);
            continue;
        }
        if (flag != 0) {
            snprintf(err, errlen, "UNIMPLEMENTED: compressed gRPC messages are not supported");
            return false;
        }
        if (!*got_msg) {
            buf_clear(msg);
            if (!buf_append(msg, payload, len)) {
                snprintf(err, errlen, "RESOURCE_EXHAUSTED: out of memory");
                return false;
            }
            *got_msg = true;
        }
    }
    return true;
}

static bool check_status(CallCtx *ctx, char *err, size_t errlen) {
    if (ctx->grpc_status[0] == '\0' || strcmp(ctx->grpc_status, "0") == 0) {
        return true;
    }
    int code = atoi(ctx->grpc_status);
    const char *name = (code >= 0 && code < (int)(sizeof STATUS_NAMES / sizeof *STATUS_NAMES))
                           ? STATUS_NAMES[code]
                           : "UNKNOWN";
    percent_decode(ctx->grpc_message);
    if (ctx->grpc_message[0]) {
        snprintf(err, errlen, "%s: %s", name, ctx->grpc_message);
    } else {
        snprintf(err, errlen, "%s", name);
    }
    return false;
}

bool transport_call(Transport *t, const Buf *request, Buf *response, char *err, size_t errlen) {
    Buf framed = {0};
    Buf payload = {0};
    Buf body = {0};
    Buf msg = {0};
    CallCtx ctx = {.body = &body};
    struct curl_slist *headers = NULL;
    bool ok = false;
    char url[320];

    buf_clear(response);
    err[0] = '\0';

    uint8_t hdr[5] = {0, (uint8_t)(request->len >> 24), (uint8_t)(request->len >> 16),
                      (uint8_t)(request->len >> 8), (uint8_t)request->len};
    if (!buf_append(&framed, hdr, 5) || !buf_append(&framed, request->data, request->len)) {
        snprintf(err, errlen, "RESOURCE_EXHAUSTED: out of memory");
        goto done;
    }

    if (t->kind == TRANSPORT_GRPC_WEB) {
        if (!b64_encode(framed.data, framed.len, &payload)) {
            snprintf(err, errlen, "RESOURCE_EXHAUSTED: out of memory");
            goto done;
        }
        snprintf(url, sizeof url, "http://%s:%d%s", t->host, t->port, SERVICE_PATH);
        headers = curl_slist_append(headers, "content-type: application/grpc-web-text");
        headers = curl_slist_append(headers, "x-grpc-web: 1");
        headers = curl_slist_append(headers, "accept: application/grpc-web-text");
    } else {
        buf_append(&payload, framed.data, framed.len);
        snprintf(url, sizeof url, "http://%s:%d%s", t->host, t->port, SERVICE_PATH);
        headers = curl_slist_append(headers, "content-type: application/grpc");
        headers = curl_slist_append(headers, "te: trailers");
    }
    headers = curl_slist_append(headers, "expect:");
    headers = curl_slist_append(headers, "user-agent: sltop/0.3");

    curl_easy_reset(t->curl);
    curl_easy_setopt(t->curl, CURLOPT_URL, url);
    curl_easy_setopt(t->curl, CURLOPT_POST, 1L);
    curl_easy_setopt(t->curl, CURLOPT_POSTFIELDS, payload.data);
    curl_easy_setopt(t->curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)payload.len);
    curl_easy_setopt(t->curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(t->curl, CURLOPT_HTTP_VERSION,
                     t->kind == TRANSPORT_GRPC ? CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE : CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(t->curl, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(t->curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(t->curl, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(t->curl, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(t->curl, CURLOPT_TIMEOUT_MS, (long)t->timeout_ms);
    curl_easy_setopt(t->curl, CURLOPT_CONNECTTIMEOUT_MS, (long)t->timeout_ms);
    curl_easy_setopt(t->curl, CURLOPT_NOSIGNAL, 1L);

    CURLcode rc = curl_easy_perform(t->curl);
    if (rc == CURLE_OPERATION_TIMEDOUT) {
        snprintf(err, errlen, "DEADLINE_EXCEEDED: no reply within %d ms", t->timeout_ms);
        goto done;
    }
    if (rc != CURLE_OK) {
        snprintf(err, errlen, "UNAVAILABLE: %s", curl_easy_strerror(rc));
        goto done;
    }
    long http = 0;
    curl_easy_getinfo(t->curl, CURLINFO_RESPONSE_CODE, &http);
    if (http != 200) {
        snprintf(err, errlen, "UNKNOWN: HTTP %ld", http);
        goto done;
    }

    bool got_msg = false;
    if (t->kind == TRANSPORT_GRPC_WEB) {
        Buf raw = {0};
        bool decoded = b64_decode(body.data, body.len, &raw);
        if (!decoded) {
            snprintf(err, errlen, "UNKNOWN: malformed grpc-web-text body");
            buf_free(&raw);
            goto done;
        }
        bool framed_ok = raw.len == 0 || unframe(&ctx, raw.data, raw.len, &msg, &got_msg, err, errlen);
        buf_free(&raw);
        if (!framed_ok) {
            goto done;
        }
    } else if (body.len && !unframe(&ctx, body.data, body.len, &msg, &got_msg, err, errlen)) {
        goto done;
    }

    if (!check_status(&ctx, err, errlen)) {
        goto done;
    }
    if (!got_msg) {
        snprintf(err, errlen, "UNKNOWN: no data frame in response");
        goto done;
    }
    buf_clear(response);
    buf_append(response, msg.data, msg.len);
    ok = true;

done:
    curl_slist_free_all(headers);
    buf_free(&framed);
    buf_free(&payload);
    buf_free(&body);
    buf_free(&msg);
    return ok;
}

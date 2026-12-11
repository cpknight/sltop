#ifndef CP_PROBE_H
#define CP_PROBE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Independent connectivity checks, so the dish's own numbers can be
 * verified from this machine:
 *
 *   - echo probes to a few hosts (LAN gateway, the dish, public resolvers),
 *     using an unprivileged ICMP socket, a raw ICMP socket when the binary
 *     has CAP_NET_RAW, or TCP connect timing when neither is allowed;
 *   - an HTTPS request to a generate_204 endpoint, timed per phase. */

typedef enum {
    PROBE_ICMP,     /* SOCK_DGRAM + IPPROTO_ICMP (net.ipv4.ping_group_range) */
    PROBE_ICMP_RAW, /* SOCK_RAW, needs CAP_NET_RAW */
    PROBE_TCP,      /* connect() round trip; a refusal counts as a reply */
} ProbeMethod;

typedef struct Pinger Pinger;

typedef struct {
    uint32_t ip;       /* network byte order */
    uint16_t tcp_port; /* used only by PROBE_TCP */
} ProbeAddr;

Pinger *pinger_new(void);
void pinger_free(Pinger *p);
ProbeMethod pinger_method(const Pinger *p);
const char *probe_method_name(ProbeMethod m);

/* Send one probe to each address and wait up to timeout_ms for replies.
 * rtt_ms[i] is the round trip in milliseconds, or NAN when nothing came back. */
void pinger_round(Pinger *p, const ProbeAddr *addrs, int n, int timeout_ms, float *rtt_ms);

/* Resolve an IPv4 host name or dotted quad. */
bool probe_resolve(const char *host, uint32_t *ip);

/* The default IPv4 gateway from /proc/net/route. */
bool probe_default_gateway(uint32_t *ip);
bool probe_parse_route(const char *text, uint32_t *ip);

uint16_t probe_checksum(const void *data, size_t n);

typedef struct {
    bool ok;            /* a 2xx/3xx answer arrived */
    long http_code;
    float dns_ms;
    float connect_ms;   /* TCP handshake only */
    float tls_ms;       /* TLS handshake only */
    float ttfb_ms;      /* request sent to first byte */
    float total_ms;
    char err[96];
} HttpCheck;

/* `cancel`, when non-NULL and set, aborts a request in flight. */
void http_check(const char *url, int timeout_ms, atomic_bool *cancel, HttpCheck *out);

#endif

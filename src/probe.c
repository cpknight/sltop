#include "probe.h"

#include <arpa/inet.h>
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/ip_icmp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "util.h"

#define PROBE_MAX_ADDRS 16

struct Pinger {
    ProbeMethod method;
    int fd;          /* ICMP socket; -1 for PROBE_TCP */
    uint16_t ident;  /* raw ICMP only: the kernel assigns it for datagram sockets */
    uint16_t seq;
};

const char *probe_method_name(ProbeMethod m) {
    switch (m) {
    case PROBE_ICMP: return "icmp";
    case PROBE_ICMP_RAW: return "icmp (raw)";
    case PROBE_TCP: return "tcp connect";
    }
    return "?";
}

uint16_t probe_checksum(const void *data, size_t n) {
    const uint8_t *p = data;
    uint32_t sum = 0;
    while (n > 1) {
        sum += (uint32_t)((p[0] << 8) | p[1]);
        p += 2;
        n -= 2;
    }
    if (n) {
        sum += (uint32_t)(p[0] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return htons((uint16_t)~sum);
}

static int open_nonblock(int type, int proto) {
    int fd = socket(AF_INET, type | SOCK_NONBLOCK | SOCK_CLOEXEC, proto);
    return fd;
}

Pinger *pinger_new(void) {
    Pinger *p = calloc(1, sizeof *p);
    if (!p) {
        return NULL;
    }
    p->ident = (uint16_t)(getpid() & 0xFFFF);
    p->fd = -1;
    /* SLTOP_PROBE_METHOD=tcp forces the fallback, for testing it. */
    const char *force = getenv("SLTOP_PROBE_METHOD");
    if (force && strcmp(force, "tcp") == 0) {
        p->method = PROBE_TCP;
        return p;
    }
    p->fd = open_nonblock(SOCK_DGRAM, IPPROTO_ICMP);
    if (p->fd >= 0) {
        p->method = PROBE_ICMP;
        return p;
    }
    p->fd = open_nonblock(SOCK_RAW, IPPROTO_ICMP);
    if (p->fd >= 0) {
        p->method = PROBE_ICMP_RAW;
        return p;
    }
    p->method = PROBE_TCP;
    p->fd = -1;
    return p;
}

void pinger_free(Pinger *p) {
    if (!p) {
        return;
    }
    if (p->fd >= 0) {
        close(p->fd);
    }
    free(p);
}

ProbeMethod pinger_method(const Pinger *p) {
    return p->method;
}

static void icmp_round(Pinger *p, const ProbeAddr *addrs, int n, int timeout_ms, float *rtt) {
    double sent_at[PROBE_MAX_ADDRS];
    uint16_t seqs[PROBE_MAX_ADDRS];
    int waiting = 0;

    for (int i = 0; i < n; i++) {
        rtt[i] = NAN;
        sent_at[i] = -1;
        uint8_t pkt[sizeof(struct icmphdr) + 16] = {0};
        struct icmphdr *h = (struct icmphdr *)pkt;
        h->type = ICMP_ECHO;
        h->code = 0;
        h->un.echo.id = htons(p->ident);
        seqs[i] = ++p->seq;
        h->un.echo.sequence = htons(seqs[i]);
        memcpy(pkt + sizeof *h, "sltop-probe-0000", 16);
        h->checksum = 0;
        h->checksum = probe_checksum(pkt, sizeof pkt);

        struct sockaddr_in sa = {.sin_family = AF_INET, .sin_addr.s_addr = addrs[i].ip};
        if (sendto(p->fd, pkt, sizeof pkt, 0, (struct sockaddr *)&sa, sizeof sa) == (ssize_t)sizeof pkt) {
            sent_at[i] = mono_now();
            waiting++;
        }
    }

    double deadline = mono_now() + timeout_ms / 1000.0;
    while (waiting > 0) {
        double now = mono_now();
        if (now >= deadline) {
            break;
        }
        struct pollfd pfd = {.fd = p->fd, .events = POLLIN};
        int left = (int)((deadline - now) * 1000.0) + 1;
        if (poll(&pfd, 1, left) <= 0) {
            continue;
        }
        for (;;) {
            uint8_t buf[1500];
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            ssize_t got = recvfrom(p->fd, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
            if (got < 0) {
                break;
            }
            double at = mono_now();
            const uint8_t *icmp = buf;
            size_t len = (size_t)got;
            if (p->method == PROBE_ICMP_RAW) {
                if (len < sizeof(struct iphdr)) {
                    continue;
                }
                size_t ihl = (size_t)(buf[0] & 0x0F) * 4;
                if (ihl > len) {
                    continue;
                }
                icmp += ihl;
                len -= ihl;
            }
            if (len < sizeof(struct icmphdr)) {
                continue;
            }
            const struct icmphdr *h = (const struct icmphdr *)icmp;
            if (h->type != ICMP_ECHOREPLY) {
                continue;
            }
            if (p->method == PROBE_ICMP_RAW && ntohs(h->un.echo.id) != p->ident) {
                continue;
            }
            uint16_t seq = ntohs(h->un.echo.sequence);
            for (int i = 0; i < n; i++) {
                if (sent_at[i] >= 0 && isnan(rtt[i]) && seqs[i] == seq && addrs[i].ip == from.sin_addr.s_addr) {
                    rtt[i] = (float)((at - sent_at[i]) * 1000.0);
                    waiting--;
                    break;
                }
            }
        }
    }
}

static void tcp_round(const ProbeAddr *addrs, int n, int timeout_ms, float *rtt) {
    int fds[PROBE_MAX_ADDRS];
    double sent_at[PROBE_MAX_ADDRS];
    int waiting = 0;

    for (int i = 0; i < n; i++) {
        rtt[i] = NAN;
        fds[i] = open_nonblock(SOCK_STREAM, 0);
        if (fds[i] < 0) {
            continue;
        }
        struct sockaddr_in sa = {
            .sin_family = AF_INET,
            .sin_addr.s_addr = addrs[i].ip,
            .sin_port = htons(addrs[i].tcp_port ? addrs[i].tcp_port : 443),
        };
        sent_at[i] = mono_now();
        int rc = connect(fds[i], (struct sockaddr *)&sa, sizeof sa);
        if (rc == 0 || errno == ECONNREFUSED) {
            rtt[i] = (float)((mono_now() - sent_at[i]) * 1000.0);
            close(fds[i]);
            fds[i] = -1;
        } else if (errno != EINPROGRESS) {
            close(fds[i]);
            fds[i] = -1;
        } else {
            waiting++;
        }
    }

    double deadline = mono_now() + timeout_ms / 1000.0;
    while (waiting > 0) {
        double now = mono_now();
        if (now >= deadline) {
            break;
        }
        struct pollfd pfds[PROBE_MAX_ADDRS];
        int idx[PROBE_MAX_ADDRS];
        int m = 0;
        for (int i = 0; i < n; i++) {
            if (fds[i] >= 0) {
                pfds[m].fd = fds[i];
                pfds[m].events = POLLOUT;
                pfds[m].revents = 0;
                idx[m++] = i;
            }
        }
        if (poll(pfds, (nfds_t)m, (int)((deadline - now) * 1000.0) + 1) <= 0) {
            continue;
        }
        double at = mono_now();
        for (int k = 0; k < m; k++) {
            if (!pfds[k].revents) {
                continue;
            }
            int i = idx[k];
            int soerr = 0;
            socklen_t sl = sizeof soerr;
            getsockopt(fds[i], SOL_SOCKET, SO_ERROR, &soerr, &sl);
            /* Either a completed handshake or an RST proves the host answered. */
            if (soerr == 0 || soerr == ECONNREFUSED) {
                rtt[i] = (float)((at - sent_at[i]) * 1000.0);
            }
            close(fds[i]);
            fds[i] = -1;
            waiting--;
        }
    }
    for (int i = 0; i < n; i++) {
        if (fds[i] >= 0) {
            close(fds[i]);
        }
    }
}

void pinger_round(Pinger *p, const ProbeAddr *addrs, int n, int timeout_ms, float *rtt_ms) {
    if (n > PROBE_MAX_ADDRS) {
        n = PROBE_MAX_ADDRS;
    }
    if (n <= 0) {
        return;
    }
    if (p->method == PROBE_TCP) {
        tcp_round(addrs, n, timeout_ms, rtt_ms);
    } else {
        icmp_round(p, addrs, n, timeout_ms, rtt_ms);
    }
}

bool probe_resolve(const char *host, uint32_t *ip) {
    struct in_addr a;
    if (inet_pton(AF_INET, host, &a) == 1) {
        *ip = a.s_addr;
        return true;
    }
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM};
    struct addrinfo *res = NULL;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        return false;
    }
    *ip = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(res);
    return true;
}

bool probe_parse_route(const char *text, uint32_t *ip) {
    /* Iface Destination Gateway Flags RefCnt Use Metric Mask ... (hex, host order
     * of the kernel, which is the same byte layout as s_addr). Pick the default
     * route with the lowest metric. */
    const char *line = strchr(text, '\n');
    bool found = false;
    unsigned best_metric = 0;
    while (line && *++line) {
        char iface[64];
        unsigned dest, gw, flags, refcnt, use, metric, mask;
        if (sscanf(line, "%63s %x %x %x %u %u %u %x", iface, &dest, &gw, &flags, &refcnt, &use, &metric, &mask) ==
                8 &&
            dest == 0 && mask == 0 && gw != 0 && (flags & 0x2) && (!found || metric < best_metric)) {
            *ip = (uint32_t)gw;
            best_metric = metric;
            found = true;
        }
        line = strchr(line, '\n');
    }
    return found;
}

bool probe_default_gateway(uint32_t *ip) {
    FILE *f = fopen("/proc/net/route", "r");
    if (!f) {
        return false;
    }
    char text[8192];
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = '\0';
    return probe_parse_route(text, ip);
}

static size_t discard(char *ptr, size_t size, size_t nmemb, void *userdata) {
    (void)ptr;
    (void)userdata;
    return size * nmemb;
}

static int on_progress(void *userdata, curl_off_t dt, curl_off_t dn, curl_off_t ut, curl_off_t un) {
    (void)dt;
    (void)dn;
    (void)ut;
    (void)un;
    atomic_bool *cancel = userdata;
    return cancel && atomic_load(cancel) ? 1 : 0;
}

static float us_to_ms(curl_off_t us) {
    return (float)us / 1000.0f;
}

void http_check(const char *url, int timeout_ms, atomic_bool *cancel, HttpCheck *out) {
    memset(out, 0, sizeof *out);
    CURL *c = curl_easy_init();
    if (!c) {
        snprintf(out->err, sizeof out->err, "curl init failed");
        return;
    }
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, discard);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, (long)timeout_ms);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, (long)timeout_ms);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_FRESH_CONNECT, 1L);
    curl_easy_setopt(c, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(c, CURLOPT_DNS_CACHE_TIMEOUT, 0L);
    curl_easy_setopt(c, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "sltop");
    if (cancel) {
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, cancel);
    }

    CURLcode rc = curl_easy_perform(c);
    if (rc != CURLE_OK) {
        snprintf(out->err, sizeof out->err, "%s", curl_easy_strerror(rc));
        curl_easy_cleanup(c);
        return;
    }
    curl_off_t dns = 0, conn = 0, app = 0, start = 0, total = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &out->http_code);
    curl_easy_getinfo(c, CURLINFO_NAMELOOKUP_TIME_T, &dns);
    curl_easy_getinfo(c, CURLINFO_CONNECT_TIME_T, &conn);
    curl_easy_getinfo(c, CURLINFO_APPCONNECT_TIME_T, &app);
    curl_easy_getinfo(c, CURLINFO_STARTTRANSFER_TIME_T, &start);
    curl_easy_getinfo(c, CURLINFO_TOTAL_TIME_T, &total);
    curl_easy_cleanup(c);

    out->dns_ms = us_to_ms(dns);
    out->connect_ms = us_to_ms(conn - dns);
    out->tls_ms = app > 0 ? us_to_ms(app - conn) : 0.0f;
    out->ttfb_ms = us_to_ms(start - (app > 0 ? app : conn));
    out->total_ms = us_to_ms(total);
    out->ok = out->http_code >= 200 && out->http_code < 400;
    if (!out->ok) {
        snprintf(out->err, sizeof out->err, "HTTP %ld", out->http_code);
    }
}

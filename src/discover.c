#include "discover.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "dish.h"
#include "util.h"

#define GRPC_PORT 9200
#define BATCH 128
#define MAX_FOUND 256

static const uint32_t WELL_KNOWN[] = {
    0xC0A86401u, /* 192.168.100.1 */
    0xC0A80101u, /* 192.168.1.1 */
    0xC0A80001u, /* 192.168.0.1 */
    0xC0A83201u, /* 192.168.50.1 */
};

static const uint32_t SWEEP_BASES[] = {
    0xC0A86400u, /* 192.168.100.0 */
    0xC0A80100u, /* 192.168.1.0 */
    0xC0A80000u, /* 192.168.0.0 */
    0xC0A83200u, /* 192.168.50.0 */
};

static bool parse_host_port(const char *s, char *host, size_t hostlen, int *port) {
    const char *p = strstr(s, "://");
    p = p ? p + 3 : s;
    transport_split_host(p, host, hostlen);
    const char *colon = strchr(p, ':');
    *port = colon ? atoi(colon + 1) : GRPC_PORT;
    return host[0] != '\0';
}

static bool probe(const char *target, int timeout_ms) {
    Transport *t = transport_new(TRANSPORT_GRPC, target, timeout_ms);
    if (!t) {
        return false;
    }
    Buf req = {0};
    Buf resp = {0};
    char err[160];
    bool ok = false;
    if (dish_build_request(RPC_DEVICE_INFO, 0, &req) && transport_call(t, &req, &resp, err, sizeof err)) {
        DeviceInfo info;
        if (dish_decode_device_info(resp.data, resp.len, &info)) {
            ok = info.id[0] != '\0' || info.hardware_version[0] != '\0';
        }
    }
    buf_free(&req);
    buf_free(&resp);
    transport_free(t);
    return ok;
}

static void ip_to_string(uint32_t ip, char *out, size_t n) {
    snprintf(out, n, "%u.%u.%u.%u", (ip >> 24) & 255, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
}

/* Non-blocking TCP connect to every host in a /24 in batches; returns the
 * hosts that accepted on `port`. */
static int sweep_subnet(uint32_t base, int port, int timeout_ms, uint32_t *found, int max_found) {
    int nfound = 0;
    for (uint32_t first = 1; first <= 254; first += BATCH) {
        int fds[BATCH];
        uint32_t ips[BATCH];
        bool isopen[BATCH] = {false};
        int n = 0;
        for (uint32_t h = first; h < first + BATCH && h <= 254; h++) {
            int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (fd < 0) {
                continue;
            }
            struct sockaddr_in sa = {0};
            sa.sin_family = AF_INET;
            sa.sin_port = htons((uint16_t)port);
            sa.sin_addr.s_addr = htonl(base + h);
            if (connect(fd, (struct sockaddr *)&sa, sizeof sa) == 0 || errno == EINPROGRESS) {
                fds[n] = fd;
                ips[n] = base + h;
                n++;
            } else {
                close(fd);
            }
        }

        int left = n;
        int waited = 0;
        while (left > 0 && waited < timeout_ms) {
            struct pollfd pfd[BATCH];
            int map[BATCH];
            int m = 0;
            for (int i = 0; i < n; i++) {
                if (fds[i] >= 0) {
                    pfd[m].fd = fds[i];
                    pfd[m].events = POLLOUT;
                    pfd[m].revents = 0;
                    map[m++] = i;
                }
            }
            int ready = poll(pfd, (nfds_t)m, 20);
            waited += 20;
            if (ready <= 0) {
                continue;
            }
            for (int k = 0; k < m; k++) {
                if (!pfd[k].revents) {
                    continue;
                }
                int i = map[k];
                int err = 0;
                socklen_t len = sizeof err;
                isopen[i] = (pfd[k].revents & POLLOUT) && getsockopt(fds[i], SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
                close(fds[i]);
                fds[i] = -1;
                left--;
            }
        }

        for (int i = 0; i < n; i++) {
            if (fds[i] >= 0) {
                close(fds[i]);
            }
            if (isopen[i] && nfound < max_found) {
                found[nfound++] = ips[i];
            }
        }
    }
    return nfound;
}

static int local_192_bases(uint32_t *bases, int max) {
    int n = 0;
    struct ifaddrs *ifa = NULL;
    if (getifaddrs(&ifa) != 0) {
        return 0;
    }
    for (struct ifaddrs *it = ifa; it && n < max; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        uint32_t ip = ntohl(((struct sockaddr_in *)it->ifa_addr)->sin_addr.s_addr);
        if ((ip >> 16) == 0xC0A8u) {
            bases[n++] = ip & 0xFFFFFF00u;
        }
    }
    freeifaddrs(ifa);
    return n;
}

static bool seen_before(char seen[][80], int n, const char *s) {
    for (int i = 0; i < n; i++) {
        if (strcmp(seen[i], s) == 0) {
            return true;
        }
    }
    return false;
}

static bool stopped(atomic_bool *stop) {
    return stop && atomic_load(stop);
}

bool discover_target(const char *explicit_target, char *out, size_t outlen, int probe_timeout_ms,
                     atomic_bool *stop) {
    /* A target the user named is used as given: no probing, no network scan. */
    const char *env = getenv("SLTOP_TARGET");
    if (!env || !*env) {
        env = getenv("CONNECTION_PULSE_TARGET");
    }
    const char *named = explicit_target && *explicit_target ? explicit_target : (env && *env ? env : NULL);
    if (named) {
        char host[64];
        int port;
        if (parse_host_port(named, host, sizeof host, &port)) {
            snprintf(out, outlen, "%s:%d", host, port);
            return true;
        }
    }

    char seen[64][80];
    int nseen = 0;

    /* 1. well-known Starlink addresses. */
    for (size_t i = 0; i < sizeof WELL_KNOWN / sizeof *WELL_KNOWN; i++) {
        char ip[32], target[64];
        ip_to_string(WELL_KNOWN[i], ip, sizeof ip);
        snprintf(target, sizeof target, "%s:%d", ip, GRPC_PORT);
        if (stopped(stop)) {
            fmt_copy(out, outlen, "192.168.100.1:9200");
            return false;
        }
        if (!seen_before(seen, nseen, target) && nseen < 64) {
            snprintf(seen[nseen++], 80, "%s", target);
            if (probe(target, probe_timeout_ms)) {
                fmt_copy(out, outlen, target);
                return true;
            }
        }
    }

    /* Sweep the usual dish subnets plus any 192.168.x we are attached to. */
    uint32_t bases[16];
    int nbases = 0;
    for (size_t i = 0; i < sizeof SWEEP_BASES / sizeof *SWEEP_BASES; i++) {
        bases[nbases++] = SWEEP_BASES[i];
    }
    uint32_t local[8];
    int nlocal = local_192_bases(local, 8);
    for (int i = 0; i < nlocal; i++) {
        bool dup = false;
        for (int j = 0; j < nbases; j++) {
            dup |= bases[j] == local[i];
        }
        if (!dup && nbases < 16) {
            bases[nbases++] = local[i];
        }
    }

    uint32_t hits[MAX_FOUND];
    for (int b = 0; b < nbases; b++) {
        if (stopped(stop)) {
            fmt_copy(out, outlen, "192.168.100.1:9200");
            return false;
        }
        int n = sweep_subnet(bases[b], GRPC_PORT, 350, hits, MAX_FOUND);
        for (int i = 0; i < n; i++) {
            if (stopped(stop)) {
                fmt_copy(out, outlen, "192.168.100.1:9200");
                return false;
            }
            char ip[32], target[64];
            ip_to_string(hits[i], ip, sizeof ip);
            snprintf(target, sizeof target, "%s:%d", ip, GRPC_PORT);
            if (!seen_before(seen, nseen, target) && nseen < 64) {
                snprintf(seen[nseen++], 80, "%s", target);
                if (probe(target, probe_timeout_ms)) {
                    fmt_copy(out, outlen, target);
                    return true;
                }
            }
        }
    }

    fmt_copy(out, outlen, "192.168.100.1:9200");
    return false;
}

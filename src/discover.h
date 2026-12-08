#ifndef CP_DISCOVER_H
#define CP_DISCOVER_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

#include "transport.h"

/* Find a dish: explicit target, $SLTOP_TARGET / $CONNECTION_PULSE_TARGET, the
 * well-known Starlink addresses, then a sweep of 192.168.x /24s on tcp/9200.
 * A candidate only counts once GetDeviceInfo answers. Returns false (and
 * writes the default target) when nothing responds. `stop` aborts the scan. */
bool discover_target(const char *explicit_target, char *out, size_t outlen, int probe_timeout_ms,
                     atomic_bool *stop);

#endif

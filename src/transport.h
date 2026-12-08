#ifndef CP_TRANSPORT_H
#define CP_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>

#include "util.h"

/* One unary call to SpaceX.API.Device.Device/Handle.
 *
 * native gRPC: HTTP/2 prior-knowledge on the dish's :9200 (default).
 * grpc-web:   grpc-web-text over HTTP/1.1 on :9201, as the dish's web UI does. */

typedef enum {
    TRANSPORT_GRPC,
    TRANSPORT_GRPC_WEB,
} TransportKind;

typedef struct Transport Transport;

Transport *transport_new(TransportKind kind, const char *target, int timeout_ms);
void transport_free(Transport *t);

/* On success `response` holds the serialized Response message. On failure
 * returns false and `err` holds "CODE: detail". */
bool transport_call(Transport *t, const Buf *request, Buf *response, char *err, size_t errlen);

/* Used by discovery: the host part of "host[:port]" without any port. */
void transport_split_host(const char *target, char *host, size_t hostlen);

#endif

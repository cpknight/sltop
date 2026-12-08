#ifndef CP_PB_H
#define CP_PB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "util.h"

/* Minimal protobuf wire-format reader/writer. Enough to decode the dish
 * messages we care about and encode empty RPC requests; unknown fields are
 * skipped, which is what keeps newer firmware working. */

enum {
    PB_VARINT = 0,
    PB_FIXED64 = 1,
    PB_LEN = 2,
    PB_FIXED32 = 5,
};

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
    bool bad;
} PbReader;

typedef struct {
    uint32_t field;
    uint32_t wire;
    uint64_t value;       /* varint, or fixed32/fixed64 bits */
    const uint8_t *data;  /* length-delimited payload */
    size_t len;
} PbField;

void pb_reader_init(PbReader *r, const uint8_t *data, size_t len);
bool pb_next(PbReader *r, PbField *f);

float pb_as_float(const PbField *f);
double pb_as_double(const PbField *f);
int64_t pb_as_int(const PbField *f);
size_t pb_read_floats(const PbField *f, float *out, size_t cap, size_t count);

void pb_put_tag(Buf *b, uint32_t field, uint32_t wire);
void pb_put_varint_field(Buf *b, uint32_t field, uint64_t value);
void pb_put_message_field(Buf *b, uint32_t field, const Buf *msg);

#endif

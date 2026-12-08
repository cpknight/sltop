#include "pb.h"

#include <string.h>

static bool read_varint(PbReader *r, uint64_t *out) {
    uint64_t v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (r->p >= r->end) {
            r->bad = true;
            return false;
        }
        uint8_t b = *r->p++;
        v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) {
            *out = v;
            return true;
        }
    }
    r->bad = true;
    return false;
}

void pb_reader_init(PbReader *r, const uint8_t *data, size_t len) {
    r->p = data;
    r->end = data + len;
    r->bad = false;
}

bool pb_next(PbReader *r, PbField *f) {
    if (r->bad || r->p >= r->end) {
        return false;
    }
    uint64_t tag;
    if (!read_varint(r, &tag)) {
        return false;
    }
    f->field = (uint32_t)(tag >> 3);
    f->wire = (uint32_t)(tag & 7);
    f->data = NULL;
    f->len = 0;
    f->value = 0;
    switch (f->wire) {
    case PB_VARINT:
        return read_varint(r, &f->value);
    case PB_FIXED64:
        if (r->end - r->p < 8) {
            r->bad = true;
            return false;
        }
        memcpy(&f->value, r->p, 8);
        r->p += 8;
        return true;
    case PB_FIXED32:
        if (r->end - r->p < 4) {
            r->bad = true;
            return false;
        }
        {
            uint32_t v;
            memcpy(&v, r->p, 4);
            f->value = v;
        }
        r->p += 4;
        return true;
    case PB_LEN: {
        uint64_t n;
        if (!read_varint(r, &n)) {
            return false;
        }
        if (n > (uint64_t)(r->end - r->p)) {
            r->bad = true;
            return false;
        }
        f->data = r->p;
        f->len = (size_t)n;
        r->p += n;
        return true;
    }
    default:
        r->bad = true;
        return false;
    }
}

float pb_as_float(const PbField *f) {
    uint32_t bits = (uint32_t)f->value;
    float v;
    memcpy(&v, &bits, 4);
    return v;
}

double pb_as_double(const PbField *f) {
    double v;
    memcpy(&v, &f->value, 8);
    return v;
}

int64_t pb_as_int(const PbField *f) {
    return (int64_t)f->value;
}

size_t pb_read_floats(const PbField *f, float *out, size_t cap, size_t count) {
    if (f->wire == PB_FIXED32) {
        if (count < cap) {
            out[count++] = pb_as_float(f);
        }
        return count;
    }
    if (f->wire != PB_LEN) {
        return count;
    }
    for (size_t i = 0; i + 4 <= f->len; i += 4) {
        if (count >= cap) {
            break;
        }
        uint32_t bits;
        memcpy(&bits, f->data + i, 4);
        float v;
        memcpy(&v, &bits, 4);
        out[count++] = v;
    }
    return count;
}

static void put_varint(Buf *b, uint64_t v) {
    uint8_t tmp[10];
    size_t n = 0;
    do {
        uint8_t byte = v & 0x7f;
        v >>= 7;
        if (v) {
            byte |= 0x80;
        }
        tmp[n++] = byte;
    } while (v);
    buf_append(b, tmp, n);
}

void pb_put_tag(Buf *b, uint32_t field, uint32_t wire) {
    put_varint(b, ((uint64_t)field << 3) | wire);
}

void pb_put_varint_field(Buf *b, uint32_t field, uint64_t value) {
    pb_put_tag(b, field, PB_VARINT);
    put_varint(b, value);
}

void pb_put_message_field(Buf *b, uint32_t field, const Buf *msg) {
    pb_put_tag(b, field, PB_LEN);
    put_varint(b, msg ? msg->len : 0);
    if (msg) {
        buf_append(b, msg->data, msg->len);
    }
}

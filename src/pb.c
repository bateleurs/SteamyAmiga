#include "pb.h"

#include <stdlib.h>
#include <string.h>

void buf_init(buf_t *b) { memset(b, 0, sizeof *b); }

void buf_free(buf_t *b)
{
    free(b->data);
    memset(b, 0, sizeof *b);
}

void buf_put(buf_t *b, const void *p, size_t n)
{
    if (b->oom || n == 0) return;
    /* sizes come from servers: never let len + n wrap, or pass the limit */
    if (n > (size_t)-1 / 2 - b->len || (b->limit && (n > b->limit || b->len > b->limit - n))) {
        b->oom = 1;
        return;
    }
    if (b->len + n > b->cap) {
        size_t c = b->cap ? b->cap : 64;
        uint8_t *d;
        while (c < b->len + n) c *= 2;
        d = realloc(b->data, c);
        if (!d) { b->oom = 1; return; }
        b->data = d;
        b->cap = c;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

void buf_u8(buf_t *b, uint8_t v) { buf_put(b, &v, 1); }

void buf_u32le(buf_t *b, uint32_t v)
{
    uint8_t t[4];
    t[0] = (uint8_t)v; t[1] = (uint8_t)(v >> 8); t[2] = (uint8_t)(v >> 16); t[3] = (uint8_t)(v >> 24);
    buf_put(b, t, 4);
}

void buf_u64le(buf_t *b, uint64_t v)
{
    buf_u32le(b, (uint32_t)v);
    buf_u32le(b, (uint32_t)(v >> 32));
}

static void raw_varint(buf_t *b, uint64_t v)
{
    uint8_t t[10];
    int n = 0;
    do {
        uint8_t c = (uint8_t)(v & 0x7f);
        v >>= 7;
        if (v) c |= 0x80;
        t[n++] = c;
    } while (v);
    buf_put(b, t, (size_t)n);
}

static void key(buf_t *b, uint32_t field, uint32_t wire) { raw_varint(b, ((uint64_t)field << 3) | wire); }

void pb_varint(buf_t *b, uint32_t field, uint64_t v) { key(b, field, 0); raw_varint(b, v); }
void pb_sint32(buf_t *b, uint32_t field, int32_t v) { key(b, field, 0); raw_varint(b, (uint64_t)(int64_t)v); }
void pb_fixed32(buf_t *b, uint32_t field, uint32_t v) { key(b, field, 5); buf_u32le(b, v); }
void pb_fixed64(buf_t *b, uint32_t field, uint64_t v) { key(b, field, 1); buf_u64le(b, v); }

void pb_float(buf_t *b, uint32_t field, float v)
{
    uint32_t u;
    memcpy(&u, &v, 4);
    pb_fixed32(b, field, u);
}

void pb_bytes(buf_t *b, uint32_t field, const void *p, size_t n)
{
    key(b, field, 2);
    raw_varint(b, n);
    buf_put(b, p, n);
}

void pb_string(buf_t *b, uint32_t field, const char *s) { pb_bytes(b, field, s, strlen(s)); }
void pb_msg(buf_t *b, uint32_t field, const buf_t *sub) { pb_bytes(b, field, sub->data, sub->len); }

void pb_reader_init(pb_reader_t *r, const void *p, size_t n)
{
    memset(r, 0, sizeof *r);
    r->p = p;
    r->end = r->p + n;
}

static int rd_varint(pb_reader_t *r, uint64_t *out)
{
    uint64_t v = 0;
    int shift = 0;
    while (r->p < r->end && shift < 64) {
        uint8_t c = *r->p++;
        v |= (uint64_t)(c & 0x7f) << shift;
        if (!(c & 0x80)) { *out = v; return 1; }
        shift += 7;
    }
    r->err = 1;
    return 0;
}

uint32_t rd_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint64_t rd_u64le(const uint8_t *p) { return rd_u32le(p) | ((uint64_t)rd_u32le(p + 4) << 32); }

int pb_next(pb_reader_t *r)
{
    uint64_t k;
    if (r->err || r->p >= r->end) return 0;
    if (!rd_varint(r, &k)) return 0;
    r->field = (uint32_t)(k >> 3);
    r->wire = (uint32_t)(k & 7);
    r->data = NULL;
    r->len = 0;
    r->v = 0;
    switch (r->wire) {
    case 0:
        return rd_varint(r, &r->v);
    case 1:
        if (r->end - r->p < 8) break;
        r->v = rd_u64le(r->p);
        r->p += 8;
        return 1;
    case 5:
        if (r->end - r->p < 4) break;
        r->v = rd_u32le(r->p);
        r->p += 4;
        return 1;
    case 2: {
        uint64_t n;
        if (!rd_varint(r, &n)) return 0;
        if ((uint64_t)(r->end - r->p) < n) break;
        r->data = r->p;
        r->len = (size_t)n;
        r->p += n;
        return 1;
    }
    default:
        break;
    }
    r->err = 1;
    return 0;
}

float pb_as_float(const pb_reader_t *r)
{
    uint32_t u = (uint32_t)r->v;
    float f;
    memcpy(&f, &u, 4);
    return f;
}

uint32_t pb_float_ms(const pb_reader_t *r)
{
    uint32_t u = (uint32_t)r->v, mant;
    int exp = (int)((u >> 23) & 0xff);
    uint64_t ms;
    if ((u & 0x80000000u) || exp == 0 || exp == 0xff) return 0; /* negative, zero/tiny, inf or NaN */
    mant = (u & 0x7fffffu) | 0x800000u;                         /* value = mant * 2^(exp - 150) */
    ms = (uint64_t)mant * 1000u;
    exp -= 150;
    if (exp >= 0) return exp > 8 ? 0xffffffffu : (uint32_t)(ms << exp);
    return exp < -40 ? 0 : (uint32_t)(ms >> -exp);
}

char *pb_strdup(const pb_reader_t *r)
{
    char *s = malloc(r->len + 1);
    if (!s) return NULL;
    if (r->len) memcpy(s, r->data, r->len);
    s[r->len] = 0;
    return s;
}

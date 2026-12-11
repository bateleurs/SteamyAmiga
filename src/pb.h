/* Minimal protobuf writer and reader, plus a growable byte buffer.
 * Only what Steam's messages need: varints, fixed32/64, length-delimited. */
#ifndef SA_PB_H
#define SA_PB_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *data;
    size_t len, cap;
    size_t limit; /* 0 = none. Set it (after buf_init) on anything a server fills: going past it sets oom */
    int oom;      /* out of memory or past the limit: the buffer stops growing, check before trusting it */
} buf_t;

void buf_init(buf_t *b);
void buf_free(buf_t *b);
void buf_put(buf_t *b, const void *p, size_t n);
void buf_u8(buf_t *b, uint8_t v);
void buf_u32le(buf_t *b, uint32_t v);
void buf_u64le(buf_t *b, uint64_t v);

/* Writers: field number, value. */
void pb_varint(buf_t *b, uint32_t field, uint64_t v);
void pb_sint32(buf_t *b, uint32_t field, int32_t v); /* plain int32 (two's complement varint) */
void pb_fixed32(buf_t *b, uint32_t field, uint32_t v);
void pb_fixed64(buf_t *b, uint32_t field, uint64_t v);
void pb_float(buf_t *b, uint32_t field, float v);
void pb_bytes(buf_t *b, uint32_t field, const void *p, size_t n);
void pb_string(buf_t *b, uint32_t field, const char *s);
void pb_msg(buf_t *b, uint32_t field, const buf_t *sub);

/* Reader. */
typedef struct {
    const uint8_t *p, *end;
    int err;
    /* current field */
    uint32_t field, wire;
    uint64_t v;            /* varint / fixed value */
    const uint8_t *data;   /* length-delimited payload */
    size_t len;
} pb_reader_t;

void pb_reader_init(pb_reader_t *r, const void *p, size_t n);
int pb_next(pb_reader_t *r); /* 1 = a field was read, 0 = end or error */
float pb_as_float(const pb_reader_t *r);
/* A float field (seconds) as whole milliseconds, with integer maths only: on a 68k Amiga without an FPU,
 * float maths goes through mathieeesingbas.library, which crashes on Kickstart 3.1. 0 if not positive. */
uint32_t pb_float_ms(const pb_reader_t *r);
/* Copy a length-delimited field into a new NUL-terminated string (malloc). */
char *pb_strdup(const pb_reader_t *r);

uint32_t rd_u32le(const uint8_t *p);
uint64_t rd_u64le(const uint8_t *p);

#endif

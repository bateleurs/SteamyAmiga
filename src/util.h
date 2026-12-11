#ifndef SA_UTIL_H
#define SA_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include "pb.h"

/* Base64 into out (NUL-terminated). Returns length, or -1 if out is too small. */
int b64_encode(const void *p, size_t n, char *out, size_t outsz);
/* Bytes to lowercase hex; out needs 2*n+1 bytes. */
void hex_encode(const void *p, size_t n, char *out);

/* SHA-1, only for the WebSocket handshake's accept key. */
void sha1(const void *p, size_t n, uint8_t out[20]);

/* Unpacks gzip data (Steam's batched messages) into out. 0 = ok. Set out->limit first: a small packed
 * message can unpack to far more than the machine's memory. */
int gunzip(const uint8_t *p, size_t n, buf_t *out);

/* Steam's text is UTF-8; the Amiga's is ISO-8859-1. Characters Latin-1 lacks become '?', control
 * characters (which a console would act on) become spaces.
 * Both write a NUL-terminated string and never more than outsz bytes. */
void utf8_to_latin1(const char *in, char *out, size_t outsz);
void latin1_to_utf8(const char *in, char *out, size_t outsz);

/* Takes Steam's BBCode tags ([b], [/url], [url=...]) out of profile text, in place; [*] becomes "- ".
 * Other square brackets stay. */
void strip_bbcode(char *s);

/* HTML (the store's game descriptions) to plain text, in place: tags out (<br>, <p>, headings and list items
 * become line breaks), entities decoded to UTF-8, runs of spaces and blank lines squeezed. */
void html_to_text(char *s);

/* A Unix time as a date (UTC), with integer maths only (no FPU on an A1200). */
void unix_date(uint32_t t, int *year, int *month, int *day);

#endif

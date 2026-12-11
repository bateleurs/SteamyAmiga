/* Reading JSON (Steam's store replies) where it lies, without building a tree: nothing is allocated, nothing
 * recurses, and every step stops at the end of the text. Text that is not JSON makes the lookups fail, never
 * read past the end. Numbers are read as whole numbers only (no floating point on an A1200). */
#ifndef SA_JSON_H
#define SA_JSON_H

#include <stddef.h>

#define JSON_MAX_DEPTH 64 /* deeper nesting than this counts as broken */

typedef struct {
    const char *p, *end; /* p: the value's first character; end: the end of the whole text */
} json_t;

typedef struct {
    const char *p, *end;
    int first, ok;
} json_iter_t;

/* The whole text as a value. */
json_t json_doc(const char *text, size_t n);
/* '{', '[', '"', '0' (a number), 't', 'f', 'n' (null), or 0 (missing or broken). */
int json_type(json_t v);
/* obj[key]: 1 if found. Keys are compared as written (Steam's keys have no escapes). */
int json_get(json_t obj, const char *key, json_t *out);
/* Walks an object's members or an array's items; key is filled in for objects (pass NULL for arrays). */
void json_iter(json_t v, json_iter_t *it);
int json_next(json_iter_t *it, json_t *key, json_t *val);
/* A string's text as UTF-8 (escapes decoded), cut to fit n-1 bytes; "" if it is not a string. Returns the
 * length of the whole string, so a caller can tell it was cut and size a buffer for it. */
size_t json_str(json_t v, char *out, size_t n);
/* A number's whole part (also from a string such as "95"); dflt if it is neither, or out of range. */
long json_int(json_t v, long dflt);
/* true: 1; false, null or anything else: 0. */
int json_bool(json_t v);

#endif

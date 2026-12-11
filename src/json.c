#include "json.h"

#include <limits.h>
#include <string.h>

static const char *ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

/* Past a string that starts at p (on its opening quote), or NULL. */
static const char *skip_string(const char *p, const char *end)
{
    for (p++; p < end; p++) {
        if (*p == '\\') {
            if (++p >= end) return NULL;
        } else if (*p == '"') {
            return p + 1;
        }
    }
    return NULL;
}

/* Past the value at p, or NULL if it is broken. Containers are crossed by counting brackets, not by
 * recursion, so a hostile reply can't use up the stack. */
static const char *skip_value(const char *p, const char *end)
{
    int depth = 0;
    p = ws(p, end);
    if (p >= end) return NULL;
    if (*p != '{' && *p != '[') {
        if (*p == '"') return skip_string(p, end);
        if (*p == '-' || (*p >= '0' && *p <= '9') || *p == 't' || *p == 'f' || *p == 'n') {
            while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' &&
                   *p != '\t')
                p++;
            return p;
        }
        return NULL;
    }
    for (; p < end; p++) {
        if (*p == '"') {
            p = skip_string(p, end);
            if (!p) return NULL;
            p--;
        } else if (*p == '{' || *p == '[') {
            if (++depth > JSON_MAX_DEPTH) return NULL;
        } else if (*p == '}' || *p == ']') {
            if (--depth == 0) return p + 1;
        }
    }
    return NULL;
}

json_t json_doc(const char *text, size_t n)
{
    json_t v;
    v.end = text + n;
    v.p = ws(text, v.end);
    return v;
}

int json_type(json_t v)
{
    char c;
    if (!v.p || v.p >= v.end) return 0;
    c = *v.p;
    if (c == '{' || c == '[' || c == '"' || c == 't' || c == 'f' || c == 'n') return c;
    if (c == '-' || (c >= '0' && c <= '9')) return '0';
    return 0;
}

void json_iter(json_t v, json_iter_t *it)
{
    int t = json_type(v);
    it->end = v.end;
    it->first = 1;
    it->ok = t == '{' || t == '[';
    it->p = it->ok ? v.p + 1 : NULL;
}

int json_next(json_iter_t *it, json_t *key, json_t *val)
{
    const char *p, *after;
    int object;
    if (!it->ok) return 0;
    object = key != NULL;
    p = ws(it->p, it->end);
    if (p >= it->end) return it->ok = 0;
    if (*p == '}' || *p == ']') return it->ok = 0;
    if (!it->first) {
        if (*p != ',') return it->ok = 0;
        p = ws(p + 1, it->end);
    }
    it->first = 0;
    if (object) {
        if (p >= it->end || *p != '"') return it->ok = 0;
        key->p = p;
        key->end = it->end;
        p = skip_string(p, it->end);
        if (!p) return it->ok = 0;
        p = ws(p, it->end);
        if (p >= it->end || *p != ':') return it->ok = 0;
        p = ws(p + 1, it->end);
    }
    after = skip_value(p, it->end);
    if (!after) return it->ok = 0;
    val->p = p;
    val->end = it->end;
    it->p = after;
    return 1;
}

int json_get(json_t obj, const char *key, json_t *out)
{
    json_iter_t it;
    json_t k, v;
    size_t n = strlen(key);
    if (json_type(obj) != '{') return 0;
    json_iter(obj, &it);
    while (json_next(&it, &k, &v)) {
        /* k.p is on the opening quote; the key matches if its text is exactly key and the quote closes */
        if (k.p + 1 + n < k.end && !memcmp(k.p + 1, key, n) && k.p[1 + n] == '"') {
            *out = v;
            return 1;
        }
    }
    return 0;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* \uXXXX at p (p on the 'u'): the value, or -1. */
static long hex4(const char *p, const char *end)
{
    long v = 0;
    int i;
    if (end - p < 5) return -1;
    for (i = 1; i <= 4; i++) {
        int h = hexval((unsigned char)p[i]);
        if (h < 0) return -1;
        v = v * 16 + h;
    }
    return v;
}

size_t json_str(json_t v, char *out, size_t n)
{
    const char *p;
    size_t o = 0, total = 0;
    if (n) out[0] = 0;
    if (json_type(v) != '"') return 0;
    for (p = v.p + 1; p < v.end && *p != '"'; p++) {
        char enc[4];
        int len = 1;
        unsigned long c = (unsigned char)*p;
        if (c >= 0x80) {
            /* UTF-8 as it came: copied whole, one character at a time; a broken sequence becomes '?' */
            int need = c >= 0xf0 && c < 0xf8 ? 4 : c >= 0xe0 ? 3 : c >= 0xc2 && c < 0xe0 ? 2 : 0, i;
            for (i = 1; need && i < need; i++)
                if (p + i >= v.end || ((unsigned char)p[i] & 0xc0) != 0x80) need = 0;
            if (need) {
                memcpy(enc, p, (size_t)need);
                len = need;
                p += need - 1;
            } else {
                enc[0] = '?';
            }
        } else if (c == '\\') {
            if (++p >= v.end) break;
            switch (*p) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'u': {
                long u = hex4(p, v.end);
                if (u < 0) { c = '?'; break; }
                p += 4;
                if (u >= 0xd800 && u < 0xdc00 && v.end - p > 6 && p[1] == '\\' && p[2] == 'u') {
                    long lo = hex4(p + 2, v.end);
                    if (lo >= 0xdc00 && lo < 0xe000) {
                        u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00);
                        p += 6;
                    }
                }
                if (u >= 0xd800 && u < 0xe000) u = 0xfffd; /* half a pair */
                if (u == 0) u = ' ';                       /* no NULs inside C strings */
                c = (unsigned long)u;
                break;
            }
            default: c = (unsigned char)*p; /* \" \\ \/ */
            }
        }
        if ((unsigned char)*p >= 0x80 || len > 1 || enc[0] == '?') {
            /* already in enc */
        } else if (c < 0x80) enc[0] = (char)c;
        else if (c < 0x800) { enc[0] = (char)(0xc0 | (c >> 6)); enc[1] = (char)(0x80 | (c & 0x3f)); len = 2; }
        else if (c < 0x10000) {
            enc[0] = (char)(0xe0 | (c >> 12)); enc[1] = (char)(0x80 | ((c >> 6) & 0x3f));
            enc[2] = (char)(0x80 | (c & 0x3f)); len = 3;
        } else {
            enc[0] = (char)(0xf0 | (c >> 18)); enc[1] = (char)(0x80 | ((c >> 12) & 0x3f));
            enc[2] = (char)(0x80 | ((c >> 6) & 0x3f)); enc[3] = (char)(0x80 | (c & 0x3f)); len = 4;
        }
        if (n && o + (size_t)len < n) {
            memcpy(out + o, enc, (size_t)len);
            o += (size_t)len;
            out[o] = 0;
        } else {
            n = 0; /* full: stop writing, but finish counting (never half a character) */
        }
        total += (size_t)len;
    }
    return total;
}

long json_int(json_t v, long dflt)
{
    const char *p = v.p;
    long r = 0;
    int neg = 0, digits = 0, t = json_type(v);
    if (t == '"') p++;
    else if (t != '0') return dflt;
    if (p < v.end && *p == '-') { neg = 1; p++; }
    for (; p < v.end && *p >= '0' && *p <= '9'; p++) {
        if (r > (LONG_MAX - 9) / 10) return dflt;
        r = r * 10 + (*p - '0');
        digits++;
    }
    if (!digits || (p < v.end && (*p == '.' || *p == 'e' || *p == 'E'))) return dflt; /* not a whole number */
    return neg ? -r : r;
}

int json_bool(json_t v)
{
    return json_type(v) == 't' && v.end - v.p >= 4 && !memcmp(v.p, "true", 4);
}

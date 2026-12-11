#include "util.h"
#include <ctype.h>

#include <stdlib.h>
#include <string.h>

/* ---------- base64, hex ---------- */

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int b64_encode(const void *p, size_t n, char *out, size_t outsz)
{
    const uint8_t *s = p;
    size_t i, o = 0, need = (n + 2) / 3 * 4 + 1;
    if (outsz < need) return -1;
    for (i = 0; i + 2 < n; i += 3) {
        uint32_t v = ((uint32_t)s[i] << 16) | ((uint32_t)s[i + 1] << 8) | s[i + 2];
        out[o++] = B64[v >> 18];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = B64[(v >> 6) & 63];
        out[o++] = B64[v & 63];
    }
    if (i < n) {
        uint32_t v = (uint32_t)s[i] << 16;
        if (i + 1 < n) v |= (uint32_t)s[i + 1] << 8;
        out[o++] = B64[v >> 18];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = i + 1 < n ? B64[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = 0;
    return (int)o;
}

void hex_encode(const void *p, size_t n, char *out)
{
    static const char H[] = "0123456789abcdef";
    const uint8_t *b = p;
    size_t i;
    for (i = 0; i < n; i++) {
        out[2 * i] = H[b[i] >> 4];
        out[2 * i + 1] = H[b[i] & 15];
    }
    out[2 * n] = 0;
}

/* ---------- profile text ---------- */

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

void strip_bbcode(char *s)
{
    static const char *const tags[] = {"b", "i", "u", "s", "h1", "h2", "h3", "strike", "spoiler", "noparse",
                                       "url", "img", "quote", "code", "list", "olist", "hr", "table", "tr",
                                       "th", "td", "previewyoutube", "*", NULL};
    char *o = s, *p = s;
    while (*p) {
        if (*p == '[') {
            const char *q = p + 1, *e;
            int closing = *q == '/', i;
            size_t n;
            if (closing) q++;
            for (e = q; *e && *e != ']' && *e != '=' && *e != '['; e++) {}
            n = (size_t)(e - q);
            for (i = 0; tags[i]; i++) {
                size_t k;
                if (strlen(tags[i]) != n) continue;
                for (k = 0; k < n && lower((unsigned char)q[k]) == tags[i][k]; k++) {}
                if (k == n) break;
            }
            if (tags[i] && *e == '=' && !closing) /* [url=...] [quote=...]: skip the value, up to 512 bytes */
                for (; *e && *e != ']' && *e != '[' && *e != '\n' && e - p < 512; e++) {}
            if (tags[i] && *e == ']') {
                if (tags[i][0] == '*') { *o++ = '-'; *o++ = ' '; } /* fits: "[*]" was three bytes */
                p = (char *)e + 1;
                continue;
            }
        }
        *o++ = *p++;
    }
    *o = 0;
}

/* Writes code point c as UTF-8 at o; the caller has made sure there is room. */
static char *put_utf8(char *o, unsigned long c)
{
    if (c < 0x80) *o++ = (char)c;
    else if (c < 0x800) { *o++ = (char)(0xc0 | (c >> 6)); *o++ = (char)(0x80 | (c & 0x3f)); }
    else if (c < 0x10000) {
        *o++ = (char)(0xe0 | (c >> 12)); *o++ = (char)(0x80 | ((c >> 6) & 0x3f)); *o++ = (char)(0x80 | (c & 0x3f));
    } else {
        *o++ = (char)(0xf0 | (c >> 18)); *o++ = (char)(0x80 | ((c >> 12) & 0x3f));
        *o++ = (char)(0x80 | ((c >> 6) & 0x3f)); *o++ = (char)(0x80 | (c & 0x3f));
    }
    return o;
}

void html_to_text(char *s)
{
    static const struct {
        const char *name, *text;
    } ent[] = {{"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "},
               {"ndash", "-"}, {"mdash", "-"}, {"hellip", "..."}, {"trade", "(TM)"}, {"reg", "(R)"},
               {"copy", "(C)"}, {NULL, NULL}};
    char *o = s, *p = s;
    /* pass 1: tags and entities; the text only ever gets shorter */
    while (*p) {
        if (*p == '<' && (isalpha((unsigned char)p[1]) || p[1] == '/' || p[1] == '!')) {
            char name[8];
            const char *q = p + 1;
            size_t n = 0;
            int closing = *q == '/';
            if (closing) q++;
            while (isalnum((unsigned char)*q) && n < sizeof name - 1) name[n++] = (char)lower((unsigned char)*q++);
            name[n] = 0;
            q = strchr(p, '>');
            if (!q) break; /* an unclosed tag: drop the rest */
            p = (char *)q + 1;
            if (!strcmp(name, "br") || !strcmp(name, "p") || !strcmp(name, "div") || !strcmp(name, "ul") ||
                (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]))
                *o++ = '\n';
            else if (!strcmp(name, "li") && !closing) { *o++ = '\n'; *o++ = '-'; *o++ = ' '; } /* "<li>" was 4 */
            continue;
        }
        if (*p == '&') {
            const char *semi = p + 1;
            while (*semi && *semi != ';' && semi - p < 10) semi++;
            if (*semi == ';') {
                size_t n = (size_t)(semi - p - 1);
                if (p[1] == '#') {
                    unsigned long c = 0;
                    const char *d = p + 2;
                    int hex = *d == 'x' || *d == 'X', ok = 1;
                    if (hex) d++;
                    if (d == semi) ok = 0;
                    for (; d < semi && ok; d++) {
                        int v = isdigit((unsigned char)*d) ? *d - '0'
                              : hex && isxdigit((unsigned char)*d) ? lower((unsigned char)*d) - 'a' + 10 : -1;
                        if (v < 0 || c > 0x10ffff) ok = 0;
                        else c = c * (hex ? 16 : 10) + (unsigned long)v;
                    }
                    if (ok) {
                        if (c == 0 || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) c = '?';
                        /* "&#N;" is at least as long as N's UTF-8 */
                        o = put_utf8(o, c);
                        p = (char *)semi + 1;
                        continue;
                    }
                } else {
                    int i;
                    for (i = 0; ent[i].name; i++)
                        if (strlen(ent[i].name) == n && !memcmp(p + 1, ent[i].name, n) && strlen(ent[i].text) <= n + 2) {
                            size_t k = strlen(ent[i].text);
                            memcpy(o, ent[i].text, k);
                            o += k;
                            break;
                        }
                    if (ent[i].name) {
                        p = (char *)semi + 1;
                        continue;
                    }
                }
            }
        }
        *o++ = *p++;
    }
    *o = 0;
    /* pass 2: tabs and CRs to spaces, spaces squeezed, no spaces at line ends or starts, at most one blank
     * line in a row, none at the start or end */
    o = p = s;
    {
        int newlines = 0, space = 0;
        for (; *p; p++) {
            char c = *p == '\t' || *p == '\r' ? ' ' : *p;
            if (c == ' ') { space = 1; continue; }
            if (c == '\n') { newlines++; space = 0; continue; }
            if (o > s) {
                if (newlines) { *o++ = '\n'; if (newlines > 1) *o++ = '\n'; }
                else if (space) *o++ = ' ';
            }
            newlines = space = 0;
            *o++ = c;
        }
        *o = 0;
    }
}

void unix_date(uint32_t t, int *year, int *month, int *day)
{
    /* days since 1970 to a civil date (H. Hinnant's algorithm), with no negative numbers on the way */
    uint32_t z = t / 86400 + 719468, era = z / 146097, doe = z - era * 146097;
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    uint32_t d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    *year = (int)(yoe + era * 400 + (m <= 2));
    *month = (int)m;
    *day = (int)d;
}

/* ---------- SHA-1 (FIPS 180) ---------- */

static uint32_t rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

static void sha1_block(uint32_t h[5], const uint8_t *p)
{
    uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (i = 0; i < 80; i++) {
        uint32_t f, k, t;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5a827999u; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1u; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu; }
        else { f = b ^ c ^ d; k = 0xca62c1d6u; }
        t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

void sha1(const void *p, size_t n, uint8_t out[20])
{
    uint32_t h[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u};
    const uint8_t *s = p;
    uint8_t last[128];
    size_t rest = n % 64, pad, i;
    for (i = 0; i + 64 <= n; i += 64) sha1_block(h, s + i);
    memset(last, 0, sizeof last);
    if (rest) memcpy(last, s + i, rest);
    last[rest] = 0x80;
    pad = rest < 56 ? 64 : 128;
    /* the length in bits, big-endian, in the last 8 bytes (n is far below 2^29 here) */
    last[pad - 5] = (uint8_t)(n >> 29);
    last[pad - 4] = (uint8_t)(n >> 21);
    last[pad - 3] = (uint8_t)(n >> 13);
    last[pad - 2] = (uint8_t)(n >> 5);
    last[pad - 1] = (uint8_t)(n << 3);
    sha1_block(h, last);
    if (pad == 128) sha1_block(h, last + 64);
    for (i = 0; i < 5; i++) {
        out[4 * i] = (uint8_t)(h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(h[i] >> 8);
        out[4 * i + 3] = (uint8_t)h[i];
    }
}

/* ---------- inflate (RFC 1951), small and slow-but-fine ---------- */

typedef struct {
    const uint8_t *p, *end;
    uint32_t bits;
    int nbits;
    int err;
    buf_t *out;
} inf_t;

typedef struct {
    uint16_t count[16];
    uint16_t sym[320];
} huff_t;

static int getbits(inf_t *s, int n)
{
    uint32_t v;
    while (s->nbits < n) {
        if (s->p >= s->end) { s->err = 1; return 0; }
        s->bits |= (uint32_t)*s->p++ << s->nbits;
        s->nbits += 8;
    }
    v = s->bits & ((1u << n) - 1);
    s->bits >>= n;
    s->nbits -= n;
    return (int)v;
}

static void build(huff_t *h, const uint8_t *lens, int n)
{
    uint16_t offs[16];
    int i;
    memset(h->count, 0, sizeof h->count);
    for (i = 0; i < n; i++) h->count[lens[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = offs[i] + h->count[i];
    for (i = 0; i < n; i++)
        if (lens[i]) h->sym[offs[lens[i]]++] = (uint16_t)i;
}

static int decode(inf_t *s, const huff_t *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len < 16; len++) {
        int count;
        code |= getbits(s, 1);
        count = h->count[len];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
        if (s->err) return -1;
    }
    s->err = 1;
    return -1;
}

static const uint16_t LBASE[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t LEXT[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t DBASE[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t DEXT[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static int codes(inf_t *s, const huff_t *lit, const huff_t *dist)
{
    for (;;) {
        int sym = decode(s, lit);
        if (s->err || sym < 0) return -1;
        if (sym < 256) {
            buf_u8(s->out, (uint8_t)sym);
            if (s->out->oom) return -1; /* out of memory, or past the caller's limit */
        } else if (sym == 256) {
            return 0;
        } else {
            int len, d;
            size_t i, from;
            sym -= 257;
            if (sym >= 29) return -1;
            len = LBASE[sym] + getbits(s, LEXT[sym]);
            d = decode(s, dist);
            if (d < 0 || d >= 30) return -1;
            d = DBASE[d] + getbits(s, DEXT[d]);
            if (s->err || (size_t)d > s->out->len) return -1;
            from = s->out->len - (size_t)d;
            for (i = 0; i < (size_t)len; i++) {
                buf_u8(s->out, s->out->data[from + i]);
                if (s->out->oom) return -1; /* it stopped growing: the next read would be past its end */
            }
        }
    }
}

static int inflate_raw(inf_t *s)
{
    static const uint8_t ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    huff_t lit, dist;
    int last;
    do {
        int type;
        last = getbits(s, 1);
        type = getbits(s, 2);
        if (s->err) return -1;
        if (type == 0) {
            uint16_t len;
            s->bits = 0;
            s->nbits = 0;
            if (s->end - s->p < 4) return -1;
            len = (uint16_t)(s->p[0] | s->p[1] << 8);
            s->p += 4;
            if (s->end - s->p < len) return -1;
            buf_put(s->out, s->p, len);
            if (s->out->oom) return -1;
            s->p += len;
        } else if (type == 1) {
            uint8_t l[320];
            int i;
            for (i = 0; i < 144; i++) l[i] = 8;
            for (; i < 256; i++) l[i] = 9;
            for (; i < 280; i++) l[i] = 7;
            for (; i < 288; i++) l[i] = 8;
            build(&lit, l, 288);
            for (i = 0; i < 30; i++) l[i] = 5;
            build(&dist, l, 30);
            if (codes(s, &lit, &dist)) return -1;
        } else if (type == 2) {
            uint8_t l[320];
            huff_t lens;
            int nlen = getbits(s, 5) + 257, ndist = getbits(s, 5) + 1, ncode = getbits(s, 4) + 4, i = 0;
            memset(l, 0, sizeof l);
            for (i = 0; i < ncode; i++) l[ORDER[i]] = (uint8_t)getbits(s, 3);
            build(&lens, l, 19);
            i = 0;
            while (i < nlen + ndist) {
                int sym = decode(s, &lens), rep = 0, val = 0;
                if (sym < 0 || s->err) return -1;
                if (sym < 16) { l[i++] = (uint8_t)sym; continue; }
                if (sym == 16) {
                    if (i == 0) return -1;
                    val = l[i - 1];
                    rep = 3 + getbits(s, 2);
                } else if (sym == 17) {
                    rep = 3 + getbits(s, 3);
                } else {
                    rep = 11 + getbits(s, 7);
                }
                if (i + rep > nlen + ndist) return -1;
                while (rep--) l[i++] = (uint8_t)val;
            }
            build(&lit, l, nlen);
            build(&dist, l + nlen, ndist);
            if (codes(s, &lit, &dist)) return -1;
        } else {
            return -1;
        }
    } while (!last);
    return s->out->oom ? -1 : 0;
}

int gunzip(const uint8_t *p, size_t n, buf_t *out)
{
    inf_t s;
    size_t i = 10;
    uint8_t flg;
    if (n < 18 || p[0] != 0x1f || p[1] != 0x8b || p[2] != 8) return -1;
    flg = p[3];
    if (flg & 4) { if (i + 2 > n) return -1; i += 2 + (p[i] | p[i + 1] << 8); }
    if (flg & 8) { while (i < n && p[i]) i++; i++; }
    if (flg & 16) { while (i < n && p[i]) i++; i++; }
    if (flg & 2) i += 2;
    if (i >= n) return -1;
    memset(&s, 0, sizeof s);
    s.p = p + i;
    s.end = p + n;
    s.out = out;
    return inflate_raw(&s);
}

/* ---------- text ---------- */

void utf8_to_latin1(const char *in, char *out, size_t outsz)
{
    const uint8_t *p = (const uint8_t *)in;
    size_t o = 0;
    if (!outsz) return;
    while (*p && o + 1 < outsz) {
        uint32_t c = *p;
        int extra = 0;
        if (c < 0x80) extra = 0;
        else if ((c & 0xe0) == 0xc0) { c &= 0x1f; extra = 1; }
        else if ((c & 0xf0) == 0xe0) { c &= 0x0f; extra = 2; }
        else if ((c & 0xf8) == 0xf0) { c &= 0x07; extra = 3; }
        else { p++; out[o++] = '?'; continue; }
        p++;
        while (extra-- > 0) {
            if ((*p & 0xc0) != 0x80) { c = '?'; break; }
            c = (c << 6) | (*p++ & 0x3f);
        }
        if (c == 0x2018 || c == 0x2019) c = '\'';
        else if (c == 0x201c || c == 0x201d) c = '"';
        else if (c == 0x2013 || c == 0x2014) c = '-';
        else if (c == 0x2026 && o + 3 < outsz) { out[o++] = '.'; out[o++] = '.'; c = '.'; }
        else if (c == 0x2122 && o + 2 < outsz) { out[o++] = 'T'; c = 'M'; } /* the store writes it everywhere */
        else if (c == 0x2022) c = 0xb7;                                  /* a bullet: Latin-1's middle dot */
        if (c < 0x20 || (c >= 0x7f && c < 0xa0)) c = ' '; /* control characters, and CSI (0x9b) */
        out[o++] = (char)(c < 0x100 ? c : '?');
    }
    out[o] = 0;
}

void latin1_to_utf8(const char *in, char *out, size_t outsz)
{
    const uint8_t *p = (const uint8_t *)in;
    size_t o = 0;
    if (!outsz) return;
    for (; *p; p++) {
        if (*p < 0x80) {
            if (o + 1 >= outsz) break;
            out[o++] = (char)*p;
        } else {
            if (o + 2 >= outsz) break;
            out[o++] = (char)(0xc0 | (*p >> 6));
            out[o++] = (char)(0x80 | (*p & 0x3f));
        }
    }
    out[o] = 0;
}

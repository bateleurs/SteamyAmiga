#include "avatar.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS 1024
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"

#define HOST "avatars.steamstatic.com"
#define IDLE_CLOSE_MS 60000
/* Steam's pictures are 32, 64 and 184 pixels square and a few KB. Anything much bigger is not one. */
#define MAX_JPEG_BYTES (256u * 1024u)
#define MAX_JPEG_SIDE 512

/* ---------- decode and scale ---------- */

int avatar_decode(const uint8_t *jpg, size_t n, int size, uint8_t *rgb)
{
    return jpeg_decode(jpg, n, size, size, rgb);
}

int jpeg_decode(const uint8_t *jpg, size_t n, int ow, int oh, uint8_t *rgb)
{
    int w, h, comp, x, y;
    uint8_t *img;
    /* look at the size before decoding: a huge picture would take all the memory */
    if (!jpg || n == 0 || n > MAX_JPEG_BYTES || !stbi_info_from_memory(jpg, (int)n, &w, &h, &comp)) return -1;
    if (w < 1 || h < 1 || w > MAX_JPEG_SIDE || h > MAX_JPEG_SIDE) return -1;
    img = stbi_load_from_memory(jpg, (int)n, &w, &h, &comp, 3);
    if (!img) return -1;
    if (ow < 1 || oh < 1) { stbi_image_free(img); return -1; }
    /* box filter: each output pixel is the average of the source pixels it covers */
    for (y = 0; y < oh; y++) {
        int y0 = y * h / oh, y1 = (y + 1) * h / oh;
        if (y1 <= y0) y1 = y0 + 1;
        for (x = 0; x < ow; x++) {
            int x0 = x * w / ow, x1 = (x + 1) * w / ow, sx, sy, c;
            uint32_t sum[3] = {0, 0, 0}, cnt = 0;
            if (x1 <= x0) x1 = x0 + 1;
            for (sy = y0; sy < y1 && sy < h; sy++)
                for (sx = x0; sx < x1 && sx < w; sx++) {
                    const uint8_t *p = img + (sy * w + sx) * 3;
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                    cnt++;
                }
            for (c = 0; c < 3; c++) rgb[(y * ow + x) * 3 + c] = (uint8_t)(cnt ? sum[c] / cnt : 0);
        }
    }
    stbi_image_free(img);
    return 0;
}

/* ---------- HTTP/1.1 with the connection kept open ---------- */

static int ci_ncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x) return x - y;
    }
    return 0;
}

void avatar_close(avatar_conn_t *ac)
{
    if (ac->c) tls_close(ac->c);
    ac->c = NULL;
}

/* Reads until the blank line after the headers; returns the header text in head, extra bytes in body. */
static int read_head(tls_conn *c, buf_t *head, buf_t *body)
{
    uint8_t t[512];
    uint32_t start = plat_ms();
    for (;;) {
        int n;
        size_t i;
        if ((int)(plat_ms() - start) > 30000) return -1;
        n = tls_read(c, t, sizeof t, 1000);
        if (n < 0) return -1;
        if (n == 0) continue;
        buf_put(head, t, (size_t)n);
        if (head->oom) return -1;
        for (i = 3; i < head->len; i++)
            if (!memcmp(head->data + i - 3, "\r\n\r\n", 4)) {
                buf_put(body, head->data + i + 1, head->len - i - 1);
                head->len = i + 1;
                buf_u8(head, 0);
                if (head->oom || body->oom) return -1;
                head->len--;
                return 0;
            }
        if (head->len > 16384) return -1;
    }
}

static long header_num(const char *head, const char *name)
{
    const char *p = head;
    size_t n = strlen(name);
    while ((p = strchr(p, '\n'))) {
        p++;
        if (!ci_ncmp(p, name, n) && p[n] == ':') return atol(p + n + 1);
    }
    return -1;
}

static int header_has(const char *head, const char *name, const char *value)
{
    const char *p = head;
    size_t n = strlen(name);
    while ((p = strchr(p, '\n'))) {
        p++;
        if (!ci_ncmp(p, name, n) && p[n] == ':') {
            const char *e = strchr(p, '\r');
            size_t vl = strlen(value);
            for (p += n + 1; e && p + vl <= e; p++)
                if (!ci_ncmp(p, value, vl)) return 1;
            return 0;
        }
    }
    return 0;
}

static int read_more(tls_conn *c, buf_t *b)
{
    uint8_t t[1024];
    uint32_t start = plat_ms();
    for (;;) {
        int n = tls_read(c, t, sizeof t, 1000);
        if (n < 0) return -1;
        if (n > 0) {
            buf_put(b, t, (size_t)n);
            return b->oom ? -1 : 0; /* too much: treat it as a broken connection */
        }
        if ((int)(plat_ms() - start) > 30000) return -1;
    }
}

/* One GET on the kept-open connection. Returns the HTTP status, -1 on a broken connection. */
static int get_once(avatar_conn_t *ac, const char *path, buf_t *out, int *keep)
{
    char req[256];
    buf_t head, body;
    long len;
    int st;

    snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: " HOST "\r\nUser-Agent: SteamyAmiga\r\n\r\n", path);
    if (tls_write(ac->c, req, strlen(req)) < 0) return -1;
    buf_init(&head);
    buf_init(&body);
    body.limit = MAX_JPEG_BYTES + 4096; /* the picture, plus chunk size lines */
    out->limit = MAX_JPEG_BYTES;
    if (read_head(ac->c, &head, &body) < 0) { buf_free(&head); buf_free(&body); return -1; }
    st = atoi(strchr((char *)head.data, ' ') ? strchr((char *)head.data, ' ') + 1 : "0");
    *keep = !header_has((char *)head.data, "Connection", "close");
    if (header_has((char *)head.data, "Transfer-Encoding", "chunked")) {
        /* chunks: hex size line, data, CRLF ... 0 */
        size_t pos = 0;
        for (;;) {
            char *crlf;
            long sz;
            while (!(body.len > pos && (crlf = memchr(body.data + pos, '\n', body.len - pos))))
                if (read_more(ac->c, &body) < 0) goto broken;
            sz = strtol((char *)body.data + pos, NULL, 16);
            if (sz < 0 || sz > (long)MAX_JPEG_BYTES) goto broken; /* never trust a size from the wire */
            pos = (size_t)(crlf - (char *)body.data) + 1;
            while (body.len < pos + (size_t)sz + 2)
                if (read_more(ac->c, &body) < 0) goto broken;
            if (sz == 0) break;
            buf_put(out, body.data + pos, (size_t)sz);
            if (out->oom) goto broken;
            pos += (size_t)sz + 2;
        }
    } else {
        len = header_num((char *)head.data, "Content-Length");
        if (len > (long)MAX_JPEG_BYTES) goto broken;
        if (len < 0) { /* until the server closes */
            while (read_more(ac->c, &body) == 0) {}
            if (body.oom) goto broken;
            *keep = 0;
        } else {
            while ((long)body.len < len)
                if (read_more(ac->c, &body) < 0) goto broken;
            body.len = (size_t)len;
        }
        buf_put(out, body.data, body.len);
        if (out->oom) goto broken;
    }
    buf_free(&head);
    buf_free(&body);
    return st;
broken:
    buf_free(&head);
    buf_free(&body);
    return -1;
}

static int http_get(avatar_conn_t *ac, const char *path, buf_t *out)
{
    int attempt;
    if (ac->c && (int)(plat_ms() - ac->last_used) > IDLE_CLOSE_MS) avatar_close(ac);
    for (attempt = 0; attempt < 2; attempt++) {
        int st, keep = 1;
        if (!ac->c && !(ac->c = tls_open(HOST, 443))) return -1;
        out->len = 0;
        st = get_once(ac, path, out, &keep);
        ac->last_used = plat_ms();
        if (st < 0 || !keep) avatar_close(ac); /* a stale kept-open connection: open a new one, once */
        if (st >= 0) return st;
    }
    return -1;
}

/* ---------- the cache ---------- */

static void cache_path(char *p, size_t n, const char *hash, int size)
{
    snprintf(p, n, "%s%s%s.jpg", plat_cache_dir(), hash, size > AVATAR_SMALL ? "_medium" : "");
}

int avatar_get(avatar_conn_t *ac, const char *hash, int size, uint8_t *rgb)
{
    char path[256], url[96];
    buf_t jpg;
    FILE *f;
    int st, r;

    if (!hash[0] || strspn(hash, "0") == strlen(hash)) hash = AVATAR_DEFAULT;
    cache_path(path, sizeof path, hash, size);
    buf_init(&jpg);
    jpg.limit = MAX_JPEG_BYTES;
    f = fopen(path, "rb");
    if (f) {
        uint8_t t[1024];
        size_t n;
        while ((n = fread(t, 1, sizeof t, f)) > 0) buf_put(&jpg, t, n);
        fclose(f);
        if (avatar_decode(jpg.data, jpg.len, size, rgb) == 0) {
            buf_free(&jpg);
            return 0;
        }
        jpg.len = 0;
        jpg.oom = 0;
    }
    snprintf(url, sizeof url, "/%s%s.jpg", hash, size > AVATAR_SMALL ? "_medium" : "");
    st = http_get(ac, url, &jpg);
    if (st != 200 || !jpg.len || jpg.oom) {
        buf_free(&jpg);
        return -1;
    }
    r = avatar_decode(jpg.data, jpg.len, size, rgb);
    if (r == 0 && (f = fopen(path, "wb"))) {
        fwrite(jpg.data, 1, jpg.len, f);
        fclose(f);
    }
    buf_free(&jpg);
    return r;
}

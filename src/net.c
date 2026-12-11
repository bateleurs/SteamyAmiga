#include "net.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Reads the HTTP response head (up to the blank line) into head; leftover body bytes go to rest. */
/* tls_read, but a 0 (timeout, or the Amiga GUI waking us) only ends it after timeout_ms in all. */
static int read_wait(tls_conn *c, void *p, size_t n, int timeout_ms)
{
    uint32_t start = plat_ms();
    for (;;) {
        int left = timeout_ms - (int)(plat_ms() - start), r;
        if (left <= 0) {
            plat_set_error("no reply in %d s", timeout_ms / 1000);
            return -1;
        }
        r = tls_read(c, p, n, left);
        if (r < 0) plat_set_error("the connection broke while reading");
        if (r != 0) return r;
    }
}

static int read_head(tls_conn *c, buf_t *head, buf_t *rest)
{
    uint8_t tmp[512];
    for (;;) {
        int n = read_wait(c, tmp, sizeof tmp, 30000);
        size_t i;
        if (n == 0) plat_set_error("the server closed the connection before replying");
        if (n <= 0) return -1;
        buf_put(head, tmp, (size_t)n);
        if (head->oom) {
            plat_set_error("out of memory");
            return -1;
        }
        for (i = 3; i < head->len; i++) {
            if (head->data[i - 3] == '\r' && head->data[i - 2] == '\n' && head->data[i - 1] == '\r' &&
                head->data[i] == '\n') {
                buf_put(rest, head->data + i + 1, head->len - i - 1);
                head->len = i + 1;
                buf_u8(head, 0);
                if (head->oom) return -1;
                head->len--;
                return 0;
            }
        }
        if (head->len > 16384) {
            plat_set_error("reply header too long");
            return -1;
        }
    }
}

static int status_of(const buf_t *head)
{
    const char *s = (const char *)head->data;
    const char *sp = s ? strchr(s, ' ') : NULL;
    return sp ? atoi(sp + 1) : -1;
}

int https_get(const char *host, const char *path, buf_t *out)
{
    tls_conn *c = tls_open(host, 443);
    char req[1024];
    buf_t head;
    uint8_t tmp[1024];
    int st, n;

    if (!c) return -1;
    /* HTTP/1.0 so the body is never chunked and ends when the server closes. */
    snprintf(req, sizeof req,
             "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: SteamyAmiga\r\nAccept: */*\r\nConnection: close\r\n\r\n", path,
             host);
    if (tls_write(c, req, strlen(req)) < 0) {
        plat_set_error("could not send the request");
        tls_close(c);
        return -1;
    }
    buf_init(&head);
    out->limit = HTTP_MAX_BODY;
    if (read_head(c, &head, out) < 0) { buf_free(&head); tls_close(c); return -1; }
    st = status_of(&head);
    buf_free(&head);
    while (!out->oom && (n = read_wait(c, tmp, sizeof tmp, 30000)) > 0) buf_put(out, tmp, (size_t)n);
    tls_close(c);
    out->limit = 0;
    buf_u8(out, 0); /* keep it usable as a string */
    if (out->oom) {
        plat_set_error("the reply was too big");
        return -1;
    }
    out->len--;
    return st;
}

/* The value of a header in the reply head, or NULL. */
static const char *header_value(const buf_t *head, const char *name)
{
    const char *p = (const char *)head->data;
    size_t n = strlen(name), i;
    while (p && (p = strchr(p, '\n'))) {
        p++;
        for (i = 0; i < n; i++) {
            int a = (unsigned char)p[i], b = (unsigned char)name[i];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
        }
        if (i == n && p[n] == ':') {
            p += n + 1;
            while (*p == ' ') p++;
            return p;
        }
    }
    return NULL;
}

int ws_connect(ws_t *ws, const char *host, int port, const char *path)
{
    static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    uint8_t keyraw[16], digest[20];
    char key[32], req[1024], both[80], want[32];
    const char *got;
    buf_t head;
    int st;

    memset(ws, 0, sizeof *ws);
    ws->in.limit = WS_MAX_MESSAGE + 65536;
    ws->msg.limit = WS_MAX_MESSAGE;
    ws->c = tls_open(host, port);
    if (!ws->c) return -1;
    plat_random(keyraw, sizeof keyraw);
    b64_encode(keyraw, sizeof keyraw, key, sizeof key);
    snprintf(req, sizeof req,
             "GET %s HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
             "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nUser-Agent: SteamyAmiga\r\n\r\n",
             path, host, port, key);
    if (tls_write(ws->c, req, strlen(req)) < 0) goto fail;
    buf_init(&head);
    if (read_head(ws->c, &head, &ws->in) < 0) { buf_free(&head); goto fail; }
    st = status_of(&head);
    /* the server proves it understood a WebSocket request: base64(SHA-1(our key + a fixed GUID)) */
    snprintf(both, sizeof both, "%s%s", key, GUID);
    sha1(both, strlen(both), digest);
    b64_encode(digest, sizeof digest, want, sizeof want);
    got = header_value(&head, "Sec-WebSocket-Accept");
    if (st != 101 || !got || strncmp(got, want, strlen(want)) || (got[strlen(want)] != '\r' && got[strlen(want)] != ' ')) {
        plat_set_error(st != 101 ? "the server answered %d, not a WebSocket" : "bad WebSocket handshake", st);
        buf_free(&head);
        goto fail;
    }
    buf_free(&head);
    return 0;
fail:
    tls_close(ws->c);
    ws->c = NULL;
    buf_free(&ws->in);
    return -1;
}

static int send_frame(ws_t *ws, int opcode, const void *p, size_t n)
{
    buf_t f;
    uint8_t mask[4];
    size_t i, start;
    int r;

    buf_init(&f);
    buf_u8(&f, (uint8_t)(0x80 | opcode));
    if (n < 126) {
        buf_u8(&f, (uint8_t)(0x80 | n));
    } else if (n < 65536) {
        buf_u8(&f, 0x80 | 126);
        buf_u8(&f, (uint8_t)(n >> 8));
        buf_u8(&f, (uint8_t)n);
    } else {
        buf_u8(&f, 0x80 | 127);
        buf_u32le(&f, 0); /* high 32 bits, big-endian: zero */
        buf_u8(&f, (uint8_t)(n >> 24));
        buf_u8(&f, (uint8_t)(n >> 16));
        buf_u8(&f, (uint8_t)(n >> 8));
        buf_u8(&f, (uint8_t)n);
    }
    plat_random(mask, 4);
    buf_put(&f, mask, 4);
    start = f.len;
    buf_put(&f, p, n);
    if (f.oom) { buf_free(&f); return -1; }
    for (i = 0; i < n; i++) f.data[start + i] ^= mask[i & 3];
    r = tls_write(ws->c, f.data, f.len);
    buf_free(&f);
    return r < 0 ? -1 : 0;
}

int ws_send(ws_t *ws, const void *p, size_t n) { return ws->c ? send_frame(ws, 2, p, n) : -1; }

/* Takes one frame out of ws->in if a whole one is there. 1 = took one, 0 = need more bytes, -1 = a frame
 * no honest server sends (too long). The length is checked before any sum: on a 32-bit machine a length
 * near 4 GB would wrap. */
static int take_frame(ws_t *ws, int *fin, int *opcode, buf_t *payload)
{
    const uint8_t *d = ws->in.data;
    size_t have = ws->in.len, hl = 2, n;
    int masked;
    if (have < 2) return 0;
    *fin = d[0] & 0x80;
    *opcode = d[0] & 0x0f;
    masked = d[1] & 0x80;
    n = d[1] & 0x7f;
    if (n == 126) {
        if (have < 4) return 0;
        n = ((size_t)d[2] << 8) | d[3];
        hl = 4;
    } else if (n == 127) {
        if (have < 10) return 0;
        if (d[2] | d[3] | d[4] | d[5]) return -1; /* 4 GB or more */
        n = ((size_t)d[6] << 24) | ((size_t)d[7] << 16) | ((size_t)d[8] << 8) | d[9];
        hl = 10;
    }
    if (masked) hl += 4;
    if (n > WS_MAX_MESSAGE) return -1;
    if (have < hl + n) return 0;
    buf_put(payload, d + hl, n);
    if (masked) {
        size_t i, s = payload->len - n;
        for (i = 0; i < n; i++) payload->data[s + i] ^= d[hl - 4 + (i & 3)];
    }
    memmove(ws->in.data, d + hl + n, have - hl - n);
    ws->in.len = have - hl - n;
    return 1;
}

int ws_recv(ws_t *ws, int timeout_ms)
{
    uint32_t start = plat_ms();
    if (!ws->partial) ws->msg.len = 0;
    if (!ws->c) return -1;
    for (;;) {
        int fin, op, n, left, took;
        buf_t pl;
        uint8_t tmp[4096];

        buf_init(&pl);
        pl.limit = WS_MAX_MESSAGE;
        while ((took = take_frame(ws, &fin, &op, &pl)) > 0) {
            if (op == 9) { /* ping */
                send_frame(ws, 10, pl.data, pl.len);
            } else if (op == 8) { /* close */
                buf_free(&pl);
                return -1;
            } else if (op == 0 || op == 1 || op == 2) {
                buf_put(&ws->msg, pl.data, pl.len);
                ws->partial = !fin;
                if (fin) { buf_free(&pl); return ws->msg.oom ? -1 : 1; }
            }
            pl.len = 0;
        }
        buf_free(&pl);
        if (took < 0 || ws->msg.oom) return -1;
        left = timeout_ms - (int)(plat_ms() - start);
        if (left < 0) left = 0;
        n = tls_read(ws->c, tmp, sizeof tmp, left);
        if (n < 0) return -1;
        if (n == 0) return 0; /* timeout, or woken early: the caller comes back */
        buf_put(&ws->in, tmp, (size_t)n);
        if (ws->in.oom) return -1; /* bytes would be lost: the stream is no use any more */
    }
}

void ws_close(ws_t *ws)
{
    if (ws->c) {
        send_frame(ws, 8, "\x03\xe8", 2);
        tls_close(ws->c);
    }
    buf_free(&ws->in);
    buf_free(&ws->msg);
    memset(ws, 0, sizeof *ws);
}

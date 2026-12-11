/* A fake platform for hostile_test: each "TLS connection" replays a canned server reply chosen by host name,
 * then closes. Nothing touches the network or the disk. */
#include "../src/platform.h"
#include "../src/pb.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct tls_conn {
    const uint8_t *p;
    size_t left;
};

buf_t fake_api, fake_cm, fake_avatar; /* filled in by the test */

int plat_init(void) { return 0; }
void plat_shutdown(void) {}
const char *plat_error(void) { return "fake"; }
void plat_set_error(const char *fmt, ...) { (void)fmt; }
void plat_random(void *p, size_t n) { memset(p, 7, n); }
uint32_t plat_ms(void)
{
    static uint32_t t;
    return t += 1;
}
const char *plat_data_dir(void) { return "/nonexistent-audit/"; }
const char *plat_cache_dir(void) { return "/nonexistent-audit/"; }
FILE *plat_fopen_private(const char *path) { (void)path; return NULL; }

tls_conn *tls_open(const char *host, int port)
{
    tls_conn *c = calloc(1, sizeof *c);
    buf_t *b = strstr(host, "api.") ? &fake_api : strstr(host, "avatars.") ? &fake_avatar : &fake_cm;
    (void)port;
    c->p = b->data;
    c->left = b->len;
    return c;
}
int tls_write(tls_conn *c, const void *p, size_t n) { (void)c; (void)p; return (int)n; }
int tls_pending(tls_conn *c) { return c->left > 0; }
int tls_read(tls_conn *c, void *p, size_t n, int timeout_ms)
{
    (void)timeout_ms;
    if (!c->left) return -1;
    if (n > c->left) n = c->left;
    memcpy(p, c->p, n);
    c->p += n;
    c->left -= n;
    return (int)n;
}
void tls_close(tls_conn *c) { free(c); }

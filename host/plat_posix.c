/* PC test build: POSIX sockets + OpenSSL. */
#include "../src/platform.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>

struct tls_conn {
    int fd;
    SSL *ssl;
};

static SSL_CTX *ctx;
static char err[256];

int plat_init(void)
{
    ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) return -1;
    SSL_CTX_set_default_verify_paths(ctx);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    return 0;
}

void plat_shutdown(void)
{
    if (ctx) SSL_CTX_free(ctx);
    ctx = NULL;
}

const char *plat_error(void) { return err; }

void plat_set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, sizeof err, fmt, ap);
    va_end(ap);
}

tls_conn *tls_open(const char *host, int port)
{
    struct addrinfo hints, *ai = NULL, *a;
    char ps[16];
    int fd = -1;
    tls_conn *c;

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &ai) != 0) {
        snprintf(err, sizeof err, "no such host %s", host);
        return NULL;
    }
    for (a = ai; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(ai);
    if (fd < 0) {
        snprintf(err, sizeof err, "connect: %s", strerror(errno));
        return NULL;
    }
    c = calloc(1, sizeof *c);
    if (!c) { close(fd); return NULL; }
    c->fd = fd;
    c->ssl = SSL_new(ctx);
    /* Check the certificate is for this host (SSL_set1_host is not in AmiSSL 6). If the check can't
     * be set up, don't connect: without it any valid certificate would do. */
    if (!c->ssl || !SSL_set_tlsext_host_name(c->ssl, host) ||
        !X509_VERIFY_PARAM_set1_host(SSL_get0_param(c->ssl), host, 0)) {
        snprintf(err, sizeof err, "TLS: could not set up the certificate check");
        tls_close(c);
        return NULL;
    }
    SSL_set_fd(c->ssl, fd);
    if (SSL_connect(c->ssl) != 1) {
        snprintf(err, sizeof err, "TLS: %s", ERR_error_string(ERR_get_error(), NULL));
        tls_close(c);
        return NULL;
    }
    return c;
}

int tls_write(tls_conn *c, const void *p, size_t n)
{
    size_t done = 0;
    while (done < n) {
        int r = SSL_write(c->ssl, (const char *)p + done, (int)(n - done));
        if (r <= 0) return -1;
        done += (size_t)r;
    }
    return (int)n;
}

int tls_pending(tls_conn *c)
{
    struct pollfd pf;
    if (SSL_pending(c->ssl)) return 1;
    pf.fd = c->fd;
    pf.events = POLLIN;
    return poll(&pf, 1, 0) > 0;
}

int tls_read(tls_conn *c, void *p, size_t n, int timeout_ms)
{
    int r;
    if (!SSL_pending(c->ssl)) {
        struct pollfd pf;
        pf.fd = c->fd;
        pf.events = POLLIN;
        r = poll(&pf, 1, timeout_ms);
        if (r == 0) return 0;
        if (r < 0) return -1;
    }
    r = SSL_read(c->ssl, p, (int)n);
    if (r > 0) return r;
    if (SSL_get_error(c->ssl, r) == SSL_ERROR_WANT_READ) return 0;
    return -1;
}

void tls_close(tls_conn *c)
{
    if (!c) return;
    if (c->ssl) {
        SSL_shutdown(c->ssl);
        SSL_free(c->ssl);
    }
    if (c->fd >= 0) close(c->fd);
    free(c);
}

void plat_random(void *p, size_t n) { RAND_bytes(p, (int)n); }

uint32_t plat_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

const char *plat_data_dir(void)
{
    static char d[512];
    if (!d[0]) {
        const char *h = getenv("HOME");
        snprintf(d, sizeof d, "%s/.steamyamiga/", h ? h : ".");
        mkdir(d, 0700);
        chmod(d, 0700);
    }
    return d;
}

FILE *plat_fopen_private(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    FILE *f;
    if (fd < 0) return NULL;
    fchmod(fd, 0600); /* also when the file was already there with wider rights */
    f = fdopen(fd, "w");
    if (!f) close(fd);
    return f;
}

const char *plat_cache_dir(void)
{
    static char d[600];
    if (!d[0]) {
        snprintf(d, sizeof d, "%scache/", plat_data_dir());
        mkdir(d, 0700);
    }
    return d;
}

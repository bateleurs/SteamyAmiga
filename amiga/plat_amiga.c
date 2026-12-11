/* AmigaOS 3.x: bsdsocket.library (Roadshow, AmiTCP, Miami, or an emulator's) and AmiSSL 5 for TLS. */
#include "../src/platform.h"
#include "plat_amiga.h"

#include <exec/types.h>
#include <devices/timer.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/timer.h>

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <proto/socket.h>

/* Same order as the AmiSSL SDK's examples. */
#include <proto/amissl.h>
#include <proto/amisslmaster.h>
#include <amissl/amissl.h>
#include <libraries/amisslmaster.h>
#include <libraries/amissl.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/rand.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Library *SocketBase;
struct Library *AmiSSLMasterBase, *AmiSSLBase, *AmiSSLExtBase;
struct Device *TimerBase;
static struct timerequest *treq;
static struct MsgPort *tport;
static int sock_errno;
static SSL_CTX *ctx;
static char err[160];
static ULONG wake_sigs;

struct tls_conn {
    long fd;
    SSL *ssl;
};

void plat_set_wake_signals(ULONG sigs) { wake_sigs = sigs; }

int plat_init(void)
{
    tport = CreateMsgPort();
    treq = tport ? (struct timerequest *)CreateIORequest(tport, sizeof(struct timerequest)) : NULL;
    if (!treq || OpenDevice((STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)treq, 0)) {
        strcpy(err, "no timer.device");
        return -1;
    }
    TimerBase = treq->tr_node.io_Device;

    SocketBase = OpenLibrary((STRPTR) "bsdsocket.library", 4);
    if (!SocketBase) {
        strcpy(err, "No TCP/IP stack (bsdsocket.library). Start Roadshow or AmiTCP first.");
        return -1;
    }
    SocketBaseTags(SBTM_SETVAL(SBTC_ERRNOPTR(sizeof sock_errno)), (ULONG)&sock_errno, TAG_DONE);

    /* AmiSSL's 68k build opens Workbench's double-precision maths libraries without checking, and
     * crashes when they are missing (they are in LIBS:, not in the Kickstart ROM). */
    {
        static const char *const maths[] = { "mathieeedoubbas.library", "mathieeedoubtrans.library" };
        int i;
        for (i = 0; i < 2; i++) {
            struct Library *m = OpenLibrary((STRPTR)maths[i], 37);
            if (!m) {
                sprintf(err, "AmiSSL needs %s from Workbench in LIBS:", maths[i]);
                return -1;
            }
            CloseLibrary(m);
        }
    }

    AmiSSLMasterBase = OpenLibrary((STRPTR) "amisslmaster.library", AMISSLMASTER_MIN_VERSION);
    if (!AmiSSLMasterBase) {
        strcpy(err, "AmiSSL 5 or newer is not installed (amisslmaster.library)");
        return -1;
    }
    if (OpenAmiSSLTags(AMISSL_CURRENT_VERSION, AmiSSL_UsesOpenSSLStructs, FALSE, AmiSSL_GetAmiSSLBase,
                       (ULONG)&AmiSSLBase, AmiSSL_GetAmiSSLExtBase, (ULONG)&AmiSSLExtBase, AmiSSL_SocketBase,
                       (ULONG)SocketBase, AmiSSL_ErrNoPtr, (ULONG)&sock_errno, TAG_DONE)) {
        strcpy(err, "AmiSSL would not open (version too old?)");
        return -1;
    }
    ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) {
        strcpy(err, "AmiSSL: no TLS context");
        return -1;
    }
    SSL_CTX_set_default_verify_paths(ctx);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    /* Prefer X25519 and AES-GCM/ChaCha: the cheapest handshake for a 68020. */
    SSL_CTX_set1_groups_list(ctx, "X25519:P-256");
    return 0;
}

void plat_shutdown(void)
{
    if (ctx) SSL_CTX_free(ctx);
    ctx = NULL;
    if (AmiSSLBase) CloseAmiSSL();
    AmiSSLBase = NULL;
    if (AmiSSLMasterBase) CloseLibrary(AmiSSLMasterBase);
    AmiSSLMasterBase = NULL;
    if (SocketBase) CloseLibrary(SocketBase);
    SocketBase = NULL;
    if (TimerBase) CloseDevice((struct IORequest *)treq);
    TimerBase = NULL;
    if (treq) DeleteIORequest((struct IORequest *)treq);
    if (tport) DeleteMsgPort(tport);
    treq = NULL;
    tport = NULL;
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
    struct hostent *he;
    struct sockaddr_in sa;
    tls_conn *c;
    long fd;
    int r;

    he = gethostbyname((STRPTR)host);
    if (!he) {
        snprintf(err, sizeof err, "no such host %s", host);
        return NULL;
    }
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        snprintf(err, sizeof err, "socket error %d", sock_errno);
        return NULL;
    }
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    memcpy(&sa.sin_addr, he->h_addr, sizeof sa.sin_addr);
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        snprintf(err, sizeof err, "connect error %d", sock_errno);
        CloseSocket(fd);
        return NULL;
    }
    c = calloc(1, sizeof *c);
    if (!c) { CloseSocket(fd); return NULL; }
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
    SSL_set_fd(c->ssl, (int)fd);
    r = SSL_connect(c->ssl); /* the slow part on a 68020: seconds */
    if (r != 1) {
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

/* Waits for the socket or for one of the GUI's signals. 1 = socket readable, 0 = timeout or signal, -1 = error.
 * A signal that is already set (the GUI has not got to it yet, e.g. during a blocking fetch) is left out:
 * WaitSelect would return at once every time and never look at the socket. */
static int wait_sock(tls_conn *c, int timeout_ms)
{
    fd_set rd;
    struct timeval tv;
    ULONG sigs = wake_sigs | SIGBREAKF_CTRL_C;
    long r;
    sigs &= ~SetSignal(0, 0);
    FD_ZERO(&rd);
    FD_SET(c->fd, &rd);
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    r = WaitSelect(c->fd + 1, &rd, NULL, NULL, &tv, &sigs);
    if (r < 0) return -1;
    if (sigs) SetSignal(sigs, sigs); /* leave them set for the GUI to see */
    return r > 0;
}

int tls_pending(tls_conn *c) { return SSL_pending(c->ssl) || wait_sock(c, 0) > 0; }

int tls_read(tls_conn *c, void *p, size_t n, int timeout_ms)
{
    int r;
    if (!SSL_pending(c->ssl)) {
        r = wait_sock(c, timeout_ms);
        if (r <= 0) return r;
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
    if (c->fd >= 0) CloseSocket(c->fd);
    free(c);
}

void plat_random(void *p, size_t n) { RAND_bytes(p, (int)n); }

uint32_t plat_ms(void)
{
    struct timeval tv;
    GetSysTime(&tv);
    return (uint32_t)tv.tv_secs * 1000u + (uint32_t)tv.tv_micro / 1000u;
}

const char *plat_data_dir(void)
{
    /* ENVARC: survives a reboot; make the drawer the first time. Without ENVARC: (a bare boot disk),
     * keep it next to the program. */
    static const char *dir;
    if (!dir) {
        BPTR l = Lock((STRPTR) "ENVARC:", SHARED_LOCK);
        dir = l ? "ENVARC:SteamyAmiga/" : "PROGDIR:Prefs/";
        if (l) UnLock(l);
        l = CreateDir((STRPTR)(l ? "ENVARC:SteamyAmiga" : "PROGDIR:Prefs"));
        if (l) UnLock(l);
    }
    return dir;
}

/* AmigaOS has no users to keep a file from: anyone at the machine can read ENVARC:. */
FILE *plat_fopen_private(const char *path) { return fopen(path, "w"); }

const char *plat_cache_dir(void)
{
    static int made;
    if (!made) {
        BPTR l = CreateDir((STRPTR) "PROGDIR:Cache");
        if (l) UnLock(l);
        made = 1;
    }
    return "PROGDIR:Cache/";
}

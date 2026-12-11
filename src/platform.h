/* What each machine provides: a TLS connection, randomness, time, a place to save files.
 * plat_posix.c (the PC test build, OpenSSL) and plat_amiga.c (bsdsocket.library + AmiSSL). */
#ifndef SA_PLATFORM_H
#define SA_PLATFORM_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct tls_conn tls_conn;

int plat_init(void);
void plat_shutdown(void);

/* Opens TCP + TLS (with certificate and host name checks). NULL on failure; plat_error() says why. */
tls_conn *tls_open(const char *host, int port);
/* Returns bytes written, or -1. Writes everything or fails. */
int tls_write(tls_conn *c, const void *p, size_t n);
/* Blocks until some data is there (or timeout_ms passes: returns 0). -1 on error or closed. */
int tls_read(tls_conn *c, void *p, size_t n, int timeout_ms);
/* 1 if data can be read now without blocking (including data buffered inside TLS). */
int tls_pending(tls_conn *c);
void tls_close(tls_conn *c);

const char *plat_error(void);
/* Sets what plat_error() says (printf-style). */
void plat_set_error(const char *fmt, ...);
void plat_random(void *p, size_t n);
uint32_t plat_ms(void); /* a millisecond clock, for heartbeats and timeouts */

/* Where the saved sign-in and settings live (e.g. "ENVARC:SteamyAmiga/" or "~/.steamyamiga/"). */
const char *plat_data_dir(void);
/* Opens a file for writing that only this user can read, where the system has such a thing
 * (for the saved sign-in token). */
FILE *plat_fopen_private(const char *path);
/* Where downloaded profile pictures are kept (not ENVARC:, which is copied to RAM at boot). */
const char *plat_cache_dir(void);

#endif

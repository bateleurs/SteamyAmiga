/* HTTPS GET and a WebSocket client, on top of platform.h's TLS connection. */
#ifndef SA_NET_H
#define SA_NET_H

#include "pb.h"
#include "platform.h"

/* The most a server may send in one piece. Steam's messages and its server list are far smaller; without
 * a limit a bad reply could use up all of an Amiga's memory. */
#define HTTP_MAX_BODY (256u * 1024u)
#define WS_MAX_MESSAGE (1024u * 1024u)

/* GET https://host/path; the body goes in out. Returns the HTTP status, or -1. */
int https_get(const char *host, const char *path, buf_t *out);

typedef struct {
    tls_conn *c;
    buf_t in;      /* raw bytes read but not yet framed */
    buf_t msg;     /* the message being put together from fragments */
    int partial;   /* msg holds fragments of an unfinished message */
} ws_t;

int ws_connect(ws_t *ws, const char *host, int port, const char *path);
int ws_send(ws_t *ws, const void *p, size_t n); /* one binary message */
/* Waits up to timeout_ms for one whole binary message: 1 = got one (in ws->msg), 0 = timeout, -1 = closed/error. */
int ws_recv(ws_t *ws, int timeout_ms);
void ws_close(ws_t *ws);

#endif

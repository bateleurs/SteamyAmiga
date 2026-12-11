/* Steam profile pictures: fetched from avatars.steamstatic.com over one kept-open HTTPS connection (a 68020
 * pays for the TLS handshake once, not per picture), cached on disk, decoded from JPEG to RGB. */
#ifndef SA_AVATAR_H
#define SA_AVATAR_H

#include <stdint.h>
#include "pb.h"
#include "platform.h"

#define AVATAR_SMALL 32  /* "<hash>.jpg" */
#define AVATAR_MEDIUM 64 /* "<hash>_medium.jpg" */
#define AVATAR_DEFAULT "fef49e7fa7e1997310d705b2a6158ff8dc1cdfeb" /* Steam's "no picture" picture */

typedef struct {
    tls_conn *c;
    uint32_t last_used;
} avatar_conn_t;

/* Gets the picture with this hash (hex; "" or all zeros = the default) at size x size, as RGB bytes
 * (size*size*3) into rgb. Uses the disk cache when it can. 0 = ok. */
int avatar_get(avatar_conn_t *ac, const char *hash, int size, uint8_t *rgb);
/* Closes the kept-open connection (also done by avatar_get after it has been idle a while). */
void avatar_close(avatar_conn_t *ac);

/* Decodes a JPEG (any size) and scales it to size x size RGB. 0 = ok. */
int avatar_decode(const uint8_t *jpg, size_t n, int size, uint8_t *rgb);
/* The same at w x h (for store pictures, which are not square). At most 256 KB and 512 pixels a side. */
int jpeg_decode(const uint8_t *jpg, size_t n, int w, int h, uint8_t *rgb);

#endif

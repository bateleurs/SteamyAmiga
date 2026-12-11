/* Profile pictures on a Workbench screen with few colours: asks the screen for a small palette (sharing pens
 * that are already there when none are free), then dithers each picture to the pens it got. */
#ifndef SA_PICS_H
#define SA_PICS_H

#include <exec/types.h>
#include <intuition/screens.h>
#include <graphics/rastport.h>
#include <stdint.h>

int pics_init(struct Screen *scr);
void pics_free(void);
/* RGB (sw x sh) to pen numbers (dw x dh), scaled with a box filter and Floyd-Steinberg dithered. */
void pics_dither(const uint8_t *rgb, int sw, int sh, int dw, int dh, uint8_t *pens);
void pics_draw(struct RastPort *rp, int x, int y, int w, int h, const uint8_t *pens);

#endif

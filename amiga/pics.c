#include "pics.h"

#include <exec/types.h>
#include <graphics/gfxbase.h>
#include <graphics/view.h>
#include <proto/graphics.h>

#include <stdlib.h>
#include <string.h>

extern struct GfxBase *GfxBase;

/* The colours we ask for: greys, then the colours faces and game art need most. */
static const uint8_t WANT[][3] = {
    {0, 0, 0},       {255, 255, 255}, {85, 85, 85},   {170, 170, 170}, {200, 40, 40},  {40, 160, 60},
    {50, 80, 200},   {230, 200, 60},  {220, 160, 120}, {120, 70, 40},  {60, 170, 200}, {160, 60, 160},
    {120, 20, 20},   {20, 80, 30},    {20, 30, 100},  {240, 130, 40},
};
#define NWANT (int)(sizeof WANT / sizeof WANT[0])

static struct ColorMap *cmap;
static LONG pens[NWANT];
static int npens;
static uint8_t pen_rgb[NWANT][3];
static uint8_t pen_num[NWANT];

static ULONG c32(uint8_t v) { return (ULONG)v * 0x01010101UL; }

int pics_init(struct Screen *scr)
{
    int i, j;
    cmap = scr->ViewPort.ColorMap;
    npens = 0;
    for (i = 0; i < NWANT; i++) {
        LONG p = ObtainBestPen(cmap, c32(WANT[i][0]), c32(WANT[i][1]), c32(WANT[i][2]), OBP_Precision,
                               PRECISION_IMAGE, OBP_FailIfBad, FALSE, TAG_DONE);
        ULONG rgb[3];
        pens[i] = p; /* -1 = not given: pics_free must not release it */
        if (p < 0) continue;
        /* the same pen for two wishes: keep it once (but release both later) */
        for (j = 0; j < npens; j++)
            if (pen_num[j] == (uint8_t)p) break;
        if (j < npens) continue;
        GetRGB32(cmap, (ULONG)p, 1, rgb);
        pen_num[npens] = (uint8_t)p;
        pen_rgb[npens][0] = (uint8_t)(rgb[0] >> 24);
        pen_rgb[npens][1] = (uint8_t)(rgb[1] >> 24);
        pen_rgb[npens][2] = (uint8_t)(rgb[2] >> 24);
        npens++;
    }
    return npens > 0 ? 0 : -1;
}

void pics_free(void)
{
    int i;
    if (!cmap) return;
    for (i = 0; i < NWANT; i++)
        if (pens[i] >= 0) ReleasePen(cmap, (ULONG)pens[i]);
    cmap = NULL;
    npens = 0;
}

static int nearest(int r, int g, int b)
{
    int i, best = 0;
    long bd = 0x7fffffff;
    for (i = 0; i < npens; i++) {
        /* weighted: the eye cares most about green, least about blue */
        long dr = r - pen_rgb[i][0], dg = g - pen_rgb[i][1], db = b - pen_rgb[i][2];
        long d = 3 * dr * dr + 4 * dg * dg + 2 * db * db;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

void pics_dither(const uint8_t *rgb, int sw, int sh, int dw, int dh, uint8_t *out)
{
    /* error rows for Floyd-Steinberg: this row and the next, with a pixel of margin each side */
    int16_t *err = calloc((size_t)(dw + 2) * 2 * 3, sizeof(int16_t));
    int x, y, c;
    if (!err || !npens) {
        memset(out, 0, (size_t)(dw * dh));
        free(err);
        return;
    }
    for (y = 0; y < dh; y++) {
        int16_t *cur = err + ((y & 1) ? (dw + 2) * 3 : 0), *nxt = err + ((y & 1) ? 0 : (dw + 2) * 3);
        int y0 = y * sh / dh, y1 = (y + 1) * sh / dh;
        if (y1 <= y0) y1 = y0 + 1;
        memset(nxt, 0, sizeof(int16_t) * (size_t)(dw + 2) * 3);
        for (x = 0; x < dw; x++) {
            int x0 = x * sw / dw, x1 = (x + 1) * sw / dw, sx, sy, k;
            long sum[3] = {0, 0, 0}, cnt = 0;
            int v[3];
            if (x1 <= x0) x1 = x0 + 1;
            for (sy = y0; sy < y1; sy++)
                for (sx = x0; sx < x1; sx++)
                    for (c = 0; c < 3; c++) sum[c] += rgb[(sy * sw + sx) * 3 + c];
            cnt = (long)(y1 - y0) * (x1 - x0);
            for (c = 0; c < 3; c++) {
                v[c] = (int)(sum[c] / cnt) + cur[(x + 1) * 3 + c] / 16;
                if (v[c] < 0) v[c] = 0;
                if (v[c] > 255) v[c] = 255;
            }
            k = nearest(v[0], v[1], v[2]);
            out[y * dw + x] = pen_num[k];
            for (c = 0; c < 3; c++) {
                int e = v[c] - pen_rgb[k][c];
                cur[(x + 2) * 3 + c] += (int16_t)(e * 7);
                nxt[(x) * 3 + c] += (int16_t)(e * 3);
                nxt[(x + 1) * 3 + c] += (int16_t)(e * 5);
                nxt[(x + 2) * 3 + c] += (int16_t)(e * 1);
            }
        }
    }
    free(err);
}

void pics_draw(struct RastPort *rp, int x, int y, int w, int h, const uint8_t *p)
{
    if (GfxBase->LibNode.lib_Version >= 40) {
        WriteChunkyPixels(rp, (ULONG)x, (ULONG)y, (ULONG)(x + w - 1), (ULONG)(y + h - 1), (UBYTE *)p, w);
    } else { /* Kickstart 3.0: one pixel at a time */
        int i, j;
        for (j = 0; j < h; j++)
            for (i = 0; i < w; i++) {
                SetAPen(rp, p[j * w + i]);
                WritePixel(rp, x + i, y + j);
            }
    }
}

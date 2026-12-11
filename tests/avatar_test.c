/* Fetches Steam's default picture twice per size over one kept-open connection (the second from the cache),
 * and checks the decoded pixels look like it (a dark grey square). Needs the network. */
#include "../src/avatar.h"

#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    static uint8_t rgb[AVATAR_MEDIUM * AVATAR_MEDIUM * 3];
    avatar_conn_t ac = {0};
    int sizes[2] = {AVATAR_SMALL, AVATAR_MEDIUM}, i, k, fails = 0;
    if (plat_init() < 0) return 1;
    for (i = 0; i < 2; i++)
        for (k = 0; k < 2; k++) {
            int sz = sizes[i], n = sz * sz, p;
            uint32_t t0 = plat_ms(), sum[3] = {0, 0, 0};
            int r = avatar_get(&ac, "", sz, rgb);
            for (p = 0; p < n; p++) {
                sum[0] += rgb[p * 3];
                sum[1] += rgb[p * 3 + 1];
                sum[2] += rgb[p * 3 + 2];
            }
            printf("%s %dx%d %s: average %u %u %u, %u ms\n", r == 0 ? "ok  " : "FAIL", sz, sz,
                   k ? "(cache)" : "(network)", sum[0] / n, sum[1] / n, sum[2] / n, plat_ms() - t0);
            fails += r != 0 || sum[0] / n < 20 || sum[0] / n > 80;
        }
    avatar_close(&ac);
    plat_shutdown();
    return fails != 0;
}

/* Just enough of platform.h for the core tests. */
#include "../src/platform.h"

#include <stdio.h>
#include <stdlib.h>

void plat_random(void *p, size_t n)
{
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(p, 1, n, f) != n) abort();
    fclose(f);
}

void plat_set_error(const char *fmt, ...) { (void)fmt; }

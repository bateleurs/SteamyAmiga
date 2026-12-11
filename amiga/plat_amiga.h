#ifndef SA_PLAT_AMIGA_H
#define SA_PLAT_AMIGA_H

#include <exec/types.h>

/* Signals (e.g. the window's IDCMP port) that end a network wait early, so the GUI stays responsive. */
void plat_set_wake_signals(ULONG sigs);

#endif

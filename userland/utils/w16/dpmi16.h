// dpmi16.h -- INT 31h's descriptor and memory services (dpmi16.c), shared by a Win386 program's
// DPMI (kernel16.c) and the DOS host's (dosdpmi16.c), which answers the rest of DPMI 0.9 itself.
#ifndef W16_DPMI16_H
#define W16_DPMI16_H

#include <stdio.h>

struct cpu16;

// INT 31h with AX the function: CF and AX as DPMI returns them. 0, or -1 after a fault.
int w16_dpmi(struct cpu16 *c);

extern FILE *g_w16_trace;     // --trace FILE: each call logged (w16.c)

#endif

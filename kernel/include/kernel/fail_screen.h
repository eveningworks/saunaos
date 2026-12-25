#ifndef KERNEL_FAIL_SCREEN_H
#define KERNEL_FAIL_SCREEN_H

#include <stdint.h>

// THE FULL SCREEN A FAILURE GETS: a coloured band with a title, lines of
// text below it, a countdown on the last one. Drawn straight onto the
// framebuffer -- no console, gfx.c, allocator or lock, since any of them
// may be what broke -- so it works from the kernel's first C
// (early_fault.c) to a panic in an NMI (panic.c).

#define FAIL_BAND_RED  0xA3262Eu   // a crash, and only that
#define FAIL_TEXT      0xFFFFFFu
#define FAIL_DIM       0xB4BCCCu

// Clears the screen and draws the band. 0 when there is no framebuffer to
// draw on; every call below then does nothing.
int fail_screen_open(const char *title, uint32_t band);

// One paragraph, wrapped at spaces.
void fail_screen_line(uint32_t colour, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void fail_screen_gap(void);

// "in FUNCTION", and up to `max` callers found on the stack from `sp`. `pc`
// is INSIDE the instruction, so a return address less one.
void fail_screen_where(uint64_t pc, uint64_t sp, int max);
// The registers of an isr.asm frame.
void fail_screen_regs(const uint64_t *regs);

// The countdown line starts here, and what is drawn so far is shown. `hint`
// follows "Restarting in N s."; a string that outlives the screen.
void fail_screen_done(const char *hint);
// Redraws it: seconds left, 0 = halted here, < 0 = restarting now. 0 when
// there is no finished screen, and the caller says it some other way.
int fail_screen_countdown(int secs_left);

#endif

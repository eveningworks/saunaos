// The virtual terminals' terminal half: VT2-4 as ttys, and the switch.
//
// A key asks (vt_request_switch(), from the keyboard IRQ); the `vt`
// kernel thread answers, because a switch redraws a whole screen and the
// first one to a VT allocates its terminal, grid and scrollback -- none
// of which an interrupt may do. Linux defers its switch to a workqueue
// (console_callback) for the same reason. The thread runs with
// interrupts off like every kernel thread, so a key's echo cannot land
// in the middle of a redraw.
#include "vt.h"
#include "tty.h"
#include "vga.h"
#include "keyboard.h"   // keyboard_compositor_owns()
#include "win_role.h"   // win_server_desktop_shown()
#include "screen.h"      // screen_return()
#include "win_surface.h" // the compositor's scanouts, hidden behind a text VT
#include "win_input.h"   // ...and its pointer
#include "display.h"     // display_power_set()
#include "splash.h"     // a text VT ends the boot splash, as Esc does
#include "kthread.h"
#include "scheduler.h"
#include "irqflags.h"
#include "kfmt.h"
#include "klog.h"
#include "signal.h"     // SIGWINCH to init
#include "syscalls.h"   // tty_fd_ops, console_fd_ops -- /dev/ttyN
#include "errno.h"
#include <stddef.h>

// [n] is VT n's terminal; [1] stays NULL, VT1 being tty0 (tty_console()).
static struct tty *g_vt[VGA_VC_COUNT + 1];

static void vt_output(struct tty *t, const char *buf, unsigned len) {
    vga_vc_write((int)(uintptr_t)tty_driver_data(t), buf, len);
}

// DERIVED, as tty0's is (tty.c's console_winsize()): the font is a
// setting, so the grid changes under a running program.
static void vt_winsize(struct tty *t, uint16_t *rows, uint16_t *cols) {
    (void)t;
    vga_vc_size(rows, cols);
}

// One driver per VT so the NAME says which: /bin/tty prints it. Filled
// by vt_start(), one per VGA_VC_COUNT.
static char g_vt_name[VGA_VC_COUNT + 1][8];
static struct tty_driver g_vt_drv[VGA_VC_COUNT + 1];

// --- what the keyboard asked for -------------------------------------

static volatile int g_want;     // a VT to switch to, 0 = none
static volatile int g_scroll;   // lines of history, negative = back
static volatile int g_light;    // the screen is wanted on
static volatile int g_console;  // the desktop is gone: its mode back, then the console
static int g_kick;              // the thread's wait channel

void vt_request_switch(int n) {
    if (n < 1 || n > VGA_VC_COUNT) return;
    g_want = n;
    scheduler_wake(&g_kick, 0);
}

void vt_request_scroll(int lines) {
    g_scroll += lines;
    scheduler_wake(&g_kick, 0);
}

void vt_request_screen_on(void) {
    g_light = 1;
    scheduler_wake(&g_kick, 0);
}

void vt_request_console(void) {
    g_console = 1;
    scheduler_wake(&g_kick, 0);
}

struct tty *vt_input_tty(void) {
    int n = vga_vc_shown();
    return n > 1 && g_vt[n] ? g_vt[n] : tty_console();
}

int vt_text_shown(void) {
    return vga_vc_shown() != 1 || !keyboard_compositor_owns();
}

// --- the switch ------------------------------------------------------

// VT1 IS THE DESKTOP'S while a compositor runs -- and, with none, the
// console's. Leaving it hides the compositor whether or not one is up, so
// a desktop that starts behind a text VT stays there until Ctrl+Alt+F1:
// the scanouts go to a scratch page (win_surface.h), the pointer and key
// presses stop reaching it, the cursor plane goes off, and it is told
// (WIN_EV_VT). Coming back reverses each, scanouts first, so the display
// returns to its last frame before it is asked for a new one. Linux's
// DRM-master drop and VT_PROCESS release/acquire, done by the kernel
// alone: a hung desktop cannot refuse the switch.
static void desktop_shown(int on) {
    if (!on) {
        screen_return();   // a game's mode is the desktop's to have, not a console's
        keyboard_desktop_hidden(1);
        win_input_set_hidden(1);
        win_surface_set_hidden(1);
        win_server_desktop_shown(0);
    } else {
        win_surface_set_hidden(0);
        win_input_set_hidden(0);
        keyboard_desktop_hidden(0);
        win_server_desktop_shown(1);
    }
}

static void vt_switch(int n) {
    int from = vga_vc_shown();
    if (n == from) return;
    // A held frame (the desktop restarting, vga.h) gives way: a text VT is
    // exactly what to want when the desktop will not come back.
    if (n > 1 && vga_held()) vga_hold_end(0);
    if (n > 1) splash_end(1);
    struct tty *t = n > 1 ? g_vt[n] : NULL;
    int made = 0;
    if (n > 1 && !t) {
        t = tty_create(&g_vt_drv[n], (void *)(uintptr_t)n);
        if (!t) {
            klog_printf("vt: no memory for tty%d\n", n);
            return;
        }
        made = 1;
    }
    if (!vga_vc_prepare(n)) {
        klog_printf("vt: no memory for tty%d's screen\n", n);
        if (made) tty_destroy(t);
        return;
    }
    if (from == 1) desktop_shown(0);
    vga_vc_show(n);
    // A VT EXISTS ONCE IT HAS BEEN SHOWN -- for its keys and for /dev/ttyN,
    // which is how init learns a shell is wanted there.
    if (n > 1) g_vt[n] = t;
    if (n == 1) desktop_shown(1);
    klog_printf("vt: tty%d shown\n", n);
    // NOBODY ON IT: init starts a shell there (vt_open_desc() says where).
    // Linux's keyboard request reaches init as the same signal.
    if (n > 1 && !tty_session(g_vt[n]) && !tty_owner(g_vt[n])) {
        int init = scheduler_init_pid();
        if (init > 0) signal_send(init, SIGWINCH);
    }
}

int vt_open_desc(int n) {
    if (n < 1 || n > VGA_VC_COUNT) return -ENXIO;
    if (scheduler_current_tgid() != scheduler_init_pid()) return -EPERM;
    if (n == 1) return fd_desc_alloc(&console_fd_ops, -1);
    struct tty *t = g_vt[n];
    if (!t) return -ENXIO;
    // A NEW SESSION'S TERMINAL, when nobody holds it: what the last one
    // left is hung up -- its descriptors now fail, so a leftover job cannot
    // write onto the next shell's screen -- and the screen starts clean,
    // colours, region and modes included. getty's vhangup().
    if (!tty_session(t) && !tty_owner(t)) {
        tty_hangup(t);
        vga_vc_clear(n);
    }
    int di = fd_desc_alloc(&tty_fd_ops, tty_index(t));
    return di >= 0 ? di : -ENFILE;
}

static void vt_thread(void *arg) {
    (void)arg;
    for (;;) {
        // Armed before the test, interrupts off throughout (a kernel
        // thread's), so a request between the two still wakes it.
        scheduler_wait_arm(&g_kick);
        uint64_t f = irq_save();
        int n = g_want, lines = g_scroll, light = g_light, console = g_console;
        g_want = 0;
        g_scroll = 0;
        g_light = 0;
        g_console = 0;
        irq_restore(f);
        if (!n && !lines && !light && !console) {
            scheduler_block_kernel(&g_kick, SCHED_WAIT_EVENT);
            continue;
        }
        scheduler_wait_disarm();
        if (console) win_server_console_back();
        if (light) display_power_set(1);
        if (n) vt_switch(n);
        if (lines < 0) vga_scroll_back(-lines);
        else if (lines > 0) vga_scroll_forward(lines);
    }
}

void vt_start(void) {
    for (int n = 2; n <= VGA_VC_COUNT; n++) {
        k_snprintf(g_vt_name[n], sizeof g_vt_name[n], "vt%d", n);
        g_vt_drv[n] = (struct tty_driver){ .name = g_vt_name[n], .output = vt_output,
                                            .winsize = vt_winsize };
    }
    if (kthread_start("vt", vt_thread, 0) <= 0)
        klog_printf(KLOG_WARN "vt: no thread -- Ctrl+Alt+F1..F4 will do nothing\n");
}

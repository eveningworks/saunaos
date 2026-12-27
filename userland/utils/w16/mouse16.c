// mouse16.c -- the mouse driver a DOS program finds (dos16.h): MS MOUSE.COM's
// INT 33h and the PS/2 BIOS's INT 15h C2h, in the host as DOSBox's is.
//
// Positions are the driver's VIRTUAL screen's, as MOUSE.COM reports them: 640
// across in every mode (a 320-pixel mode's x is doubled, a text cell 8 wide,
// 16 in 40 columns), as many down as the mode has lines (a text row is 8).
// The window gives the pointer as a place in its picture -- the desktop's
// pointer IS the mouse there -- or as motion while it holds a pointer lock;
// mickeys are made from either, so a program counting mickeys (0Bh, a
// handler's SI/DI, the PS/2 packets) sees motion both ways.
//
// A program's handlers run from IRQ 12's guest stub (bios16_init()): the stub
// asks mouse16_bop() whether to call INT 33h's handler and with what, then
// the PS/2 BIOS's. THE PS/2 MOUSE ITSELF SITS ON THE 8042's AUXILIARY PORT
// (pc16.c): its packets and replies go through port 60h with IRQ 12, and the
// BIOS's INT 15h C2h drives that same mouse, its IRQ 12 gathering the packet
// from port 60h as SeaBIOS's does -- so a program that hooks IRQ 12 and reads
// the 8042 itself (Windows 3.1's MOUSE.DRV) gets the same bytes.
//
// THE CURSOR IS NEVER WRITTEN INTO VIDEO MEMORY: the driver keeps its state
// and mouse16_snapshot() draws it into the picture the window shows, so a
// program reading the screen back never finds it there.
//
// UNDER WINDOWS 3.x'S ENHANCED MODE EACH VIRTUAL MACHINE HAS A MOUSE OF ITS OWN, as MOUSE.COM's do:
// the driver's state lies in DOS's memory (DOS16_MOUSE_OFF), INT 2Fh 1605h asks WIN386 to keep a copy
// of it per machine, and every call works on the running one's (vm_in(), vm_out()). What the window
// sends belongs to no machine yet: it waits for the one WIN386 gives IRQ 12 to (pend_take()), and a DOS
// box in a window hears from WIN386 itself, through the callout 1607h hands out (DOS16_MOUSE_CALLOUT).
//
// DOUBLE SPEED (13h) DOUBLES ONLY RELATIVE MOTION: with the pointer locked
// (mouse16_move) the cursor moves twice as far above the threshold, as
// MOUSE.COM's does; the desktop's pointer is already accelerated, and over
// the picture it must stay where the DOS cursor is. Mickeys are never doubled.
#include "dos16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BDA(o) (DOS16_BDA_SEG * 16u + (o))

// What happened since a handler last ran: 0Ch's condition bits.
enum { EV_MOVE = 1, EV_LDOWN = 2, EV_LUP = 4, EV_RDOWN = 8, EV_RUP = 16, EV_MDOWN = 32, EV_MUP = 64, EV_WHEEL = 128 };

// MOUSE.COM's arrow: the screen mask, then the cursor mask, hot spot at its tip.
static const uint16_t g_arrow[32] = {
    0x3FFF, 0x1FFF, 0x0FFF, 0x07FF, 0x03FF, 0x01FF, 0x00FF, 0x007F,
    0x003F, 0x001F, 0x01FF, 0x10FF, 0x30FF, 0xF87F, 0xF87F, 0xFC7F,
    0x0000, 0x4000, 0x6000, 0x7000, 0x7800, 0x7C00, 0x7E00, 0x7F00,
    0x7F80, 0x7C00, 0x6C00, 0x4600, 0x0600, 0x0300, 0x0300, 0x0000,
};

static uint16_t rd16(struct dos16 *d, uint32_t a) { return dos16_rd16(d, a); }
static void wr16(struct dos16 *d, uint32_t a, uint16_t v) { dos16_wr16(d, a, v); }
static uint32_t at(uint16_t seg, uint16_t off) { return (uint32_t)seg * 16u + off; }

// The state one program has, INT 33h's and the PS/2 BIOS's: what a virtual machine has of its own.
#define VM_STATE offsetof(struct dos16_mouse, ps2_on)
// ...and INT 33h's part of it, which 15h-17h save and restore.
#define I33_STATE offsetof(struct dos16_mouse, ps2_off)
_Static_assert(VM_STATE <= DOS16_DATA_END - DOS16_MOUSE_OFF, "a virtual machine's mouse fits in DOS's data");

static int vm_in(struct dos16 *d) {
    if (!d->mouse.win) return 0;
    const uint8_t *p = dos16_lin(d, at(DOS16_DATA_SEG, DOS16_MOUSE_OFF), VM_STATE);
    if (!p) return -1;                                // its page to map first: nothing done yet
    memcpy(&d->mouse, p, VM_STATE);
    return 0;
}

// The mouse's motion not yet reported, dropped (a reset, an enable, the program's end).
static void ps2_forget(struct dos16_mouse *m) {
    m->ps2_ax = m->ps2_ay = 0;
    m->ps2_dirty = 0;
}

// The PS/2 mouse is Windows' once it is on under WIN386, until Windows ends: a DOS box's program turning
// it off, or only ending, would take Windows' own arrow with it.
static int ps2_kept(const struct dos16_mouse *m) { return m->win && m->ps2_on; }

// The mode in the BIOS data area `bda` as the driver sees it.
static void vscreen_at(const struct dos16 *d, const uint8_t *bda, struct dos16_vscreen *v) {
    uint8_t mode = bda[0x49];
    // Under WIN386 the card may be another machine's: the running one's mode is the BIOS's to say, and a
    // VESA mode its own only when that is one set_mode() starts from (vbe16.c).
    int vbe = d->vbe.mode && (!d->mouse.win || mode == 0x13 || mode == 0x6A);
    v->text = d->mouse.win ? mode <= 3 || mode == 7 : !vga16_graphics(d);
    v->w = 640;
    if (v->text) {
        v->h = (int16_t)((bda[0x84] + 1) * 8);         // the BIOS's rows, 8 mouse lines each (80x50: 400)
        v->xshift = bda[0x4A] == 40 ? 4 : 3;
        v->yshift = 3;
        return;
    }
    v->yshift = 0;
    if (vbe || mode == 0x6A) {                   // an SVGA mode: its own pixels, as CuteMouse takes a VESA one
        v->xshift = 0;
        v->w = (int16_t)(vbe ? d->vbe.w : 800);
        v->h = (int16_t)(vbe ? d->vbe.h : 600);
        return;
    }
    unsigned ew, eh;
    if (d->video == DOS16_VIDEO_ET4000 && et4k16_mode_size(mode, &ew, &eh)) {   // the ET4000's own, the same way
        v->xshift = 0;
        v->w = (int16_t)ew;
        v->h = (int16_t)eh;
        return;
    }
    v->xshift = mode == 4 || mode == 5 || mode == 0x0D || mode == 0x13;
    v->h = mode == 0x0F || mode == 0x10 ? 350 : mode == 0x11 || mode == 0x12 ? 480 : 200;
}

// The running program's mode: under WIN386 each virtual machine's BDA is its own, read through the page
// tables -- the CPU thread's alone, so the window's thread takes the arena's (mouse16_snapshot()).
static void vscreen_of(struct dos16 *d, struct dos16_vscreen *v) {
    const uint8_t *bda = dos16_lin(d, BDA(0), 0x100);
    vscreen_at(d, bda ? bda : d->mem + BDA(0), v);
}

// The PS/2 mouse's idea of the pointer: the screen's middle, where Windows puts its arrow. Windows sets its
// mode a moment before WIN386 gives it the screen, so a machine without it is centred when it gets it.
static void ps2_centre(struct dos16 *d) {
    if (d->vga_away) {
        d->mouse.centre = 1;
        return;
    }
    struct dos16_vscreen v;
    vscreen_of(d, &v);
    d->mouse.ps2_px = (int16_t)(v.w / 2);
    d->mouse.ps2_py = (int16_t)(v.h / 2);
    d->mouse.centre = 0;
}

// The running virtual machine has the screen when its video memory is the card's: WIN386 gives the
// others memory of their own to draw in.
static void show_if_on_screen(struct dos16 *d) {
    uint32_t a = bios16_video_at(d);
    if (cpu16_peek_lin(&d->cpu, a, 1) != cpu16_phys_ptr(&d->cpu, a, 1)) return;
    vscreen_of(d, &d->mouse.shown_v);
    if (d->mouse.centre && !d->vga_away) {
        d->mouse.centre = 0;
        dos16_wr8(d, at(DOS16_DATA_SEG, DOS16_MOUSE_OFF) + offsetof(struct dos16_mouse, centre), 0);
        ps2_centre(d);
    }
    memcpy(d->mouse.shown, &d->mouse, VM_STATE);
}

static void vm_out(struct dos16 *d) {
    if (!d->mouse.win) return;
    uint8_t *p = dos16_lin(d, at(DOS16_DATA_SEG, DOS16_MOUSE_OFF), VM_STATE);
    if (p) memcpy(p, &d->mouse, VM_STATE);
    show_if_on_screen(d);
}

// WIN386 maps a virtual machine's video memory when it is first touched, so a program with its cursor
// shown touches it here, as MOUSE.COM does by drawing -- BEFORE its call does anything: the page fault
// runs the call again. (Not with Windows' arrow over its window: that touch would be a repaint.)
static int touch_screen(struct dos16 *d) {
    const struct dos16_mouse *m = &d->mouse;
    if (!m->win || m->show < 0 || m->win_arrow || cpu16_peek_lin(&d->cpu, bios16_video_at(d), 1)) return 0;
    return cpu16_linear_ptr(&d->cpu, bios16_video_at(d), 1) ? 0 : -1;
}

// Every virtual machine hears the timer: the one that has got the screen since the last mouse call takes
// the picture's cursor over, so another's is not left standing on it.
void mouse16_tick(struct dos16 *d) {
    if (d->mouse.win && !vm_in(d)) show_if_on_screen(d);
}

// A position as programs are given it: a cell's or a doubled pixel's first (DOSBox's granularity).
static int16_t gran_x(struct dos16 *d, int16_t x) {
    struct dos16_vscreen v;
    vscreen_of(d, &v);
    return (int16_t)(x & ~((1 << v.xshift) - 1));
}
static int16_t gran_y(struct dos16 *d, int16_t y) {
    struct dos16_vscreen v;
    vscreen_of(d, &v);
    return (int16_t)(y & ~((1 << v.yshift) - 1));
}

static int16_t clamp(int v, int lo, int hi) { return (int16_t)(v < lo ? lo : v > hi ? hi : v); }

// The ranges the whole screen, the mouse kept inside them.
static void full_ranges(struct dos16 *d) {
    struct dos16_mouse *m = &d->mouse;
    struct dos16_vscreen v;
    vscreen_of(d, &v);
    m->minx = 0;
    m->maxx = (int16_t)(v.w - 1);
    m->miny = 0;
    m->maxy = (int16_t)(v.h - 1);
    m->x = clamp(m->x, m->minx, m->maxx);
    m->y = clamp(m->y, m->miny, m->maxy);
}

// 00h and 21h: the driver as it starts, in the mode on screen, the buttons as they are held.
static void reset(struct dos16 *d) {
    struct dos16_mouse *m = &d->mouse;
    uint8_t held = m->buttons, arrow = m->win_arrow;
    memset(m, 0, I33_STATE);
    m->buttons = held;
    m->win_arrow = arrow;
    m->used = 1;
    m->owner = d->psp;
    m->show = -1;
    m->ratio_x = 8;
    m->ratio_y = 16;
    m->sens_x = m->sens_y = m->dspeed = 50;
    m->dthresh = 64;
    m->scr_mask = 0x77FF;
    m->cur_mask = 0x7700;
    memcpy(m->gmask, g_arrow, sizeof g_arrow);
    full_ranges(d);
    m->x = (int16_t)((m->maxx + 1) / 2);
    m->y = (int16_t)((m->maxy + 1) / 2);
}

void mouse16_init(struct dos16 *d) {
    memset(&d->mouse, 0, sizeof d->mouse);
    reset(d);
    d->mouse.used = 0;
    d->mouse.owner = 0;
    d->mouse.ps2_rate = 100;
    d->mouse.ps2_res = 2;
    ps2_centre(d);
}

void mouse16_mode(struct dos16 *d) {
    if (vm_in(d)) return;
    full_ranges(d);
    d->mouse.excl_on = 0;
    ps2_centre(d);
    vm_out(d);
}

static void ended(struct dos16 *d, uint16_t psp, uint16_t parent) {
    struct dos16_mouse *m = &d->mouse;
    if (!psp || m->owner != psp) return;
    // Its handlers point into memory DOS has just freed: MOUSE.COM would call them. Back at the
    // prompt its cursor goes too; back in a parent that uses the mouse, the parent keeps it.
    m->mask = m->h_off = m->h_seg = 0;
    memset(m->alt, 0, sizeof m->alt);
    // (WIN386's own PS/2 handler, set before its virtual machines were made, is in each one's state.)
    if (!m->win || m->ps2_owner == psp) m->ps2_off = m->ps2_seg = 0;
    m->pkt_n = 0;
    if (!ps2_kept(m)) {
        m->ps2_on = 0;
        ps2_forget(m);
        pc16_aux_flush(d);
    }
    m->events = 0;
    if (command16_is_shell(d, parent)) {
        m->show = -1;
        m->used = 0;
        m->owner = 0;
    } else {
        m->owner = parent;
    }
}

void mouse16_ended(struct dos16 *d, uint16_t psp, uint16_t parent) {
    if (vm_in(d)) return;
    ended(d, psp, parent);
    vm_out(d);
}

// --- input from the window ----------------------------------------------------

// IRQ 12 raised when INT 33h's handlers have something to hear (the PS/2 packets raise their own
// through the 8042).
static void kick(struct dos16 *d) {
    struct dos16_mouse *m = &d->mouse;
    int want = 0;
    if (m->win) return;                               // the machine it is for is being asked (pend_take())
    if (!m->disabled && m->events) {
        want |= (m->h_off || m->h_seg) && (m->events & m->mask);
        for (int i = 0; i < 3; i++) want |= (m->alt[i].off || m->alt[i].seg) && (m->events & m->alt[i].mask & 0x1F);
    }
    if (want) pc16_irq(d, 12);
}

// Motion for the mouse to report (y up, as the device counts it): added up until its next sample.
static void ps2_queue(struct dos16 *d, int dx, int dy) {
    struct dos16_mouse *m = &d->mouse;
    if (!m->ps2_on) return;
    m->ps2_ax = m->ps2_ax + dx > 4095 ? 4095 : m->ps2_ax + dx < -4095 ? -4095 : m->ps2_ax + dx;
    m->ps2_ay = m->ps2_ay + dy > 4095 ? 4095 : m->ps2_ay + dy < -4095 ? -4095 : m->ps2_ay + dy;
    m->ps2_dirty = 1;
}

// THE MOUSE REPORTS AT ITS SAMPLE RATE, as a real one does: the motion since its last report in one
// packet (at most 255 an axis, the rest carried to the next), its bytes a millisecond apart (pc16.c).
// A packet for every motion, a third of a millisecond a byte, outran Windows' enhanced mode: its VxD
// takes each byte at IRQ 12, a byte coming before the VM had read the last was lost, and a packet
// short of its Y byte took the next one's -- the arrow jumped up and down.
static void ps2_report(struct dos16 *d, uint64_t now) {
    struct dos16_mouse *m = &d->mouse;
    int px = m->ps2_ax > 255 ? 255 : m->ps2_ax < -255 ? -255 : m->ps2_ax;
    int py = m->ps2_ay > 255 ? 255 : m->ps2_ay < -255 ? -255 : m->ps2_ay;
    const uint8_t pkt[3] = { (uint8_t)(0x08 | (m->held & 7) | (px < 0 ? 0x10 : 0) | (py < 0 ? 0x20 : 0)),
                             (uint8_t)px, (uint8_t)py };
    if (pc16_aux_bytes(d, pkt, 3) < 0) return;
    m->ps2_ax -= px;
    m->ps2_ay -= py;
    m->ps2_dirty = m->ps2_ax || m->ps2_ay;
    m->ps2_next_ns = now + 1000000000ull / (m->ps2_rate ? m->ps2_rate : 100);
}

void mouse16_ps2_sample(struct dos16 *d, uint64_t now) {
    if (mouse16_ps2_due(d) <= now) ps2_report(d, now);
}

uint64_t mouse16_ps2_due(const struct dos16 *d) {
    const struct dos16_mouse *m = &d->mouse;
    return m->ps2_on && m->ps2_dirty && !d->kbc.an && !d->kbc.obf ? m->ps2_next_ns : UINT64_MAX;
}

// The mouse at (nx, ny) after `mdx`, `mdy` mickeys, and `pdx`, `pdy` PS/2 counts.
static void moved(struct dos16 *d, int nx, int ny, int mdx, int mdy, int pdx, int pdy) {
    struct dos16_mouse *m = &d->mouse;
    m->mick_x = (int16_t)(m->mick_x + mdx);
    m->mick_y = (int16_t)(m->mick_y + mdy);
    m->raw_x = (int16_t)(m->raw_x + mdx);
    m->raw_y = (int16_t)(m->raw_y + mdy);
    if (nx != m->x || ny != m->y || mdx || mdy) m->events |= EV_MOVE;
    m->x = (int16_t)nx;
    m->y = (int16_t)ny;
    if (pdx || pdy) ps2_queue(d, pdx, -pdy);
    kick(d);
}

// WIN386 runs: input kept for the virtual machine it gives IRQ 12 to, which the PS/2 mouse's packet
// raises -- or this, while Windows has not turned that mouse on.
static void pend_irq(struct dos16 *d) {
    if (!d->mouse.ps2_on) pc16_irq(d, 12);
}

static void pend_move(struct dos16 *d, int dx, int dy) {
    struct dos16_mouse *m = &d->mouse;
    if (!dx && !dy) return;
    m->pend_x = m->pend_x + dx > 32767 ? 32767 : m->pend_x + dx < -32767 ? -32767 : m->pend_x + dx;
    m->pend_y = m->pend_y + dy > 32767 ? 32767 : m->pend_y + dy < -32767 ? -32767 : m->pend_y + dy;
    ps2_queue(d, dx, -dy);
    pend_irq(d);
}

void mouse16_at(struct dos16 *d, int x, int y, int w, int h) {
    struct dos16_mouse *m = &d->mouse;
    if (w <= 0 || h <= 0) return;
    x = clamp(x, 0, w - 1);
    y = clamp(y, 0, h - 1);
    // The whole picture spans the program's ranges, as DOSBox maps an unlocked pointer: a range the
    // program narrowed (a game's 0-319) is still reached from edge to edge.
    int nx = m->minx + (int)((long)x * (m->maxx - m->minx + 1) / w);
    int ny = m->miny + (int)((long)y * (m->maxy - m->miny + 1) / h);
    // The PS/2 counts are the pointer's motion in the screen's pixels, not INT 33h's mickeys, whose
    // 16 for 8 rows doubled a move down for a driver drawing its own arrow (Windows'): one for one,
    // that arrow stays under the pointer while the driver does not accelerate.
    struct dos16_vscreen v = m->shown_v;               // under WIN386 the screen's, whichever machine runs now
    if (!m->win) vscreen_of(d, &v);
    int px = (int)((long)x * v.w / w), py = (int)((long)y * v.h / h);
    int pdx = px - m->ps2_px, pdy = py - m->ps2_py;
    m->ps2_px = (int16_t)px;
    m->ps2_py = (int16_t)py;
    if (pdx || pdy) d->mouse_moved = 1;
    if (m->win) { pend_move(d, pdx, pdy); return; }
    moved(d, nx, ny, (nx - m->x) * m->ratio_x / 8, (ny - m->y) * m->ratio_y / 8, pdx, pdy);
}

// Motion with the pointer locked; `ps2`, for the PS/2 mouse too.
static void rel_move(struct dos16 *d, int dx, int dy, int ps2) {
    struct dos16_mouse *m = &d->mouse;
    int mdx = dx * m->sens_x / 50, mdy = dy * m->sens_y / 50;
    // The speed over the time since the last motion (at most 100 ms of it: a hand at rest restarts).
    uint64_t dt = d->ms - m->move_ms;
    m->move_ms = d->ms;
    dt = dt < 1 ? 1 : dt > 100 ? 100 : dt;
    int k = (uint64_t)(abs(mdx) + abs(mdy)) * 1000u / dt > m->dthresh ? 2 : 1;
    int fx = m->fx + mdx * 8 * k, fy = m->fy + mdy * 8 * k;
    int sx = fx / (m->ratio_x ? m->ratio_x : 8), sy = fy / (m->ratio_y ? m->ratio_y : 16);
    m->fx = (int16_t)(fx - sx * (m->ratio_x ? m->ratio_x : 8));
    m->fy = (int16_t)(fy - sy * (m->ratio_y ? m->ratio_y : 16));
    moved(d, clamp(m->x + sx, m->minx, m->maxx), clamp(m->y + sy, m->miny, m->maxy), mdx, mdy, ps2 ? mdx : 0, ps2 ? mdy : 0);
}

void mouse16_move(struct dos16 *d, int dx, int dy) {
    if (dx || dy) d->mouse_moved = 1;
    if (d->mouse.win) pend_move(d, dx, dy);
    else rel_move(d, dx, dy, 1);
}

// INT 33h's buttons now `held`: each change a press or a release where the mouse is.
static void buttons_to(struct dos16_mouse *m, unsigned held) {
    unsigned changed = held ^ m->buttons;
    if (!changed) return;
    m->buttons = (uint8_t)held;
    for (int i = 0; i < 3; i++) {
        if (!(changed & (1u << i))) continue;
        if (held & (1u << i)) {
            m->presses[i]++;
            m->press_x[i] = m->x;
            m->press_y[i] = m->y;
            m->events |= (uint16_t)(EV_LDOWN << (2 * i));
        } else {
            m->releases[i]++;
            m->rel_x[i] = m->x;
            m->rel_y[i] = m->y;
            m->events |= (uint16_t)(EV_LUP << (2 * i));
        }
    }
}

void mouse16_buttons(struct dos16 *d, unsigned held) {
    struct dos16_mouse *m = &d->mouse;
    held &= 7;
    if (held == m->held) return;
    m->held = (uint8_t)held;
    if (m->win) {
        // Each change with the motion before it. More of them than anyone takes: the last state stays.
        if (m->npend == sizeof m->pend_btn) {
            m->npend--;
            m->pend_x += m->pend_bx[m->npend];
            m->pend_y += m->pend_by[m->npend];
        }
        m->pend_btn[m->npend] = (uint8_t)held;
        m->pend_bx[m->npend] = m->pend_x;
        m->pend_by[m->npend++] = m->pend_y;
        m->pend_x = m->pend_y = 0;
        pend_irq(d);
    } else {
        buttons_to(m, held);
    }
    if (m->ps2_on) ps2_report(d, pc16_now_ns(d));   // a button's change in a packet of its own, at once:
    kick(d);                                          // a click inside one sample would otherwise be lost
}

static void wheel_by(struct dos16_mouse *m, int notches) {
    if (!m->wheel_api || !notches) return;           // a program that never asked hears nothing
    int w = m->wheel + notches;
    m->wheel = (int16_t)(w > 32767 ? 32767 : w < -32768 ? -32768 : w);
    m->events |= EV_WHEEL;
}

void mouse16_wheel(struct dos16 *d, int notches) {
    struct dos16_mouse *m = &d->mouse;
    if (m->win) {
        m->pend_wheel += notches;
        m->ps2_dirty = 1;                             // a packet of no motion, whose IRQ 12 brings them
        pend_irq(d);
        return;
    }
    wheel_by(m, notches);
    kick(d);
}

// What the window sent, now this virtual machine's: WIN386 has given it the mouse's IRQ 12.
static void pend_take(struct dos16 *d) {
    struct dos16_mouse *m = &d->mouse;
    uint64_t since = m->move_ms;                      // one stretch of time, whatever pieces it comes in
    for (int i = 0; i < m->npend; i++) {
        if (m->pend_bx[i] || m->pend_by[i]) {
            m->move_ms = since;
            rel_move(d, m->pend_bx[i], m->pend_by[i], 0);
        }
        buttons_to(m, m->pend_btn[i]);
    }
    if (m->pend_x || m->pend_y) {
        m->move_ms = since;
        rel_move(d, m->pend_x, m->pend_y, 0);
    }
    wheel_by(m, m->pend_wheel);
    m->pend_x = m->pend_y = m->pend_wheel = 0;
    m->npend = 0;
}

// The wheel's notches since the last read, as a signed byte (03h's BH, a handler's); more than a
// byte holds wait for the next read.
static uint8_t take_wheel8(struct dos16_mouse *m) {
    int w = m->wheel < -128 ? -128 : m->wheel > 127 ? 127 : m->wheel;
    m->wheel = (int16_t)(m->wheel - w);
    return (uint8_t)w;
}

// --- IRQ 12's stub -----------------------------------------------------------------

// WIN386's mouse device calling with a windowed DOS box's mouse, as MOUSE.COM 8.20 answers it: AX 1 the
// pointer over the box at BX, CX in the driver's positions, DX the buttons, SI what happened (0Ch's
// bits); 2 Windows' arrow shows there, 3 it no longer does: a box full screen again gets its video memory
// by touching it, so its own cursor shows before the mouse moves. 1: a handler may have to hear.
static int win_callout(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_mouse *m = &d->mouse;
    uint16_t fn = c->r[R_AX].w;
    if (fn == 2 || fn == 3) m->win_arrow = fn == 2;
    if (fn == 3 && touch_screen(d)) return 0;
    if (fn != 1) return 0;
    int nx = clamp((int16_t)c->r[R_BX].w, m->minx, m->maxx), ny = clamp((int16_t)c->r[R_CX].w, m->miny, m->maxy);
    moved(d, nx, ny, (nx - m->x) * m->ratio_x / 8, (ny - m->y) * m->ratio_y / 8, 0, 0);
    buttons_to(m, c->r[R_DX].w & 7);
    m->events |= EV_MOVE;                             // with every event, as MOUSE.COM's
    return 1;
}

static int bop_run(struct dos16 *d, uint8_t n) {
    struct cpu16 *c = &d->cpu;
    struct dos16_mouse *m = &d->mouse;
    c->r[R_BP].w = 0;
    if (n == 0 || n == 2) {                           // INT 33h's handler, or one of 18h's for the keys held
        if (n == 0) pend_take(d);
        else if (!win_callout(d)) return 0;
        uint16_t ev = m->events;
        m->events = 0;
        if (m->disabled || !ev) return 0;
        uint8_t kb = dos16_rd8(d, BDA(0x17));
        uint16_t keys = (uint16_t)((kb & 3 ? 0x20 : 0) | (kb & 4 ? 0x40 : 0) | (kb & 8 ? 0x80 : 0));
        uint16_t off = 0, seg = 0, cond = 0;
        for (int i = 0; i < 3 && keys; i++)
            if ((m->alt[i].off || m->alt[i].seg) && (m->alt[i].mask & 0xE0) == keys && (ev & m->alt[i].mask & 0x1F)) {
                off = m->alt[i].off;
                seg = m->alt[i].seg;
                cond = ev & m->alt[i].mask & 0x1F;
                break;
            }
        if (!cond && (m->h_off || m->h_seg) && (ev & m->mask)) {
            off = m->h_off;
            seg = m->h_seg;
            cond = ev & m->mask;
        }
        if (!cond) return 0;
        uint32_t sp = at(c->sreg[S_SS], c->r[R_SP].w);   // the two words the stub made room for, its RETF's
        wr16(d, sp, off);
        wr16(d, sp + 2, seg);
        c->r[R_AX].w = cond;
        c->r[R_BX].w = (uint16_t)(m->buttons | (cond & EV_WHEEL ? take_wheel8(m) << 8 : 0));
        c->r[R_CX].w = (uint16_t)gran_x(d, m->x);
        c->r[R_DX].w = (uint16_t)gran_y(d, m->y);
        c->r[R_SI].w = (uint16_t)m->raw_x;
        c->r[R_DI].w = (uint16_t)m->raw_y;
        c->r[R_BP].w = 1;
        return 0;
    }
    if (n == 1) {                                     // the PS/2 BIOS's: AL the stub read at 60h; the third calls
        uint8_t b = (uint8_t)c->r[R_AX].w;
        if (!m->ps2_on || m->ps2_deaf || !(m->ps2_off || m->ps2_seg) || (!m->pkt_n && !(b & 0x08))) {
            m->pkt_n = 0;                             // nobody to hear it, or out of step: a first byte has bit 3
            return 0;
        }
        m->pkt[m->pkt_n++] = b;
        if (m->pkt_n < 3) return 0;
        m->pkt_n = 0;
        c->r[R_DI].w = m->ps2_off;                    // the stub pushes them for its RETF
        c->r[R_SI].w = m->ps2_seg;
        c->r[R_AX].w = m->pkt[0];
        c->r[R_BX].w = m->pkt[1];
        c->r[R_CX].w = m->pkt[2];
        c->r[R_DX].w = 0;
        c->r[R_BP].w = 1;
        return 0;
    }
    cpu16_set_fault(c, FAULT_INT, "an unknown mouse host call");
    return -1;
}

int mouse16_bop(struct dos16 *d, uint8_t n) {
    if (vm_in(d) || touch_screen(d)) return -1;
    int r = bop_run(d, n);
    if (d->cpu.fault) return -1;                      // the callout's screen to map first: run again from the state kept
    vm_out(d);
    return r;
}

// --- INT 33h -------------------------------------------------------------------------

#define AX (c->r[R_AX].w)
#define BX (c->r[R_BX].w)
#define CX (c->r[R_CX].w)
#define DX (c->r[R_DX].w)

static void f00(struct dos16 *d, struct cpu16 *c) {   // reset: installed, two buttons
    reset(d);
    dos16_used(d, DOS16_USE_MOUSE, 0);
    AX = 0xFFFF;
    BX = 2;
}
static void f01(struct dos16 *d, struct cpu16 *c) {
    (void)c;
    if (d->mouse.show < 0) d->mouse.show++;
    d->mouse.excl_on = 0;
}
static void f02(struct dos16 *d, struct cpu16 *c) { (void)c; d->mouse.show--; }
static void f03(struct dos16 *d, struct cpu16 *c) {
    BX = (uint16_t)(d->mouse.buttons | (d->mouse.wheel_api ? take_wheel8(&d->mouse) << 8 : 0));
    CX = (uint16_t)gran_x(d, d->mouse.x);
    DX = (uint16_t)gran_y(d, d->mouse.y);
}
static void f04(struct dos16 *d, struct cpu16 *c) {
    struct dos16_mouse *m = &d->mouse;
    m->x = clamp((int16_t)CX, m->minx, m->maxx);
    m->y = clamp((int16_t)DX, m->miny, m->maxy);
    if (!m->win) m->warps++;                          // the window puts the desktop's pointer there too: not under
                                                      // WIN386, where its move would come back as motion
}
// 05h and 06h: button BX's presses or releases since the last ask, and where the last one was.
static void presses(struct dos16 *d, struct cpu16 *c, uint16_t *count, int16_t *xs, int16_t *ys) {
    if (BX == 0xFFFF && d->mouse.wheel_api) {         // the WheelAPI's: the notches, all 16 bits of them
        AX = d->mouse.buttons;
        BX = (uint16_t)d->mouse.wheel;
        d->mouse.wheel = 0;
        CX = (uint16_t)gran_x(d, d->mouse.x);
        DX = (uint16_t)gran_y(d, d->mouse.y);
        return;
    }
    unsigned b = BX < 3 ? BX : 0;
    AX = d->mouse.buttons;
    BX = count[b];
    CX = (uint16_t)gran_x(d, xs[b]);
    DX = (uint16_t)gran_y(d, ys[b]);
    count[b] = 0;
}
static void f05(struct dos16 *d, struct cpu16 *c) { presses(d, c, d->mouse.presses, d->mouse.press_x, d->mouse.press_y); }
static void f06(struct dos16 *d, struct cpu16 *c) { presses(d, c, d->mouse.releases, d->mouse.rel_x, d->mouse.rel_y); }
static void f07(struct dos16 *d, struct cpu16 *c) {
    struct dos16_mouse *m = &d->mouse;
    int16_t a = (int16_t)CX, b = (int16_t)DX;
    m->minx = a < b ? a : b;
    m->maxx = a < b ? b : a;
    m->x = clamp(m->x, m->minx, m->maxx);
}
static void f08(struct dos16 *d, struct cpu16 *c) {
    struct dos16_mouse *m = &d->mouse;
    int16_t a = (int16_t)CX, b = (int16_t)DX;
    m->miny = a < b ? a : b;
    m->maxy = a < b ? b : a;
    m->y = clamp(m->y, m->miny, m->maxy);
}
static void f09(struct dos16 *d, struct cpu16 *c) {   // the graphics cursor: hot spot, then ES:DX's 32 words
    d->mouse.hot_x = (int16_t)BX;
    d->mouse.hot_y = (int16_t)CX;
    for (unsigned i = 0; i < 32; i++) d->mouse.gmask[i] = rd16(d, at(c->sreg[S_ES], (uint16_t)(DX + i * 2)));
}
static void f0a(struct dos16 *d, struct cpu16 *c) {
    d->mouse.text_hw = BX == 1;
    if (BX == 1) {                                    // CX and DX: the scan lines, as INT 10h 01h's CH and CL
        d->mouse.hw_start = (uint8_t)CX;
        d->mouse.hw_end = (uint8_t)DX;
    } else {
        d->mouse.scr_mask = CX;
        d->mouse.cur_mask = DX;
    }
}
static void f0b(struct dos16 *d, struct cpu16 *c) {
    CX = (uint16_t)d->mouse.mick_x;
    DX = (uint16_t)d->mouse.mick_y;
    d->mouse.mick_x = d->mouse.mick_y = 0;
}
static void f0c(struct dos16 *d, struct cpu16 *c) {
    d->mouse.mask = CX;
    d->mouse.h_off = DX;
    d->mouse.h_seg = c->sreg[S_ES];
    d->mouse.owner = d->psp;
    d->mouse.events = 0;                              // a handler hears what happens from now on
}
static void f0f(struct dos16 *d, struct cpu16 *c) {
    if (CX) d->mouse.ratio_x = CX;
    if (DX) d->mouse.ratio_y = DX;
}
static void f10(struct dos16 *d, struct cpu16 *c) {   // the cursor hidden while it is in this area
    struct dos16_mouse *m = &d->mouse;
    int16_t x1 = (int16_t)CX, y1 = (int16_t)DX, x2 = (int16_t)c->r[R_SI].w, y2 = (int16_t)c->r[R_DI].w;
    m->excl[0] = x1 < x2 ? x1 : x2;
    m->excl[1] = y1 < y2 ? y1 : y2;
    m->excl[2] = x1 < x2 ? x2 : x1;
    m->excl[3] = y1 < y2 ? y2 : y1;
    m->excl_on = 1;
}
static void f11(struct dos16 *d, struct cpu16 *c) {   // CuteMouse's WheelAPI: here, a wheel, and on from now
    AX = 0x574D;                                      // "WM"
    BX = 0;
    CX = 1;
    d->mouse.wheel_api = 1;
}
static void f13(struct dos16 *d, struct cpu16 *c) { (void)c; d->mouse.dthresh = DX ? DX : 64; }
static void f14(struct dos16 *d, struct cpu16 *c) {   // a handler swapped in, the old one handed back
    struct dos16_mouse *m = &d->mouse;
    uint16_t mask = m->mask, off = m->h_off, seg = m->h_seg;
    f0c(d, c);
    CX = mask;
    DX = off;
    c->sreg[S_ES] = seg;
}
static void f15(struct dos16 *d, struct cpu16 *c) { (void)d; BX = (uint16_t)I33_STATE; }
static void f16(struct dos16 *d, struct cpu16 *c) {
    uint32_t a = at(c->sreg[S_ES], DX);
    uint8_t *to = dos16_lin(d, a, I33_STATE);
    if (to) memcpy(to, &d->mouse, I33_STATE);
}
static void f17(struct dos16 *d, struct cpu16 *c) {
    uint32_t a = at(c->sreg[S_ES], DX);
    // What is held now and who owns the driver stay as they are, whatever the saved bytes say.
    struct dos16_mouse now = d->mouse;
    const uint8_t *from = dos16_lin(d, a, I33_STATE);
    if (!from) return;
    memcpy(&d->mouse, from, I33_STATE);
    d->mouse.buttons = now.buttons;
    d->mouse.used = now.used;
    d->mouse.owner = now.owner;
    d->mouse.events = 0;
}
static void f18(struct dos16 *d, struct cpu16 *c) {   // a handler for a Shift/Ctrl/Alt combination
    struct dos16_mouse *m = &d->mouse;
    uint16_t keys = CX & 0xE0;
    int free_slot = -1;
    for (int i = 0; i < 3; i++) {
        if ((m->alt[i].off || m->alt[i].seg) && (m->alt[i].mask & 0xE0) == keys) { free_slot = i; break; }
        if (free_slot < 0 && !m->alt[i].off && !m->alt[i].seg) free_slot = i;
    }
    if (!keys || free_slot < 0) {
        AX = 0xFFFF;                                  // no room, or no keys named
        return;
    }
    m->alt[free_slot].mask = CX;
    m->alt[free_slot].off = DX;
    m->alt[free_slot].seg = c->sreg[S_ES];
    m->owner = d->psp;
    m->events = 0;
    AX = 0x0018;
}
static void f19(struct dos16 *d, struct cpu16 *c) {
    struct dos16_mouse *m = &d->mouse;
    for (int i = 0; i < 3; i++)
        if ((m->alt[i].off || m->alt[i].seg) && (m->alt[i].mask & 0xE0) == (CX & 0xE0)) {
            CX = m->alt[i].mask;
            DX = m->alt[i].off;
            BX = m->alt[i].seg;
            return;
        }
    CX = 0;
}
static void f1a(struct dos16 *d, struct cpu16 *c) {
    d->mouse.sens_x = BX >= 1 && BX <= 100 ? BX : 50;
    d->mouse.sens_y = CX >= 1 && CX <= 100 ? CX : 50;
    d->mouse.dspeed = DX >= 1 && DX <= 100 ? DX : 50;   // kept for 1Bh; 13h's threshold is its own (DOSBox's)
}
static void f1b(struct dos16 *d, struct cpu16 *c) {
    BX = d->mouse.sens_x;
    CX = d->mouse.sens_y;
    DX = d->mouse.dspeed;
}
static void f1d(struct dos16 *d, struct cpu16 *c) { d->mouse.page = BX; }
static void f1e(struct dos16 *d, struct cpu16 *c) { BX = d->mouse.page; }
static void f1f(struct dos16 *d, struct cpu16 *c) {   // disabled: the old INT 33h vector handed back, as MOUSE.COM's
    d->mouse.disabled = 1;
    AX = 0x001F;
    BX = rd16(d, 0x33 * 4);
    c->sreg[S_ES] = rd16(d, 0x33 * 4 + 2);
}
static void f20(struct dos16 *d, struct cpu16 *c) { (void)c; d->mouse.disabled = 0; }
static void f21(struct dos16 *d, struct cpu16 *c) {   // the software reset: 00h without the hardware
    uint8_t wheel_api = d->mouse.wheel_api;
    reset(d);
    dos16_used(d, DOS16_USE_MOUSE, 0);
    d->mouse.wheel_api = wheel_api;
    AX = 0xFFFF;
    BX = 2;
}
static void f22(struct dos16 *d, struct cpu16 *c) { d->mouse.language = BX; }
static void f23(struct dos16 *d, struct cpu16 *c) { BX = d->mouse.language; }
static void f24(struct dos16 *d, struct cpu16 *c) {   // version 8.05, a PS/2 mouse (its IRQ reads 0)
    (void)d;
    BX = 0x0805;
    CX = 0x0400;
}
static void f26(struct dos16 *d, struct cpu16 *c) {   // enabled, and the virtual screen's corner
    struct dos16_vscreen v;
    vscreen_of(d, &v);
    BX = d->mouse.disabled ? 0xFFFF : 0;
    CX = (uint16_t)(v.w - 1);
    DX = (uint16_t)(v.h - 1);
}
static void nop33(struct dos16 *d, struct cpu16 *c) { (void)d; (void)c; }   // the light pen (0Dh/0Eh), 1Ch's rate

static void (*const g_f33[])(struct dos16 *, struct cpu16 *) = {
    f00, f01, f02, f03, f04, f05, f06, f07, f08, f09, f0a, f0b, f0c, nop33, nop33, f0f,
    f10, f11, 0, f13, f14, f15, f16, f17, f18, f19, f1a, f1b, nop33, f1d, f1e, f1f,
    f20, f21, f22, f23, f24, 0, f26,
};

int mouse16_int33(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    uint16_t fn = AX;
    if (fn < sizeof g_f33 / sizeof g_f33[0] && g_f33[fn]) {
        if (vm_in(d) || touch_screen(d)) return -1;
        g_f33[fn](d, c);
        if (!c->fault) vm_out(d);
        return 0;
    }
    // MOUSE.COM leaves a call it does not know alone; a program probing for another driver's (a
    // version string, a wheel) reads its registers back unchanged. Said once each, for the log.
    static uint8_t said[256];
    if (!said[fn & 0xFF]++) fprintf(stderr, "w16: INT 33h function %04Xh is not implemented, left alone\n", fn);
    return 0;
}

// --- INT 15h C2h ---------------------------------------------------------------------

// The mouse as it resets (FFh), takes its defaults (F6h) or the BIOS initialises it: not reporting,
// 100 a second, 4 counts a millimetre, 1:1 -- and whatever it had still to send gone.
static void ps2_defaults(struct dos16 *d) {
    struct dos16_mouse *m = &d->mouse;
    m->pkt_n = 0;
    if (ps2_kept(m)) return;
    m->ps2_on = 0;
    m->ps2_rate = 100;
    m->ps2_res = 2;
    m->ps2_scale = 0;
    m->ps2_cmd = 0;
    ps2_forget(m);
    pc16_aux_flush(d);
}

// A byte to the mouse through the 8042 (D4h), as a PS/2 mouse answers it (QEMU's ps2.c): FAh for
// each, FEh for one it does not know. Its queue empties first -- the replies are what the program
// waits for.
static void aux_write(struct dos16 *d, uint8_t v) {
    struct dos16_mouse *m = &d->mouse;
    uint8_t r[4] = { 0xFA }, n = 1;
    pc16_aux_flush(d);
    if (m->ps2_cmd) {                                 // E8h's resolution or F3h's rate
        if (m->ps2_cmd == 0xE8) m->ps2_res = v & 3;
        else m->ps2_rate = v;
        m->ps2_cmd = 0;
        pc16_aux_bytes(d, r, n);
        return;
    }
    switch (v) {
    case 0xE6: m->ps2_scale = 0; break;
    case 0xE7: m->ps2_scale = 1; break;
    case 0xE8: case 0xF3: m->ps2_cmd = v; break;
    case 0xE9:                                        // status: stream mode, on, scaling, L M R; resolution, rate
        r[1] = (uint8_t)((m->ps2_on ? 0x20 : 0) | (m->ps2_scale ? 0x10 : 0) | (m->held & 1 ? 4 : 0) |
                         (m->held & 4 ? 2 : 0) | (m->held & 2 ? 1 : 0));
        r[2] = m->ps2_res;
        r[3] = m->ps2_rate;
        n = 4;
        break;
    case 0xEA: case 0xF0: case 0xEC: case 0xEE: break;   // stream, remote and wrap modes: streams always
    case 0xEB:                                        // read data: a packet of no motion
        r[1] = (uint8_t)(0x08 | (m->held & 7));
        r[2] = r[3] = 0;
        n = 4;
        break;
    case 0xF2: r[1] = 0x00; n = 2; break;             // its ID: a standard mouse
    case 0xF4:
        if (!m->ps2_on) ps2_forget(m);
        m->ps2_on = 1;
        m->ps2_deaf = 0;
        m->used = 1;
        dos16_used(d, DOS16_USE_MOUSE, 0);
        break;
    case 0xF5: if (!ps2_kept(m)) m->ps2_on = 0; break;
    case 0xF6: ps2_defaults(d); break;
    case 0xFF: ps2_defaults(d); r[1] = 0xAA; r[2] = 0x00; n = 3; break;   // passed its self-test
    default: r[0] = 0xFE; break;
    }
    pc16_aux_bytes(d, r, n);
}

// The pointing device as the PS/2 BIOS drives it: CF and AH say how a call went (00h, or 01h a bad
// function, 02h bad input, 05h no handler for an enable).
static int ps2_ret(struct dos16 *d, uint8_t ah) {
    struct cpu16 *c = &d->cpu;
    AX = (uint16_t)(ah << 8 | (AX & 0xFF));
    bios16_ret_flag(d, F_CF, ah != 0);
    return 0;
}

static int int15(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_mouse *m = &d->mouse;
    uint8_t bh = (uint8_t)(BX >> 8);
    switch (AX & 0xFF) {
    case 0x00:                                        // enable (BH 1) or disable (0)
        if (bh > 1) return ps2_ret(d, 0x02);
        if (bh && !m->ps2_off && !m->ps2_seg) return ps2_ret(d, 0x05);
        m->pkt_n = 0;
        m->ps2_deaf = !bh;
        if (ps2_kept(m)) {
            m->used |= bh;
            return ps2_ret(d, 0);
        }
        m->ps2_on = bh;
        ps2_forget(m);
        pc16_aux_flush(d);
        if (bh) { m->used = 1; dos16_used(d, DOS16_USE_MOUSE, 0); }
        return ps2_ret(d, 0);
    case 0x01:                                        // reset: disabled, the defaults, its ID and AAh
        ps2_defaults(d);
        BX = 0x00AA;
        return ps2_ret(d, 0);
    case 0x02: {                                      // the sample rate, by its number: reports a second
        static const uint8_t hz[7] = { 10, 20, 40, 60, 80, 100, 200 };
        if (bh > 6) return ps2_ret(d, 0x02);
        m->ps2_rate = hz[bh];
        return ps2_ret(d, 0);
    }
    case 0x03:
        if (bh > 3) return ps2_ret(d, 0x02);
        m->ps2_res = bh;
        return ps2_ret(d, 0);
    case 0x04: BX = (uint16_t)(BX & 0xFF); return ps2_ret(d, 0);   // a standard mouse: ID 00h
    case 0x05:                                        // initialised for BH-byte packets: disabled
        if (bh < 1 || bh > 8) return ps2_ret(d, 0x02);
        ps2_defaults(d);
        return ps2_ret(d, 0);
    case 0x06:
        if (bh == 0) {                                // the status: buttons, scaling, enabled; resolution, rate
            BX = (uint16_t)((m->held & 2 ? 1 : 0) | (m->held & 1 ? 4 : 0) | (m->held & 4 ? 2 : 0) |
                            (m->ps2_scale ? 0x10 : 0) | (m->ps2_on ? 0x20 : 0));
            CX = m->ps2_res;
            DX = m->ps2_rate;
            return ps2_ret(d, 0);
        }
        if (bh > 2) return ps2_ret(d, 0x02);
        m->ps2_scale = bh == 2;
        return ps2_ret(d, 0);
    case 0x07:                                        // the handler, ES:BX (0000:0000 none)
        m->ps2_off = BX;
        m->ps2_seg = c->sreg[S_ES];
        m->owner = m->ps2_owner = d->psp;
        return ps2_ret(d, 0);
    default:
        return ps2_ret(d, 0x01);
    }
}

void mouse16_aux_write(struct dos16 *d, uint8_t v) {
    if (vm_in(d)) return;
    aux_write(d, v);
    vm_out(d);
}

int mouse16_int15(struct dos16 *d) {
    if (vm_in(d)) return -1;
    int r = int15(d);
    vm_out(d);
    return r;
}

// --- Windows' enhanced mode ----------------------------------------------------------

// INT 2Fh 1605h: a startup structure (version 3.0, the one before it, no VxD of ours) whose instance list
// names the driver's state. Before 3.1 WIN386 has no mouse device to call out with: left alone, as
// DOSBox Staging leaves it.
static void win_start(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    struct dos16_mouse *m = &d->mouse;
    if (!c->real || (DX & 1) || c->r[R_DI].w < 0x030A) return;
    uint32_t sis = at(DOS16_BIOS_SEG, DOS16_MOUSE_SIS);
    const uint16_t w[] = { 0x0003, BX, c->sreg[S_ES], 0, 0, 0, 0, DOS16_MOUSE_SIS + 18, DOS16_BIOS_SEG,
                           DOS16_MOUSE_OFF, DOS16_DATA_SEG, VM_STATE, 0, 0 };
    for (unsigned i = 0; i < sizeof w / sizeof w[0]; i++) wr16(d, sis + i * 2, w[i]);
    BX = DOS16_MOUSE_SIS;
    c->sreg[S_ES] = DOS16_BIOS_SEG;
    m->win = 1;
    m->win_psp = d->psp;
    m->ps2_before = m->ps2_on;
    m->pend_x = m->pend_y = m->pend_wheel = 0;
    m->npend = 0;
    memcpy(m->shown, m, VM_STATE);
    vm_out(d);
}

// Windows ended: the state of before its virtual machines.
static void win_end(struct dos16 *d) {
    if (vm_in(d)) return;
    d->mouse.win = 0;
    d->mouse.ps2_deaf = 0;
    d->mouse.ps2_on = d->mouse.ps2_before;
    if (!d->mouse.ps2_on) ps2_defaults(d);
    d->mouse.buttons = d->mouse.held;
}

void mouse16_win_died(struct dos16 *d, uint16_t psp) {
    if (d->mouse.win && d->mouse.win_psp == psp && d->cpu.real) win_end(d);
}

void mouse16_int2f(struct dos16 *d) {
    struct cpu16 *c = &d->cpu;
    if (AX == 0x1605) win_start(d);
    else if (AX == 0x1606 && !(DX & 1) && d->mouse.win) {
        win_end(d);
    } else if (AX == 0x1607 && BX == 0x000C && d->mouse.win) {   // its mouse device: is there a callout, and where
        if (CX == 0) {
            CX = 1;
        } else if (CX == 1) {
            AX = 0;
            c->sreg[S_DS] = DOS16_BIOS_SEG;
            c->r[R_SI].w = DOS16_MOUSE_CALLOUT;
        }
    }
}

// --- the cursor in the picture ---------------------------------------------------

void mouse16_snapshot(const struct dos16 *d, struct dos16_screen *s) {
    struct dos16_mouse one = d->mouse;
    const struct dos16_mouse *m = &one;
    if (m->win) {                                     // the virtual machine's that has the screen
        memcpy(&one, d->mouse.shown, VM_STATE);
        one.used |= one.ps2_on;
    }
    s->mouse_used = m->used;
    s->mouse_rel = m->ps2_on;
    s->mouse_warps = m->warps;
    s->mouse_at[0] = (uint16_t)(m->x - m->minx);
    s->mouse_at[1] = (uint16_t)(m->y - m->miny);
    s->mouse_span[0] = (uint16_t)(m->maxx - m->minx + 1);
    s->mouse_span[1] = (uint16_t)(m->maxy - m->miny + 1);
    if (m->show < 0 || m->disabled || (m->win && m->win_arrow) || voodoo16_showing(d)) return;   // the 3D card's picture is not the VGA's
    if (m->excl_on && m->x >= m->excl[0] && m->x <= m->excl[2] && m->y >= m->excl[1] && m->y <= m->excl[3]) return;
    struct dos16_vscreen v = m->shown_v;
    if (!m->win) vscreen_at(d, d->mem + BDA(0), &v);
    if (v.text != !s->gfx) return;                    // the snapshot and the BDA disagree mid mode set
    if (!s->gfx) {
        // A cell's character and attribute through the screen mask, then the cursor mask -- or,
        // for 0Ah's hardware cursor, the VGA's cursor moved there in its scan lines, as MOUSE.COM
        // programs the CRTC: one cursor on the screen, the program's own hidden while it shows.
        unsigned col = (unsigned)m->x >> v.xshift, row = (unsigned)m->y >> v.yshift;
        if (col >= s->cols || row >= s->rows) return;
        if (m->text_hw) {
            uint8_t start = m->hw_start, end = m->hw_end;
            bios16_cursor_lines(&start, &end);
            s->row = (uint8_t)row;
            s->col = (uint8_t)col;
            s->cur_start = start & 0x3F;
            s->cur_end = end & 0x1F;
            return;
        }
        uint8_t *cell = s->cells + (row * s->cols + col) * 2;
        uint16_t w = (uint16_t)(cell[0] | cell[1] << 8);
        uint16_t sm = m->scr_mask, cm = m->cur_mask;
        w = (uint16_t)((w & sm) ^ cm);
        cell[0] = (uint8_t)w;
        cell[1] = (uint8_t)(w >> 8);
        return;
    }
    // 16x16 pixels from the hot spot: kept or cleared by the screen mask, then flipped by the cursor
    // mask -- in the colour memory holds, before the attribute controller, as MOUSE.COM drew it.
    unsigned all = s->colours >= 256 ? 0x0F : s->colours - 1u;
    int x0 = (m->x >> v.xshift) - m->hot_x, y0 = m->y - m->hot_y;
    for (int r = 0; r < 16; r++) {
        int y = y0 + r;
        if (y < 0 || y >= s->h) continue;
        for (int b = 0; b < 16; b++) {
            int x = x0 + b;
            if (x < 0 || x >= s->w) continue;
            unsigned keep = m->gmask[r] >> (15 - b) & 1, flip = m->gmask[16 + r] >> (15 - b) & 1;
            if (keep && !flip) continue;
            if (s->gfx == 2) {                        // direct colour: white flips, as a driver drawing there would
                uint32_t *p = &s->rgb[y * s->w + x];
                *p = (keep ? *p : 0) ^ (flip ? 0xFFFFFFu : 0);
                continue;
            }
            unsigned col = vga16_raw_get(d, (unsigned)x, (unsigned)y);
            col = (keep ? col : 0) ^ (flip ? all : 0);
            s->idx[y * s->w + x] = vga16_raw_index(d, col);
        }
    }
}

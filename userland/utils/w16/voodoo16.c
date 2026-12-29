// voodoo16.c -- a 3dfx Voodoo Graphics for DOS programs (docs/design/voodoo-design.md): the SST-1's
// FBI with 2 MB of frame buffer and one TMU with 2 MB of texture memory, on the PCI bus (pci16.c),
// driven by the program's own Glide through a 16 MB window in `cpu16` (its CPU16_MMIO_3D slot).
// Adapted in part from MAME's Voodoo (BSD-3-Clause, Aaron Giles; LICENSE), beside 3dfx's SST-1 spec.
//
// THIS FILE IS THE CARD: PCI configuration, the window and its three ranges, time and the retrace,
// swaps, the DAC, the CLUT, the LFB and the picture. Drawing is voodoo16_raster.c's, the TMU's
// texture memory voodoo16_tmu.c's; the state all three share is voodoo16_internal.h's.
//
// A WRITE TAKES EFFECT AT ONCE -- UNLESS A SWAP WAITS FOR THE RETRACE: then it, and every FIFO'd
// write after it, queues behind the swap as the SST-1's FIFO holds them, and `status` says busy
// until the swap is done and the queue has run. Run at once instead, Glide's clear for the next frame
// went into the buffer about to be shown -- a black frame each swap. Time is the machine's emulated
// time (pc16_now_ns()), which paces the retrace: `vRetrace`, `status` bit 6, and the waiting swap,
// done here whenever the card is touched and once an emulated millisecond.
//
// IN W16'S WINDOW THE DRAWING IS A THREAD OF ITS OWN (voodoo16_threads): the CPU thread hands every
// FIFO'd write to it through a ring and goes on, as a program's CPU went on while the chip drew --
// drawn on the CPU thread, a frame's triangles froze the emulated clock for as long as they took, and
// the game read that as its frame time. `status` read once is read live; read again with no write
// between (a poll loop), it waits for the chip to settle, to the machine's millisecond's end at most,
// that time passing on the machine's clock (settle(), pc16_stall()). A read of anything else, an init
// or video register's write, or the ring full waits for the chip (a waiting swap let go at once: the
// CPU thread is what counts the retraces). dos16_check draws on the CPU thread unless
// --3d-thread, so its results do not depend on scheduling.
//
// THERE THE PROGRAM SEES A CHIP THAT DRAWS IN NO TIME, and the drawing runs behind it: `status` says
// busy only while a swap waits for its retrace, as that chip would (shown_wait()), never for drawing
// left to do -- whatever could tell reads through flush() -- and room in the FIFO until the ring is
// nearly full. A program too many frames ahead is held between instructions, not in a loop of its own
// (voodoo16_hold()). And a swap is done up to one retrace early
// (swapbuffer()), the next frame drawn meanwhile: the monitor's picture is copied at a retrace, under
// `mu`, so what is shown and when is the same.
#include "dos16.h"
#include "dossnap16.h"
#include "lin16.h"
#include "voodoo16_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LFB_STRIDE 10                                   // an LFB address's x bits: 1024 pixels a row
#define CFG_BAR0 0x10

// What a read of each register answers: the value written (its valid bits), or nothing (0), as the
// chip's write-only registers read. vRetrace, status and fbiInit2 are computed.
static uint32_t readable(unsigned r) {
    switch (r) {
    case R_FBZCOLORPATH: return 0x0FFFFFFFu;
    case R_FOGMODE: return 0x3F;
    case R_ALPHAMODE: case R_STIPPLE: case R_COLOR0: case R_COLOR1: return 0xFFFFFFFFu;
    case R_FBZMODE: return 0x1FFFFF;
    case R_LFBMODE: return 0x1FFFF;
    case R_CLIPLR: case R_CLIPY: return 0x3FFFFFF;
    case R_FBIINIT4: return 0x0FFFFFFFu;
    case R_BACKPORCH: return 0xFFFFFF;
    case R_VIDEODIM: return 0x3FFFFFF;
    case R_FBIINIT0: return 0x7FFFFFFFu;
    case R_FBIINIT1: case R_FBIINIT2: case R_FBIINIT3: return 0xFFFFFFFFu;
    default: return r >= R_PIXELSIN && r <= R_PIXELSOUT ? 0xFFFFFF : 0;
    }
}

static struct {                                         // the window: once a process, kept for the next machine
    uint8_t *at;
    uint32_t off;
    int tried;
} g_win;

uint32_t voodoo16_window(void) { return g_win.at ? g_win.off : 0; }

unsigned voodoo16_trace;                                // dos16_check's --trace-3d: the accesses still to print
int voodoo16_threads;                                   // a card fitted from now on draws on a thread of its own
FILE *voodoo16_record;                                  // dos16_check's --record-3d: every write, for voodoo16_replay()
static __thread int t_render;                           // this thread is a card's render thread
#define FIFO_MAX 65536u                                 // the SST-1's memory FIFO: 64K entries
#define RING 524288u                                    // the render thread's: the frames voodoo16_hold() lets wait

// Whether to print this access, counting it off --trace-3d's N: the render thread prints its writes.
static int tracing(void) {
    unsigned n = __atomic_load_n(&voodoo16_trace, __ATOMIC_RELAXED);
    while (n && !__atomic_compare_exchange_n(&voodoo16_trace, &n, n - 1, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
    return n != 0;
}

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
#define bits vbits

// --- time: the retrace -----------------------------------------------------------------------------

// The frame's length from the video timing Glide programmed -- lines at a VGA monitor's 31.5 kHz --
// or 60 a second before it has.
static uint64_t frame_ns(const struct voodoo16 *v) {
    unsigned vtotal = bits(v->reg[R_VSYNC], 0, 12) + bits(v->reg[R_VSYNC], 16, 12);
    return vtotal >= 100 ? (uint64_t)vtotal * 1000000000ull / 31500 : 1000000000ull / 60;
}

static unsigned visible_lines(const struct voodoo16 *v) {
    unsigned h = bits(v->reg[R_VIDEODIM], 16, 10);
    return h ? h : 480;
}

// The line the beam is on, and whether it is in the vertical blank (the frame's last 1 - visible/total).
static unsigned beam(const struct dos16 *d, int *blank) {
    const struct voodoo16 *v = d->voodoo;
    uint64_t f = frame_ns(v), at = pc16_now_ns(d) % f;
    unsigned vtotal = bits(v->reg[R_VSYNC], 0, 12) + bits(v->reg[R_VSYNC], 16, 12), vis = visible_lines(v);
    if (vtotal <= vis) vtotal = vis + vis / 10;
    unsigned line = (unsigned)(at * vtotal / f);
    *blank = line >= vis;
    return line;
}

static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

// A frame's time swap to swap into `--stats`' histograms (dos16.h's buckets), on the thread drawing.
static void frame_done(struct voodoo16 *v) {
    uint64_t now = mono_ns(), last = v->last_swap_ns;
    v->last_swap_ns = now;
    uint64_t park = v->frame_park_ns, idle = v->frame_idle_ns;
    v->frame_park_ns = v->frame_idle_ns = 0;
    if (!last) return;
    uint64_t frame = now - last, busy = frame > park + idle ? frame - park - idle : 0;
    static const uint64_t busy_ms[VOODOO16_BUSY_BUCKETS - 1] = {20, 25, 30, 33, 40, 50};
    uint64_t retraces = (frame + frame_ns(v) / 2) / frame_ns(v);   // the nearest: a wake-up's lateness is not one
    unsigned f = retraces ? (unsigned)(retraces < VOODOO16_FRAME_BUCKETS ? retraces - 1 : VOODOO16_FRAME_BUCKETS - 1) : 0, b = 0;
    while (b < VOODOO16_BUSY_BUCKETS - 1 && busy > busy_ms[b] * 1000000) b++;
    __atomic_fetch_add(&v->frame_hist[f], 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&v->busy_hist[b], 1, __ATOMIC_RELAXED);
}

// The CPU thread waited for the chip from t0 to now: the machine's time passed too (pc16_stall()).
static void cpu_waited(struct dos16 *d, uint64_t t0) {
    struct voodoo16 *v = d->voodoo;
    uint64_t ns = mono_ns() - t0;
    v->cpu_wait_ns += ns;
    v->cpu_waits++;
    pc16_stall(d, ns);
}

static void swap_now(struct voodoo16 *v) {
    int n = v->rgb[2] == ~0u ? 2 : 3, f = (v->front + 1) % n;
    v->back = (f + 1) % n;
    __atomic_store_n(&v->front, f, __ATOMIC_RELEASE);
    if (__atomic_load_n(&v->swaps_pending, __ATOMIC_RELAXED)) __atomic_fetch_sub(&v->swaps_pending, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&v->swaps, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&v->picture_gen, 1, __ATOMIC_RELEASE);
    if (t_render && v->settling) pthread_cond_signal(&v->cv_settled);   // under `mu` there: voodoo16_hold()'s wait
    frame_done(v);
}

static void drain(struct dos16 *d);
static void flush(struct dos16 *d);

// The retraces until the chip the program sees has done every swap written (the CPU thread's).
static unsigned shown_wait(const struct voodoo16 *v) {
    return v->shown_due > v->retraces ? (unsigned)(v->shown_due - v->retraces) : 0;
}

// THE RENDER THREAD WOKEN FOR WORK, NOT FOR EVERY WRITE: asleep on an empty ring, it is woken by a
// command (a triangle, a fast fill, a swap, a NOP) or each WAKE_BATCH-th write, and by kick() at
// every millisecond and before the CPU waits on it. A stream of plain writes -- a movie's pixels into
// the LFB, one store each -- otherwise woke it for each one, a lock and a signal a pixel, and it slept
// again after (86Box wakes its FIFO thread the same way: past a fill level, or from a timer).
#define WAKE_BATCH 256

static void kick(struct voodoo16 *v) {
    if (!v->threaded || __atomic_load_n(&v->ring_done, __ATOMIC_ACQUIRE) == v->ring_w) return;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);            // ring_w's store before `sleeping` is read (ring_push())
    if (__atomic_load_n(&v->sleeping, __ATOMIC_SEQ_CST)) {
        pthread_mutex_lock(&v->mu);
        pthread_cond_signal(&v->cv_work);
        pthread_mutex_unlock(&v->mu);
    }
}

// The retraces since last seen: the waiting swap done once its retraces have passed, then the writes
// queued behind it run -- until another swap waits, which the retraces left over count towards.
static void catch_up(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    if (t_render) return;                               // the CPU thread's clock alone
    if (pc16_before(d, v->frame_end)) return;           // no division at each of a frame's thousands of writes
    uint64_t now = pc16_now_ns(d);
    uint64_t len = frame_ns(v), frame = now / len;
    v->frame_end = (frame + 1) * len;
    if (frame == v->frame_seen) return;
    uint64_t passed = frame - v->frame_seen;
    v->frame_seen = frame;
    if (v->threaded) {                                  // the render thread's swap counts them
        pthread_mutex_lock(&v->mu);
        v->retraces += passed;
        pthread_cond_broadcast(&v->cv_retrace);
        pthread_mutex_unlock(&v->mu);
        return;
    }
    while (passed && v->wait_left && !v->draining) {
        if (passed < v->wait_left) {
            v->wait_left -= (unsigned)passed;
            break;
        }
        passed -= v->wait_left;
        v->wait_left = 0;
        swap_now(v);
        drain(d);
    }
}

void voodoo16_tick(struct dos16 *d) {
    catch_up(d);
    kick(d->voodoo);
}

// --- the registers ------------------------------------------------------------------------------

// The render thread through all it was handed, or parked behind a swap at the retrace: what a status
// read IN A POLL LOOP sees, as the chip did -- quick to the next swap, slow only for the retrace. A
// poll loop of Glide's with a count (its TMU memory sizing among them) otherwise ran out while a
// thread woke.
static int settled(const struct voodoo16 *v) {
    return __atomic_load_n(&v->ring_done, __ATOMIC_ACQUIRE) == v->ring_w || __atomic_load_n(&v->parked, __ATOMIC_ACQUIRE);
}

// Swaps the program has written and the card has not done.
static unsigned ahead(const struct voodoo16 *v) { return __atomic_load_n(&v->swaps_pending, __ATOMIC_RELAXED); }

// The CPU thread waits for settled(), or for fewer than `swaps` waiting, at most `ns`, WOKEN BY THE RENDER
// THREAD as it goes idle, parks or swaps.
// Not by looking again after a short nanosleep(): SaunaOS sleeps whole milliseconds, and Screamer 2 waits
// ~47 times a frame for a few triangles each.
static void wait_settled(struct voodoo16 *v, uint64_t ns, unsigned swaps) {
    if (!ns) return;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);                 // pthread_cond_timedwait()'s clock
    ns += (uint64_t)ts.tv_nsec;
    ts.tv_sec += (time_t)(ns / 1000000000ull);
    ts.tv_nsec = (long)(ns % 1000000000ull);
    pthread_mutex_lock(&v->mu);
    v->settling = 1;
    while (!settled(v) && ahead(v) >= swaps && pthread_cond_timedwait(&v->cv_settled, &v->mu, &ts) == 0) {}
    v->settling = 0;
    pthread_mutex_unlock(&v->mu);
}

// A poll waits to the end of the machine's millisecond at most, and that much emulated time passes: the
// program's loop polls again after the millisecond's timers and interrupts, as it polled on through a
// frame's drawing on the chip. Waiting the whole frame instead froze the clock for it, and full speed's
// pacer cut the instruction count for a CPU that was only waiting (Descent II's level, 10 fps).
static void settle(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    if (settled(v)) return;
    kick(v);
    uint64_t t0 = mono_ns();
    wait_settled(v, pc16_ms_left_ns(d), 0);
    cpu_waited(d, t0);
}

// A PROGRAM TWO FRAMES AHEAD OF THE CARD GETS A TENTH OF THE CPU until one is shown: as an emulated
// millisecond begins, the part of it that passes with nothing run, in instructions -- waited for on the
// wall clock while the thread draws, or at once where only a retrace is to come. NOT BY THE FIFO'S ROOM in
// `status`, which is how the chip held a program: Glide polls that in one loop, so every interrupt of the
// wait came there, and what the extender's handler leaves on the stack at that depth is an unset field of
// Redguard's next vertex, read as a signalling NaN with the exception unmasked -- the game's end.
#define HOLD_SWAPS 2
uint32_t voodoo16_hold(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    if (!v->threaded || ahead(v) < HOLD_SWAPS) return 0;
    uint32_t most = d->cycles - d->cycles / 10, steps = 0;
    if (!settled(v)) {
        kick(v);
        uint64_t t0 = mono_ns();
        wait_settled(v, 900000, HOLD_SWAPS);
        uint64_t ns = mono_ns() - t0, n = ns * d->cycles / 1000000ull;
        v->cpu_wait_ns += ns;
        v->cpu_waits++;
        d->stall_ns += ns;
        steps = n < most ? (uint32_t)n : most;
        d->stall_steps += steps;
    }
    return ahead(v) >= HOLD_SWAPS && settled(v) ? most : steps;
}

// Reads of status with no write between before they are a loop that waits for something the drawing
// brings (FIFO room, a swap): Glide's idle check reads it a few times running and goes on.
#define POLL_LOOP 8

static uint32_t status(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    // A lone read -- Glide's check for FIFO room, a thousand a frame, or its idle check, before each
    // texture -- answers at once: settled, it held the CPU to the render thread's pace, and the game's
    // next frame waited for this one's drawing.
    unsigned wait = v->threaded ? shown_wait(v) : 0;
    if (v->polls++ && v->threaded && (wait || v->polls > POLL_LOOP)) settle(d);
    int blank;
    beam(d, &blank);
    unsigned queued = v->threaded ? (unsigned)(__atomic_load_n(&v->ring_w, __ATOMIC_RELAXED) -
                                               __atomic_load_n(&v->ring_done, __ATOMIC_ACQUIRE))
                                  : v->fifo_len - v->fifo_head;
    unsigned size = v->threaded ? RING : FIFO_MAX, room = queued + 0xFFFF < size ? 0xFFFF : queued < size ? size - queued : 0;
    unsigned busy = v->threaded ? wait != 0 : v->wait_left || queued;
    unsigned pending = __atomic_load_n(&v->swaps_pending, __ATOMIC_RELAXED);
    unsigned shown = wait ? (wait + v->shown_n - 1) / v->shown_n : 0;   // done early, but not for the program
    if (pending < shown) pending = shown;
    return 0x3Fu                                        // the PCI FIFO's free entries: all of them
           | (uint32_t)blank << 6                       // the vertical retrace
           | (busy ? 7u : 0u) << 7                      // FBI, TMU and the chip busy behind a swap
           | (uint32_t)__atomic_load_n(&v->front, __ATOMIC_ACQUIRE) << 10   // the buffer shown
           | (uint32_t)room << 12                       // the memory FIFO's free entries
           | (pending > 7 ? 7u : pending) << 28;
}

static uint32_t reg_read(struct dos16 *d, unsigned r) {
    struct voodoo16 *v = d->voodoo;
    catch_up(d);
    if (r == R_STATUS) return status(d);
    if (r == R_VRETRACE) {
        int blank;
        unsigned line = beam(d, &blank);
        return blank ? 0 : line;
    }
    if (r == R_FBIINIT2 && get32(v->cfg + 0x40) & 4) return v->dac_read;   // initEnable remaps it to the DAC
    return v->reg[r] & readable(r);
}

// dacData: the RAMDAC's registers, written, or one read back through fbiInit2. The answers to Glide's
// detection are MAME's: an ICS5342-shaped part identifying itself through register 7's commands.
static void dac_write(struct voodoo16 *v, uint32_t data) {
    unsigned r = bits(data, 8, 3);
    if (!bits(data, 11, 1)) {
        v->dac_reg[r] = (uint8_t)data;
        return;
    }
    v->dac_read = v->dac_reg[r];
    switch (v->dac_reg[7]) {
    case 0x01: v->dac_read = 0x55; break;
    case 0x07: v->dac_read = 0x71; break;
    case 0x0B: v->dac_read = 0x79; break;
    default: break;
    }
}

// swapbufferCMD at the FIFO's head: now, or waiting for its retraces (at least one) -- everything
// written after it then queues behind it. swaps_pending counted it as it arrived.
//
// ON THE RENDER THREAD A SWAP WAITS ONLY FOR THE RETRACE OF THE ONE BEFORE IT, a triple-buffered card's
// pace: a frame of 1.1 retraces otherwise took two, the thread parked for the rest (Screamer 2 on the
// ASUS, 8 ms of each 34). Never more than one ahead, so no faster than the monitor.
static void swapbuffer(struct voodoo16 *v, struct dos16 *d, uint32_t data) {
    if (!(data & 1) || !d) {                            // not synced to the retrace (or a replay): now
        if (t_render) pthread_mutex_lock(&v->mu);       // not while the picture is copied (voodoo16_snapshot())
        swap_now(v);
        if (t_render) pthread_mutex_unlock(&v->mu);
        return;
    }
    unsigned n = bits(data, 1, 8) ? bits(data, 1, 8) : 1;
    if (!t_render) {
        v->wait_left = n;
        return;
    }
    pthread_mutex_lock(&v->mu);                         // the render thread: the retraces counted for it
    uint64_t own = v->retraces + n, until = own, t0 = mono_ns();
    if (until > v->swap_due) until = v->swap_due;       // (a swap let go early by flush() leaves it ahead)
    v->swap_due = (until > v->retraces ? until : v->retraces) + n;
    v->park_until = until;
    __atomic_store_n(&v->parked, 1, __ATOMIC_RELEASE);
    if (v->settling) pthread_cond_signal(&v->cv_settled);
    while (v->retraces < until && !__atomic_load_n(&v->force, __ATOMIC_ACQUIRE) && !v->quit)
        pthread_cond_wait(&v->cv_retrace, &v->mu);
    __atomic_store_n(&v->parked, 0, __ATOMIC_RELEASE);
    uint64_t parked = mono_ns() - t0;
    v->frame_park_ns += parked;
    __atomic_fetch_add(&v->park_ns, parked, __ATOMIC_RELAXED);
    if (v->retraces < own) __atomic_fetch_add(&v->early, 1, __ATOMIC_RELAXED);
    swap_now(v);
    pthread_mutex_unlock(&v->mu);
}

// `d` NULL: a replay (voodoo16_replay()), with no machine and no time -- a swap is done at once.
static void reg_write(struct voodoo16 *v, struct dos16 *d, unsigned chips, unsigned r, uint32_t data) {
    uint32_t init_enable = get32(v->cfg + 0x40);
    if (d) catch_up(d);
    if (r >= R_TMU_FIRST) {                             // the TMU's: one fitted
        if (chips & CHIP_TMU0) voodoo16_tmu_write(&v->tmu0, r, data);
        return;
    }
    if (voodoo16_render_write(v, chips, r, data)) return;
    if (!(chips & CHIP_FBI)) return;
    if (r >= R_FBIINIT4) __atomic_fetch_add(&v->picture_gen, 1, __ATOMIC_RELAXED);   // the video block: the picture may change
    switch (r) {
    case R_FBIINIT0: case R_FBIINIT1: case R_FBIINIT2: case R_FBIINIT3: case R_FBIINIT4:
        if (!(init_enable & 1)) return;                 // initEnable bit 0: the init registers writable
        v->reg[r] = data;
        if (r == R_FBIINIT1 || r == R_FBIINIT2) voodoo16_recompute_memory(v);
        return;
    case R_STATUS: case R_VRETRACE: return;
    case R_SWAP: swapbuffer(v, d, data); return;
    case R_DACDATA: dac_write(v, data); return;
    case R_CLUTDATA:
        if (!bits(v->reg[R_FBIINIT1], 8, 1) && bits(data, 24, 8) <= 32) v->clut[bits(data, 24, 8)] = data & 0xFFFFFF;
        return;
    case R_VSYNC: v->frame_end = 0;                     // a frame of another length (catch_up())
        // fall through
    default:
        v->reg[r] = data;
        return;
    }
}

// The register a window offset names, through the alternate map when fbiInit3 bit 0 asks (Glide's
// triangle setup registers, grouped start/dX/dY per parameter) -- MAME's alias().
static unsigned reg_of(const struct voodoo16 *v, uint32_t off) {
    unsigned r = off >> 2 & 0xFF;
    if (!(off & (1u << 21)) || !(v->reg[R_FBIINIT3] & 1) || r >= 0x40) return r;
    unsigned base = r & 0x20, k = r & 0x1F;
    if (k < 8) return r;
    k -= 8;
    return base + (k % 3 == 0 ? 0x08 : k % 3 == 1 ? 0x10 : 0x18) + k / 3;
}

// --- the linear frame buffer ---------------------------------------------------------------------

// A pixel of lfbMode's write format as ARGB (the alpha zaColor's top byte when the format has none)
// and a depth; how many pixels the dword holds. Formats 0-2 hold two 16-bit pixels, 4-5 one 32-bit,
// 12-14 a pixel and its depth, 15 two depths. Lanes (bits 9-10): ARGB, ABGR, RGBA, BGRA.
static int lfb_expand(const struct voodoo16 *v, uint32_t data, uint32_t argb[2], int has_rgb[2], int has_a[2],
                      uint16_t z[2], int has_z[2]) {
    uint32_t mode = v->reg[R_LFBMODE];
    unsigned fmt = bits(mode, 0, 4), lanes = bits(mode, 9, 2), alpha = v->reg[R_ZACOLOR] >> 24;
    z[0] = z[1] = (uint16_t)v->reg[R_ZACOLOR];
    has_rgb[0] = has_rgb[1] = has_a[0] = has_a[1] = has_z[0] = has_z[1] = 0;
    for (int p = 0; p < 2; p++) {
        uint32_t w = p ? data >> 16 : data & 0xFFFF;
        unsigned r, g, b, a = alpha;
        switch (fmt) {
        case 0: case 12:                                // 5-6-5
            r = bits(w, 11, 5), g = bits(w, 5, 6), b = bits(w, 0, 5);
            if (lanes & 1) { unsigned t = r; r = b; b = t; }
            argb[p] = a << 24 | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
            break;
        case 1: case 2: case 13: case 14:               // x-5-5-5 and 1-5-5-5
            if (fmt == 2 || fmt == 14) {
                a = bits(w, lanes >= 2 ? 0 : 15, 1) ? 0xFF : 0;
                has_a[p] = 1;
            }
            if (lanes >= 2) w >>= 1;
            r = bits(w, 10, 5), g = bits(w, 5, 5), b = bits(w, 0, 5);
            if (lanes & 1) { unsigned t = r; r = b; b = t; }
            argb[p] = a << 24 | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
            break;
        case 4: case 5: {                               // x-8-8-8 and 8-8-8-8
            uint32_t x = lanes >= 2 ? data >> 8 : data;
            if (fmt == 5) {
                a = lanes >= 2 ? data & 0xFF : data >> 24;
                has_a[0] = 1;
            }
            argb[0] = a << 24 | (lanes & 1 ? (x & 0xFF) << 16 | (x & 0xFF00) | (x >> 16 & 0xFF) : x & 0xFFFFFF);
            has_rgb[0] = 1;
            return 1;
        }
        case 15:                                        // depth only
            z[p] = (uint16_t)w;
            has_z[p] = 1;
            continue;
        default:
            return 0;
        }
        has_rgb[p] = 1;
        if (fmt >= 12) {                                // the depth in the high half: one pixel
            z[0] = (uint16_t)(data >> 16);
            has_z[0] = 1;
            return 1;
        }
    }
    return 2;
}

// An LFB write: byte offset `off` in the LFB's 4 MB, `data` the dword it lies in and `mask` its bytes.
// Written straight to the buffer lfbMode names, dithered as fbzMode says -- or, with lfbMode bit 8,
// through the pixel pipeline (voodoo16_raster.c).
static void lfb_write(struct voodoo16 *v, uint32_t off, uint32_t data, uint32_t mask) {
    uint32_t mode = v->reg[R_LFBMODE], fbzmode = v->reg[R_FBZMODE];
    if (bits(mode, 12, 1)) data = __builtin_bswap32(data), mask = __builtin_bswap32(mask);
    if (bits(mode, 11, 1)) data = data << 16 | data >> 16, mask = mask << 16 | mask >> 16;
    uint32_t argb[2] = {0, 0};                          // format 15 has no colour: black, as MAME's
    uint16_t z[2];
    int has_rgb[2], has_a[2], has_z[2];
    int n = lfb_expand(v, data, argb, has_rgb, has_a, z, has_z);
    if (!n) return;
    uint32_t pix = n == 2 ? (off & ~3u) >> 1 : off >> 2;    // the first pixel's index: 1024 a row
    unsigned x = pix & ((1u << LFB_STRIDE) - 1), y = pix >> LFB_STRIDE & 0x3FF;
    uint16_t *dst = voodoo16_buffer(v, bits(mode, 4, 2)), *aux = voodoo16_buffer(v, 2), *end = v->fb + FB_PIXELS;
    if (bits(mode, 8, 1)) {                             // the pixel pipeline: the rows fbzMode's origin names
        unsigned scry = bits(fbzmode, 17, 1) ? bits(v->reg[R_FBIINIT3], 22, 10) - y : y;
        if (!dst || scry > 1023) return;
        uint16_t *row = dst + scry * v->rowpixels, *zrow = aux ? aux + scry * v->rowpixels : 0;
        for (int p = 0; p < n; p++)
            if ((uint16_t)(mask >> 16 * p) || n == 1) voodoo16_lfb_pixel(v, row, zrow, (int)(x + p), (int)y, argb[p], z[p]);
        if (bits(mode, 4, 2) == 0) __atomic_fetch_add(&v->picture_gen, 1, __ATOMIC_RELEASE);   // the monitor's, written
        return;
    }
    if (bits(mode, 13, 1)) y = bits(v->reg[R_FBIINIT3], 22, 10) - y;   // the Y origin at the bottom
    unsigned fmt = bits(mode, 0, 4), raw565 = fmt == 0 && !(bits(mode, 9, 2) & 1);
    for (int p = 0; p < n; p++) {
        uint16_t half = (uint16_t)(mask >> 16 * p);
        if (!half && n == 2) continue;                  // a 16-bit store: its half only
        uint32_t at = y * v->rowpixels + x + p;
        if (n == 2 && half != 0xFFFF) {                 // a byte of a pixel (a byte store, a file read
            uint16_t word = (uint16_t)(data >> 16 * p); //   replayed): merged into what is there
            uint16_t *to = fmt == 15 ? aux : raw565 ? dst : 0;
            if (to && to + at < end) to[at] = (uint16_t)((to[at] & ~half) | (word & half));
            continue;
        }
        if (has_rgb[p] && dst && dst + at < end)
            dst[at] = voodoo16_dither(fbzmode, (int)(x + p), (int)y, argb[p] >> 16 & 0xFF, argb[p] >> 8 & 0xFF, argb[p] & 0xFF);
        if (!aux || aux + at >= end) continue;
        if (bits(fbzmode, 18, 1)) {                     // the aux buffer holds alpha
            if (has_a[p]) aux[at] = (uint16_t)(argb[p] >> 24);
        } else if (has_z[p]) {
            aux[at] = z[p];
        }
    }
    if (bits(mode, 4, 2) == 0) __atomic_fetch_add(&v->picture_gen, 1, __ATOMIC_RELEASE);   // the monitor's, written
}

static uint32_t lfb_read(struct voodoo16 *v, uint32_t off) {
    uint32_t mode = v->reg[R_LFBMODE], pix = (off & ~3u) >> 1;
    unsigned x = pix & ((1u << LFB_STRIDE) - 1), y = pix >> LFB_STRIDE & 0x3FF;
    if (bits(mode, 13, 1)) y = bits(v->reg[R_FBIINIT3], 22, 10) - y;
    uint16_t *src = voodoo16_buffer(v, bits(mode, 6, 2));
    uint32_t at = y * v->rowpixels + x;
    if (!src || src + at + 1 >= v->fb + FB_PIXELS) return 0xFFFFFFFFu;
    uint32_t data = src[at] | (uint32_t)src[at + 1] << 16;
    if (bits(mode, 15, 1)) data = data << 16 | data >> 16;
    if (bits(mode, 16, 1)) data = __builtin_bswap32(data);
    return data;
}

// --- the window ---------------------------------------------------------------------------------

static uint32_t win_rd(struct cpu16 *c, uint32_t at, unsigned size) {
    struct dos16 *d = c->user;
    struct voodoo16 *v = d->voodoo;
    if (!v) return 0xFFFFFFFFu;
    if ((at & 3) + size > 4) {                          // across two dwords: two PCI cycles, as the bus splits it
        unsigned lo = 4 - (at & 3);
        return win_rd(c, at, lo) | win_rd(c, at + lo, size - lo) << 8 * lo;
    }
    uint32_t off = at - g_win.off, shift = 8 * (off & 3), width = size >= 4 ? 0xFFFFFFFFu : (1u << 8 * size) - 1;
    uint32_t dword;
    if (off < 0x400000) {
        unsigned r = reg_of(v, off);
        if (v->threaded && r != R_STATUS && r != R_VRETRACE) flush(d);   // what the queued writes leave
        dword = reg_read(d, r);
        if (tracing()) fprintf(stderr, "3D rd %03x = %08x\n", reg_of(v, off) * 4, dword);
    }
    else if (off < 0x800000) {
        flush(d);                                       // the pixels as the queued drawing leaves them
        dword = lfb_read(v, off - 0x400000);
        if (tracing()) fprintf(stderr, "3D lfb rd %06x = %08x\n", off - 0x400000, dword);
    }
    else dword = 0xFFFFFFFFu;                           // texture memory is write only
    return dword >> shift & width;
}

// A write in the window, its offset decoded: a register (swizzled and aliased as the address says, a
// byte or word merged into what the register holds), the LFB, or texture memory.
static void do_write(struct voodoo16 *v, struct dos16 *d, uint32_t off, uint32_t data, uint32_t mask) {
    if (off < 0x400000) {
        unsigned chips = off >> 10 & 0xF, r = reg_of(v, off);
        if (!chips) chips = 0xF;
        if (off & (1u << 20) && v->reg[R_FBIINIT0] & 8) {   // the swizzled alias
            data = __builtin_bswap32(data);
            mask = __builtin_bswap32(mask);
        }
        if (mask != 0xFFFFFFFFu && r < R_TMU_FIRST) data = (v->reg[r] & ~mask) | data;   // a byte or word of one
        if (tracing()) fprintf(stderr, "3D wr %03x chips %x = %08x\n", r * 4, chips, data);
        reg_write(v, d, chips & (CHIP_FBI | CHIP_TMU0), r, data);
    } else if (off < 0x800000) {
        if (tracing())
            fprintf(stderr, "3D lfb wr %06x = %08x mask %08x\n", off - 0x400000, data, mask);
        lfb_write(v, off - 0x400000, data, mask);
    } else {
        voodoo16_texture_write(v, off - 0x800000, data, mask);
    }
}

// The writes queued behind a swap, run in order until another swap waits.
static void drain(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    v->draining = 1;
    while (v->fifo_head < v->fifo_len && !v->wait_left) {
        struct voodoo16_cmd c = v->fifo[v->fifo_head++];
        do_write(v, d, c.off, c.data, c.mask);
    }
    if (v->fifo_head == v->fifo_len) v->fifo_head = v->fifo_len = 0;
    v->draining = 0;
}

// The FIFO full (a program writing without ever reading status), or the LFB read: what the chip
// would make the CPU wait for, done now -- the swap, and the writes behind it.
static void flush(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    if (v->threaded) {                                  // the render thread idle, a waiting swap let go
        v->shown_due = v->retraces;
        if (__atomic_load_n(&v->ring_done, __ATOMIC_ACQUIRE) == v->ring_w) return;
        kick(v);
        __atomic_store_n(&v->force, 1, __ATOMIC_RELEASE);
        uint64_t t0 = mono_ns();
        pthread_mutex_lock(&v->mu);
        pthread_cond_broadcast(&v->cv_retrace);
        v->settling = 1;                                // woken as wait_settled() is, once the ring is empty
        while (__atomic_load_n(&v->ring_done, __ATOMIC_ACQUIRE) != v->ring_w) pthread_cond_wait(&v->cv_settled, &v->mu);
        v->settling = 0;
        pthread_mutex_unlock(&v->mu);
        __atomic_store_n(&v->force, 0, __ATOMIC_RELEASE);
        cpu_waited(d, t0);
        return;
    }
    for (unsigned guard = 0; v->wait_left && guard < 65536; guard++) {
        v->wait_left = 0;
        swap_now(v);
        drain(d);
    }
}

// A FIFO'd write handed to the render thread; the ring full, the CPU waits for room, as the chip's
// FIFO made it -- letting a waiting swap go, since only this thread counts the retraces it waits for.
// `now`: a command, which wakes it at once (kick()'s comment).
// ring_done is read only when done_seen says the ring is full (the struct's comment).
static void ring_push(struct dos16 *d, uint32_t off, uint32_t data, uint32_t mask, int now) {
    struct voodoo16 *v = d->voodoo;
    uint64_t w = v->ring_w;
    if (w - v->done_seen >= RING) v->done_seen = __atomic_load_n(&v->ring_done, __ATOMIC_ACQUIRE);
    if (w - v->done_seen >= RING) {
        kick(v);
        __atomic_store_n(&v->force, 1, __ATOMIC_RELEASE);
        pthread_mutex_lock(&v->mu);
        pthread_cond_broadcast(&v->cv_retrace);
        pthread_mutex_unlock(&v->mu);
        struct timespec ts = {0, 20000};
        uint64_t t0 = mono_ns();
        while (w - (v->done_seen = __atomic_load_n(&v->ring_done, __ATOMIC_ACQUIRE)) >= RING) nanosleep(&ts, 0);
        cpu_waited(d, t0);
        __atomic_store_n(&v->force, 0, __ATOMIC_RELEASE);
    }
    v->ring[w & (RING - 1)] = (struct voodoo16_cmd){off, data, mask};
    __atomic_store_n(&v->ring_w, w + 1, __ATOMIC_RELEASE);
    if (!now && (w + 1) % WAKE_BATCH) return;
    // A fence here and seq_cst on the render thread's side: one of us sees the other.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&v->sleeping, __ATOMIC_SEQ_CST)) {
        pthread_mutex_lock(&v->mu);
        pthread_cond_signal(&v->cv_work);
        pthread_mutex_unlock(&v->mu);
    }
}

static void *render_main(void *arg) {
    struct dos16 *d = arg;
    struct voodoo16 *v = d->voodoo;
    t_render = 1;
    for (;;) {
        uint64_t done = v->ring_done, w = __atomic_load_n(&v->ring_w, __ATOMIC_ACQUIRE);
        if (done == w) {
            uint64_t t0 = mono_ns();
            pthread_mutex_lock(&v->mu);
            __atomic_store_n(&v->sleeping, 1, __ATOMIC_SEQ_CST);
            if (v->settling) pthread_cond_signal(&v->cv_settled);
            while (__atomic_load_n(&v->ring_w, __ATOMIC_SEQ_CST) == v->ring_done && !v->quit)
                pthread_cond_wait(&v->cv_work, &v->mu);
            __atomic_store_n(&v->sleeping, 0, __ATOMIC_SEQ_CST);
            int quit = v->quit;
            pthread_mutex_unlock(&v->mu);
            uint64_t idle = mono_ns() - t0;
            v->frame_idle_ns += idle;
            __atomic_fetch_add(&v->idle_ns, idle, __ATOMIC_RELAXED);
            if (quit) return 0;
            continue;
        }
        for (; done != w; done++) {
            const struct voodoo16_cmd *c = &v->ring[done & (RING - 1)];
            do_write(v, d, c->off, c->data, c->mask);
            __atomic_store_n(&v->ring_done, done + 1, __ATOMIC_RELEASE);
        }
    }
}

static void render_start(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    v->ring = malloc(RING * sizeof *v->ring);
    if (!v->ring) return;                               // no room: drawn on the CPU thread
    pthread_mutex_init(&v->mu, 0);
    pthread_cond_init(&v->cv_work, 0);
    pthread_cond_init(&v->cv_retrace, 0);
    pthread_cond_init(&v->cv_settled, 0);
    v->threaded = 1;
    voodoo16_split_start(v);                            // big triangles on a second thread (none: one does) --
                                                        //   before the render thread, which reads `split`
    if (pthread_create(&v->thread, 0, render_main, d) != 0) {
        v->threaded = 0;
        voodoo16_split_stop(v);
        pthread_cond_destroy(&v->cv_work);
        pthread_cond_destroy(&v->cv_retrace);
        pthread_cond_destroy(&v->cv_settled);
        pthread_mutex_destroy(&v->mu);
        free(v->ring);
        v->ring = 0;
    }
}

static void render_stop(struct voodoo16 *v) {
    if (!v->threaded) return;
    pthread_mutex_lock(&v->mu);
    v->quit = 1;
    pthread_cond_broadcast(&v->cv_work);
    pthread_cond_broadcast(&v->cv_retrace);
    pthread_mutex_unlock(&v->mu);
    pthread_join(v->thread, 0);
    pthread_cond_destroy(&v->cv_work);
    pthread_cond_destroy(&v->cv_retrace);
    pthread_cond_destroy(&v->cv_settled);
    pthread_mutex_destroy(&v->mu);
    free(v->ring);
    v->ring = 0;
    v->threaded = 0;
}

// The window's registers that bypass the FIFO: the init, video and DAC block (0x200-0x2FF).
static int bypasses_fifo(uint32_t off) { return off < 0x400000 && (off >> 2 & 0xFF) >= 0x80 && (off >> 2 & 0xFF) < 0xC0; }

static void win_wr(struct cpu16 *c, uint32_t at, uint32_t val, unsigned size) {
    struct dos16 *d = c->user;
    struct voodoo16 *v = d->voodoo;
    if (!v) return;
    if ((at & 3) + size > 4) {
        unsigned lo = 4 - (at & 3);
        win_wr(c, at, val & ((1u << 8 * lo) - 1), lo);
        win_wr(c, at + lo, val >> 8 * lo, size - lo);
        return;
    }
    uint32_t off = at - g_win.off, shift = 8 * (off & 3), width = size >= 4 ? 0xFFFFFFFFu : (1u << 8 * size) - 1;
    uint32_t data = val << shift, mask = width << shift;
    if (voodoo16_record) {
        uint32_t rec[3] = {off, data, mask};
        fwrite(rec, sizeof rec, 1, voodoo16_record);
    }
    catch_up(d);
    v->polls = 0;
    unsigned chips = off >> 10 & 0xF, to = off < 0x400000 ? reg_of(v, off) : 0;
    if (to == R_SWAP && (!chips || chips & CHIP_FBI)) {
        __atomic_fetch_add(&v->swaps_pending, 1, __ATOMIC_RELAXED);   // counted as it arrives, queued or not
        if (v->threaded && (data & 1)) {
            v->shown_n = bits(data, 1, 8) ? bits(data, 1, 8) : 1;
            v->shown_due = v->retraces + shown_wait(v) + v->shown_n;
        }
    }
    if (v->threaded) {
        if (bypasses_fifo(off)) {                       // the init and video block: the chip idle first
            unsigned r = off >> 2 & 0xFF;
            if (r != R_CLUTDATA && r != R_DACDATA) flush(d);
            do_write(d->voodoo, d, off, data, mask);
        } else {
            ring_push(d, off, data, mask, to == R_TRIANGLE || to == R_FTRIANGLE || to == R_NOP || to == R_FASTFILL ||
                                          to == R_SWAP);
        }
        return;
    }
    if (!v->wait_left || bypasses_fifo(off)) {
        do_write(d->voodoo, d, off, data, mask);
        return;
    }
    if (v->fifo_len - v->fifo_head >= FIFO_MAX) {       // full: the CPU would wait for the swap
        flush(d);
        do_write(d->voodoo, d, off, data, mask);
        return;
    }
    if (v->fifo_len == v->fifo_cap) {
        if (v->fifo_head) {                             // room at the front: moved down
            memmove(v->fifo, v->fifo + v->fifo_head, (v->fifo_len - v->fifo_head) * sizeof *v->fifo);
            v->fifo_len -= v->fifo_head;
            v->fifo_head = 0;
        }
        if (v->fifo_len == v->fifo_cap) {
            unsigned cap = v->fifo_cap ? v->fifo_cap * 2 : 1024;
            struct voodoo16_cmd *q = realloc(v->fifo, cap * sizeof *q);
            if (!q) {                                   // no room to hold it: the swap done now instead
                flush(d);
                do_write(d->voodoo, d, off, data, mask);
                return;
            }
            v->fifo = q;
            v->fifo_cap = cap;
        }
    }
    v->fifo[v->fifo_len++] = (struct voodoo16_cmd){off, data, mask};
}

// --- PCI configuration ---------------------------------------------------------------------------

uint32_t voodoo16_cfg_read(struct dos16 *d, unsigned reg) {
    struct voodoo16 *v = d->voodoo;
    if (tracing()) fprintf(stderr, "3D cfg rd %02x\n", reg);
    if (reg == CFG_BAR0 && v->bar_sizing) return 0xFF000008u;   // 16 MB, prefetchable, anywhere in 32 bits
    return get32(v->cfg + reg);
}

void voodoo16_cfg_write(struct dos16 *d, unsigned reg, uint32_t val, uint32_t mask) {
    struct voodoo16 *v = d->voodoo;
    uint32_t old = get32(v->cfg + reg), now = (old & ~mask) | (val & mask);
    if (tracing()) fprintf(stderr, "3D cfg wr %02x = %08x mask %08x\n", reg, val, mask);
    if (voodoo16_record && reg >= 0x40 && reg <= 0x48) {   // initEnable and the snoops: what drawing reads
        uint32_t rec[3] = {0xFF000000u | reg, val, mask};
        fwrite(rec, sizeof rec, 1, voodoo16_record);
    }
    switch (reg) {
    case 0x04:                                          // the command register: memory space only
        put32(v->cfg + reg, (old & 0xFFFF0000u) | (now & 0x0002));
        return;
    case CFG_BAR0:                                      // sized, never moved: the window is the arena's
        v->bar_sizing = (now & 0xFF000000u) == 0xFF000000u && (now & ~0xFu) != g_win.off;
        return;
    case 0x0C:
        put32(v->cfg + reg, (old & ~0xFFu) | (now & 0xFF));   // the cache line size
        return;
    case 0x3C:
        put32(v->cfg + reg, (old & ~0xFFu) | (now & 0xFF));   // the interrupt line
        return;
    case 0x40: case 0x44: case 0x48:                    // initEnable, busSnoop0, busSnoop1
        put32(v->cfg + reg, now);
        return;
    default:
        return;
    }
}

// --- the machine ---------------------------------------------------------------------------------

int voodoo16_install(struct dos16 *d) {
    if (d->voodoo) return 0;
    if (!g_win.tried) {
        g_win.tried = 1;
        g_win.at = lin16_take_top(VOODOO16_WINDOW, VOODOO16_WINDOW);   // on its own size, as a BAR is
        if (g_win.at) g_win.off = (uint32_t)(g_win.at - d->mem);
    } else if (g_win.at && lin16_take_at(g_win.off, VOODOO16_WINDOW) < 0) {
        return -1;                                      // a restored snapshot's memory lies there now
    }
    if (!g_win.at) return -1;
    struct voodoo16 *v = voodoo16_chip_new();
    if (!v) return -1;
    put32(v->cfg + 0x00, 0x0001121Au);                  // 3dfx, Voodoo Graphics
    put32(v->cfg + 0x08, 0x00000002u);                  // revision 2, class 0: a device from before classes
    put32(v->cfg + CFG_BAR0, g_win.off | 8);
    put32(v->cfg + 0x3C, 0x0000010Bu);                  // INTA#, IRQ 11 (nothing raises it)
    d->voodoo = v;
    if (voodoo16_threads) render_start(d);
    struct cpu16_mmio *m = &d->cpu.mmio[CPU16_MMIO_3D];
    m->rd = win_rd;
    m->wr = win_wr;
    cpu16_set_mmio(&d->cpu, CPU16_MMIO_3D, g_win.off, VOODOO16_WINDOW);
    return 0;
}

void voodoo16_free(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    if (!v) return;
    cpu16_set_mmio(&d->cpu, CPU16_MMIO_3D, 0, 0);
    render_stop(v);
    voodoo16_chip_free(v);
    d->voodoo = 0;
}

// --- snapshots -----------------------------------------------------------------------------------

// The chip's own state from `src` into `dst`: configuration, registers, iterators, tables, the buffer
// layout, the swaps owed -- never a pointer, a thread or --stats' counts. The texture is recomputed from
// the TMU's registers when next drawn.
static void copy_chip(struct voodoo16 *dst, const struct voodoo16 *src) {
    memcpy(dst->cfg, src->cfg, sizeof dst->cfg);
    dst->bar_sizing = src->bar_sizing;
    memcpy(dst->reg, src->reg, sizeof dst->reg);
    dst->w = src->w;
    dst->dwdx = src->dwdx;
    dst->dwdy = src->dwdy;
    uint8_t *ram = dst->tmu0.ram;
    dst->tmu0 = src->tmu0;
    dst->tmu0.ram = ram;
    dst->tmu0.tex = (struct voodoo16_tex){ 0 };
    dst->tmu0.tex_dirty = 1;
    memcpy(dst->fogblend, src->fogblend, sizeof dst->fogblend);
    memcpy(dst->fogdelta, src->fogdelta, sizeof dst->fogdelta);
    memcpy(dst->dac_reg, src->dac_reg, sizeof dst->dac_reg);
    dst->dac_read = src->dac_read;
    memcpy(dst->clut, src->clut, sizeof dst->clut);
    memcpy(dst->rgb, src->rgb, sizeof dst->rgb);
    dst->aux = src->aux;
    dst->rowpixels = src->rowpixels;
    dst->front = src->front;
    dst->back = src->back;
    dst->swaps_pending = src->swaps_pending;
    dst->frame_seen = src->frame_seen;
    dst->polls = src->polls;
    dst->shown_n = src->shown_n ? src->shown_n : 1;                        // counted from a machine's first retrace: what is left of them
    dst->shown_due = dst->retraces + shown_wait(src);
    dst->swap_due = dst->retraces + (src->swap_due > src->retraces ? src->swap_due - src->retraces : 0);
}

// The render thread through all it was handed -- or parked at a swap whose retrace has yet to come,
// which only the CPU thread (the caller) can bring: the swap at ring_done, and what follows it unrun.
static int quiet(struct voodoo16 *v) {
    if (__atomic_load_n(&v->ring_done, __ATOMIC_ACQUIRE) == v->ring_w) return 1;
    if (!__atomic_load_n(&v->parked, __ATOMIC_ACQUIRE)) return 0;
    pthread_mutex_lock(&v->mu);
    int q = v->parked && v->retraces < v->park_until;
    pthread_mutex_unlock(&v->mu);
    return q;
}

// "VOOD": whether a card is fitted, its window, the chip, its two memories, and a swap still waiting
// for the retrace with the writes queued behind it -- saved as they are, not done early, so the
// restored machine shows the same frames at the same retraces. Drawn on a thread or not, the queue is
// saved one way: the retraces the swap still waits for, then the writes after it.
void voodoo16_snap_save(struct dos16 *d, struct snap16_w *w) {
    struct voodoo16 *v = d->voodoo;
    snap16_tag(w, "VOOD");
    snap16_u32(w, v != 0);
    if (!v) return;
    uint32_t left = v->wait_left, nq = v->fifo_len - v->fifo_head;
    const struct voodoo16_cmd *q = v->fifo + v->fifo_head;
    struct voodoo16_cmd *held = 0;
    if (v->threaded) {
        struct timespec ts = { 0, 20000 };
        kick(v);
        while (!quiet(v)) nanosleep(&ts, 0);
        uint64_t done = v->ring_done;
        left = nq = 0;
        if (done != v->ring_w) {
            left = (uint32_t)(v->park_until - v->retraces);
            nq = (uint32_t)(v->ring_w - done - 1);
            if (!(held = malloc((nq ? nq : 1) * sizeof *held))) {
                snap16_fail(w, "no memory for the 3D card's queue");
                return;
            }
            for (uint32_t i = 0; i < nq; i++) held[i] = v->ring[(done + 1 + i) & (RING - 1)];
            q = held;
        }
    }
    struct voodoo16 *t = calloc(1, sizeof *t);
    if (!t) {
        free(held);
        snap16_fail(w, "no memory for the 3D card");
        return;
    }
    copy_chip(t, v);
    snap16_u32(w, g_win.off);
    snap16_u32(w, sizeof *t);
    snap16_put(w, t, sizeof *t);
    free(t);
    snap16_put(w, v->fb, FB_BYTES);
    snap16_put(w, v->tmu0.ram, TMU_BYTES);
    snap16_u32(w, left);
    snap16_u32(w, nq);
    snap16_put(w, q, nq * sizeof *q);
    free(held);
}

// The card fitted again at the snapshot's window (restore()'s fresh machine has none), the chip's state
// over its power-on one, and the waiting swap and its queue handed to whichever draws: the render
// thread through its ring, or the CPU thread's FIFO.
int voodoo16_snap_load(struct dos16 *d, struct snap16_r *r) {
    if (snap16_rtag(r, "VOOD") < 0) return -1;
    uint32_t has = snap16_ru32(r);
    if (r->err || !has) return r->err ? -1 : 0;
    uint32_t off = snap16_ru32(r);
    if (snap16_rsize(r, sizeof(struct voodoo16), "the 3D card") < 0) return -1;
    if ((off & 0xFFF) || off > d->cpu.lin_size || VOODOO16_WINDOW > d->cpu.lin_size - off) {
        snap16_bad(r, "the 3D card's window is outside its memory");
        return -1;
    }
    g_win.tried = 1;                                    // the snapshot's window, wherever this process put its own
    g_win.at = d->mem + off;
    g_win.off = off;
    voodoo16_free(d);
    struct voodoo16 *t = malloc(sizeof *t);
    if (!t || voodoo16_install(d) < 0) {
        free(t);
        snap16_bad(r, "no memory for the 3D card");
        return -1;
    }
    struct voodoo16 *v = d->voodoo;
    snap16_get(r, t, sizeof *t);
    copy_chip(v, t);
    snap16_get(r, v->fb, FB_BYTES);
    snap16_get(r, v->tmu0.ram, TMU_BYTES);
    if (voodoo16_record && !r->err) {                   // the state the writes after it start from
        uint32_t rec[3] = {VOODOO16_REC_STATE, sizeof *t, 0};
        copy_chip(t, v);
        fwrite(rec, sizeof rec, 1, voodoo16_record);
        fwrite(t, sizeof *t, 1, voodoo16_record);
        fwrite(v->fb, FB_BYTES, 1, voodoo16_record);
        fwrite(v->tmu0.ram, TMU_BYTES, 1, voodoo16_record);
    }
    free(t);
    uint32_t left = snap16_ru32(r), nq = snap16_ru32(r);
    if (r->err) return -1;
    if (left > 0xFF || (nq && !left) || nq > RING || nq > (r->n - r->at) / sizeof(struct voodoo16_cmd)) {
        snap16_bad(r, "the 3D card's queue is damaged");
        return -1;
    }
    struct voodoo16_cmd *q = malloc((nq ? nq : 1) * sizeof *q);
    if (!q) {
        snap16_bad(r, "no memory for the 3D card's queue");
        return -1;
    }
    snap16_get(r, q, nq * sizeof *q);
    for (uint32_t i = 0; i < nq && !r->err; i++)
        if (q[i].off >= VOODOO16_WINDOW) snap16_bad(r, "the 3D card's queue is damaged");
    if (r->err) {
        free(q);
        return -1;
    }
    if (voodoo16_record) {                              // the queue as the writes it is: a replay swaps at once
        uint32_t rec[3] = {R_SWAP * 4, 1u | left << 1, 0xFFFFFFFFu};
        if (left) fwrite(rec, sizeof rec, 1, voodoo16_record);
        for (uint32_t i = 0; i < nq; i++) {
            uint32_t w[3] = {q[i].off, q[i].data, q[i].mask};
            fwrite(w, sizeof w, 1, voodoo16_record);
        }
    }
    if (v->threaded) {                                  // the swap again, waiting what it had left; swaps_pending counted it
        if (left) ring_push(d, R_SWAP * 4, 1u | left << 1, 0xFFFFFFFFu, 1);
        for (uint32_t i = 0; i < nq; i++) ring_push(d, q[i].off, q[i].data, q[i].mask, 0);
        kick(v);
        free(q);
    } else {
        v->wait_left = left;
        v->fifo = q;
        v->fifo_cap = nq ? nq : 1;
        v->fifo_len = nq;
        v->fifo_head = 0;
    }
    __atomic_fetch_add(&v->picture_gen, 1, __ATOMIC_RELEASE);
    return 0;
}

// --- the picture ---------------------------------------------------------------------------------

// Everything handed to the card drawn (a waiting swap let go): the end of a run's picture and counts.
void voodoo16_settle(struct dos16 *d) {
    if (d->voodoo) flush(d);
}

void voodoo16_report_missed(struct dos16 *d, const char *exe, const char *path) {
    voodoo16_settle(d);                                 // the tally is the drawing thread's until then
    if (!d->voodoo || !(d->voodoo->table_pixels + d->voodoo->generic_pixels)) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    voodoo16_write_missed(d->voodoo, exe, f);
    fclose(f);
}

// A recorded write replayed into a chip with no machine (dos16_check voodoo-replay): a window offset,
// or 0xFF000000 | a configuration register.
void voodoo16_replay(struct voodoo16 *v, uint32_t off, uint32_t data, uint32_t mask) {
    if (off >> 24 == 0xFF) {
        unsigned reg = off & 0xFC;
        uint32_t old = get32(v->cfg + reg);
        put32(v->cfg + reg, (old & ~mask) | (data & mask));
        return;
    }
    do_write(v, 0, off, data, mask);
}

int voodoo16_replay_state(struct voodoo16 *v, FILE *f, uint32_t size) {
    struct voodoo16 *t = size == sizeof *t ? malloc(sizeof *t) : 0;
    if (!t) return -1;
    if (fread(t, sizeof *t, 1, f) != 1 || fread(v->fb, FB_BYTES, 1, f) != 1 || fread(v->tmu0.ram, TMU_BYTES, 1, f) != 1) {
        free(t);
        return -1;
    }
    copy_chip(v, t);
    free(t);
    return 0;
}

void voodoo16_counts(const struct dos16 *d, struct voodoo16_counts *c) {
    const struct voodoo16 *v = d->voodoo;
    if (!v) {
        memset(c, 0, sizeof *c);
        return;
    }
    *c = (struct voodoo16_counts){__atomic_load_n(&v->swaps, __ATOMIC_RELAXED),
                                  __atomic_load_n(&v->triangles, __ATOMIC_RELAXED),
                                  __atomic_load_n(&v->pixels, __ATOMIC_RELAXED),
                                  __atomic_load_n(&v->draw_tsc, __ATOMIC_RELAXED),
                                  __atomic_load_n(&v->picture_gen, __ATOMIC_ACQUIRE),
                                  v->cpu_wait_ns, v->cpu_waits,
                                  __atomic_load_n(&v->park_ns, __ATOMIC_RELAXED),
                                  __atomic_load_n(&v->idle_ns, __ATOMIC_RELAXED), {0}, {0},
                                  __atomic_load_n(&v->table_pixels, __ATOMIC_RELAXED),
                                  __atomic_load_n(&v->generic_pixels, __ATOMIC_RELAXED),
                                  __atomic_load_n(&v->early, __ATOMIC_RELAXED)};
    for (int i = 0; i < VOODOO16_FRAME_BUCKETS; i++) c->frame_hist[i] = __atomic_load_n(&v->frame_hist[i], __ATOMIC_RELAXED);
    for (int i = 0; i < VOODOO16_BUSY_BUCKETS; i++) c->busy_hist[i] = __atomic_load_n(&v->busy_hist[i], __ATOMIC_RELAXED);
}

// The pass-through cable: fbiInit0 bit 0 puts the card's output on the monitor, the VGA's off.
int voodoo16_showing(const struct dos16 *d) {
    const struct voodoo16 *v = d->voodoo;
    return v && (v->reg[R_FBIINIT0] & 1) && v->rowpixels && bits(v->reg[R_VIDEODIM], 0, 10);
}

// videoDimensions' width field is the last visible pixel (Glide writes the width less one), its height
// field the line count.
static unsigned visible_width(const struct voodoo16 *v) { return bits(v->reg[R_VIDEODIM], 0, 10) + 1; }

// The front buffer as the RAMDAC shows it: each 5-6-5 component through the CLUT's 33 entries,
// interpolated between the two either side (MAME's pens), and software blank (fbiInit1 bit 12) black.
void voodoo16_snapshot(const struct dos16 *d, struct dos16_screen *s) {
    const struct voodoo16 *v = d->voodoo;
    unsigned w = visible_width(v), h = visible_lines(v);
    if ((uint64_t)w * h > DOS16_GFX_MAX) h = DOS16_GFX_MAX / w;
    s->gfx = 2;
    s->w = (uint16_t)w;
    s->h = (uint16_t)h;
    s->colours = 65536;
    memcpy(s->card, "3dfx", 5);
    uint8_t lut[3][64];
    for (unsigned k = 0; k < 64; k++)
        for (int ch = 0; ch < 3; ch++) {
            unsigned n = ch == 1 ? 6 : 5, raw = k & ((1u << n) - 1);
            unsigned c = n == 5 ? (raw << 3 | raw >> 2) : (raw << 2 | raw >> 4), i = c >> 3, f = c & 7;
            unsigned sh = ch == 0 ? 16 : ch == 1 ? 8 : 0;
            unsigned a = v->clut[i] >> sh & 0xFF, b = v->clut[i < 32 ? i + 1 : 32] >> sh & 0xFF;
            lut[ch][k] = (uint8_t)((a * (8 - f) + b * f) >> 3);
        }
    // No swap while the picture is copied: the render thread's next clear would go into it.
    if (v->threaded) pthread_mutex_lock(&d->voodoo->mu);
    uint32_t start = v->rgb[__atomic_load_n(&v->front, __ATOMIC_ACQUIRE)];
    int blank = bits(v->reg[R_FBIINIT1], 12, 1) || start == ~0u;
    for (unsigned y = 0; y < h; y++) {
        uint32_t *o = s->rgb + y * w;
        for (unsigned x = 0; x < w; x++) {
            uint32_t at = start + y * v->rowpixels + x;
            uint16_t px = blank || at >= FB_PIXELS ? 0 : v->fb[at];
            o[x] = blank ? 0 : (uint32_t)lut[0][px >> 11] << 16 | (uint32_t)lut[1][px >> 5 & 63] << 8 | lut[2][px & 31];
        }
    }
    if (v->threaded) pthread_mutex_unlock(&d->voodoo->mu);
}

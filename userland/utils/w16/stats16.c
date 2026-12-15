// stats16.c -- `w16 --stats FILE`: where a program's time goes, rewritten every few seconds and at
// its end. The program's own instructions against the time inside each module's calls (USER, GDI,
// KERNEL, ...) and DOS/DPMI's interrupts, MIPS over the wall clock and over the program's own
// time, and what the JIT did (jit16.h). What the 2026-11-15 timing build measured, kept as a switch
// so the build that is published is the build that is measured.
//
// THE TIME IS EXCLUSIVE: a stack of who is running -- the program, a module's call, an interrupt
// -- and a window procedure the program gave USER, called back from inside DispatchMessage, is
// the program's again (w16_stats_enter(W16_STATS_OWN)). THE CLOCK IS THE TSC, calibrated against
// CLOCK_MONOTONIC: a call into Windows is a few hundred nanoseconds, and a clock_gettime() around
// each would be most of what it measured.
#include "w16_internal.h"                 // the w16_stats_* declarations
#include "jit16.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define STATS_EVERY_S 5
#define DEPTH 64                          // nested calls and callbacks; deeper ones are not split

int g_w16_stats_on;
uint64_t g_w16_stats_pictures, g_w16_stats_emulated_ms;
uint64_t g_w16_stats_3d_swaps, g_w16_stats_3d_triangles, g_w16_stats_3d_pixels, g_w16_stats_3d_draw_tsc;
uint64_t g_w16_stats_3d_table_pixels, g_w16_stats_3d_generic_pixels;
uint64_t g_w16_stats_3d_wait_ns, g_w16_stats_3d_waits, g_w16_stats_3d_park_ns, g_w16_stats_3d_idle_ns;
uint64_t g_w16_stats_3d_frames[5], g_w16_stats_3d_busy[7];
uint64_t g_w16_stats_run_ns, g_w16_stats_slow_ms, g_w16_stats_cycles, g_w16_stats_idle;
uint64_t g_w16_stats_pace_down, g_w16_stats_pace_up, g_w16_stats_pace_kept, g_w16_stats_pace_late;
uint64_t g_w16_stats_let_go, g_w16_stats_let_go_ns;
uint64_t g_w16_stats_ms_hist[5], g_w16_stats_ms_max_ns;
uint32_t g_w16_stats_ms_max_ip;
uint16_t g_w16_stats_ms_max_cs;
static FILE *g_f;
static const char *g_path;
static uint64_t g_t0, g_ref_tsc, g_mark;
static double g_ref_s;
// A row's name is COPIED: a module's name lives in w->thunks, which grows by realloc as modules load.
// One row per module the program calls, grown as they appear.
struct row { char name[16]; uint64_t tsc, calls; };
static struct row *g_row;
static int g_nrow, g_caprow, g_cur, g_stack[DEPTH], g_depth;

static uint64_t tsc(void) { return __builtin_ia32_rdtsc(); }
static double mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

int w16_stats_open(const char *path) {
    g_f = fopen(path, "w");
    if (!g_f) return -1;
    g_path = path;
    g_ref_s = mono();
    g_t0 = g_ref_tsc = g_mark = tsc();
    g_caprow = 16;
    if (!(g_row = calloc((size_t)g_caprow, sizeof *g_row))) { fclose(g_f); g_f = 0; return -1; }
    snprintf(g_row[0].name, sizeof g_row[0].name, "%s", W16_STATS_OWN);
    snprintf(g_row[1].name, sizeof g_row[1].name, "%s", W16_STATS_INT);
    g_nrow = 2;
    g_cur = 0;
    g_w16_stats_on = 1;
    return 0;
}

static int row_of(const char *name) {
    for (int i = 0; i < g_nrow; i++)
        if (!strncmp(g_row[i].name, name, sizeof g_row[i].name - 1)) return i;
    if (g_nrow == g_caprow) {
        struct row *n = realloc(g_row, sizeof *g_row * (size_t)g_caprow * 2);
        if (!n) return 0;                        // no memory: charged to the program's own row
        g_row = n;
        g_caprow *= 2;
    }
    memset(&g_row[g_nrow], 0, sizeof g_row[g_nrow]);
    snprintf(g_row[g_nrow].name, sizeof g_row[g_nrow].name, "%s", name);
    return g_nrow++;
}

void w16_stats_enter(const char *name) {
    if (!g_f) return;
    uint64_t now = tsc();
    g_row[g_cur].tsc += now - g_mark;
    g_mark = now;
    if (g_depth < DEPTH) g_stack[g_depth] = g_cur;
    g_depth++;
    g_cur = row_of(name);
    g_row[g_cur].calls++;
}

void w16_stats_leave(void) {
    if (!g_f || !g_depth) return;
    uint64_t now = tsc();
    g_row[g_cur].tsc += now - g_mark;
    g_mark = now;
    g_depth--;
    if (g_depth < DEPTH) g_cur = g_stack[g_depth];
}

static void write_all(struct cpu16 *c, const char *when) {
    uint64_t now = tsc();
    g_row[g_cur].tsc += now - g_mark;            // what is running now, up to now
    g_mark = now;
    double s = mono() - g_ref_s;
    if (s < 0.5) return;
    double hz = (double)(now - g_ref_tsc) / s;   // the TSC's rate over the whole run
    double wall = (double)(now - g_t0) / hz, own = (double)g_row[0].tsc / hz;
    if (!freopen(g_path, "w", g_f)) { g_f = 0; return; }
    fprintf(g_f, "w16 stats (%s): %.1f s, %llu instructions\n", when, wall, (unsigned long long)c->steps);
    fprintf(g_f, "MIPS %.1f over the wall clock, %.1f over the program's own time\n",
            (double)c->steps / wall / 1e6, own > 0 ? (double)c->steps / own / 1e6 : 0.0);
    if (g_w16_stats_emulated_ms)                 // a DOS program's machine: how its own clock kept up
        fprintf(g_f, "machine: %.1f s emulated (%.0f%% of the wall clock), %llu pictures changed (%.1f a second)\n",
                (double)g_w16_stats_emulated_ms / 1000, 100 * (double)g_w16_stats_emulated_ms / 1000 / wall,
                (unsigned long long)g_w16_stats_pictures, (double)g_w16_stats_pictures / wall);
    if (g_w16_stats_3d_swaps || g_w16_stats_3d_triangles)   // a 3D card: its frames and its drawing's share
        fprintf(g_f, "3d card: %llu frames (%.1f a second), %llu triangles (%.0f a second), %.1f M pixels a second, "
                     "drawing %.1f s (%.0f%% of the wall clock), %.0f%% of pixels in compiled modes\n",
                (unsigned long long)g_w16_stats_3d_swaps, (double)g_w16_stats_3d_swaps / wall,
                (unsigned long long)g_w16_stats_3d_triangles, (double)g_w16_stats_3d_triangles / wall,
                (double)g_w16_stats_3d_pixels / wall / 1e6, (double)g_w16_stats_3d_draw_tsc / hz,
                100 * (double)g_w16_stats_3d_draw_tsc / hz / wall,
                g_w16_stats_3d_table_pixels + g_w16_stats_3d_generic_pixels
                    ? 100 * (double)g_w16_stats_3d_table_pixels /
                          (double)(g_w16_stats_3d_table_pixels + g_w16_stats_3d_generic_pixels)
                    : 0.0);
    if (g_w16_stats_3d_swaps) {
        const uint64_t *f = g_w16_stats_3d_frames, *b = g_w16_stats_3d_busy;
        fprintf(g_f, "3d card: the CPU waited for it %.1f s (%llu times); its thread parked at a retrace %.1f s, "
                     "idle %.1f s\n", (double)g_w16_stats_3d_wait_ns / 1e9, (unsigned long long)g_w16_stats_3d_waits,
                (double)g_w16_stats_3d_park_ns / 1e9, (double)g_w16_stats_3d_idle_ns / 1e9);
        fprintf(g_f, "3d card: frames lasting 1, 2, 3, 4 and more retraces: %llu %llu %llu %llu %llu; drawing up to "
                     "20, 25, 30, 33, 40, 50 ms and longer: %llu %llu %llu %llu %llu %llu %llu\n",
                (unsigned long long)f[0], (unsigned long long)f[1], (unsigned long long)f[2],
                (unsigned long long)f[3], (unsigned long long)f[4], (unsigned long long)b[0],
                (unsigned long long)b[1], (unsigned long long)b[2], (unsigned long long)b[3],
                (unsigned long long)b[4], (unsigned long long)b[5], (unsigned long long)b[6]);
    }
    if (g_w16_stats_emulated_ms)
        fprintf(g_f, "machine: its milliseconds took %.1f s to run (%.0f%% over a wall millisecond), "
                     "%.0f instructions each (%.0f%% halted)\n", (double)g_w16_stats_run_ns / 1e9,
                100 * (double)g_w16_stats_slow_ms / (double)g_w16_stats_emulated_ms,
                (double)g_w16_stats_cycles / (double)g_w16_stats_emulated_ms,
                g_w16_stats_cycles ? 100 * (double)g_w16_stats_idle / (double)g_w16_stats_cycles : 0.0);
    if (g_w16_stats_emulated_ms)
        fprintf(g_f, "machine: pacing %llu windows lowered the count, %llu raised it, %llu kept it (%llu late); "
                     "fell too far behind %llu times, %.1f s let go\n",
                (unsigned long long)g_w16_stats_pace_down, (unsigned long long)g_w16_stats_pace_up,
                (unsigned long long)g_w16_stats_pace_kept, (unsigned long long)g_w16_stats_pace_late,
                (unsigned long long)g_w16_stats_let_go, (double)g_w16_stats_let_go_ns / 1e9);
    if (g_w16_stats_emulated_ms)
        fprintf(g_f, "machine: milliseconds that ran in up to 1, 5, 20, 100 ms and longer: %llu %llu %llu %llu %llu; "
                     "the longest %.1f ms, from %04x:%08x\n",
                (unsigned long long)g_w16_stats_ms_hist[0], (unsigned long long)g_w16_stats_ms_hist[1],
                (unsigned long long)g_w16_stats_ms_hist[2], (unsigned long long)g_w16_stats_ms_hist[3],
                (unsigned long long)g_w16_stats_ms_hist[4], (double)g_w16_stats_ms_max_ns / 1e6,
                g_w16_stats_ms_max_cs, (unsigned)g_w16_stats_ms_max_ip);
    for (int i = 0; i < g_nrow; i++) {
        double t = (double)g_row[i].tsc / hz;
        fprintf(g_f, "%-10s %8.2f s  %5.1f%%", g_row[i].name, t, 100 * t / wall);
        if (i) fprintf(g_f, "  %llu %s", (unsigned long long)g_row[i].calls, i == 1 ? "interrupts" : "calls");
        fprintf(g_f, "\n");
    }
    const struct jit16_stats *j = jit16_stats(c);
    if (!j) {
        fprintf(g_f, "jit: off\n");
    } else {
        fprintf(g_f, "jit: %llu blocks of %llu instructions, %llu KiB of code; %.1f%% of instructions run "
                     "translated\n", (unsigned long long)j->blocks, (unsigned long long)j->insns,
                (unsigned long long)(j->code_bytes >> 10),
                c->steps ? 100.0 * (double)j->run_insns / (double)c->steps : 0.0);
        uint64_t calls = 0;
        for (int k = 0; k < 512; k++) calls += j->callout[k];
        fprintf(g_f, "jit: %llu dispatcher runs, %llu ended, %llu left early, %llu refused, "
                     "%llu invalidated, %llu flushes, %llu segment changes\n",
                (unsigned long long)j->runs, (unsigned long long)j->exit_end, (unsigned long long)j->exit_slow,
                (unsigned long long)j->refused, (unsigned long long)j->invalidated, (unsigned long long)j->flushes,
                (unsigned long long)j->guard_miss);
        fprintf(g_f, "jit: %llu exits chained, %llu indirect jumps into a translated block, %llu back to the "
                     "dispatcher, %llu MOVS copied in one piece\n", (unsigned long long)j->links,
                (unsigned long long)j->lookup_hit, (unsigned long long)j->lookup_miss, (unsigned long long)j->movs);
        fprintf(g_f, "jit: %llu rewritten operands read as they run, %llu stores into code lines dropped nothing\n",
                (unsigned long long)j->fields, (unsigned long long)j->fields_kept);
        fprintf(g_f, "jit: %llu far transfers in 16-bit protected mode taken in a block (%llu without decoding, "
                     "%llu on through their far site), %llu left to the interpreter, %llu DPMI host stubs run in a "
                     "block\n", (unsigned long long)j->far, (unsigned long long)j->far_direct,
                (unsigned long long)j->far_site, (unsigned long long)j->far_declined, (unsigned long long)j->far_bop);
        fprintf(g_f, "jit: %llu segment loads in protected mode loaded by a block (a selector held already not counted), %llu "
                     "left to the interpreter\n",
                (unsigned long long)j->sreg, (unsigned long long)j->sreg_declined);
        fprintf(g_f, "jit: %llu loads from the program's own tables answered by the memo, %llu parsed\n",
                (unsigned long long)j->gpm_memo, (unsigned long long)j->gpm_memo_miss);
        fprintf(g_f, "jit: %llu times a wait loop changed nothing and its time passed idle\n",
                (unsigned long long)j->waits);
        fprintf(g_f, "jit: %llu instructions handed to the interpreter from inside a block (%.1f%%), "
                     "%llu of them leaving it:\n", (unsigned long long)calls,
                c->steps ? 100.0 * (double)calls / (double)c->steps : 0.0, (unsigned long long)j->callout_exit);
        int done[12], nd = 0;
        while (nd < 12) {
            int best = -1;
            uint64_t bv = 0;
            for (int k = 0; k < 512; k++) {
                int dup = 0;
                for (int m = 0; m < nd; m++) dup |= done[m] == k;
                if (!dup && j->callout[k] > bv) { bv = j->callout[k]; best = k; }
            }
            if (best < 0) break;
            done[nd++] = best;
            fprintf(g_f, "  %s%02x: %llu\n", best < 256 ? "" : "0f ", best & 0xFF, (unsigned long long)bv);
        }
        // Where runs fell out of translated code for want of an instruction -- how often, most
        // first -- and how many blocks end there: the translator's next instructions.
        fprintf(g_f, "jit: runs that ended before an instruction it lacks (blocks ending there):\n");
        int shown[24], n = 0;
        while (n < 24) {
            int best = -1;
            uint64_t bv = 0;
            for (int k = 0; k < 512; k++) {
                int dup = 0;
                for (int m = 0; m < n; m++) dup |= shown[m] == k;
                if (!dup && j->run_stop[k] > bv) { bv = j->run_stop[k]; best = k; }
            }
            if (best < 0) break;
            shown[n++] = best;
            fprintf(g_f, "  %s%02x: %llu (%u)\n", best < 256 ? "" : "0f ", best & 0xFF, (unsigned long long)bv,
                    best < 256 ? j->stop_op[best] : j->stop_0f[best - 256]);
        }
    }
    fflush(g_f);
}

// From the program's tick (every CPU16_TICK_STEPS instructions): one clock read each.
void w16_stats_tick(struct cpu16 *c) {
    static double next;
    if (!g_f) return;
    double now = mono();
    if (now < next) return;
    next = now + STATS_EVERY_S;
    write_all(c, "running");
}

void w16_stats_close(struct cpu16 *c) {
    if (!g_f) return;
    write_all(c, "ended");
    fclose(g_f);
    g_f = 0;
    g_w16_stats_on = 0;
}

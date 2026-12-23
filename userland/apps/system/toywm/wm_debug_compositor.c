// The `gui` reports on the COMPOSITOR ITSELF -- its frames, latency,
// framebuffer and idle clock -- and the levers a test pulls on it
// (pacing, present, damage verification, the ping and backlog limits).
// See wm_debug.c for the layout.
#include "wm_debug_internal.h"
#include "wm_prof.h"
#include "wm_glass.h"   // wm_glass_forget() -- `gui simd`
#include "wm_idle.h"
#include "wm_background.h"
#include "wm_desklets.h"
#include "wm_shell.h"
#include "wm_shelldesk.h"
#include "desktop.h"   // desktop_wallpaper_shown() -- `gui frameio`
#include "base/uclock.h"  // gui latency: what resolution the numbers have
#include <stdlib.h> // setenv() -- `gui simd`
#include "base/uconf.h"   // `gui frameio`
#include "base/uworker.h"
#include "media/icon_cache.h"
#include "wm_watch.h"

static const char *pacing_name(void) {
    switch (wm_pacing()) {
    case WM_PACING_VBLANK:  return "vblank";
    case WM_PACING_REFRESH: return "refresh";
    default:                return "off";
    }
}

// Is there a second consumer of the input stream, and is it keeping up?
//
// No other `gui` subcommand can see one: everything else reports the
// WM's own state, and a registered compositor is by definition another
// process. Without this, "the compositor received the click" could only
// be asserted from the client's own log -- which cannot distinguish
// "delivered and handled" from "never delivered" when the client is the
// thing under test.
//
// `dropped` is the load-bearing number. The queue is 32 deep and drops
// the OLDEST, so a compositor falling behind loses input silently; that
// is exactly the failure this has to be able to name.
static void cmd_compositor(struct dbg_out *o, int json) {
    struct wm_vblank_stats vb;
    wm_vblank_stats(&vb);
    // WIN_REQ_EVENT_STATS rather than the kernel's own counters: this
    // process IS the compositor, so it asks about itself, and the reply
    // carries the registered pid so the answer cannot disagree with who
    // the kernel thinks is composing.
    struct win_request_msg q;
    k_memset(&q, 0, sizeof q);
    q.type = WIN_REQ_EVENT_STATS;
    q.a = 0; // 0 = "me" -- see WIN_REQ_EVENT_STATS
    int pid = 0, pending = 0, dropped = 0;
    if (sys_win_request(&q) == 0) {
        pending = q.a;
        dropped = q.b;
        pid = q.c;
    }

    unsigned long long last_us, max_us, avg_us;
    unsigned pings;
    wm_client_ping_stats(&last_us, &max_us, &avg_us, &pings);
    unsigned long long last_cyc, max_cyc, avg_cyc;
    wm_client_ping_cycles(&last_cyc, &max_cyc, &avg_cyc);

    // What a frame COSTS, the two buckets kept apart (wm_render.c).
    unsigned long long ff_last, ff_max, ff_avg, ff_cyc, fp_last, fp_max, fp_avg, fp_cyc;
    unsigned ff_n, fp_n;
    wm_frame_stats(1, &ff_last, &ff_max, &ff_avg, &ff_cyc, &ff_n);
    wm_frame_stats(0, &fp_last, &fp_max, &fp_avg, &fp_cyc, &fp_n);
    struct wm_cull_stats cs;   // windows drawn and occlusion-culled (wm_render.c)
    wm_cull_stats(&cs);
    struct wm_frame_pct pf, pp;   // the frames a mean hides
    wm_frame_percentiles(1, &pf);
    wm_frame_percentiles(0, &pp);
    // WHERE THE TIME WENT, per stage (wm_prof.h), in microseconds by the
    // bucket's own cycles-per-microsecond.
    unsigned long long st_us[2][WMS_COUNT];
    for (int b = 0; b < 2; b++) {
        unsigned long long cyc[WMS_COUNT], us = b ? ff_avg : fp_avg, c = b ? ff_cyc : fp_cyc;
        wm_stage_stats(b, cyc);
        for (int k = 0; k < WMS_COUNT; k++) st_us[b][k] = c ? cyc[k] * us / c : 0;
    }

    if (json) {
        dbg_out_printf(o, "{\"pid\":%d,\"pending\":%d,\"dropped\":%d,\"simd\":\"%s\","
                          "\"pings\":%u,\"ping_us_last\":%llu,\"ping_us_max\":%llu,\"ping_us_avg\":%llu,"
                          "\"ping_cyc_last\":%llu,\"ping_cyc_max\":%llu,\"ping_cyc_avg\":%llu,",
                    pid, pending, dropped, ugfx_simd(), pings, last_us, max_us, avg_us, last_cyc,
                    max_cyc, avg_cyc);
        dbg_out_printf(o, "\"frame_full\":{\"n\":%u,\"us_last\":%llu,\"us_max\":%llu,"
                          "\"us_avg\":%llu,\"cyc_avg\":%llu,\"p50\":%u,\"p90\":%u,\"p99\":%u,"
                          "\"over_budget\":%u},",
                    ff_n, ff_last, ff_max, ff_avg, ff_cyc, pf.p50, pf.p90, pf.p99, pf.over);
        dbg_out_printf(o, "\"frame_partial\":{\"n\":%u,\"us_last\":%llu,\"us_max\":%llu,"
                          "\"us_avg\":%llu,\"cyc_avg\":%llu,\"p50\":%u,\"p90\":%u,\"p99\":%u,"
                          "\"over_budget\":%u},\"budget_us\":%u,",
                    fp_n, fp_last, fp_max, fp_avg, fp_cyc, pp.p50, pp.p90, pp.p99, pp.over,
                    pf.budget_us);
        for (int b = 1; b >= 0; b--) {
            dbg_out_printf(o, "\"stages_%s\":{", b ? "full" : "partial");
            for (int k = 0; k < WMS_COUNT; k++)
                dbg_out_printf(o, "%s\"%s\":%llu", k ? "," : "", wm_stage_name(k), st_us[b][k]);
            dbg_out_write(o, "},");
        }
        dbg_out_printf(o, "\"windows\":{\"drawn\":%u,\"culled\":%u,\"drawn_total\":%u,"
                          "\"culled_total\":%u,\"frames\":%u,\"presents_unchanged\":%u,"
                          "\"presents_full\":%u},",
                    cs.drawn, cs.culled, cs.drawn_total, cs.culled_total, cs.frames,
                    wm_client_presents_unchanged(), wm_client_presents_full());
        dbg_out_printf(o, "\"desktop\":{\"passes\":%u,\"px_drawn\":%llu},", cs.desk_passes,
                    cs.desk_px_drawn);
        dbg_out_printf(o, "\"copies\":{\"client_px\":%llu,\"present_px\":%llu},"
                          "\"frames_soon\":%u,\"pacing\":%s,\"pacing_mode\":\"%s\",\"paced\":%u,"
                          "\"vblank\":{\"known\":%s,\"period_us\":%u,\"render_us\":%u,"
                          "\"shown\":%u,\"dropped\":%u,\"lag_n\":%u,\"lag_p50\":%u,"
                          "\"lag_p99\":%u}}\r\n",
                    cs.client_px, cs.present_px, cs.frames_soon,
                    wm_pacing() ? "true" : "false", pacing_name(), wm_frames_paced(),
                    vb.known ? "true" : "false", vb.period_us, vb.render_us, vb.shown,
                    vb.dropped, vb.lag_n, vb.lag_p50, vb.lag_p99);
    } else if (!pid) {
        dbg_out_write(o, "compositor: none registered\r\n");
    } else {
        dbg_out_printf(o, "compositor: pid %d  pending %d  dropped %d  ping rtt us last %llu max %llu avg %llu over %u\r\n",
                    pid, pending, dropped, last_us, max_us, avg_us, pings);
        dbg_out_printf(o, "  frame us  full: last %llu max %llu avg %llu over %u\r\n",
                    ff_last, ff_max, ff_avg, ff_n);
        dbg_out_printf(o, "            damage-limited: last %llu max %llu avg %llu over %u\r\n",
                    fp_last, fp_max, fp_avg, fp_n);
        dbg_out_printf(o, "  percentiles us  full: p50 %u p90 %u p99 %u of the last %u; "
                          "damage-limited: p50 %u p90 %u p99 %u of the last %u\r\n",
                    pf.p50, pf.p90, pf.p99, pf.n, pp.p50, pp.p90, pp.p99, pp.n);
        dbg_out_printf(o, "  past one 60 Hz refresh (%u us): %u full, %u damage-limited\r\n",
                    pf.budget_us, pf.over, pp.over);
        dbg_out_printf(o, "  composed within a refresh of the frame before: %u of %u "
                          "(the display shows only the newest)\r\n", cs.frames_soon, cs.frames);
        dbg_out_printf(o, "  pacing %s: %u passes owed a frame and waited for the refresh\r\n",
                    pacing_name(), wm_frames_paced());
        if (vb.known)
            dbg_out_printf(o, "  vblank every %u us: %u frames shown, %u replaced before a vblank "
                              "showed them; change -> shown p50 %u p99 %u us of %u; a frame "
                              "costs %u us\r\n",
                           vb.period_us, vb.shown, vb.dropped, vb.lag_p50, vb.lag_p99,
                           vb.lag_n, vb.render_us);
        else
            dbg_out_write(o, "  vblank: not known (the display cannot say where the beam is)\r\n");
        dbg_out_printf(o, "  windows drawn/culled: last frame %u/%u, %u/%u over %u frames\r\n",
                    cs.drawn, cs.culled, cs.drawn_total, cs.culled_total, cs.frames);
        dbg_out_printf(o, "  desktop: %u wallpaper passes, %llu px\r\n",
                    cs.desk_passes, cs.desk_px_drawn);
        dbg_out_printf(o, "  copies: client %llu px, present %llu px, over all %u frames\r\n",
                    cs.client_px, cs.present_px, cs.frames);
        dbg_out_printf(o, "  pixel loops: %s\r\n", ugfx_simd());
        for (int b = 1; b >= 0; b--) {
            dbg_out_printf(o, "  stages us %s:", b ? "full" : "damage-limited");
            for (int k = 0; k < WMS_COUNT; k++)
                if (st_us[b][k]) dbg_out_printf(o, " %s %llu", wm_stage_name(k), st_us[b][k]);
            dbg_out_write(o, "\r\n");
        }
    }
}

int run_compositor(struct dbg_out *o, char *p) {
    // `gui compositor reset` zeroes the frame-cost stats, so a
    // measurement can be scoped to an interval -- "while this window
    // animates" -- rather than being an average since boot, which is
    // dominated by whatever the desktop did while starting up.
    // The cursor is SAVED and restored: next_tok() consumes, and
    // wants_json() has to see the whole tail or `gui compositor
    // --json` silently loses its flag.
    char *save = p;
    char *arg = next_tok(&p);
    if (arg && k_strcmp(arg, "reset") == 0) {
        wm_frame_stats_reset();
        wm_stage_reset();
        wm_vblank_stats_reset();
        dbg_out_write(o, "compositor: frame stats reset\r\n");
        return 1;
    }
    p = save;
    cmd_compositor(o, wants_json(p));
    return 1;
}

// The framebuffer grant as the compositor sees it: how many scanouts,
// which one it draws into next, and how many presents FLIPPED. The
// last number is what a test asserts -- a display that reports three
// buffers and never changes the index is a flip that is not happening.
void cmd_fb(struct dbg_out *o, int json) {
    const struct ugfx_screen *s = &g_wm_screen;
    if (json) {
        // age_ms: since the last present, -1 before one. ANSWERED BETWEEN
        // FRAMES -- this loop both presents and serves the console -- so
        // two asks with the same `presents` bracket a moment the display
        // held one whole frame (QMPSession.screenshot()'s quiet path).
        // A lessee's own presents are not counted: `lease` says so.
        long long age = s->presented_ns
            ? (long long)((sys_monotonic_ns() - s->presented_ns) / 1000000ull) : -1;
        dbg_out_printf(o, "{\"buffers\":%d,\"back\":%d,\"presents\":%u,\"flips\":%u,"
                          "\"lease\":%d,\"age_ms\":%lld}\r\n",
                     s->buffers, s->back_index, s->presents, s->flips, wm_scanout_lessee(), age);
        return;
    }
    dbg_out_printf(o, "fb: %d scanout%s, back=%d, presents=%u flips=%u lease=%d\r\n",
                 s->buffers, s->buffers == 1 ? "" : "s", s->back_index,
                 s->presents, s->flips, wm_scanout_lessee());
}

// What frame work spent waiting rather than working (wm_watchdog.c).
static void emit_waits(struct dbg_out *o) {
    const struct wmwd_waits *t = wmwd_waits_total(), *p = wmwd_waits_peak();
    dbg_out_printf(o, "  waited inside frame work: disk %llu ms, lock %llu ms, for the CPU %llu ms\r\n",
                   (unsigned long long)(t->disk_us / 1000), (unsigned long long)(t->lock_us / 1000),
                   (unsigned long long)(t->runq_us / 1000));
    dbg_out_printf(o, "  the slowest frame waited: disk %llu ms, lock %llu ms, for the CPU %llu ms\r\n",
                   (unsigned long long)(p->disk_us / 1000), (unsigned long long)(p->lock_us / 1000),
                   (unsigned long long)(p->runq_us / 1000));
    dbg_out_printf(o, "  filesystem calls inside frame work: %llu\r\n", (unsigned long long)t->fs_calls);
}

static void emit_dist(struct dbg_out *o, const char *name,
                      const struct wmwd_dist *d, int json) {
    unsigned long long avg = d->n ? d->sum_us / d->n : 0;
    if (json) {
        dbg_out_printf(o, "\"%s\":{\"n\":%u,\"avg_us\":%llu,\"max_us\":%llu,\"buckets\":[",
                       name, d->n, avg, (unsigned long long)d->max_us);
        for (int i = 0; i < WMWD_BUCKETS; i++)
            dbg_out_printf(o, i ? ",%u" : "%u", d->bucket[i]);
        dbg_out_write(o, "]}");
    } else {
        dbg_out_printf(o, "  %s: n %u  avg %llu us  max %llu us\r\n",
                       name, d->n, avg, (unsigned long long)d->max_us);
    }
}

// The latency yardstick's read-out (wm_watchdog.c). Three distributions
// answering three different questions: WORK is what the WM did, WAKE is
// how much later than it asked the wait returned -- the only one that
// moves when another process is holding the CPU -- and PING is the same
// round trip the compositor already measures, from the client's side of
// the channel.
//
// `reset` before a measured interval, since every counter here is
// otherwise lifetime-of-boot.
static void cmd_latency(struct dbg_out *o, char *rest, int json) {
    char *p = rest, *t;
    while ((t = next_tok(&p)) != 0) {
        if (k_strcmp(t, "reset") == 0) { wmwd_reset(); wm_client_ping_reset(); }
    }
    if (json) {
        dbg_out_write(o, "{");
        emit_dist(o, "work", wmwd_work(), 1);
        dbg_out_write(o, ",");
        emit_dist(o, "wake", wmwd_wake(), 1);
        dbg_out_write(o, ",");
        emit_dist(o, "ping", wm_client_ping_dist(), 1);
        dbg_out_printf(o, ",\"bucket_base_us\":1,\"clock_ns\":%llu,"
                          "\"slow_frames\":%u,\"threshold_ms\":%u}\r\n",
                       (unsigned long long)uclock_granularity_ns(),
                       wmwd_slow_frames(), wmwd_threshold_ms());
        return;
    }
    dbg_out_write(o, "latency (microseconds; bucket i is [2^i, 2^(i+1)) us):\r\n");
    emit_dist(o, "work", wmwd_work(), 0);
    emit_dist(o, "wake", wmwd_wake(), 0);
    emit_dist(o, "ping", wm_client_ping_dist(), 0);
    uint64_t gran = uclock_granularity_ns();
    if (gran == UCLOCK_NEVER_MOVED)
        dbg_out_write(o, "  clock granularity: the clock never advanced -- every figure is noise\r\n");
    else
        dbg_out_printf(o, "  clock granularity %llu ns -- anything finer is floor-zero noise\r\n",
                       (unsigned long long)gran);
    dbg_out_printf(o, "  %u slow frame(s); slowest frame %u ms\r\n",
                   wmwd_slow_frames(), wmwd_peak_ms());
    emit_waits(o);
}

int run_latency(struct dbg_out *o, char *p) {
    cmd_latency(o, p, wants_json(p));
    return 1;
}

// WHO ASKED FOR EACH FULL-SCREEN FRAME (wm_redraw.c).
int run_frames(struct dbg_out *o, char *p) {
    const char *arg = next_tok(&p);
    wm_redraw_report(o, arg && k_strcmp(arg, "reset") == 0);
    return 1;
}

// FRAME PACING (wm.c): off composes a frame per input again, and
// refresh paces without the vblank's phase, so a test can measure
// what each step saves on the same build. `on` is the default,
// vblank -- which is refresh wherever the display cannot say.
int run_pacing(struct dbg_out *o, char *p) {
    const char *arg = next_tok(&p);
    if (!arg) {
    } else if (k_strcmp(arg, "on") == 0 || k_strcmp(arg, "vblank") == 0) {
        wm_set_pacing(WM_PACING_VBLANK);
    } else if (k_strcmp(arg, "refresh") == 0) {
        wm_set_pacing(WM_PACING_REFRESH);
    } else if (k_strcmp(arg, "off") == 0) {
        wm_set_pacing(WM_PACING_OFF);
    } else {
        dbg_out_write(o, "usage: gui pacing [on|vblank|refresh|off]\r\n");
        return 1;
    }
    dbg_out_printf(o, "gui: pacing %s, %u passes waited\r\n",
                   pacing_name(), wm_frames_paced());
    return 1;
}

// `present [full|hold on|off]` -- the buffer-age bypass and the held
// present (ugfx.h). Reports
// the scanout count too, since the lever does nothing with one
// buffer and that is the first thing to check when it seems inert.
int run_present(struct dbg_out *o, char *p) {
    char *arg = next_tok(&p);
    if (arg && k_strcmp(arg, "full") == 0) {
        char *onoff = next_tok(&p);
        if (onoff) {
            ugfx_screen_present_full(k_strcmp(onoff, "on") == 0);
            WM_REDRAW();   // the buffers are stale by whatever it was doing
        }
    } else if (arg && k_strcmp(arg, "hold") == 0) {
        char *onoff = next_tok(&p);
        if (onoff) {
            ugfx_screen_present_hold(k_strcmp(onoff, "on") == 0);
            WM_REDRAW();
        }
    }
    dbg_out_printf(o, "present: full=%s hold=%s buffers=%d\r\n",
                   ugfx_screen_present_full_get() ? "on" : "off",
                   ugfx_screen_present_hold_get() ? "on" : "off",
                   g_wm_screen.buffers);
    return 1;
}

int run_simd(struct dbg_out *o, char *p) {
    // `gui simd [off|sse2|auto]`: which pixel loops this compositor
    // runs (ui/ugfx_pix.h). Every tier draws the same bytes, so this
    // is for timing `gui compositor` both ways in one boot; programs
    // started after it inherit the choice.
    char *arg = next_tok(&p);
    if (arg) {
        if (ugfx_simd_set(arg) != 0) {
            dbg_out_printf(o, "simd: unknown tier '%s' (off, sse2, auto)\r\n", arg);
            return 1;
        }
        setenv("UGFX_SIMD", ugfx_simd(), 1);
        wm_glass_forget();
        wm_damage_rect(0, 0, screen_w, screen_h);
        WM_REDRAW();
    }
    dbg_out_printf(o, "simd: %s\r\n", ugfx_simd());
    return 1;
}

int run_damage(struct dbg_out *o, char *p) {
    char *arg = next_tok(&p);
    if (arg && k_strcmp(arg, "verify") == 0) {
        char *onoff = next_tok(&p);
        if (!onoff) {
            dbg_out_printf(o, "damage verification is %s, skew %d ms\r\n",
                         wm_damage_verify_enabled() ? "on" : "off",
                         wm_damage_verify_skew_ms());
            return 1;
        }
        if (k_strcmp(onoff, "skew") == 0) {
            char *ms = next_tok(&p);
            int v = 0;
            if (!parse_int(ms, &v) || v < 0 || v > 100) {
                dbg_out_write(o, "usage: damage verify skew <0..100 ms>\r\n");
                return 1;
            }
            wm_damage_verify_skew(v);
            dbg_out_printf(o, "damage verify skew %d ms\r\n", v);
            return 1;
        }
        wm_damage_verify_set(k_strcmp(onoff, "on") == 0);
        return 1;
    }
    // `damage shrink <n>`: shrink every WINDOW damage rect for the next
    // n rendered frames, so the sweep's positive control has a miss to
    // find (wm_internal.h).
    if (arg && k_strcmp(arg, "shrink") == 0) {
        char *cnt = next_tok(&p);
        int n = 1;
        if (cnt && !parse_int(cnt, &n)) n = 1;
        wm_damage_shrink(n);
        dbg_out_printf(o, "damage: window damage shrunk for the next %d frame(s)\r\n", n);
        return 1;
    }
    int dx, dy, dw, dh;
    wm_debug_damage(&dx, &dy, &dw, &dh);
    dbg_out_printf(o, "damage: x=%d y=%d w=%d h=%d  verify=%s\r\n", dx, dy, dw, dh,
                 wm_damage_verify_enabled() ? "on" : "off");
    return 1;
}

// The slow-frame watchdog (wm_watchdog.c). Reporting the counters
// matters as much as the threshold: "no SLOW FRAME lines in the log"
// is only evidence the WM was fast if the watchdog was actually
// armed, and those two states otherwise look identical from outside.
int run_watchdog(struct dbg_out *o, char *p) {
    char *arg = next_tok(&p);
    if (arg) {
        int ms;
        if (k_strcmp(arg, "off") == 0) {
            wmwd_set_threshold_ms(0);
        } else if (parse_int(arg, &ms) && ms >= 0) {
            wmwd_set_threshold_ms((uint32_t)ms);
        } else {
            dbg_out_write(o, "usage: gui watchdog [<ms>|off]\r\n");
            return 1;
        }
    }
    uint32_t th = wmwd_threshold_ms();
    if (th) dbg_out_printf(o, "watchdog: on, threshold %u ms\r\n", th);
    else    dbg_out_write(o, "watchdog: off\r\n");
    dbg_out_printf(o, "  %u slow frame(s) so far; slowest frame %u ms\r\n",
                   wmwd_slow_frames(), wmwd_peak_ms());
    emit_waits(o);
    return 1;
}

// WHAT THE WM'S OWN THREAD READ (wm_watch.c, base/uworker.h): config
// files from disk, icons decoded by icon_get() itself -- monotonic
// counters a test differences across a change.
int run_frameio(struct dbg_out *o, char *p) {
    char *verb = next_tok(&p);
    if (verb && !k_strcmp(verb, "trace")) {
        char *arg = next_tok(&p);
        int on = wmwd_trace(arg && !k_strcmp(arg, "on"));   // off before the watch is
        dbg_out_printf(o, "frameio trace %s\r\n", on ? "on" : "off");
        return 1;
    }
    unsigned long refreshes;
    int last;
    wm_watch_refresh_stats(&refreshes, &last);
    // fs_calls: the kernel's io watch on this thread (PR_SET_IOWATCH),
    // every filesystem call however it was made; -1 before it is on.
    struct proc_info pi;
    long fs = sys_proc_info(PROC_INFO_SELF, &pi) == 0 && wm_iowatch_on() ? (long)pi.iowatch_hits : -1;
    // fonts_inline: sized bold faces a draw rasterized itself; fonts_installed: built on the worker.
    unsigned fonts_inline, fonts_installed;
    ugfx_font_sized_stats(&fonts_inline, &fonts_installed);
    dbg_out_printf(o, "{\"conf_reads\":%llu,\"icon_decodes\":%lu,\"refreshes\":%lu,"
                   "\"refresh_read\":%d,\"conf_cached\":%d,\"pending\":%d,\"wallpaper\":\"%s\","
                   "\"fs_calls\":%ld,\"fonts_inline\":%u,\"fonts_installed\":%u}\r\n",
                   uconf_thread_reads(), icon_cache_inline_decodes(), refreshes, last,
                   uconf_cache_slots(), uworker_pending(), desktop_wallpaper_shown(), fs,
                   fonts_inline, fonts_installed);
    return 1;
}

// THE IDLE CLOCK AND THE SCREENSAVER (wm_idle.h). `start` and
// `stop` exist because the shortest configurable timeout is ONE
// MINUTE: a test that waited for it would take a minute per check,
// which is how a tool stops being run. The clock itself is still
// the thing under test -- `gui idle` reports it, and nothing here
// fakes a quiet machine.
int run_idle(struct dbg_out *o, char *p) {
    const char *arg = next_tok(&p);
    if (arg && k_strcmp(arg, "start") == 0) {
        dbg_out_write(o, wm_idle_force_start() ? "gui: screensaver started\r\n"
                                               : "gui: screensaver did not start\r\n");
        return 1;
    }
    if (arg && k_strcmp(arg, "stop") == 0) {
        wm_idle_force_stop();
        dbg_out_write(o, "gui: screensaver stopped\r\n");
        return 1;
    }
    if (arg && k_strcmp(arg, "screenoff") == 0) {
        dbg_out_write(o, wm_idle_force_screen_off() ? "gui: screen off\r\n"
                                                     : "gui: screen not turned off\r\n");
        return 1;
    }
    char buf[224];
    k_snprintf(buf, sizeof buf,
               "{\"seconds\":%u,\"pid\":%d,\"saver\":\"%s\",\"minutes\":%d,"
               "\"screen_minutes\":%d,\"screen_off\":%d}\r\n",
               (unsigned)wm_idle_seconds(), wm_idle_saver_pid(),
               wm_idle_saver_name(), wm_idle_minutes(),
               wm_idle_screen_minutes(), wm_idle_screen_off());
    dbg_out_write(o, buf);
    return 1;
}

// THE BACKGROUND CLIENT (wm_background.h), as one JSON line.
int run_shell(struct dbg_out *o, char *p) {
    char *a = next_tok(&p);
    if (a && !k_strcmp(a, "open")) wm_shell_start_open();
    else if (a && !k_strcmp(a, "close")) wm_shell_start_close();
    else if (a && !k_strcmp(a, "desk")) {
        char *v = next_tok(&p);
        if (!v || (k_strcmp(v, "on") && k_strcmp(v, "off"))) {
            dbg_out_write(o, "usage: gui shell desk on|off\r\n");
            return 1;
        }
        wm_shelldesk_set(!k_strcmp(v, "on"));
    }
    static char buf[4608];   // the buttons' rects ride it (wm_winview.c)
    wm_shell_describe(buf, sizeof buf);
    dbg_out_printf(o, "%s\r\n", buf);
    return 1;
}

int run_desklets(struct dbg_out *o, char *p) {
    (void)p;
    char *buf = malloc(8192);
    if (!buf) return 1;
    wm_desklets_describe(buf, 8192);
    dbg_out_write(o, buf);
    dbg_out_write(o, "\r\n");
    free(buf);
    return 1;
}

int run_background(struct dbg_out *o, char *p) {
    (void)p;
    char buf[256];
    wm_bg_describe(buf, sizeof buf);
    dbg_out_write(o, buf);
    dbg_out_write(o, "\r\n");
    return 1;
}

// The not-responding ping timeout. A TEST lever, not a setting --
// see wm_internal.h. Reports the value either way, so a tool can
// assert it actually took rather than assuming.
int run_pingtimeout(struct dbg_out *o, char *p) {
    char *arg = next_tok(&p);
    if (arg) {
        int ticks;
        if (parse_int(arg, &ticks) && ticks > 0) {
            wm_ping_timeout_ticks = ticks;
        } else {
            dbg_out_write(o, "usage: gui pingtimeout [<ticks>]\r\n");
            return 1;
        }
    }
    dbg_out_printf(o, "pingtimeout: %d ticks (%d ms at 100Hz)\r\n",
                   wm_ping_timeout_ticks, wm_ping_timeout_ticks * 10);
    return 1;
}

// How often every client is ASKED, the other half of the lever
// above. A test wanting a hang detected quickly has to shorten both:
// detection is interval + timeout.
int run_pinginterval(struct dbg_out *o, char *p) {
    char *arg = next_tok(&p);
    if (arg) {
        int ticks;
        if (parse_int(arg, &ticks) && ticks > 0) {
            wm_ping_interval_ticks = ticks;
        } else {
            dbg_out_write(o, "usage: gui pinginterval [<ticks>]\r\n");
            return 1;
        }
    }
    dbg_out_printf(o, "pinginterval: %d ticks (%d ms at 100Hz)\r\n",
                   wm_ping_interval_ticks, wm_ping_interval_ticks * 10);
    return 1;
}

// The input backlog's cap (wm_client.c). A TEST lever: the real cap
// is far more input than a tool can type.
int run_evline(struct dbg_out *o, char *p) {
    char *arg = next_tok(&p);
    if (arg) {
        int n;
        if (parse_int(arg, &n) && n >= 1) {
            wm_ev_line_cap = n;
        } else {
            dbg_out_write(o, "usage: gui evline [<events>]\r\n");
            return 1;
        }
    }
    dbg_out_printf(o, "evline: %d events\r\n", wm_ev_line_cap);
    return 1;
}

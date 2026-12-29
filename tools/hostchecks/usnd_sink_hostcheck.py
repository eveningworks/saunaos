#!/usr/bin/env python3
"""Check usnd's mixer and direct device sink against a simulated 16-bit card, on the HOST.

WHAT IS UNDER TEST. userland/libs/media/usnd_mix.c and usnd_sink_dev.c, as
they are, playing with no sound daemon: every sample written must be heard
once, in order, with no hole -- the first sound, a later one after an idle
stretch, one shorter than a mixing pass, a source pushed in real time, one
followed at once by a file at another rate -- a stop must fall silent soon,
and a card that will not start is not asked for ever.

THE CARD IS THE KERNEL'S RULES, simulated: 512-frame chunks, `hw_pos`
moved on and the finished chunk zeroed at each end, and each chunk
converted SND_CONVERT_LEAD ahead of the one playing (kernel/drivers/sound/
sound.c, struct snd_bounce). What is written into a chunk already converted
is not heard, which is the fault this exists for and which no recording
from a guest can place. Time is virtual: the worker runs as a coroutine,
so every run is the same run and takes milliseconds.

POSITIVE CONTROL (--positive-control): in a COPY of the sources, the card
started on the first write or at the first pause between two pushed lumps,
the idle cursor held one chunk ahead, no cushion before a pushed source, a
rate change dropping a sound not yet started, a refused start asked again on
every pass, the drain returning with the tail unplayed, and the flush leaving old samples;
each must go red.

  python3 tools/hostchecks/usnd_sink_hostcheck.py
  python3 tools/hostchecks/usnd_sink_hostcheck.py --positive-control

Needs gcc.
"""

RUNNER = {"name": "usnd_sink_host", "covers": "a sound with no daemon is heard whole, start to end",
          "parallel": True}

import argparse
import os
import shutil
import sys
import subprocess
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import hostcheck  # noqa: E402

TOOL = "usnd_sink_hostcheck"
MIX = "userland/libs/media/usnd_mix.c"
SINK = "userland/libs/media/usnd_sink_dev.c"
# (name, file, old, new)
CONTROLS = [
    ("started on the first write", SINK, "used >= START_BYTES ||", "used ||"),
    ("idle cursor one chunk ahead", SINK, "((SND_CONVERT_LEAD + 3u) * SND_CHUNK_BYTES)", "(1u * SND_CHUNK_BYTES)"),
    ("drain leaves the tail", MIX, "if (tail_ms) sys_sleep_ms", "if (0) sys_sleep_ms"),
    ("no cushion before a pushed source", MIX, "if (cushion > 0 && !g_push_tail)", "if (0)"),
    ("a pause between lumps taken for the end", SINK, "#define STILL_PASSES 4", "#define STILL_PASSES 1"),
    ("a rate change drops an unstarted sound", SINK, "if (!g_running && used_bytes() && engine_start())", "if (0)"),
    ("a refused start asked every pass", SINK, "if (g_refused == g_wr) return 0;", ""),
    ("flush leaves old samples", SINK, "        g_ring[at / 4] = 0;", "        (void)g_ring;"),
]

# What the two sources include that a host has not got.
SYS_H = r"""
#pragma once
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
int sys_snd_open(void);
int sys_snd_ctl(int op);
int sys_snd_format(uint32_t rate, uint32_t bits);
int sys_errno(void);
void sys_sleep_ms(uint64_t ms);
size_t strlcpy(char *d, const char *s, size_t n);
"""
QUERY_H = r"""
#pragma once
#include <stdint.h>
struct query_sound { char name[16]; int active; uint32_t rates, depths; };
#define QUERY_FOREACH(cls, rec, i) for (int i = 0; i < 1 && sim_card(&rec); i++)
int sim_card(struct query_sound *q);
"""

DRIVER = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <pthread.h>
#include <sys/mman.h>
#include "media/usnd.h"
#include "media/usnd_internal.h"
#include "media/usnd_sink.h"
#include "media/usndfmt.h"
#include "rt/sys.h"
#include "query_abi.h"
#include "sound_abi.h"

/* --- the card -------------------------------------------------------- */
static struct snd_ctl_page *ctl;
static int32_t *ring;
static int32_t copy[SND_RING_BYTES / 4];     /* what the driver converted */
static uint32_t conv;                        /* the next chunk to convert */
static uint64_t now_us, chunk_end_us;
static int32_t *heard;                       /* left channel, one a frame */
static size_t nheard, cap;
static int refuse, starts;                   /* a card that will not start, and how often it was asked */
#define CHUNK_US (SND_CHUNK_FRAMES * 1000000ull / SND_RATE)
#define PER (SND_CHUNK_BYTES / 4)

static void hear(uint32_t chunk, uint32_t frames) {
    if (nheard + frames > cap) heard = realloc(heard, (cap = 2 * cap + 65536) * sizeof *heard);
    for (uint32_t f = 0; f < frames; f++) heard[nheard++] = copy[chunk * PER + 2 * f];
}
static void convert_to(uint32_t chunk) {
    uint32_t want = (chunk + SND_CONVERT_LEAD + 1) % SND_CHUNKS;
    for (; conv != want; conv = (conv + 1) % SND_CHUNKS)
        memcpy(copy + conv * PER, ring + conv * PER, SND_CHUNK_BYTES);
}
static void advance(uint64_t to) {
    while (ctl->running && chunk_end_us <= to) {
        uint32_t c = ctl->hw_pos / SND_CHUNK_BYTES, n = (c + 1) % SND_CHUNKS;
        hear(c, SND_CHUNK_FRAMES);
        memset(ring + c * PER, 0, SND_CHUNK_BYTES);
        ctl->hw_pos = n * SND_CHUNK_BYTES;
        convert_to(n);
        chunk_end_us += CHUNK_US;
    }
    now_us = to;
}
int sys_snd_open(void) {
    memset(ring, 0, SND_RING_BYTES);
    ctl->magic = SND_CTL_MAGIC; ctl->rate = SND_RATE; ctl->channels = SND_CHANNELS;
    ctl->ring_bytes = SND_RING_BYTES; ctl->sample_bits = SND_SAMPLE_BITS;
    ctl->hw_pos = ctl->running = 0;
    return 0;
}
int sys_snd_ctl(int op) {
    if (op == SND_CTL_START) {
        starts++;
        if (refuse) return -1;
        ctl->hw_pos = 0; conv = 0; convert_to(0);
        ctl->running = 1; chunk_end_us = now_us + CHUNK_US;
    } else if (ctl->running) {               /* cut where it had got to */
        hear(ctl->hw_pos / SND_CHUNK_BYTES,
             (uint32_t)((now_us + CHUNK_US - chunk_end_us) * SND_CHUNK_FRAMES / CHUNK_US));
        ctl->running = 0;
    }
    return 0;
}
int sys_snd_format(uint32_t rate, uint32_t bits) { (void)bits; ctl->rate = rate; return 0; }
int sys_errno(void) { return 0; }
int sim_card(struct query_sound *q) {
    strcpy(q->name, "sim"); q->active = 1; q->rates = SND_RATE_44100 | SND_RATE_48000; q->depths = SND_DEPTH_16;
    return 1;
}
void usndfmt_load(const char *c, struct usndfmt *f) { (void)c; memset(f, 0, sizeof *f); f->match = 1; }
uint32_t usndfmt_pick_rate(const struct usndfmt *f, uint32_t r, uint32_t w) { (void)f; (void)r; return w ? w : SND_RATE; }
uint32_t usndfmt_pick_bits(const struct usndfmt *f, uint32_t d) { (void)f; (void)d; return 16; }

/* --- the worker, a coroutine on the virtual clock ---------------------- */
static ucontext_t main_ctx, work_ctx;
static void *(*work_fn)(void *);
static int in_worker, work_live;
static uint64_t work_at;
static void work_main(void) { work_fn(0); work_live = 0; }
int pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
    (void)t; (void)a; (void)arg;
    static char stack[1 << 18];
    getcontext(&work_ctx);
    work_ctx.uc_stack.ss_sp = stack; work_ctx.uc_stack.ss_size = sizeof stack; work_ctx.uc_link = &main_ctx;
    makecontext(&work_ctx, work_main, 0);
    work_fn = fn; work_live = 1; work_at = now_us;
    return 0;
}
static void run_to(uint64_t to) {            /* main sleeps; the worker runs when due */
    while (work_live && work_at <= to) {
        advance(work_at);
        in_worker = 1; swapcontext(&main_ctx, &work_ctx); in_worker = 0;
    }
    advance(to);
}
int pthread_join(pthread_t t, void **r) { (void)t; (void)r; while (work_live) run_to(now_us + 1000); return 0; }
int pthread_mutex_lock(pthread_mutex_t *m) { (void)m; return 0; }
int pthread_mutex_unlock(pthread_mutex_t *m) { (void)m; return 0; }
void sys_sleep_ms(uint64_t ms) {
    if (in_worker) { work_at = now_us + ms * 1000 + 100; swapcontext(&work_ctx, &main_ctx); }  /* +100: never quite on time */
    else run_to(now_us + ms * 1000);
}

/* --- the library's other half: no daemon, no files --------------------- */
static int no_open(void) { return -19; }
const struct usnd_sink usnd_sink_daemon = { .name = "daemon", .open = no_open };
void usnd_fail(const char *w) { (void)w; }
int usnd_open(const char *p, struct usnd_stream *s) { (void)p; memset(s, 0, sizeof *s); s->fmt.rate = 44100; return 0; }
void usnd_close(struct usnd_stream *s) { (void)s; }
long usnd_read(struct usnd_stream *s, int32_t *d, long n) { (void)s; (void)d; (void)n; return 0; }
int usnd_seek(struct usnd_stream *s, uint64_t f) { (void)s; (void)f; return 0; }
uint64_t usnd_stream_frames(const struct usnd_stream *s) { (void)s; return 0; }
void usnd_stream_set_rate(struct usnd_stream *s, uint32_t r) { (void)s; (void)r; }
int usnd_clip_drain(struct usnd_stream *s, struct usnd_clip *c) { (void)s; (void)c; return -1; }

/* --- the cases ----------------------------------------------------------- */
static int fails;
/* From `from`: frames 1..n in order (value = frame << 16)? Says what it found. */
static void whole(const char *what, size_t from, long n) {
    size_t i = from;
    while (i < nheard && !heard[i]) i++;
    long first = i < nheard ? heard[i] >> 16 : 0, last = 0, holes = 0;
    for (long prev = first - 1; i < nheard; i++) {
        long v = heard[i] >> 16;
        if (!v) { if (last && last < n) holes++; continue; }
        if (v != prev + 1) holes++;
        prev = last = v;
    }
    int ok = first == 1 && last == n && !holes;
    if (!ok) fails++;
    printf("  %s  %s: frames %ld..%ld of %ld heard, %ld frame(s) missing or silent inside\n",
           ok ? "PASS" : "FAIL", what, first, last, n, holes);
}
static struct usnd_clip clip(long n) {
    struct usnd_clip c; memset(&c, 0, sizeof c);
    c.pcm = malloc((size_t)n * 8); c.frames = (uint64_t)n;
    for (long i = 0; i < n; i++) c.pcm[2 * i] = c.pcm[2 * i + 1] = (int32_t)(i + 1) * 65536;
    return c;
}
int main(void) {
    char *map = mmap((void *)(uintptr_t)SND_MAP_VADDR, 4096 + SND_RING_BYTES, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (map == MAP_FAILED) { perror("mmap"); return 2; }
    ctl = (void *)map; ring = (void *)(map + 4096);
    char what[96];

    struct usnd_clip lng = clip(30000), tiny = clip(100);
    usnd_init(); usnd_clip_play(&lng, 256); usnd_drain(); usnd_shutdown();
    whole("the first sound", 0, 30000);
    size_t at = nheard;
    usnd_init(); usnd_clip_play(&tiny, 256); usnd_drain(); usnd_shutdown();
    whole("one shorter than a pass", at, 100);

    /* A later sound, begun at every phase of the card's chunk. */
    usnd_init(); usnd_clip_play(&tiny, 256); usnd_drain();
    for (int ms = 0; ms < 12; ms++) {
        sys_sleep_ms(500 + (uint64_t)ms); at = nheard;
        usnd_clip_play(&lng, 256); usnd_drain();
        snprintf(what, sizeof what, "a later sound, %d ms into the idle stretch", 500 + ms);
        whole(what, at, 30000);
    }
    /* A stop: what was queued is gone, not played by the idle ring. */
    usnd_voice_t v = usnd_voice_play(&lng, 256, 256);
    sys_sleep_ms(200);
    usnd_voice_stop(v); usnd_stop(); at = nheard;
    sys_sleep_ms(1000);
    long after = 0;
    for (size_t i = at; i < nheard; i++) if (heard[i]) after = (long)(i - at) + 1;
    int ok = after * 1000 / SND_RATE <= 75;
    if (!ok) fails++;
    printf("  %s  a stop falls silent: the last sample %ld ms after it\n", ok ? "PASS" : "FAIL", after * 1000 / SND_RATE);
    usnd_shutdown();

    /* Pushed as it is made, in lumps, from a cold card and then a warm one. */
    usnd_init();
    for (int round = 0; round < 2; round++) {
        static int16_t pcm[30000 * 2];
        for (int i = 0; i < 30000; i++) pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(i + 1);
        at = nheard;
        usnd_push_open();
        for (long done = 0; done < 30000; ) {
            long n = 30000 - done < 960 ? 30000 - done : 960;
            done += usnd_push(pcm + 2 * done, n);
            sys_sleep_ms(20);
        }
        sys_sleep_ms(100); usnd_push_close(); usnd_drain();
        whole(round ? "a pushed source, on a card already running" : "a pushed source, from a cold start", at, 30000);
        sys_sleep_ms(700);
    }
    usnd_shutdown();

    /* A short pushed sound, then a file at another rate before the card has
       started on it. The switch may cut the chunk playing, no more. */
    usnd_init();
    static int16_t pcm[1500 * 2];
    for (int i = 0; i < 1500; i++) pcm[2 * i] = pcm[2 * i + 1] = (int16_t)(i + 1);
    at = nheard;
    usnd_push_open(); usnd_push(pcm, 1500); sys_sleep_ms(15);
    usnd_play("other-rate"); sys_sleep_ms(300);
    long top = 0;
    for (size_t i = at; i < nheard; i++) if (heard[i] >> 16 == top + 1) top++;     /* 1, 2, 3... from the first */
    ok = top >= 1500 - SND_CHUNK_FRAMES && ctl->rate == 44100;
    if (!ok) fails++;
    printf("  %s  a short sound before a rate change: %ld of 1500 frames heard, the card at %u Hz\n",
           ok ? "PASS" : "FAIL", top, ctl->rate);
    usnd_push_close(); usnd_shutdown();

    /* A card that refuses is not asked on every pass. */
    refuse = 1; starts = 0;
    usnd_init(); usnd_clip_play(&lng, 256); sys_sleep_ms(3000);
    ok = starts >= 1 && starts <= 40;
    if (!ok) fails++;
    printf("  %s  a card that will not start: asked %d time(s) in 3 s\n", ok ? "PASS" : "FAIL", starts);
    usnd_shutdown();
    printf("%d failed\n", fails);
    return fails != 0;
}
"""


def run(edits=()):
    """(exit status, output) of the driver over the sources, `edits` made to copies."""
    tmp = tempfile.mkdtemp(prefix="usnd_sink_")
    try:
        os.makedirs(os.path.join(tmp, "rt"))
        hostcheck.write(os.path.join(tmp, "rt"), "sys.h", SYS_H)
        hostcheck.write(tmp, "query_abi.h", QUERY_H)
        srcs = [hostcheck.stage(tmp, rel, edits=[(a, b) for f, a, b in edits if f == rel],
                                apply=bool(edits), tool=TOOL) for rel in (MIX, SINK)]
        drv = hostcheck.write(tmp, "driver.c", DRIVER)
        exe = hostcheck.compile(tmp, "sim", [drv, *srcs], flags=["-O1", "-g", "-w", "-fno-builtin"],
                                includes=[tmp, "userland/libs", "kernel/include/abi"], tool=TOOL)
        r = subprocess.run([exe], capture_output=True, text=True, timeout=60)
        return r.returncode, r.stdout + r.stderr
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--positive-control", action="store_true")
    args = ap.parse_args()
    if args.positive_control:
        green = 0
        for name, rel, a, b in CONTROLS:
            rc, out = run([(rel, a, b)])
            green += rc == 0
            print(f"  {'red ' if rc else 'GREEN'}  {name}: " +
                  (next((ln.strip() for ln in out.splitlines() if 'FAIL' in ln), out.strip()[-200:])))
        print(f"{TOOL}: positive control {'FAILED to go red' if green else 'RED as it must be'}")
        return 1 if green else 0
    stale = hostcheck.stale_controls([(n, f, a) for n, f, a, _ in CONTROLS])
    for line in stale:
        print(f"  FAIL  {line}")
    rc, out = run()
    rc = rc or bool(stale)
    print(out, end="")
    print(f"{TOOL}: {'FAILED' if rc else 'PASS'}")
    return 1 if rc else 0


if __name__ == "__main__":
    sys.exit(main())

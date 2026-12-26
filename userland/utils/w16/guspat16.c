// guspat16.c -- the Ultrasound's instrument files (gus16.c), made from the installed SoundFont. A game that
// plays General MIDI on an Ultrasound (DOOM, Duke Nukem 3D, Warcraft II) has no synth to send notes to: it
// loads %ULTRADIR%\MIDI\ACPIANO.PAT and the rest into the card and plays them itself. Gravis's own set is
// theirs, so none ships: these are the same names and the same format (the SDK's PATCH.H) with our sounds.
//
// A SONG'S INSTRUMENTS SHARE ONE MEGABYTE, so a file is held to Gravis's sizes, not the SoundFont's: a few
// key zones, resampled, and a sample still too long is cut and given a loop of its own (cut_loop()), its
// envelope taking over the decay that was cut away.
//
// The files stay on the disk until the SoundFont changes: MADEFROM.TXT, written last, names what they
// were made from, so a set cut short is made again.
#include "dos16.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "media/usnd_sf2.h"

#define VERSION 1                 // of what this file makes: raised, everyone's set is made again
#define ZONES 4                   // key zones a patch keeps
#define TONE_BYTES 36000u         // a melodic patch's samples, all zones together
#define DRUM_BYTES 16000u
#define MIN_RATE 14000.0          // resampled no lower than this to fit
#define TAPS 20                   // the resampler's, at the lower of the two rates

static const char *const tone_name[128] = {
    "acpiano", "britepno", "synpiano", "honky", "epiano1", "epiano2", "hrpschrd", "clavinet",
    "celeste", "glocken", "musicbox", "vibes", "marimba", "xylophon", "tubebell", "santur",
    "homeorg", "percorg", "rockorg", "church", "reedorg", "accordn", "harmonca", "concrtna",
    "nyguitar", "acguitar", "jazzgtr", "cleangtr", "mutegtr", "odguitar", "distgtr", "gtrharm",
    "acbass", "fngrbass", "pickbass", "fretless", "slapbas1", "slapbas2", "synbass1", "synbass2",
    "violin", "viola", "cello", "contraba", "tremstr", "pizzcato", "harp", "timpani",
    "marcato", "slowstr", "synstr1", "synstr2", "choir", "doo", "voices", "orchhit",
    "trumpet", "trombone", "tuba", "mutetrum", "frenchrn", "hitbrass", "synbras1", "synbras2",
    "sprnosax", "altosax", "tenorsax", "barisax", "oboe", "englhorn", "bassoon", "clarinet",
    "piccolo", "flute", "recorder", "woodflut", "bottle", "shakazul", "whistle", "ocarina",
    "sqrwave", "sawwave", "calliope", "chiflead", "charang", "voxlead", "lead5th", "basslead",
    "fantasia", "warmpad", "polysyn", "ghostie", "bowglass", "metalpad", "halopad", "sweeper",
    "aurora", "soundtrk", "crystal", "atmosphr", "freshair", "unicorn", "echovox", "startrak",
    "sitar", "banjo", "shamisen", "koto", "kalimba", "bagpipes", "fiddle", "shannai",
    "carillon", "agogo", "steeldrm", "woodblk", "taiko", "toms", "syntom", "revcym",
    "fx-fret", "fx-blow", "seashore", "jungle", "telephon", "helicptr", "applause", "pistol",
};
#define DRUM_FIRST 27             // the key of the first of these
static const char *const drum_name[] = {
    "highq", "slap", "scratch1", "scratch2", "sticks", "sqrclick", "metclick", "metbell", "kick1", "kick2",
    "stickrim", "snare1", "claps", "snare2", "tomlo2", "hihatcl", "tomlo1", "hihatpd", "tommid2", "hihatop",
    "tommid1", "tomhi2", "cymcrsh1", "tomhi1", "cymride1", "cymchina", "cymbell", "tamborin", "cymsplsh", "cowbell",
    "cymcrsh2", "vibslap", "cymride2", "bongohi", "bongolo", "congahi1", "congahi2", "congalo", "timbaleh", "timbalel",
    "agogohi", "agogolo", "cabasa", "maracas", "whistle1", "whistle2", "guiro1", "guiro2", "clave", "woodblk1",
    "woodblk2", "cuica1", "cuica2", "triangl1", "triangl2", "shaker", "jingles", "belltree", "castinet", "surdo1",
    "surdo2",
};

// The file's four records (PATCH.H, packed), each field put where its offset says.
enum { HEAD = 129, INST = 63, LAYER = 47, SAMPLE = 96 };
static void p16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *p, uint32_t v) { p16(p, v & 0xFFFF); p16(p + 2, v >> 16); }

struct wave {
    int16_t *s;
    uint32_t n, loop_start, loop_end;   // in samples; equal: none
    double rate;                  // its playback rate at the region's root
    double decay;                 // dB a second that cut_loop() cut away: the envelope's to do
};

static double key_hz(double key) { return 440.0 * pow(2, (key - 69) / 12); }
static double tc_seconds(int tc) { return tc <= -12000 ? 0 : pow(2, tc / 1200.0); }

// --- the samples ----------------------------------------------------------------------------

struct src { const int16_t *d; uint32_t start, end, ls, le; };
static double at(const struct src *s, int64_t i) {
    if (s->le > s->ls && i >= s->le) i = s->ls + (i - s->ls) % (s->le - s->ls);
    return i < s->start || i >= s->end ? 0 : s->d[i];
}

// The resampler's kernel by |t| / its half width: a sinc of TAPS / 2 lobes a side under a raised cosine.
#define KERNEL 2048
static float g_kernel[KERNEL + 2];
static void kernel_init(void) {
    if (g_kernel[0]) return;
    for (int i = 0; i <= KERNEL; i++) {
        double u = (double)i / KERNEL, a = u * TAPS * M_PI / 2;
        g_kernel[i] = (float)((i ? sin(a) / a : 1) * (0.5 + 0.5 * cos(M_PI * u)));
    }
}

// `src` at `ratio` of its rate, low-passed at `cut` of its rate. A loop comes out a whole number of samples
// long and starts on one, so it closes as cleanly as it did: *ratio is moved to the nearest that does.
static int resample(const struct src *s, double *ratio, double cut, double gain, uint32_t max, struct wave *w) {
    uint32_t loop = s->le - s->ls;
    if (loop) {
        double l = floor(loop * *ratio + 0.5);
        *ratio = (l < 1 ? 1 : l) / loop;
    }
    double r = *ratio, origin = s->start;
    uint32_t n = (uint32_t)((s->end - s->start) * r);
    w->loop_start = w->loop_end = 0;
    if (loop) {
        w->loop_start = (uint32_t)((s->ls - s->start) * r);
        w->loop_end = w->loop_start + (uint32_t)(loop * r + 0.5);
        origin = s->ls - w->loop_start / r;
        n = w->loop_end;
    }
    if (!loop && n > max) n = max;                     // a loop fits already, bar its rounding
    w->n = n;
    w->s = calloc(n + 4, sizeof *w->s);               // room for loop_tail()'s
    if (!w->s) return -1;
    if (cut > 0.5 * r) cut = 0.5 * r;
    double half = TAPS / (4 * cut);                    // the window's reach, in source samples
    for (uint32_t i = 0; i < n; i++) {
        double x = origin + i / r, sum = 0, norm = 0;
        for (int64_t k = (int64_t)ceil(x - half); k <= (int64_t)floor(x + half); k++) {
            double t = fabs((double)k - x) / half * KERNEL;
            int j = t < KERNEL ? (int)t : KERNEL;
            double h = g_kernel[j] + (g_kernel[j + 1] - g_kernel[j]) * (t - j);
            sum += h * at(s, k);
            norm += h;
        }
        double v = norm > 0 ? sum / norm * gain : 0;
        w->s[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrint(v));
    }
    return 0;
}

static double rms(const int16_t *s, uint32_t n) {
    double e = 0;
    for (uint32_t i = 0; i < n; i++) e += (double)s[i] * s[i];
    return n ? sqrt(e / n) : 0;
}

// A wave cut at `n` samples loops over its last part: from the place there most like its end, the end
// faded into what comes before that place so the two meet. What it would have died away by after the
// cut is measured before it, for the envelope.
static void cut_loop(struct wave *w) {
    uint32_t n = w->n, win = (uint32_t)(w->rate * 0.012), lo = n / 2;
    if (win < 32 || lo < 2 * win) return;
    double best = -2;
    uint32_t from = lo;
    const int16_t *e = w->s + n - win;
    double ee = rms(e, win);
    for (uint32_t p = lo; p + 2 * win < n; p++) {      // candidate loop starts: the window before each
        const int16_t *q = w->s + p - win;
        double x = 0;
        for (uint32_t i = 0; i < win; i += 2) x += (double)q[i] * e[i];
        double c = x * 2 / win / (ee * rms(q, win) + 1);
        if (c > best) best = c, from = p;
    }
    double a = rms(w->s + lo - win, 2 * win), b = rms(w->s + n - 2 * win, 2 * win);
    if (a > b && b > 0) w->decay = 20 * log10(a / b) / ((n - win - lo) / w->rate);
    // The loop held at its end's level throughout, or it would pump: the fall is the envelope's now.
    double per = w->decay / 20 * log(10) / w->rate;
    for (uint32_t i = from - win; i < n; i++) {
        double v = w->s[i] * exp(per * ((double)i - (from - win)));
        w->s[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    for (uint32_t i = 0; i < win; i++) {
        double t = (i + 1.0) / win;
        w->s[n - win + i] = (int16_t)(w->s[n - win + i] * (1 - t) + w->s[from - win + i] * t);
    }
    w->loop_start = from;
    w->loop_end = n;
}

// A sample's place in the bank, and the pitch `key` plays it at: cents above its own.
static double cents_at(const struct sf2_region *r, int key) {
    return (key - r->root) * (double)r->gen[SF2_SCALE_TUNING] + r->gen[SF2_COARSE_TUNE] * 100 + r->gen[SF2_FINE_TUNE] +
           r->correction;
}

// The region's sound as a wave of at most `bytes`, its rate no higher than `top`: a patch holds 16 bits of it.
static int make_wave(const struct sf2_bank *b, const struct sf2_region *r, uint32_t bytes, double top, struct wave *w) {
    int loops = (r->gen[SF2_SAMPLE_MODES] & 1) && r->loop_end > r->loop_start + 1;
    struct src s = { b->data, r->start, loops ? r->loop_end : r->end, loops ? r->loop_start : 0, loops ? r->loop_end : 0 };
    uint32_t max = bytes / 2;
    double ratio = (double)max / (s.end - s.start + 1.0), least = MIN_RATE / r->rate;
    if (ratio < least) ratio = least;
    if (ratio > 1) ratio = 1;
    if (ratio * r->rate > top) ratio = top / r->rate;
    if (loops && (s.end - s.start) * ratio > max) {    // its own loop is out of reach: cut_loop() makes one
        s.end = r->end;
        s.ls = s.le = 0;
    }
    // The region's low-pass filter where it settles, half its envelope's sweep over it: baked in.
    double fc = r->gen[SF2_FILTER_FC] + (r->gen[SF2_MODENV_FC] > 0 ? r->gen[SF2_MODENV_FC] / 2 : 0);
    double hz = 8.176 * pow(2, fc / 1200), low = 6 * key_hz(r->root);
    // Never down to the note itself: a bank opens such a filter with the key, which one sample cannot.
    if (hz < low) hz = low;
    double cut = hz > 13000 ? 0.5 : hz / r->rate;
    if (cut > 0.5) cut = 0.5;
    double gain = pow(10, -(r->gen[SF2_ATTENUATION] * 0.04) / 20);   // 0.4 of a centibel a unit, as usnd_synth.c
    uint32_t whole = (uint32_t)((s.end - s.start) * ratio);
    if (resample(&s, &ratio, cut, gain > 1 ? 1 : gain, max, w) < 0) return -1;
    w->rate = r->rate * ratio;
    w->decay = 0;
    if (!s.le && whole > w->n) {
        cut_loop(w);
        // A sample with no loop of its own ENDS: silent by when it would have, however level its cut end was.
        double left = (whole - w->n) / w->rate;
        if (!loops && w->loop_end && w->decay < 60 / left) w->decay = 60 / left;
    }
    // The sample past the loop, for the card's interpolation: the loop's first ones again.
    if (w->loop_end) {
        for (int i = 0; i < 2; i++) w->s[w->loop_end + i] = w->s[w->loop_start + i % (w->loop_end - w->loop_start)];
        w->n = w->loop_end + 2;
    }
    return 0;
}

// --- the envelope ------------------------------------------------------------------------------

// A ramp's rate register to move `units` of the volume's 12 bits in `t` seconds: the finest of the four
// step clocks that is slow enough. A game writes the file's rates to the card as they are, and the card
// steps them once a frame: 22050 a second with the 28 voices DOOM's sound system enables.
#define RAMP_HZ 22050
static uint8_t ramp_rate(double units, double t) {
    double per = t > 0 ? units / (t * RAMP_HZ) : 1e9;
    for (int s = 0; s < 4; s++, per *= 8)
        if (per >= 1 || s == 3) {
            int inc = per >= 63 ? 63 : per < 1 ? 1 : (int)(per + 0.5);
            // A step of 1 to 3 is coarse, the next clock's 8 to 24 finer.
            if (inc >= 8 || s == 3) return (uint8_t)(s << 6 | inc);
        }
    return 0xC1;
}

#define PEAK 252                  // an envelope's top, of 255
#define UNITS_DB (16 * 16 / 6.0206)   // 12-bit volume steps a decibel

static void envelope(uint8_t *rate, uint8_t *offset, const struct sf2_region *r, const struct wave *w, int holds) {
    double sus_db = r->gen[SF2_VOLENV_SUSTAIN] / 10.0;
    if (sus_db < 0) sus_db = 0;
    double sus = PEAK - sus_db * UNITS_DB / 16;
    double decay = tc_seconds(r->gen[SF2_VOLENV_DECAY]), fall = decay > 0 ? 96 / decay : 0;
    if (w->decay > 0.5) {                              // the sample's own, on top of the bank's
        fall = (sus_db > 1 ? fall : 0) + w->decay;
        sus = 0;
    }
    if (!holds && !w->loop_end) sus = PEAK, fall = 0;  // one that just plays out needs none
    // EVERY STEP GOES DOWN AND TAKES TIME, silence being 10, 8, 4, 0: a ramp with nowhere to go ends at once,
    // and the SDK's interrupt handler, in DOOM and others, takes a voice's second end in one pass for an echo
    // of the first -- the envelope then stops there and the note sounds on.
    if (sus > PEAK - 4) sus = PEAK - 4;
    if (sus < 10) sus = 10;
    static const uint8_t fast = 63, slow = 0x42;       // slow: a level or two in some milliseconds
    // The bank's attack is straight in amplitude, the card's in decibels: most of the first is loud.
    rate[0] = ramp_rate(PEAK * 16, tc_seconds(r->gen[SF2_VOLENV_ATTACK]) * 0.7);
    offset[0] = PEAK;
    rate[1] = slow;
    offset[1] = PEAK - 2;
    rate[2] = fall > 0 ? ramp_rate(fall * UNITS_DB, 1) : slow;
    offset[2] = (uint8_t)sus;
    double rel = tc_seconds(r->gen[SF2_VOLENV_RELEASE]);
    rate[3] = rel < 0.02 ? ramp_rate(PEAK * 16, 0.02) : ramp_rate(96 * UNITS_DB, rel);
    offset[3] = 8;
    rate[4] = rate[5] = fast;
    offset[4] = 4;
    offset[5] = 0;
}

// --- the file ---------------------------------------------------------------------------------

struct zone { int lo, hi; const struct sf2_region *r; };

// How loud a region starts: its first half second as a held key plays it, 512 samples of that. A key-up
// layer (a silent loop, its click behind it) is silence here.
static double loudness(const struct sf2_bank *b, const struct sf2_region *r) {
    int loops = (r->gen[SF2_SAMPLE_MODES] & 1) && r->loop_end > r->loop_start;
    struct src s = { b->data, r->start, r->end, r->loop_start, loops ? r->loop_end : 0 };
    uint32_t n = r->rate / 2, step = n / 512 + 1;
    double e = 0;
    for (uint32_t i = 0; i < n; i += step) e += at(&s, r->start + i) * at(&s, r->start + i);
    return sqrt(e / (n / step + 1)) * pow(10, -r->gen[SF2_ATTENUATION] * 0.002);
}

// The region that carries key `key` at an ordinary velocity: of several (a stereo pair, a layer), the loudest.
static const struct sf2_region *region_at(const struct sf2_bank *b, const struct sf2_preset *p, int key) {
    const struct sf2_region *best = 0;
    double loud = 0;
    for (uint32_t i = p->first; i < p->first + p->count; i++) {
        const struct sf2_region *r = &b->regions[i];
        if (key < r->key_lo || key > r->key_hi || 96 < r->vel_lo || 96 > r->vel_hi || r->end < r->start + 8) continue;
        double l = loudness(b, r);
        if (!best || l > loud) best = r, loud = l;
    }
    return best;
}

// The keys a song uses, 0-127 split where the region changes, then the narrowest zones given to a neighbour
// until ZONES are left.
static int zones_of(const struct sf2_bank *b, const struct sf2_preset *p, struct zone *z) {
    struct zone all[128];
    int n = 0;
    for (int k = 24; k <= 108; k++) {
        const struct sf2_region *r = region_at(b, p, k);
        if (!r) continue;
        if (n && all[n - 1].r == r) all[n - 1].hi = k;
        else all[n++] = (struct zone){ k, k, r };
    }
    while (n > ZONES) {
        int thin = 0;
        for (int i = 1; i < n; i++)
            if (all[i].hi - all[i].lo < all[thin].hi - all[thin].lo) thin = i;
        // Upward when it can: a sample played lower than it was made is dull, higher it is thin and short.
        int to = thin + 1 < n ? thin + 1 : thin - 1;
        if (to > thin) all[to].lo = all[thin].lo;
        else all[to].hi = all[thin].hi;
        memmove(&all[thin], &all[thin + 1], (size_t)(n - thin - 1) * sizeof *all);
        n--;
    }
    for (int i = 0; i < n; i++) {
        z[i] = all[i];
        z[i].lo = i ? all[i - 1].hi + 1 : 0;           // no key between two zones is nobody's
    }
    if (n) z[n - 1].hi = 127;
    return n;
}

// The four parts as one string, the caller's to free.
static char *joined(const char *a, const char *b, const char *c, const char *d) {
    size_t n = strlen(a) + strlen(b) + strlen(c) + strlen(d) + 1;
    char *s = malloc(n);
    if (s) snprintf(s, n, "%s%s%s%s", a, b, c, d);
    return s;
}

static int write_patch(const struct sf2_bank *b, const char *dir, const char *name, int number, const struct zone *z,
                       int nz, int drum) {
    struct wave w[ZONES] = { 0 };
    uint8_t rec[ZONES][SAMPLE] = { 0 };
    uint32_t data = 0;
    int bad = 0;
    for (int i = 0; i < nz && !bad; i++) {
        const struct sf2_region *r = z[i].r;
        // A sample's own pitch: a tone's as a frequency (its root), a drum's in the RATE, so that its key
        // is its root and it sounds right whether a program plays the key or the root.
        double cents = cents_at(r, drum ? z[i].lo : r->root), up = drum ? pow(2, cents / 1200) : 1;
        if (make_wave(b, r, (drum ? DRUM_BYTES : TONE_BYTES) / (unsigned)nz, 64000 / up, &w[i]) < 0) { bad = 1; break; }
        uint8_t *p = rec[i];
        int holds = !drum && w[i].loop_end;
        double rate = w[i].rate * up;
        double root = drum ? key_hz(z[i].lo) : key_hz(r->root - cents / 100);
        double hz = rate > 65535 ? 65535 : floor(rate + 0.5);   // over `top` only by a short loop's rounding
        root *= hz / rate;                             // the rate is whole hertz: the root takes the rest
        snprintf((char *)p, 7, "%.6s", name);
        p32(p + 8, w[i].n * 2);
        p32(p + 12, w[i].loop_start * 2);
        p32(p + 16, w[i].loop_end ? w[i].loop_end * 2 : w[i].n * 2);
        p16(p + 20, (unsigned)hz);
        p32(p + 22, (uint32_t)lrint(key_hz(drum ? 0 : z[i].lo) * 1000));
        p32(p + 26, (uint32_t)lrint(key_hz(drum ? 127 : z[i].hi) * 1000));
        p32(p + 30, (uint32_t)lrint(root * 1000));
        p16(p + 34, 1);                                // "tune", unused since the rate says it
        p[36] = 7;                                     // the middle
        envelope(p + 37, p + 43, r, &w[i], holds);
        // 16-bit, an envelope, and a loop; a sustained one waits for the key's release.
        p[55] = (uint8_t)(0x01 | 0x40 | (w[i].loop_end ? 0x04 : 0) | (holds ? 0x20 : 0));
        p16(p + 56, (unsigned)(drum ? z[i].lo : 60));
        p16(p + 58, drum ? 0 : 1024);                  // a drum's pitch does not follow the key
        data += w[i].n * 2;
    }
    uint8_t head[HEAD + INST + LAYER] = { 0 }, *in = head + HEAD, *la = in + INST;
    memcpy(head, "GF1PATCH110", 12);
    memcpy(head + 12, "ID#000002", 10);
    snprintf((char *)head + 22, 60, "SaunaOS, from %.40s", b->name[0] ? b->name : "a SoundFont");
    head[82] = 1;                                      // instruments
    head[83] = 14;                                     // voices
    p16(head + 85, (unsigned)nz);
    p16(head + 87, 127);
    p32(head + 89, data);
    p16(in, (unsigned)number);
    snprintf((char *)in + 2, 16, "%s", name);
    p32(in + 18, INST + LAYER + (uint32_t)nz * SAMPLE + data);
    in[22] = 1;                                        // layers
    p32(la + 2, (uint32_t)nz * SAMPLE + data);
    la[6] = (uint8_t)nz;
    char *path = joined(dir, "/", name, ".pat");
    FILE *f = bad || !path ? 0 : fopen(path, "wb");
    free(path);
    if (!f) bad = 1;
    else {
        bad |= fwrite(head, sizeof head, 1, f) != 1;
        for (int i = 0; i < nz; i++) {                 // each sample's record, then its data
            bad |= fwrite(rec[i], SAMPLE, 1, f) != 1;
            for (uint32_t k = 0; k < w[i].n; k++) p16((uint8_t *)&w[i].s[k], (uint16_t)w[i].s[k]);
            bad |= fwrite(w[i].s, 2, w[i].n, f) != w[i].n;
        }
        bad |= fclose(f) != 0;
    }
    for (int i = 0; i < nz; i++) free(w[i].s);
    return bad ? -1 : 0;
}

// The drum kit's region for key `key`; a key the kit leaves out has its nearest neighbour's.
static const struct sf2_region *drum_at(const struct sf2_bank *b, const struct sf2_preset *kit, int key) {
    for (int off = 0; off < 64; off++) {
        const struct sf2_region *r = region_at(b, kit, key + off);
        if (!r && off) r = region_at(b, kit, key - off);
        if (r) return r;
    }
    return 0;
}

static int stamp_is(const char *path, const char *want) {
    char have[400] = "";
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(have, 1, sizeof have - 1, f);
    fclose(f);
    return n == strlen(want) && !memcmp(have, want, n);
}

int gus16_patches(const char *root, const char *sf2) {
    char from[400], bankpath[256];
    struct stat st = { 0 };
    sf2_default_path(sf2, bankpath, sizeof bankpath);
    stat(bankpath, &st);
    snprintf(from, sizeof from, "%d %s %lld %lld\r\n", VERSION, bankpath, (long long)st.st_size, (long long)st.st_mtime);
    char *stamp = joined(root, "/ULTRASND/MADEFROM.TXT", "", ""), *dir = 0;
    struct sf2_bank *b;
    int made = stamp && stamp_is(stamp, from);
    if (made || !stamp || sf2_get_default(sf2, &b) < 0) {
        free(stamp);
        return made ? 0 : -1;
    }
    static const char *const sub[] = { "", "/ULTRASND", "/ULTRASND/MIDI" };
    int bad = 0;
    kernel_init();
    for (int i = 0; i < 3; i++) {
        free(dir);
        dir = joined(root, sub[i], "", "");
        if (!dir || (mkdir(dir, 0755) < 0 && errno != EEXIST)) bad = 1;
    }
    remove(stamp);
    const struct sf2_preset *kit = sf2_find(b, 128, 0), *piano = sf2_find(b, 0, 0);
    for (int i = 0; i < 128 && !bad; i++) {
        const struct sf2_preset *p = sf2_find(b, 0, i);
        struct zone z[ZONES];
        int n = p ? zones_of(b, p, z) : 0;
        if (!n && piano) n = zones_of(b, piano, z);
        if (n && write_patch(b, dir, tone_name[i], i, z, n, 0) < 0) bad = 1;
        if (n && i == 127 && write_patch(b, dir, "ringwhsl", i, z, n, 0) < 0) bad = 1;   // DOOM's name for it
    }
    for (unsigned i = 0; i < sizeof drum_name / sizeof drum_name[0] && !bad && kit; i++) {
        int key = DRUM_FIRST + (int)i;
        struct zone z = { key, key, drum_at(b, kit, key) };
        if (z.r && write_patch(b, dir, drum_name[i], key, &z, 1, 1) < 0) bad = 1;
    }
    sf2_put(b);
    free(dir);
    FILE *f = bad ? 0 : fopen(stamp, "wb");
    free(stamp);
    if (!f) return -1;
    bad = fputs(from, f) < 0;
    return fclose(f) != 0 || bad ? -1 : 0;
}

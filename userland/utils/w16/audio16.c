// audio16.c -- what a DOS machine sounds like (dos16.h): each emulated
// millisecond becomes DOS16_AUDIO_MS_FRAMES stereo frames at 48 kHz, the PC
// speaker, the Sound Blaster's samples, the OPL3, the MIDI synth and the CD-ROM drive's music
// (cdrom16.c) and an Ultrasound's voices (gus16.c) mixed into d->audio.frame, which the window pushes to the sound daemon and the host
// check writes out.
//
// RENDERED UP TO NOW BEFORE EVERY CHANGE: a write to port 61h, the PIT's
// counter 2, the DSP, the mixer or the OPL first calls audio16_update(), so
// the frames before it are made with the state that played then, and the
// change lands within a frame (21 microseconds). The speaker is integrated
// over each frame's time, so a program pulsing it faster than 48 kHz -- PWM
// samples, RealSound's way -- comes out as the level it averaged. The Sound
// Blaster, the OPL and MIDI are taken at each frame's END: a frame being
// rendered late, after a new transfer started inside it, plays that transfer.
// MIDI is the card's master level only: the CT1745 has no control of its own
// for a synth on the MPU-401's port.
//
// A machine that never touched a sound device renders nothing (d->audio.used).
#include "dos16.h"

#include "media/umidi.h"
#include "media/uopl.h"

#define FRAMES DOS16_AUDIO_MS_FRAMES
#define SPK_AMP 10000               // the speaker pushed out, before its DC is blocked: +-5000 a square wave

static uint64_t frame_end(const struct dos16 *d, unsigned k) {
    return d->ms * 1000000ull + (uint64_t)(k + 1) * 1000000ull / FRAMES;
}

static int16_t clip(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

static void finish_frame(struct dos16 *d, uint64_t start, uint64_t end, const int32_t vg[2], const int32_t fg[2],
                         const int32_t mg[2], const int32_t cg[2], const int32_t midi[2]) {
    struct dos16_audio *a = &d->audio;
    // The speaker's level over the frame, then a one-pole DC blocker (about 37 Hz): the cone moves
    // with changes, and a speaker left pushed out is silent.
    int32_t x = (int32_t)(a->spk_acc / (int64_t)(end - start) * SPK_AMP / 65536);
    // Divided, not shifted: a shift floors, and the filter would settle at -1 instead of silence.
    int32_t y = x - a->spk_in + (int32_t)((int64_t)a->spk_out * 1019 / 1024);
    a->spk_in = x;
    a->spk_out = y;
    a->spk_acc = 0;
    int32_t l, r;
    sb16_sample(d, end, &l, &r);
    int16_t o[2] = { 0, 0 };
    if (d->sb.opl_used && d->sb.opl) uopl_render(d->sb.opl, o, 1);
    int32_t cl, cr, gl, gr;
    cdrom16_sample(d, &cl, &cr);
    gus16_sample(d, end, &gl, &gr);                   // a card of its own: past the Sound Blaster's mixer
    a->frame[2 * a->done] = clip(y + l * vg[0] / 4096 + o[0] * fg[0] / 4096 + (midi[0] >> 16) * mg[0] / 4096 +
                                 cl * cg[0] / 4096 + gl);
    a->frame[2 * a->done + 1] = clip(y + r * vg[1] / 4096 + o[1] * fg[1] / 4096 + (midi[1] >> 16) * mg[1] / 4096 +
                                     cr * cg[1] / 4096 + gr);
    a->done++;
}

static void render_to(struct dos16 *d, uint64_t now) {
    struct dos16_audio *a = &d->audio;
    uint64_t ms0 = d->ms * 1000000ull;
    if (now > ms0 + 1000000ull) now = ms0 + 1000000ull;
    if (a->at_ns < ms0) a->at_ns = ms0;
    sb16_advance(d, now);
    gus16_advance(d, now);
    if (!a->used) {                                   // nothing sounds: keep the place only
        while (a->done < FRAMES && frame_end(d, a->done) <= now) a->done++;
        if (now > a->at_ns) a->at_ns = now;
        return;
    }
    int32_t vg[2], fg[2], mg[2], cg[2];
    sb16_gains(d, vg, fg, mg);
    sb16_cd_gain(d, cg);
    // MIDI for every frame this call finishes, in one go: the synth renders blocks, not frames.
    int32_t midi[FRAMES * 2] = { 0 };
    unsigned n = 0, first = a->done;
    while (first + n < FRAMES && frame_end(d, first + n) <= now) n++;
    if (n && d->sb.midi_used && d->sb.midi) umidi_render(d->sb.midi, midi, (long)n);
    while (a->done < FRAMES && a->at_ns < now) {
        uint64_t fe = frame_end(d, a->done), seg = now < fe ? now : fe;
        a->spk_acc += (int64_t)pc16_speaker(d, a->at_ns, seg) * (int64_t)(seg - a->at_ns);
        a->at_ns = seg;
        if (seg < fe) break;
        finish_frame(d, a->done ? frame_end(d, a->done - 1) : ms0, fe, vg, fg, mg, cg, midi + 2 * (a->done - first));
    }
}

void audio16_update(struct dos16 *d) { render_to(d, pc16_now_ns(d)); }

void audio16_end_ms(struct dos16 *d) {
    render_to(d, (d->ms + 1) * 1000000ull);
    d->audio.done = 0;
}

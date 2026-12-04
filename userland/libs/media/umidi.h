// media/umidi.h -- a live MIDI out port: the bytes a program sends a
// synthesizer, one at a time, played by usnd_synth over the system's
// General MIDI SoundFont (sf2_get_default). usnd_mid.c drives the same
// synth from a file; this is the other driver usnd_synth.h names.
//
// The byte stream is MIDI 1.0's: running status, real-time bytes (F8h-FFh)
// anywhere without disturbing it, SysEx collected only to recognise a GM,
// GS or XG reset, other system messages skipped with their data.
//
// Not thread-safe: one caller at a time, like the synth beneath it.
#ifndef UMIDI_H
#define UMIDI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct umidi;

// A port rendering at `rate`, over the bank at `sf2` (NULL: the default
// bank). NULL when no bank loads or memory runs out.
struct umidi *umidi_open(uint32_t rate, const char *sf2);
void umidi_close(struct umidi *m);

// One byte of the stream; a message it completes sounds from the next
// frame rendered.
void umidi_byte(struct umidi *m, uint8_t b);

// Every voice silenced, every controller at its power-on value, and the
// parser waiting for a status byte.
void umidi_reset(struct umidi *m);

// As usynth_render: interleaved s32 stereo, full scale in the top bits.
void umidi_render(struct umidi *m, int32_t *out, long frames);

// Whether a SysEx message's bytes after F0h (its F7h optional) are a GM1/GM2
// System On, a GS Reset or an XG System On, for any device id.
int umidi_sysex_is_reset(const uint8_t *p, size_t n);

#ifdef __cplusplus
}
#endif

#endif

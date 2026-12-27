// A tone through SDL2's audio CALLBACK -- ScummVM's shape -- by way of
// sdl2-compat, for tools/tests/sweep/sdl_audio_test.py: 1.5 s of 750 Hz,
// mono S16 at 22.05 kHz, in buffers bigger than usnd's whole queue. A different pitch from sdltone_test's, so a
// recording cannot be the other program's. Lines: "sdltone2: driver
// <name>", then "sdltone2: played on <driver>" or "sdltone2: failed: <why>".
#include <SDL2/SDL.h>
#include <stdarg.h>
#include <stdio.h>
#include "rt/sys.h"

#define RATE 22050
#define HZ 750.0f

// ONE WRITE A LINE: another program's line lands between two.
static void say(const char *fmt, ...) {
    char line[180];
    int at = snprintf(line, sizeof line, "sdltone2: ");
    int room = (int)sizeof line - 1 - at;   // the newline's byte kept
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line + at, (size_t)room, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > room - 1) n = room - 1;
    line[at + n] = '\n';
    line[at + n + 1] = '\0';
    sys_eprint(line);
}

static SDL_atomic_t g_done;
static int g_pos, g_left = RATE * 3 / 2;

// The audio thread's: g_pos and g_left are its alone.
static void fill(void *userdata, Uint8 *stream, int len) {
    (void)userdata;
    Sint16 *out = (Sint16 *)stream;
    for (int i = 0; i < len / 2; i++, g_pos++) {
        out[i] = g_left > 0 ? (Sint16)(16000.0f * SDL_sinf(2.0f * 3.14159265f * HZ * (float)g_pos / RATE)) : 0;
        if (g_left > 0 && --g_left == 0) SDL_AtomicSet(&g_done, 1);
    }
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    if (SDL_Init(SDL_INIT_AUDIO) != 0) {
        say("failed: init: %s", SDL_GetError());
        return 1;
    }
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 16384;   // twice usnd's queue: the driver must push it in pieces
    want.callback = fill;
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!dev) {
        say("failed: open: %s", SDL_GetError());
        return 1;
    }
    say("driver %s", SDL_GetCurrentAudioDriver());
    SDL_PauseAudioDevice(dev, 0);
    while (!SDL_AtomicGet(&g_done)) SDL_Delay(20);
    SDL_Delay(200);   // the callback's last buffer, still ahead of the card
    const char *drv = SDL_GetCurrentAudioDriver();
    char name[32];
    SDL_strlcpy(name, drv ? drv : "none", sizeof name);
    SDL_CloseAudioDevice(dev);
    SDL_Quit();
    say("played on %s", name);
    return 0;
}

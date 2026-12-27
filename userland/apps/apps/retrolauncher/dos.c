// dos.c -- what Retro Launcher says of a DOS program (DOS stage 5, docs/design/dos-design.md): which
// icon its tile has, and its last run's `used ...` lines (common/w16prefs.h) put into words -- the
// page's words for its last run and the tile's short second line. Text only: the page and
// its settings are retrolauncher.c's.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "apps/apps/retrolauncher/retrolauncher.h"

static int ends_with(const char *path, const char *ext) {
    size_t n = strlen(path), e = strlen(ext);
    return n > e + 1 && path[n - e - 1] == '.' && !strcasecmp(path + n - e, ext);
}

int retro_dos_by_name(const char *path) {
    return ends_with(path, "com") || ends_with(path, "bat") || ends_with(path, "bas");
}

int retro_is_program(const char *name) { return ends_with(name, "exe") || retro_dos_by_name(name); }

const char *retro_dos_icon(const char *path) {
    return ends_with(path, "bas") ? "dosbasic" : ends_with(path, "bat") ? "dosbatch" : "dosprompt";
}

// A video mode: what it is, and the card it needs -- the ET4000's own, VESA's SVGA modes, VGA's own, EGA's,
// CGA's, else text. Mode X is 13h unchained, so a game that used it reads as 13h's 256 colours; 6Ah is VESA's 102h.
enum { CARD_TEXT, CARD_CGA, CARD_EGA, CARD_VGA, CARD_VESA, CARD_ET4000 };
static const struct { unsigned mode; int card; const char *what; } MODES[] = {
    { 0x04, CARD_CGA, "CGA 320x200, 4 colours" }, { 0x05, CARD_CGA, "CGA 320x200, 4 greys" },
    { 0x06, CARD_CGA, "CGA 640x200, 2 colours" }, { 0x0D, CARD_EGA, "EGA 320x200, 16 colours" },
    { 0x0E, CARD_EGA, "EGA 640x200, 16 colours" }, { 0x0F, CARD_EGA, "EGA 640x350, monochrome" },
    { 0x10, CARD_EGA, "EGA 640x350, 16 colours" }, { 0x11, CARD_VGA, "VGA 640x480, 2 colours" },
    { 0x12, CARD_VGA, "VGA 640x480, 16 colours" }, { 0x13, CARD_VGA, "VGA 320x200, 256 colours" },
    { 0x6A, CARD_VESA, "VESA 800x600, 16 colours" }, { 0x102, CARD_VESA, "VESA 800x600, 16 colours" },
    { 0x100, CARD_VESA, "VESA 640x400, 256 colours" }, { 0x101, CARD_VESA, "VESA 640x480, 256 colours" },
    { 0x103, CARD_VESA, "VESA 800x600, 256 colours" }, { 0x105, CARD_VESA, "VESA 1024x768, 256 colours" },
    { 0x107, CARD_VESA, "VESA 1280x1024, 256 colours" },
    { 0x10D, CARD_VESA, "VESA 320x200, 32,768 colours" }, { 0x10E, CARD_VESA, "VESA 320x200, 65,536 colours" },
    { 0x10F, CARD_VESA, "VESA 320x200, 16.7 million colours" },
    { 0x110, CARD_VESA, "VESA 640x480, 32,768 colours" }, { 0x111, CARD_VESA, "VESA 640x480, 65,536 colours" },
    { 0x112, CARD_VESA, "VESA 640x480, 16.7 million colours" },
    { 0x113, CARD_VESA, "VESA 800x600, 32,768 colours" }, { 0x114, CARD_VESA, "VESA 800x600, 65,536 colours" },
    { 0x115, CARD_VESA, "VESA 800x600, 16.7 million colours" },
    { 0x116, CARD_VESA, "VESA 1024x768, 32,768 colours" }, { 0x117, CARD_VESA, "VESA 1024x768, 65,536 colours" },
    { 0x118, CARD_VESA, "VESA 1024x768, 16.7 million colours" },
    { 0x119, CARD_VESA, "VESA 1280x1024, 32,768 colours" }, { 0x11A, CARD_VESA, "VESA 1280x1024, 65,536 colours" },
    { 0x11B, CARD_VESA, "VESA 1280x1024, 16.7 million colours" },
    { 0x140, CARD_VESA, "VESA 320x200, 16.7 million colours" }, { 0x141, CARD_VESA, "VESA 640x480, 16.7 million colours" },
    { 0x142, CARD_VESA, "VESA 800x600, 16.7 million colours" }, { 0x143, CARD_VESA, "VESA 1024x768, 16.7 million colours" },
    { 0x144, CARD_VESA, "VESA 1280x1024, 16.7 million colours" },
    { 0x2E, CARD_ET4000, "ET4000 640x480, 256 colours" }, { 0x30, CARD_ET4000, "ET4000 800x600, 256 colours" },
    { 0x38, CARD_ET4000, "ET4000 1024x768, 256 colours" },
};
static const char *const CARD_NAMES[] = { "Text", "CGA", "EGA", "VGA", "VESA", "ET4000" };

static int mode_at(const char *hex) {
    unsigned m = (unsigned)strtoul(hex, 0, 16);
    for (unsigned i = 0; i < sizeof MODES / sizeof MODES[0]; i++)
        if (MODES[i].mode == m) return (int)i;
    return -1;
}

// "used <word> <rest>": `word`'s line, its rest, or NULL.
static const char *used(char *const *lines, int n, const char *word) {
    size_t k = strlen(word);
    for (int i = 0; i < n; i++)
        if (!strncmp(lines[i], word, k) && (!lines[i][k] || lines[i][k] == ' ')) return lines[i] + k + (lines[i][k] != 0);
    return 0;
}

static void add(char *out, size_t cap, const char *sep, const char *t) {
    size_t n = strlen(out);
    if (n < cap) snprintf(out + n, cap - n, "%s%s", n ? sep : "", t);
}

// The sound it made, most telling first: the Sound Blaster's DSP is digital sound, the OPL music.
static void sound_words(char *const *lines, int n, char *out, size_t cap, int full) {
    int sb = used(lines, n, "sb") != 0, fm = used(lines, n, "fm") != 0;
    if (sb && fm) add(out, cap, " \xc2\xb7 ", full ? "Sound Blaster (digital + FM)" : "Sound Blaster");
    else if (sb) add(out, cap, " \xc2\xb7 ", full ? "Sound Blaster (digital)" : "Sound Blaster");
    else if (fm) add(out, cap, " \xc2\xb7 ", full ? "FM music (OPL)" : "FM music");
    if (used(lines, n, "midi")) add(out, cap, " \xc2\xb7 ", "MIDI");
    if (used(lines, n, "cd")) add(out, cap, " \xc2\xb7 ", "CD audio");
    if (used(lines, n, "speaker") && (full || (!sb && !fm))) add(out, cap, " \xc2\xb7 ", "PC speaker");
}

void retro_dos_used(char *const *lines, int n, char *video, size_t vcap, char *more, size_t mcap) {
    video[0] = more[0] = 0;
    for (int i = 0; i < n; i++) {
        if (strncmp(lines[i], "mode ", 5)) continue;
        int k = mode_at(lines[i] + 5);
        if (k >= 0 && !strstr(video, MODES[k].what)) add(video, vcap, ", then ", MODES[k].what);   // 6Ah is 102h
    }
    if (!video[0]) add(video, vcap, "", "Text");
    if (used(lines, n, "mouse")) add(video, vcap, " \xc2\xb7 ", "the mouse");
    sound_words(lines, n, more, mcap, 1);
    static const struct { const char *word, *how; } MEM[] = { { "dpmi", "through DPMI" }, { "xms", "of XMS" },
                                                              { "ems", "of EMS" } };
    for (unsigned i = 0; i < sizeof MEM / sizeof MEM[0]; i++) {
        const char *kb = used(lines, n, MEM[i].word);
        long v = kb ? strtol(kb, 0, 10) : 0;
        if (v <= 0) continue;
        char t[48];
        if (v % 1024 == 0) snprintf(t, sizeof t, "%ld MB %s", v / 1024, MEM[i].how);
        else if (v >= 1024) snprintf(t, sizeof t, "%.1f MB %s", v / 1024.0, MEM[i].how);
        else snprintf(t, sizeof t, "%ld KB %s", v, MEM[i].how);
        add(more, mcap, " \xc2\xb7 ", t);
    }
}

void retro_dos_summary(char *const *lines, int n, char *out, size_t cap) {
    int card = CARD_TEXT;
    out[0] = 0;
    for (int i = 0; i < n; i++)
        if (!strncmp(lines[i], "mode ", 5)) {
            int k = mode_at(lines[i] + 5);
            if (k >= 0 && MODES[k].card > card) card = MODES[k].card;
        }
    add(out, cap, "", CARD_NAMES[card]);
    sound_words(lines, n, out, cap, 0);
    if (card == CARD_TEXT && !strchr(out, '\xb7') && used(lines, n, "mouse")) add(out, cap, " \xc2\xb7 ", "mouse");
}

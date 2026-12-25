// Persists the console's font size selection across reboots, the same
// way tz.c persists the timezone city -- a small "font.size=<n>" key
// inside the shared /etc/saunaos.conf every setting lives in by default,
// read/applied once at boot (see kernel.c's kernel_main():
// fs_mkdir("/etc") runs before any INIT_CONFIG initcall),
// through the shared reader/writer in kernel/lib/etc_config.c.
//
// `<n>` is a number of pixels, snapped to one of the sizes
// tools/gen/genttf.py bakes in. `font.face` and `font.mono` record the
// DESKTOP's faces, which /bin/fontd draws -- or the literal `builtin`.
#include "font_config.h"
#include "gfx.h"
#include "font_faces.h" // the directory listing -- ring 0 parses no font
#include "fs.h"
#include "knum.h"
#include "kfmt.h"
#include "string.h"
#include "etc_config.h"
#include "setting.h"
#include "win_role.h" // win_server_font_changed() -- clients cache the metrics
#include "initcall.h"

#define FONT_CONFIG_FILE "/etc/saunaos.conf"
#define FONT_CONFIG_KEY "font.size"
#define FACE_CONFIG_KEY "font.face"
#define MONO_CONFIG_KEY "font.mono"

// The name a face-less machine reports and persists. Not a face name --
// no file may be called this -- so "the baked font" is a value the
// setting can hold and round-trip rather than an absence that reads as
// a missing key.
#define FACE_BUILTIN "builtin"

// What a machine with no `font_face` key uses, when the file is there.
//
// **A NAME, NOT A GUARANTEE.** If /usr/share/fonts/dejavu-sans-mono.ttf
// is missing -- a live boot, an image built from a tree with an empty
// data/fonts/ -- this quietly comes to nothing and the baked font
// draws, which is the whole point of the baked font. Compiled in rather
// than seeded into /etc because there is no seeded saunaos.conf: every
// setting here gets its default from code, and a first boot has no
// config file to read.
//
// **PROPORTIONAL, because this is the INTERFACE face.** It was
// dejavu-sans-mono for as long as there was only one face setting and
// the Terminal had to share it -- which made the whole desktop look
// like a terminal, for a reason that was never about taste. With
// `font_mono` beside it (below) the constraint is gone.
//
// Liberation Sans because it is metric-compatible with Arial, ships in
// this tree already, and has a real bold companion -- so the bold
// weight exercises the LOADED path on every boot rather than the
// smeared fallback.
#define FACE_DEFAULT "liberation-sans"

// The MONOSPACE family's default: the face a Linux terminal has looked
// like for twenty years. A default that exercises the rasterizer on
// every boot is one that cannot silently rot -- the same argument that
// keeps one test booting -vga virtio.
#define MONO_DEFAULT "dejavu-sans-mono"

void font_config_init(void) {
    char value[FONT_FACE_NAME_LEN];

    // **RING 0 NO LONGER LOADS A FACE.** It records which one is
    // SELECTED and nothing more: /bin/fontd reads the same setting,
    // parses the file and publishes the atlas the desktop draws from.
    // The console keeps the baked tables whatever this says.
    if (etc_config_get(FONT_CONFIG_FILE, FACE_CONFIG_KEY, value, sizeof(value)))
        font_faces_set_selected(value);
    else
        font_faces_set_selected(FACE_DEFAULT);

    if (etc_config_get(FONT_CONFIG_FILE, MONO_CONFIG_KEY, value, sizeof(value)))
        font_faces_set_selected_mono(value);
    else
        font_faces_set_selected_mono(MONO_DEFAULT);

    uint32_t px = 0;
    if (etc_config_get(FONT_CONFIG_FILE, FONT_CONFIG_KEY, value, sizeof(value))
        && k_parse_u32(value, &px) && px > 0)
        gfx_set_font_px((int)px);
}
INITCALL(font_config_init, INIT_CONFIG);

int font_config_save(enum font_size size) {
    (void)size;
    return font_config_save_px(gfx_font_px());
}

// Persists whatever size is actually in effect, as a number. The old
// entry point took a baked enum and is kept because Settings and the
// setting registry both speak in choices; this one is what the shell's
// `fontsize <n>` reaches, and both write the same key.
int font_config_save_px(int px) {
    char buf[16];
    k_snprintf(buf, sizeof buf, "%d", px);
    return etc_config_set(FONT_CONFIG_FILE, FONT_CONFIG_KEY, buf)
               ? SETTING_SAVED : SETTING_UNSAVED;
}

int font_config_px(void) { return gfx_font_px(); }

// --- the one place a font change is APPLIED for the machine ---------
//
// Set it, persist it, and tell every GUI client its cached metrics are
// stale (WIN_EV_FONT). Both entry points that change the font for real
// -- the shell's `fontsize`/`fontface` and the two registered settings
// -- go through here, so there is ONE place that can forget the
// notification rather than one per caller. A KTEST that changes the font
// and puts it back deliberately does NOT come through here: it has no
// business repainting the user's desktop twice.
int font_config_apply_px(int px) {
    if (!gfx_set_font_px(px)) return SETTING_INVALID;
    int r = font_config_save_px(gfx_font_px());   // the baked size it snapped to
    win_server_font_changed();
    return r;
}

int font_config_apply_face(const char *name) {
    int builtin = !name || !name[0] || k_strcmp(name, FACE_BUILTIN) == 0;
    // REFUSED IF THE FILE IS NOT THERE, which is as much validation as
    // ring 0 can honestly do now: whether a `.ttf` is well formed is a
    // question only the parser can answer, and the parser is in ring 3.
    // A face that will not parse is fontd's to report.
    if (!builtin && !font_faces_have(name)) return SETTING_INVALID;
    font_faces_set_selected(builtin ? FACE_BUILTIN : name);
    int r = font_config_save_face(builtin ? "" : name);
    // The clients cache metrics, and fontd will republish when it
    // notices the setting -- this is what makes them look again.
    win_server_font_changed();
    return r;
}

int font_config_save_face(const char *name) {
    return etc_config_set(FONT_CONFIG_FILE, FACE_CONFIG_KEY,
                          (name && name[0]) ? name : FACE_BUILTIN)
               ? SETTING_SAVED : SETTING_UNSAVED;
}

// --- the registry descriptor (see setting.h) -------------------------
//
// THE TEXT CONSOLE'S SIZE, and the desktop's only where its font is
// `builtin`: every other desktop text is `display.scale` times a base size
// (userland/libs/base/udisplaysize.h). An INT that snaps to the nearest
// baked size (gfx_set_font_px).

static void font_get(char *out, uint32_t out_size) {
    k_snprintf(out, out_size, "%d", font_config_px());
}

static int font_apply(const char *value) {
    uint32_t px = 0;
    if (!k_parse_u32(value, &px) || px == 0) return SETTING_INVALID;
    return font_config_apply_px((int)px);
}

// --- the font FACE setting -------------------------------------------
//
// Choice 0 is always the baked font, so a machine with no font files
// still has a valid two-state... one-state list, and so "go back to the
// built-in" is reachable from Settings rather than only by editing
// /etc/saunaos.conf.

static int face_choice(int index, char *out, uint32_t out_size) {
    if (index == 0) { k_strlcpy(out, FACE_BUILTIN, out_size); return 1; }
    return font_faces_name(index - 1, out, out_size);
}

static void face_get(char *out, uint32_t out_size) {
    k_strlcpy(out, font_faces_selected(), out_size);
}

static int face_apply(const char *value) {
    return font_config_apply_face(value);
}

static void mono_get(char *out, uint32_t out_size) {
    k_strlcpy(out, font_faces_selected_mono(), out_size);
}

// **REFUSES A PROPORTIONAL FACE? NO -- ring 0 cannot tell.** Whether
// every advance is equal is a question only the rasterizer can answer
// and the rasterizer is in ring 3, so this validates existence exactly
// as the UI face does and fontd reports the rest (its published header
// carries a `monospace` flag for precisely this).
static int mono_apply(const char *value) {
    int builtin = !value || !value[0] || k_strcmp(value, FACE_BUILTIN) == 0;
    if (!builtin && !font_faces_have(value)) return SETTING_INVALID;
    font_faces_set_selected_mono(builtin ? FACE_BUILTIN : value);
    int r = etc_config_set(FONT_CONFIG_FILE, MONO_CONFIG_KEY,
                           builtin ? FACE_BUILTIN : value)
                ? SETTING_SAVED : SETTING_UNSAVED;
    win_server_font_changed();
    return r;
}

static const struct setting g_mono_setting = {
    .who = SETTING_WHO_PERSON,
    .name   = MONO_CONFIG_KEY,
    .label  = "Monospace",
    .type   = SETTING_TYPE_ENUM,
    .file   = FONT_CONFIG_FILE,
    .category = "Appearance",
    .group = "Fonts",
    .choice = face_choice,   // the same list; a face is a face
    .get    = mono_get,
    .apply  = mono_apply,
};

static const struct setting g_face_setting = {
    .who = SETTING_WHO_PERSON,
    .name   = FACE_CONFIG_KEY,
    // "Interface face", not "Font face": with a monospace face beside
    // it the unqualified name says nothing about which of the two it
    // is. GNOME's Interface Text / Monospace Text pair.
    .label  = "Interface",
    .type   = SETTING_TYPE_ENUM,
    .file   = FONT_CONFIG_FILE,
    .category = "Appearance",
    .group = "Fonts",
    .choice = face_choice,
    .get    = face_get,
    .apply  = face_apply,
};

static const struct setting g_font_setting = {
    .who = SETTING_WHO_PERSON,
    .name   = FONT_CONFIG_KEY,
    .label  = "Console text size",
    .type   = SETTING_TYPE_INT,
    .file   = FONT_CONFIG_FILE,
    .category = "Appearance",
    .group = "Fonts",
    .min = 8, .max = 32, .step = 1, .unit = "px",
    .get    = font_get,
    .apply  = font_apply,
};

void font_config_setting_register(void) {
    setting_register(&g_font_setting);
    setting_register(&g_face_setting);
    setting_register(&g_mono_setting);
}

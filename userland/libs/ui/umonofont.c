// The desktop's monospace face at a chosen size -- see ui/umonofont.h.
#include "ui/umonofont.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font_faces.h"
#include "base/usetting.h"
#include "base/ulog.h"

// `variant` of the desktop's monospace face ("" the regular) at `px`, into
// `m`; what was there goes. The path, for the caller's log line.
static int load(struct umonofont *m, int px, const char *variant, char *path, size_t cap) {
    char face[48];
    if (!usetting_get("system.font.mono", face, sizeof face) || !face[0] || strcmp(face, "builtin") == 0)
        strlcpy(face, "dejavu-sans-mono", sizeof face);
    snprintf(path, cap, "%s/%s%s%s.ttf", FONT_FACE_DIR, face, variant[0] ? "-" : "", variant);
    unsigned long need = ugfx_font_arena_size(px);
    void *arena = malloc(need);
    if (arena && !ugfx_font_load(path, px, 0, &m->font, arena, need)) {
        free(arena);
        arena = 0;
    }
    free(m->arena);
    m->arena = arena;
    m->px = arena ? px : 0;
    return arena != 0;
}

const struct ugfx_font *umonofont_get(struct umonofont *m, int px, const char *who) {
    if (px != m->asked) {
        char path[96];
        m->asked = px;
        if (!px) { free(m->arena); m->arena = 0; m->px = 0; }
        else if (!load(m, px, "", path, sizeof path))
            ulogf("%s: cannot rasterize %s at %dpx; using the desktop font\n", who, path, px);
    }
    return m->px ? &m->font : ugfx_font_mono(UGFX_FONT_REGULAR);
}

const struct ugfx_font *umonofont_get_variant(struct umonofont *m, int px, const char *variant) {
    if (!px && !strcmp(variant, "bold")) return ugfx_font_mono(UGFX_FONT_BOLD);
    if (!px) px = ugfx_font_session_px();
    if (px != m->asked) {
        char path[96];
        m->asked = px;
        load(m, px, variant, path, sizeof path);
    }
    return m->px ? &m->font : 0;
}

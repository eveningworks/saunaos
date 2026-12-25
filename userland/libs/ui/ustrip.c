// See ustrip.h.
#include "ui/ustrip.h"
#include "ui/ugfx.h"
#include "ui/ustyle.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h"

int ustrip_themed(void) { return ustyle_face(USTYLE_TASKBAR, UUI_STATE_REST) != 0; }

int ustrip_dark(int setting) { return ustrip_themed() ? ugfx_luminance(UTHEME_CHROME) < 128 : setting; }

static uint32_t hex(uint32_t rgb) { return ugfx_rgb((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb); }

// FILLED AT RUNTIME, as utheme's is: ugfx_rgb() knows the surface's pixel
// format and a static initialiser cannot.
const struct ustrip_palette *ustrip_palette(int dark) {
    static struct ustrip_palette pal;
    struct ustrip_palette *p = &pal;
    uint32_t accent = UTHEME_ACCENT;
    if (ustrip_themed()) {
        uint32_t chrome = UTHEME_CHROME, text = UTHEME_TEXT;
        *p = (struct ustrip_palette){
            .bar = chrome, .edge = UTHEME_SEPARATOR, .focus = chrome, .focus_edge = UTHEME_OUTLINE, .text = text,
            .dim = utheme_current()->text_muted, .running = utheme_current()->text_muted, .accent = accent,
            .bar_rgb = chrome & 0xFFFFFF, .edge_rgb = UTHEME_SEPARATOR & 0xFFFFFF, .text_rgb = text & 0xFFFFFF,
        };
    } else {
        if (dark) {
            p->bar_rgb = 0x1E1E22; p->edge_rgb = 0x2E2E35;
            p->focus = hex(0x383842);
            p->focus_edge = 0;
            p->text_rgb = 0xE6E6E6; p->dim = hex(0x9C9CA6);
            p->running = hex(0x8A8A94);
            p->accent = ugfx_blend(accent, hex(0xFFFFFF), 77);
        } else {
            p->bar_rgb = 0xECECEC; p->edge_rgb = 0xCDCDD2;
            p->focus = hex(0xFFFFFF);
            p->focus_edge = hex(0xC8C8D0);
            p->text_rgb = 0x141414; p->dim = hex(0x62626A);
            p->running = hex(0x8C8C96);
            p->accent = accent;
        }
        p->bar = hex(p->bar_rgb);
        p->edge = hex(p->edge_rgb);
        p->text = hex(p->text_rgb);
    }
    // Derived, never picked: uui_state_bg() lightens a dark ground and
    // darkens a light one, as every control's hover does.
    p->hover = uui_state_bg(p->bar, UUI_STATE_HOVER);
    return p;
}

void ustrip_buttons(int bar_h, int edge, int px, int py, int pw, int ph, int radius, struct ustrip_buttons *b) {
    int vert = edge == USTRIP_LEFT || edge == USTRIP_RIGHT;
    // The lines a theme draws along the strip: on the inner side, or all
    // round a panel that floats.
    int frame = ustrip_themed() ? ustyle_metric(USTYLE_M_TASKBAR_FRAME, 0) : 0;
    int far = radius ? frame : 0;
    int inset = (bar_h - frame - far) / 12;   // 4 at the 48px default
    if (inset < 2) inset = 2;
    // A row's buttons are as long along a column as they are thick across a
    // row; the column's width is its own.
    b->h = b->w = bar_h - frame - far - 2 * inset;
    if (vert) b->w = pw - frame - far - 2 * inset;
    // What is over goes both sides alike; the frame's room moves the buttons
    // away from the desktop by half of it.
    int in = (frame - far) / 2;
    b->y = py + (ph - b->h) / 2 + (edge == USTRIP_BOTTOM ? in : edge == USTRIP_TOP ? -in : 0);
    b->x = px + (pw - b->w) / 2 + (edge == USTRIP_RIGHT ? in : edge == USTRIP_LEFT ? -in : 0);
    // Nested corners stay concentric: the panel's radius less the inset.
    b->r = ustrip_themed() ? 0 : radius > inset ? radius - inset : 4;
}

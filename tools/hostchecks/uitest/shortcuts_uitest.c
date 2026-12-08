// uui_shortcuts, the sheet of keycaps (the DOS window's "Keys in this window", userland/utils/w16/dosapp16.c):
// its layout -- every cap clear of the descriptions' column and of its neighbours, inside its row, the
// groups stacked in order under their headings -- drawn in the theme's colours (a cap's face is the
// control colour, its depth the outline's, the gap between caps the sheet's ground), measured from the
// font (a larger face makes every measure larger), and selected and copied by row.
//
// THE POSITIVE CONTROLS: the overlap check is shown to fire on a descriptions' column moved left into the
// caps, and the pixel check to tell the ground from a cap.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uitest.h"
#include "ui/utheme.h"
#include "ui/uui_shortcuts.h"

static const struct uui_shortcut WINDOW[] = {
    { { "Alt", "Enter" }, "Full screen, and back" },
    { { "F10" }, "The menu bar, once the program has ended" },
};
static const struct uui_shortcut MOUSE[] = { { { "Ctrl", "F10" }, "Lock the mouse to the program, and let it go" } };
static const struct uui_shortcut SNAPS[] = {
    { { "Ctrl", "F5" }, "Take a snapshot of this moment" },
    { { "Ctrl", "F6" }, "Go back to a snapshot; the program waits" },
};
static const struct uui_shortcut_group GROUPS[] = {
    { "WINDOW", WINDOW, 2 }, { "MOUSE", MOUSE, 1 }, { "SNAPSHOTS", SNAPS, 2 },
};
#define NGROUPS 3
#define NROWS 5

// How many caps reach past x (the descriptions' column) or into the cap before them, or out of their row.
static int overlaps(const struct uui_shortcuts *s, int text_x) {
    int bad = 0;
    for (int r = 0; r < uui_shortcuts_rows(s); r++) {
        int rx, ry, rw, rh, prev_end = -1;
        uui_shortcuts_row_rect(s, r, &rx, &ry, &rw, &rh);
        for (int k = 0; k < UUI_SHORTCUT_KEYS; k++) {
            int x, y, w, h;
            if (!uui_shortcuts_cap_rect(s, r, k, &x, &y, &w, &h)) break;
            bad += x + w > text_x || x <= prev_end || y < ry || y + h > ry + rh;
            prev_end = x + w;
        }
    }
    return bad;
}

static uint32_t rgb(uint32_t c) { return c & 0xFFFFFF; }

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("shortcuts", "the keycap sheet's layout, colours, measures and selection");

    struct uui_shortcuts s;
    uui_shortcuts_init(&s, GROUPS, NGROUPS);         // on the window's own ground, the panel colour
    int nw, nh;
    uui_shortcuts_ops.natural_size(&s, &nw, &nh);
    uitest_check_int("five rows in three groups", uui_shortcuts_rows(&s), NROWS);
    uitest_check_int("it asks for room", nw > 0 && nh > 0, 1);

    struct uui_item items[] = { { .ops = &uui_shortcuts_ops, .widget = &s, .id = 1, .name = "sheet" } };
    struct uitest_win win;
    uitest_window(&win, items, 1, 0, nw + 20, nh + 20);
    uui_shortcuts_ops.set_geometry(&s, 10, 10, nw, nh);
    uitest_frame(&win);

    // Layout: the caps clear of the text, of each other and inside their rows; the control fires.
    int tx = uui_shortcuts_text_x(&s);
    uitest_check_int("no cap reaches the descriptions' column, overlaps the cap before it or leaves its row",
                     overlaps(&s, tx), 0);
    uitest_check_int("...and the same check fires on a column moved into the caps (the control)",
                     overlaps(&s, tx - ugfx_px(24) - 1) > 0, 1);
    int ok = 1, last = s.y - 1;
    for (int g = 0, row = 0; g < NGROUPS; g++) {
        int hx, hy, hw, hh;
        ok &= uui_shortcuts_heading_rect(&s, g, &hx, &hy, &hw, &hh) && hy >= last;
        last = hy + hh;
        for (int i = 0; i < GROUPS[g].count; i++, row++) {
            int x, y, w, h;
            ok &= uui_shortcuts_row_rect(&s, row, &x, &y, &w, &h) && y >= last;
            last = y + h;
        }
    }
    uitest_check_int("the groups stack: each heading below the rows before it, each row below the one before",
                     ok, 1);
    uitest_check_int("...and the last row ends inside the natural height", last <= s.y + nh, 1);

    // Colours: a cap's face, its depth, the ground between two caps -- and the ground beside the text.
    int cx, cy, cw, ch, dx, dy, dw, dh;
    uui_shortcuts_cap_rect(&s, 0, 0, &cx, &cy, &cw, &ch);   // Alt
    uui_shortcuts_cap_rect(&s, 0, 1, &dx, &dy, &dw, &dh);   // Enter
    uint32_t face = rgb(uitest_pixel_at(&win, cx + 3, cy + ch / 2 - 2));   // left of the label, inside the edge
    uint32_t side = rgb(uitest_pixel_at(&win, cx + cw / 2, cy + ch - 1));  // the depth under the face
    uint32_t gap = rgb(uitest_pixel_at(&win, cx + cw + 1, cy + 1));        // between the caps, above the "+"
    uint32_t ground = rgb(UTHEME_PANEL_BG);
    uitest_check_int("a cap's face is the theme's control colour", face == rgb(UTHEME_BUTTON_BG), 1);
    uitest_check_int("...its lower edge the outline colour", side == rgb(UTHEME_OUTLINE), 1);
    uitest_check_int("...the gap to the next cap the sheet's ground", gap == ground, 1);
    uitest_check_int("...and the ground is not a cap's colour (the control)", ground != face, 1);
    uitest_check_int("the far end of a short description's row is untouched ground",
                     rgb(uitest_pixel_at(&win, s.x + nw - 2, cy + 1)) == ground, 1);

    // Selection by row: a drag over rows 1 and 2, its text the two lines; Ctrl+A all; a press elsewhere none.
    int r1x, r1y, r1w, r1h, r2x, r2y, r2w, r2h;
    uui_shortcuts_row_rect(&s, 1, &r1x, &r1y, &r1w, &r1h);
    uui_shortcuts_row_rect(&s, 2, &r2x, &r2y, &r2w, &r2h);
    uitest_drag_at(&win, tx + 4, r1y + r1h / 2, tx + 4, r2y + r2h / 2, 3);
    char *t = uui_shortcuts_text(&s);
    uitest_check_int("a drag over two rows selects them: their text is those two lines",
                     t && !strcmp(t, "F10\tThe menu bar, once the program has ended\n"
                                     "Ctrl+F10\tLock the mouse to the program, and let it go\n"), 1);
    free(t);
    uitest_frame(&win);
    uitest_check_int("...drawn on the selection's tint",
                     rgb(uitest_pixel_at(&win, s.x + nw - 2, r1y + r1h / 2)) == rgb(UTHEME_SELECTION), 1);
    // A drag up from the first snapshot row that stops over the SNAPSHOTS heading: the rows down to the one
    // above that heading, never the sheet's last row.
    int r3x, r3y, r3w, r3h, hx, hy, hw, hh;
    uui_shortcuts_row_rect(&s, 3, &r3x, &r3y, &r3w, &r3h);
    uui_shortcuts_heading_rect(&s, 2, &hx, &hy, &hw, &hh);
    uitest_drag_at(&win, tx + 4, r3y + r3h / 2, tx + 4, hy + hh / 2, 3);
    uitest_check_int("a drag over a heading reaches the row above it", s.anchor == 3 && s.cur == 2, 1);
    uui_shortcuts_key(&s, 0x01, 0);                     // Ctrl+A, as its window hands it on
    uitest_check_int("Ctrl+A selects every row", s.anchor == 0 && s.cur == NROWS - 1, 1);
    uui_shortcuts_ops.press(&s, s.x + 2, s.y + nh + 5, 0);   // a press on no row clears it
    t = uui_shortcuts_text(&s);
    uitest_check_int("with nothing selected the text is the whole sheet, its headings too",
                     t && !strncmp(t, "WINDOW\nAlt+Enter\tFull screen, and back\n", 39) && strstr(t, "\nSNAPSHOTS\n"), 1);
    free(t);

    // Measures from the font: the same sheet in a face twice as large asks for more in both directions.
    static struct ugfx_font big[2];
    unsigned long need = ugfx_font_arena_size(UITEST_FONT_PX * 2);
    const char *face_file[2] = { "/usr/share/fonts/liberation-sans.ttf", "/usr/share/fonts/liberation-sans-bold.ttf" };
    int loaded = 1;
    for (int k = 0; k < 2; k++) {
        void *arena = malloc(need);
        loaded &= arena && ugfx_font_load(face_file[k], UITEST_FONT_PX * 2, 0, &big[k], arena, need);
    }
    uitest_check_int("the larger face loads", loaded, 1);
    if (loaded) {
        ugfx_font_adopt(UGFX_FONT_SLOT(UGFX_FONT_FAMILY_UI, UGFX_FONT_REGULAR), &big[0]);
        ugfx_font_adopt(UGFX_FONT_SLOT(UGFX_FONT_FAMILY_UI, UGFX_FONT_BOLD), &big[1]);
        ugfx_set_font(NULL);
        int bw, bh;
        uui_shortcuts_ops.natural_size(&s, &bw, &bh);
        uui_shortcuts_ops.set_geometry(&s, 0, 0, bw, bh);
        int bx, by, bcw, bch;
        uui_shortcuts_cap_rect(&s, 0, 0, &bx, &by, &bcw, &bch);
        uitest_check_int("in a face twice the size the sheet asks for more width and height",
                         bw > nw && bh > nh, 1);
        uitest_check_int("...and its caps are taller and wider", bch > ch && bcw > cw, 1);
        uitest_check_int("...still clear of the descriptions", overlaps(&s, uui_shortcuts_text_x(&s)), 0);
    }

    uitest_window_free(&win);
    return uitest_end();
}

// uui_pathbar's readout at its right end ("12 items") is shown WHOLE OR NOT
// AT ALL: across widths, wherever the bar says it has room for it (the
// describe op's `note`), the words and the padding on each side fit the
// third of the bar it may take -- the File Manager's narrow window cut it
// to "6 ite.." while the one crumb still fitted.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <string.h>
#include "uitest.h"
#include "ui/uui_pathbar.h"
#include "ui/uui_describe.h"

#define PAD 10   // uui_pathbar.c's padding each side of a segment and of the note

static struct uui_pathbar pb;

static void on_line(void *ctx, const char *line) {
    int v;
    if (sscanf(line, "t: layout p.note %d", &v) == 1) *(int *)ctx = v;
}

static int note_shown(void) {
    int v = -1;
    struct uui_describe d = { on_line, &v, "t", "p" };
    uui_pathbar_ops.describe(&pb, &d);
    return v;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("pathnote", "the path bar's readout is whole or gone");
    uui_pathbar_init(&pb, "System", 0);
    pb.capsule = 1;
    pb.home = "/home/u";
    pb.home_label = "Home";
    pb.note = "12 items";
    uui_pathbar_set_path(&pb, "/home/u");

    int tw = ugfx_text_width(pb.note), shown_at = -1, cut_at = -1;
    for (int w = 120; w <= 600; w += 2) {
        uui_pathbar_ops.set_geometry(&pb, 0, 0, w, 32);
        int on = note_shown();
        if (on == 1 && shown_at < 0) shown_at = w;
        if (on == 1 && tw + 2 * PAD > w / 3 && cut_at < 0) cut_at = w;
    }
    utest_checkf(shown_at > 0, "the note is shown once the bar is wide enough (from %d px)", shown_at);
    utest_checkf(cut_at < 0, "it is never shown with less room than its words (%d px wide: %d px of words in %d)",
                 cut_at, tw + 2 * PAD, cut_at / 3);
    uui_pathbar_free(&pb);
    return uitest_end();
}

// pic16.h -- A PROGRAM'S OWN PICTURE, chosen from what it drew: Retro Launcher shows it in place of the icon
// (docs/design/dos-design/window.md, "Automatic pictures"). The window gives it a look a second; at the end it
// names one. No files here: w16.c's w16_picture_save() writes them, and dos16_check --picture prints the choice.
//
// THE TITLE is the first bright, colourful graphics picture that stood still for three looks, in the first minute
// of graphics; a later one replaces it only by being much livelier, so a game's map does not take its title's
// place. Black screens and small logos on black are too dark for it. THE SCENE, for a program with no title, is
// the liveliest look of five or so, taken before the last few seconds: a program's last picture is its "Quit?".
#ifndef W16_PIC16_H
#define W16_PIC16_H

#include <stdint.h>

#define PIC16_LOOK_MS 1000
#define PIC16_MAX_W 720                      // a kept picture is at most this, text's own size; larger is shrunk
#define PIC16_MAX_H 480
#define PIC16_TW 80                          // the size a look is judged at
#define PIC16_TH 60

struct pic16_shot { uint32_t *px; int w, h; unsigned score; };   // 0xRRGGBB; px NULL: none

struct pic16 {
    uint8_t want_title;                      // 0: it has one from an earlier run
    uint8_t gfx;                             // graphics seen: text no longer counts
    unsigned looks, still;                   // since the first graphics; looks running that changed nothing
    unsigned in_window;                      // looks into `now`'s five
    uint32_t thumb[PIC16_TW * PIC16_TH];     // the look before
    uint32_t t[PIC16_TW * PIC16_TH];         // this one, while it is judged
    int have_thumb;
    struct pic16_shot title, now, before;    // before: the five looks before `now`'s
};

void pic16_init(struct pic16 *p, int want_title);   // over a zeroed or a used one
void pic16_free(struct pic16 *p);
// The screen as it is now: `px` w x h, drawn as text (`text`) or graphics.
void pic16_look(struct pic16 *p, const uint32_t *px, int w, int h, int text);
// The one to keep, NULL for none; *title: a title, which is never looked for again.
const struct pic16_shot *pic16_pick(const struct pic16 *p, int *title);

// `px` copied into `s`, shrunk when larger than PIC16_MAX. 0, or -1 without memory (`s` is left empty).
int pic16_keep(struct pic16_shot *s, const uint32_t *px, int w, int h);
// How lit, detailed and colourful a picture is, 0-1900; *lit how much of it is not near black, in thousandths.
unsigned pic16_score(const uint32_t *thumb, unsigned *lit);
// `px` (w x h) shrunk to tw x th, each pixel the mean of those it covers.
void pic16_shrink(const uint32_t *px, int w, int h, int tw, int th, uint32_t *out);

#endif

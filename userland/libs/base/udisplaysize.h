#ifndef ULIB_UDISPLAYSIZE_H
#define ULIB_UDISPLAYSIZE_H

#ifdef __cplusplus
extern "C" {
#endif

// udisplaysize -- how large the desktop is drawn: ONE size for text,
// controls and icons, `display.scale`, and a factor on top of it for text
// alone, `display.text_size`. fontd puts both into effect; System Settings
// and First-boot setup show them.
//
// The value is a percentage, or `auto`: nobody has picked one, and the
// screen's own dimensions decide (Windows does the same until a person
// chooses). Picking a size stores the number.

#define UDISPLAYSIZE_SETTING "display.scale"
#define UDISPLAYSIZE_AUTO    "auto"

// The interface's and the monospace text at 100 %, em pixels. Every text
// size is this times the scale; a theme's own font brings its own.
#define UDISPLAYSIZE_TEXT_PX 14
#define UDISPLAYSIZE_TEXT_SETTING "display.text_size"

// Text that is `base` px at 100 %, at a size and a text size.
static inline int udisplaysize_px(int base, int scale_pct, int text_pct) {
    return base * scale_pct * text_pct / 10000;
}
// The percentage a stored text size means: 100 for anything that is none.
int udisplaysize_text_pct(const char *value);
// ...the one in effect.
int udisplaysize_text(void);

// The size for a screen `width_px` wide and `w_mm` x `h_mm`, in quarter
// steps, 100..200: its DPI over 96, times 0.72, which puts a 13" 1080p
// laptop on 125 % and a 24" 1080p monitor on 100 %. 0 when the screen does
// not say how wide it is -- and when it gives its SHAPE for a size, as
// televisions and projectors do (16 x 9 mm, 160 x 90 mm).
int udisplaysize_for(int width_px, int w_mm, int h_mm);

// ...for the screen there is now (QUERY_DISPLAY); 0 when it does not say.
int udisplaysize_recommended(void);

// The percentage a stored value means: `recommended` for `auto` (100 when
// that is 0), 100 for anything that is no size.
int udisplaysize_pct(const char *value, int recommended);

#ifdef __cplusplus
}
#endif

#endif

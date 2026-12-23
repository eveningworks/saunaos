#ifndef DESKTOP_H
#define DESKTOP_H

#include <stdint.h>

// THE DESKTOP'S GROUND: a wallpaper, a plain colour or a live background's
// frame, and the version text over it. THE ICONS ARE THE DESKTOP SHELL'S
// (wm_shelldesk.h; docs/design/deskshell-design.md, stage 5), on a surface
// blended over this. The ground stayed: glass, the lock and sign-in screens
// need the picture itself, and it stands while there is no shell.

// Under the current clip, as often as it has visible pieces (wm_render.c's
// draw_desktop_visible()); the version text once over them all.
void desktop_draw_background(void);
void desktop_draw_version(void);

// The BACKGROUND alone into a screen-sized `dst`, for wm_glass.c's
// blurred-wallpaper cache; and a counter that moves whenever that picture
// would change.
struct ugfx_surface;
void desktop_draw_background_into(struct ugfx_surface *dst);
// The wallpaper stem last installed (or found missing): `gui frameio`.
const char *desktop_wallpaper_shown(void);
uint32_t desktop_background_gen(void);
// The background changed under it -- a live frame arrived or went away
// (wm_background.c): moves the counter above and repaints.
void desktop_background_changed(void);

// Once a frame: the background's settings read again when one has changed --
// one compare when nothing has -- and a finished decode installed.
void desktop_poll_config(void);

#endif

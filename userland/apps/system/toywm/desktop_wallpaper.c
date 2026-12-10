// The desktop's background: the wallpaper (decoded on the worker, drawn
// through uui_image), a plain colour, or a live background's frame.
// Split out of desktop.c, which keeps the icons; desktop_internal.h is
// the glue between them.
#include "desktop.h"
#include "desktop_internal.h"
#include "wm_internal.h"
#include "wm_background.h"   // a live frame, drawn where the picture would be
#include "apps/system/toywm/wm_log.h"
#include "base/usetting.h"
#include "base/uworker.h"      // the decode, off the frame
#include "base/uwallpaper.h"   // which of a picture's sizes fits the screen
#include "media/uimg.h"
#include "ui/uui_image.h"
#include "ui/ulivewall.h"      // ulivewall_colour() -- the plain colours
#include "kapi.h"
#include "rt/sys.h"
#include <stdint.h>
#include <string.h>

// Where wallpapers live, and what a machine shows when the setting
// cannot be read at all (the registry's own default is the one that
// normally answers -- see desktop_wall_reload()).
#define WALLPAPER_DIR     "/usr/share/wallpapers"
#define WALLPAPER_DEFAULT "lakeside"

// --- the wallpaper ----------------------------------------------------
//
// A background image, read from the `desktop.wallpaper` setting and
// placed according to `WallpaperMode` (fill / fit). Image Viewer writes
// both; nothing else has to know about either.
//
// THE DESKTOP DECODES IT, IN RING 3, and that is the whole layering
// point: KWin and Mutter do not parse image formats -- their shell
// decodes a wallpaper through a toolkit and hands the compositor
// pixels. Here the desktop IS a ring-3 process, so it can simply call
// uimg_load(); the kernel gained nothing to parse and nothing to be
// exploited through (media/uimg.h has the argument in full).
//
// It is drawn through uui_image, the same widget Image Viewer uses.
// That is worth more than the few lines it saves: the fit maths, the
// centring, the cropping and -- the part that matters at this size --
// the CACHE of the scaled copy are one implementation. Rescaling
// 1280x720 on every desktop repaint would be a stutter that looks like
// the compositor's fault.
static struct uimg wallpaper_src;        // the decoded file, full size
static struct uui_image wallpaper_view;  // placement, and the scaled cache
static char wallpaper_name[SETTING_ABI_VALUE_MAX];
static char wallpaper_mode[16];
static int wallpaper_loaded;
static uint32_t g_background_gen;   // desktop_background_gen()
// `desktop.wallpaper.type` is colour: the picture stays loaded (a switch
// back costs no decode) but is not drawn.
static int g_plain_only;
static uint32_t g_plain_rgb = 0x183c5a;   // `desktop.background_colour`
// The decode in flight, and the stem last installed (or found missing).
// <dir>/<stem>/<W>x<H>.<ext>: the stem is a setting's value at most.
#define WALL_PATH_MAX (sizeof WALLPAPER_DIR + 2 * SETTING_ABI_VALUE_MAX + 16)

struct wall_job {
    struct uworker_job job;   // first: the worker hands this pointer back
    char name[SETTING_ABI_VALUE_MAX];
    int screen_w, screen_h;   // the screen the size is picked for
    char shown[WALL_PATH_MAX];// the file on screen now: picked again, not decoded again
    char path[WALL_PATH_MAX];
    int same;                 // the pick is `shown`: nothing to decode
    struct uimg img;
    int rc;
    const char *err;
    uint64_t ticks;
};
static struct wall_job wall_job;
static char g_wall_shown[SETTING_ABI_VALUE_MAX];
static char g_wall_file[WALL_PATH_MAX];   // the file g_wall_shown was decoded from
static int g_wall_for_w, g_wall_for_h;    // the screen it was picked for
static int g_wall_tried;
static void wall_run(struct uworker_job *j);
static void wall_install(void);

// Reads the two settings and reloads only when something actually
// changed -- so this is safe to call on a generation bump, which fires
// for any write anywhere on the filesystem.
//
// IT ASKS THE SETTINGS REGISTRY, not the file. `wallpaper` and
// `wallpaper_mode` are registered settings (kernel/lib/wallpaper_config.c),
// so the registry knows their defaults and their legal values; reading
// /etc/desktop.conf directly here would mean a second copy of the
// default in a second place, and the two would disagree the first time
// either moved.
void desktop_wall_reload(void) {
    char name[sizeof wallpaper_name];
    char mode[sizeof wallpaper_mode];

    k_strlcpy(name, WALLPAPER_DEFAULT, sizeof name);
    k_strlcpy(mode, "fill", sizeof mode);
    // usetting_get(), NOT sys_setting(): these are DECLARED in
    // /etc/settings.d, and the syscall answers for the kernel's
    // settings alone -- it would read both as unset.
    char v[SETTING_ABI_VALUE_MAX];
    if (usetting_get("desktop.wallpaper", v, sizeof v) && v[0])
        k_strlcpy(name, v, sizeof name);
    if (usetting_get("desktop.wallpaper.mode", v, sizeof v) && v[0])
        k_strlcpy(mode, v, sizeof mode);

    // THE TYPE AND THE PLAIN COLOUR.
    char type[16] = "picture";
    if (usetting_get("desktop.wallpaper.type", v, sizeof v) && v[0])
        k_strlcpy(type, v, sizeof type);
    uint32_t plain = ulivewall_colour(
        usetting_get("desktop.background_colour", v, sizeof v) ? v : "blue");
    int plain_only = k_strcmp(type, "colour") == 0;
    if (plain != g_plain_rgb || plain_only != g_plain_only) {
        g_plain_rgb = plain;
        g_plain_only = plain_only;
        desktop_background_changed();
    }

    int name_changed = k_strcmp(name, wallpaper_name) != 0;
    int mode_changed = k_strcmp(mode, wallpaper_mode) != 0;
    if (!name_changed && !mode_changed) return;

    k_strlcpy(wallpaper_name, name, sizeof wallpaper_name);
    k_strlcpy(wallpaper_mode, mode, sizeof wallpaper_mode);
    g_background_gen++;

    // THE WHOLE DESKTOP IS NOW WRONG, so declare it rather than waiting
    // to be noticed. Honest scope: this makes the change PROMPT, not
    // correct -- the desktop is repainted on its own cadence anyway, so
    // a wallpaper set without this still appears, about a second later.
    // Measured, by removing these two lines and watching
    // tools/tests/gui/imgview_test.py stay green: the tool cannot tell the two
    // apart, and its comment says so rather than claiming a bug this
    // fixed.
    WM_REDRAW();
    wm_damage_rect(0, 0, screen_w, screen_h);

    // "fit" letterboxes the whole picture; "fill" covers the screen and
    // crops, which is what every desktop defaults to.
    uui_image_set_fit(&wallpaper_view,
                      k_strcmp(mode, "fit") == 0 ? UIMG_FIT_CONTAIN : UIMG_FIT_COVER);

    // A MODE CHANGE IS NOT A NEW PICTURE. uui_image_draw() derives the
    // drawn size from `fit` every frame and rescales its own cache, so
    // the same decoded source serves either mode -- decoding it again
    // would spend a whole JPEG to arrive at identical pixels, on the
    // thread that owes the next frame.
    if (!name_changed && wallpaper_loaded) return;

    if (!name[0]) {
        uui_image_set(&wallpaper_view, NULL);
        if (wallpaper_loaded) {
            uimg_free(&wallpaper_src);
            wallpaper_loaded = 0;
        }
        g_wall_shown[0] = '\0';   // a stem chosen again decodes again
        g_wall_file[0] = '\0';
        wm_logf("desktop: no wallpaper");
        return;
    }
    // THE FIRST PICTURE IS DECODED HERE, before the desktop's first frame
    // (a plain-colour flash between the splash and the picture otherwise);
    // every later one on the worker, the old picture shown meanwhile.
    if (!wallpaper_loaded && !g_wall_tried) {
        g_wall_tried = 1;
        k_strlcpy(wall_job.name, name, sizeof wall_job.name);
        wall_job.screen_w = screen_w;
        wall_job.screen_h = screen_h;
        wall_job.shown[0] = '\0';
        wall_run(&wall_job.job);
        wall_install();
    }
}

// THE DECODE, on the worker (base/uworker.h): the size the picture's
// folder has for this screen, else the stem tried in each format until
// one loads. Touches nothing but its job.
static void wall_run(struct uworker_job *j) {
    struct wall_job *w = (struct wall_job *)j;
    // THE FIRST FORMAT THAT LOADS: the value is the stem, as a ChoiceDir
    // in stem mode lists it, so the file may be any of these.
    static const char *const EXT[] = { "jpg", "gif", "png", "qoi" };
    uint64_t t0 = sys_ticks();
    w->rc = -1;
    w->same = 0;
    if (uwallpaper_path(WALLPAPER_DIR, w->name, w->screen_w, w->screen_h, w->path, sizeof w->path)) {
        // A NEW SCREEN SIZE OFTEN PICKS THE SAME FILE (1280x720 and 1366x768
        // both take 1920x1080's): the decoded one stays.
        if (k_strcmp(w->path, w->shown) == 0) {
            w->same = 1;
            w->rc = 0;
            w->err = "";
            w->ticks = 0;
            return;
        }
        w->rc = uimg_load(w->path, &w->img);
    }
    // A picture with no sizes is one file whatever the screen.
    if (w->rc < 0 && w->shown[0] && k_strncmp(w->shown, WALLPAPER_DIR "/", sizeof WALLPAPER_DIR) == 0) {
        const char *rest = w->shown + sizeof WALLPAPER_DIR;
        size_t n = k_strlen(w->name);
        if (k_strncmp(rest, w->name, n) == 0 && rest[n] == '.') {
            k_strlcpy(w->path, w->shown, sizeof w->path);
            w->same = 1;
            w->rc = 0;
            w->err = "";
            w->ticks = 0;
            return;
        }
    }
    for (unsigned e = 0; e < sizeof EXT / sizeof EXT[0] && w->rc < 0; e++) {
        k_snprintf(w->path, sizeof w->path, "%s/%s.%s", WALLPAPER_DIR, w->name, EXT[e]);
        w->rc = uimg_load(w->path, &w->img);   // a GIF's first frame: a picture is a still
    }
    // uimg_last_error() is one process-wide pointer: read it at once.
    w->err = w->rc < 0 ? uimg_last_error() : "";
    w->ticks = sys_ticks() - t0;
}

// On the WM's thread: the finished decode replaces the picture -- if it
// is still the one asked for.
static void wall_install(void) {
    struct wall_job *w = &wall_job;
    if (k_strcmp(w->name, wallpaper_name) != 0) {   // superseded: the next poll asks again
        if (w->rc >= 0) uimg_free(&w->img);
        return;
    }
    k_strlcpy(g_wall_shown, w->name, sizeof g_wall_shown);
    g_wall_for_w = w->screen_w;
    g_wall_for_h = w->screen_h;
    if (w->same) return;
    if (w->rc < 0 && w->shown[0] && wallpaper_loaded) {
        // A RE-PICK FOR A NEW SCREEN that failed keeps what is shown.
        wm_logf("desktop: wallpaper %s kept at %dx%d -- %s: %s", w->name,
                wallpaper_src.w, wallpaper_src.h, w->path, w->err);
        return;
    }
    k_strlcpy(g_wall_file, w->rc < 0 ? "" : w->path, sizeof g_wall_file);
    if (w->rc < 0) {
        // NOT fatal and NOT silent: the desktop falls back to its plain
        // colour and says why, because a background that quietly does
        // not appear is indistinguishable from a compositor bug.
        uui_image_set(&wallpaper_view, NULL);
        if (wallpaper_loaded) { uimg_free(&wallpaper_src); wallpaper_loaded = 0; }
        wm_logf("desktop: wallpaper %s not shown -- %s", w->path, w->err);
        desktop_background_changed();
        return;
    }
    uui_image_set(&wallpaper_view, NULL);
    if (wallpaper_loaded) uimg_free(&wallpaper_src);
    wallpaper_src = w->img;
    k_memset(&w->img, 0, sizeof w->img);
    wallpaper_loaded = 1;
    uui_image_set(&wallpaper_view, &wallpaper_src);
    desktop_background_changed();
    wm_logf("desktop: wallpaper %s %dx%d (%s) mode %s in %u ticks", w->name,
            wallpaper_src.w, wallpaper_src.h, w->path, wallpaper_mode, (unsigned)w->ticks);
}

// Every frame: take a finished decode, and ask for the picture the
// settings name when it is not the one shown.
void desktop_wall_poll(void) {
    if (uworker_take(&wall_job.job)) wall_install();
    if (uworker_busy(&wall_job.job)) return;
    if (!wallpaper_name[0]) return;
    // A NEW SCREEN SIZE ASKS AGAIN: its picture may have a better size --
    // once it is drawn; a plain colour defers it. (A live background
    // does not: the picture is its fallback.)
    if (k_strcmp(wallpaper_name, g_wall_shown) == 0 &&
        ((screen_w == g_wall_for_w && screen_h == g_wall_for_h) || g_plain_only)) return;
    k_strlcpy(wall_job.name, wallpaper_name, sizeof wall_job.name);
    wall_job.screen_w = screen_w;
    wall_job.screen_h = screen_h;
    k_strlcpy(wall_job.shown, k_strcmp(wallpaper_name, g_wall_shown) == 0 ? g_wall_file : "",
              sizeof wall_job.shown);
    wall_job.job.run = wall_run;
    uworker_submit(&wall_job.job);
}


// Paints the background: the wallpaper if there is one, the plain colour
// otherwise. The plain colour is also what shows THROUGH a letterboxed
// ("fit") wallpaper, which is why it is the widget's own background
// rather than a separate fill.
static void draw_background(void) {
    const uint32_t *live = wm_bg_frame();
    if (live) {
        ugfx_blit(wm_surface(), 0, 0, screen_w, screen_h, live, screen_w);
        return;
    }
    if (wallpaper_loaded && !g_plain_only) {
        wallpaper_view.x = 0;
        wallpaper_view.y = 0;
        wallpaper_view.w = screen_w;
        wallpaper_view.h = screen_h;
        uui_image_draw(wm_surface(), &wallpaper_view);
        return;
    }
    ugfx_fill(wm_surface(), g_plain_rgb);
}

void desktop_draw_background_into(struct ugfx_surface *dst) {
    g_wm_surface_override = dst;
    ugfx_clear_clip_rect(dst);
    draw_background();
    g_wm_surface_override = 0;
}

uint32_t desktop_background_gen(void) { return g_background_gen; }

const char *desktop_wallpaper_shown(void) { return g_wall_shown; }

void desktop_background_changed(void) {
    g_background_gen++;
    WM_REDRAW();
    wm_damage_rect(0, 0, screen_w, screen_h);
}

void desktop_draw_background(void) { draw_background(); }

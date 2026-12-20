#ifndef UI_UDESKLET_H
#define UI_UDESKLET_H

// THE DESKLET PLUGIN ABI: what /lib/desklets/<id>.so exports and what the
// desklet host, /bin/wm/system/desklets, gives it
// (docs/design/desklets-design.md). A plugin draws ONE widget's content --
// a clock's digits, a note's text -- and nothing of the frame around it:
// the host paints the ground (the look), runs the hover strip, the drag,
// the resize, the menu and the settings dialog, and saves where it is.
//
// THE PLUGIN EXPORTS ONE SYMBOL, `desklet_plugin`, a struct udesklet_plugin
// whose `abi` is UDESKLET_ABI; the host refuses any other number. It is
// linked against the toolkit's .so files like any program, which the host
// has already loaded, so ugfx and uui are its to call. Calls go from the
// host to the plugin and back through `d->host` -- never to a symbol of
// the host's own, which a dlopen'd object cannot see.
//
// EVERY CALL IS ON THE HOST'S MAIN THREAD. A plugin that waits on a disk or
// the network starts a thread of its own and asks for a redraw.
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ugfx_surface;

#define UDESKLET_ABI 1

// The look the host painted under the plugin's content (never "default":
// the host resolves the global choice first).
enum udesklet_look {
    UDESKLET_GLASS,       // a translucent dark card over the blurred wallpaper
    UDESKLET_WALLPAPER,   // nothing: straight on the wallpaper, a shadow under the ink
    UDESKLET_LIGHT,       // a light card in the apps' own theme
};

struct udesklet;

// What the host does for a plugin. Every pointer is set.
struct udesklet_host {
    // Draw again soon -- after the plugin's own state changed. While no part
    // of the desklet can be seen the host keeps it owed, and draws it once
    // some does: a plugin asks as if it were always in sight.
    void (*redraw)(struct udesklet *d);
    // A setting's value as text: the saved one, else its declared Default.
    // "" for a key the manifest does not declare. Valid until the next call.
    const char *(*setting)(struct udesklet *d, const char *key);
    // 1 for a switch that is "on".
    int (*setting_on)(struct udesklet *d, const char *key);
    // tick() every `ms`, 0 for never -- ON the wall clock's whole multiples of
    // it, so 60000 is the turn of the minute, not a minute from now. A slow
    // tick (over a second) also comes when the clock or a setting is changed.
    // It goes on while the desklet is out of sight: what collects data keeps
    // collecting. The host sleeps between ticks, so ask for no more than shows.
    void (*set_tick)(struct udesklet *d, unsigned ms);
    // A directory of this desklet's own -- ~/.local/share/desklets/<n> --
    // made on the first ask: where a note keeps its text. NULL when it
    // cannot be made.
    const char *(*data_dir)(struct udesklet *d);
};

struct udesklet {
    const struct udesklet_host *host;
    void *state;          // the plugin's own, from create()
    int w, h;             // the CONTENT's size, the card's inside
    int look;             // enum udesklet_look
    // The colours that read on that ground: text, and a quieter line.
    uint32_t ink, ink_muted, accent;
    int focused;          // has the keyboard (a press in it gave it)
    void *host_priv;      // the host's; never touched
};

struct udesklet_plugin {
    uint32_t abi;         // UDESKLET_ABI
    // Made: allocate d->state, read settings. 0 refuses the desklet.
    int  (*create)(struct udesklet *d);
    void (*destroy)(struct udesklet *d);
    // Draw the content into (0, 0, d->w, d->h) of `s`, over a ground the
    // host has painted -- never fill all of it, or the look goes. Text in
    // d->ink. The host may call this twice per frame (the two-ground
    // alpha), so it draws, and changes no state.
    void (*draw)(struct udesklet *d, struct ugfx_surface *s);
    // Optional, each of them: NULL ignores.
    void (*tick)(struct udesklet *d);
    void (*press)(struct udesklet *d, int x, int y, unsigned buttons);
    // Held or not: `buttons` 0 is a hover, and (-1, -1) with none the
    // pointer leaving the content.
    void (*motion)(struct udesklet *d, int x, int y, unsigned buttons);
    void (*release)(struct udesklet *d, int x, int y, unsigned buttons);
    // A key while it has the keyboard: 1 when it was used.
    int  (*key)(struct udesklet *d, int key, unsigned mods);
    void (*focus)(struct udesklet *d, int focused);
    // A setting was changed in its dialog (`key`), or NULL for "all of them
    // may have" (the look, or the settings file changed on disk).
    void (*setting_changed)(struct udesklet *d, const char *key);
    // d->w/h are new.
    void (*resized)(struct udesklet *d);
    // The pointer's shape at (x, y) of the content: a WIN_CURSOR_* -- the
    // I-beam over text that takes a caret (abi/win_proto.h). NULL: the arrow.
    int  (*cursor_at)(struct udesklet *d, int x, int y);
    // Wheel notches over the content, + up.
    void (*wheel)(struct udesklet *d, int notches);
};

// What every plugin defines.
extern const struct udesklet_plugin desklet_plugin;

#ifdef __cplusplus
}
#endif

#endif // UI_UDESKLET_H

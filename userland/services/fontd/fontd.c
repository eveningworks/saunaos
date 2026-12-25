// fontd -- the session font, parsed and rasterized in RING 3.
//
// A `.ttf` is attacker-shaped data, and parsing it was ring-0 work here
// until this existed: the surface Windows spent a decade of GDI CVEs on
// before Windows 10 moved it to a sandboxed user-mode host. This is that
// host. A malformed font now crashes a restartable service instead of
// the kernel.
//
// WHAT IT DOES. Reads `system.font.face` and `system.font.size` -- or the
// font the chosen theme brings (base/uthemepath.h's utheme_font()) -- loads
// the face from /usr/share/fonts, rasterizes both weights with
// api/font_atlas.h -- the same implementation the kernel used to run --
// and publishes each as a public shm object every client maps read-only
// (abi/font_shm.h). Then it watches the settings and republishes when
// they move.
//
// ONE PER SESSION (users D3c), as Windows runs a fontdrvhost per session:
// the person's account while a session is on, `greeter` on the login
// screen (services.d/fontd's NoSessionUser=), so `display.scale` is the
// person's and init restarts it at each sign-in and sign-out.
//
// IT RUNS SANDBOXED (sandbox() below): the fonts, its settings, its
// shared memory and nothing else, as fontdrvhost runs in an AppContainer.
//
// WHAT IT DELIBERATELY DOES NOT DO. It does not serve the KERNEL. Ring 0
// draws its console, its shell and its panics from the baked tables
// compiled into the image, and must: those have to work before any
// process exists, and a console that cannot draw until a service starts
// is a console that cannot report why the service did not start.
//
// See docs/commands/fontd.md.
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <dirent.h>
#include "rt/sys.h"
#include "ttf.h"
#include "font_atlas.h"
#include "font_face.h"   // FONT_WEIGHT_*, FONT_BOLD_SUFFIX
#include "font_shm.h"
#include "diag_abi.h"
#include "syscall_abi.h"   // SHM_*, SYS_PROT_*, SYS_MAP_SHARED
#include "base/usetting.h"
#include "base/ufile.h"
#include "base/uconf.h"   // uconf_user_path() -- the person's display.scale
#include "base/usetting_decl.h"   // where the declarations are, unveiled
#include "base/uchange.h" // the settings watch and its counter
#include "base/uthemepath.h" // the font a theme brings
#include "kappend.h"

#define FONT_DIR   "/usr/share/fonts/"
#define STRIKE_DIR "strikes/"   // in FONT_DIR: a pixel font's other sizes
#define POLL_MS    250
// A face's NAME, as its setting holds it: the ABI's value length,
// mirrored -- 32 cut a longer stem short.
#define FACE_MAX   SETTING_ABI_VALUE_MAX

// **ONE FACE PER FAMILY.** The UI family is what menus and labels draw
// with and the monospace one is what a terminal's grid needs; a single
// face cannot serve both, which is why GNOME keeps `font-name` beside
// `monospace-font-name`.
static char g_face[FONT_FAMILY_COUNT][FACE_MAX];
static int  g_px[FONT_FAMILY_COUNT];   // one size for both, unless the theme brings the interface its own
static int g_scale = 100;   // display.scale, percent: an atlas is its family's g_px * g_scale / 100
static int g_scale_moved;   // since the last beacon bump
static uint32_t g_generation;

// One weight's object. Kept open so a republish can unlink the old name
// before creating the new one -- an object somebody still has mapped
// survives its own unlink, which is what stops a client faulting
// mid-frame while the font changes under it.
struct published {
    int fd;
    void *base;
    size_t bytes;
};
static struct published g_pub[FONT_SHM_SLOT_COUNT];

// The beacon: one page, created once, written IN PLACE. It is how a
// client notices a republish at all -- see abi/font_shm.h on why the
// atlas objects themselves cannot say.
static struct font_beacon *g_beacon;

static void beacon_init(void) {
    sys_shm_unlink(FONT_BEACON_NAME);
    int fd = sys_shm_open(FONT_BEACON_NAME, sizeof(struct font_beacon),
                          SHM_CREATE | SHM_EXCL | SHM_PUBLIC);
    if (fd < 0) { printf("fontd: cannot create the beacon (%d)\n", fd); return; }
    void *p = sys_mmap(0, sizeof(struct font_beacon),
                       SYS_PROT_READ | SYS_PROT_WRITE, SYS_MAP_SHARED, fd, 0);
    sys_close(fd);
    if (!p) { printf("fontd: cannot map the beacon\n"); return; }
    g_beacon = (struct font_beacon *)p;
    g_beacon->generation = 0;
    g_beacon->scale_pct = 100;
    g_beacon->magic = FONT_BEACON_MAGIC;
}

// AFTER both weights, never between them: a client that re-opened on a
// half-done republish would take the new regular and the old bold, and
// draw a heading in the wrong face.
static void beacon_bump(void) {
    if (g_beacon) g_beacon->generation = g_generation;
}

static void unpublish(int slot) {
    struct published *p = &g_pub[slot];
    if (p->base) sys_munmap(p->base, p->bytes);
    if (p->fd >= 0) sys_close(p->fd);
    p->base = NULL;
    p->fd = -1;
    p->bytes = 0;
}

// A PIXEL FONT'S FILE FOR `px`: a face whose dots are pixels at one size
// (ttf.h's `strike`) may have others drawn for it, `strikes/<face>-<px>.ttf`,
// and the one nearest to a whole multiple of itself is the file to use --
// the larger of two as near. Fills `out` with its stem under FONT_DIR;
// returns its own size, or `strike` with `out` untouched.
static int nearest_strike(const char *face, int strike, int px, char *out, size_t cap) {
    int best = strike, off = abs(ttf_strike_px(strike, px) - px);
    size_t n = strlen(face);
    DIR *d = opendir(FONT_DIR STRIKE_DIR);
    if (!d) return strike;
    for (struct dirent *e; (e = readdir(d)); ) {
        if (strncmp(e->d_name, face, n) || e->d_name[n] != '-') continue;
        char *end;
        long s = strtol(e->d_name + n + 1, &end, 10);
        if (s < 6 || s > 64 || strcmp(end, ".ttf")) continue;
        int o = abs(ttf_strike_px((int)s, px) - px);
        if (o > off || (o == off && s <= best)) continue;
        if (snprintf(out, cap, STRIKE_DIR "%s-%ld", face, s) >= (int)cap) continue;
        best = (int)s;
        off = o;
    }
    closedir(d);
    return best;
}

// Rasterizes one (family, weight) of its family's face and publishes it.
// Returns 1 on success; a failure leaves the PREVIOUS object in place,
// because a client drawing yesterday's font is better than one drawing
// none.
static int publish(int family, int weight) {
    char path[128];
    uint8_t *bytes = NULL;
    size_t len = 0;
    int synthesizing = 0;
    const char *face = g_face[family];
    char strike[32];   // font_shm's own room for a face
    int slot = FONT_SHM_SLOT(family, weight);

    // A family set to `builtin` publishes nothing and its clients fall
    // back to the baked tables -- the same state the whole service has
    // when `font_face` is `builtin`, now reachable one family at a time.
    if (!face[0] || strcmp(face, "builtin") == 0) return 0;

    if (weight == FONT_WEIGHT_BOLD) {
        snprintf(path, sizeof path, "%s%s%s.ttf", FONT_DIR, face, FONT_BOLD_SUFFIX);
        // A FAMILY WITH NO BOLD FILE gets its regular outlines smeared,
        // which is what GDI, Cairo and DirectWrite all fall back to. A
        // client cannot tell and does not need to.
        if (ufile_slurp(path, 0, &bytes, &len) != UFILE_OK) synthesizing = 1;
    }
    if (!bytes) {
        snprintf(path, sizeof path, "%s%s.ttf", FONT_DIR, face);
        if (ufile_slurp(path, 0, &bytes, &len) != UFILE_OK) {
            printf("fontd: cannot read %s\n", path);
            return 0;
        }
    }

    struct ttf_font t;
    if (!ttf_open(&t, bytes, len)) {
        printf("fontd: %s is not a TrueType outline font\n", path);
        free(bytes);
        return 0;
    }

    int px = g_px[family] * g_scale / 100;
    if (t.strike) {
        int s = nearest_strike(face, t.strike, px, strike, sizeof strike);
        uint8_t *other = NULL;
        size_t olen = 0;
        struct ttf_font o;
        if (s != t.strike) snprintf(path, sizeof path, "%s%s.ttf", FONT_DIR, strike);
        if (s != t.strike && ufile_slurp(path, 0, &other, &olen) == UFILE_OK &&
            ttf_open(&o, other, olen) && o.strike == s) {
            free(bytes);
            bytes = other;
            t = o;
            face = strike;   // the file a client draws a rarer character from
        } else free(other);
        px = ttf_strike_px(t.strike, px);
    }

    // Scratch for measuring the hinted glyphs (the plan) and rendering them.
    struct ttf_scratch *sc = (struct ttf_scratch *)malloc(sizeof *sc);
    if (!sc) {
        printf("fontd: no memory for scratch\n");
        free(bytes);
        return 0;
    }

    struct font_atlas_plan plan;
    if (!font_atlas_plan(&t, px, weight, synthesizing, 0, &plan, sc)) {
        printf("fontd: %s refused at %dpx\n", face, px);
        free(sc);
        free(bytes);
        return 0;
    }

    size_t total = sizeof(struct font_shm) + (size_t)plan.total_bytes;
    char name[SHM_NAME_MAX];
    snprintf(name, sizeof name, FONT_SHM_NAME_FMT, slot);

    // UNLINK THEN CREATE, never reuse: a client holding the old object
    // keeps reading it until it re-opens, and writing a new atlas into
    // memory somebody is drawing from would tear every glyph on screen.
    sys_shm_unlink(name);
    int fd = sys_shm_open(name, total, SHM_CREATE | SHM_EXCL | SHM_PUBLIC);
    if (fd < 0) {
        printf("fontd: cannot create %s (%d)\n", name, fd);
        free(sc);
        free(bytes);
        return 0;
    }
    void *base = sys_mmap(0, total, SYS_PROT_READ | SYS_PROT_WRITE,
                          SYS_MAP_SHARED, fd, 0);
    if (!base) {
        printf("fontd: cannot map %s\n", name);
        sys_close(fd);
        sys_shm_unlink(name);
        free(sc);
        free(bytes);
        return 0;
    }

    struct font_shm *h = (struct font_shm *)base;
    memset(h, 0, sizeof *h);
    uint8_t *blob = (uint8_t *)base + sizeof *h;

    memset(blob, 0, (size_t)plan.total_bytes);
    font_atlas_render(&t, &plan, blob, sc);
    free(sc);
    free(bytes);

    h->version   = FONT_SHM_VERSION;
    h->px        = (uint32_t)plan.px;
    h->weight    = (uint32_t)weight;
    h->family    = (uint32_t)family;
    h->cell_w    = (uint32_t)plan.cell_w;
    h->cell_h    = (uint32_t)plan.cell_h;
    h->line_h    = (uint32_t)plan.line_h;
    h->baseline  = (uint32_t)plan.baseline;
    h->count     = (uint32_t)plan.count;
    h->monospace = (uint32_t)plan.monospace;
    h->synthetic = (uint32_t)plan.synthetic;
    h->glyph_off = (uint32_t)sizeof *h;
    h->adv_off   = (uint32_t)(sizeof *h + plan.glyph_bytes);
    h->kern_off  = (uint32_t)(sizeof *h + plan.glyph_bytes + (uint64_t)plan.count);
    h->bytes     = (uint32_t)total;
    strlcpy(h->face, face, sizeof h->face);

    // THE MAGIC AND THE GENERATION GO LAST, in that order. A client that
    // maps this while it is being filled must see either "not ready" or a
    // complete atlas, never a half-written one -- so nothing else is
    // published until every byte above is in place.
    h->generation = ++g_generation;
    h->magic = FONT_SHM_MAGIC;

    unpublish(slot);
    g_pub[slot].fd = fd;
    g_pub[slot].base = base;
    g_pub[slot].bytes = total;

    // **A MONOSPACE FAMILY THAT IS NOT MONOSPACE IS SAID OUT LOUD.**
    // Nothing refuses it -- a face's advances are only knowable once it
    // is rasterized, which is here -- but a terminal whose cells have
    // stopped lining up should not be a mystery.
    if (family == FONT_FAMILY_MONO && !plan.monospace)
        printf("fontd: %s is PROPORTIONAL and is the monospace family -- "
               "terminal cells will not line up\n", face);

    printf("fontd: %s %s %s at %dpx -- %dx%d cell (line %d), %d glyphs, %s, gen %u\n",
          family == FONT_FAMILY_MONO ? "mono" : "ui", face,
          weight == FONT_WEIGHT_BOLD ? "bold" : "regular", plan.px,
          plan.cell_w, plan.cell_h, plan.line_h, plan.count,
          plan.monospace ? "monospace" : "proportional", h->generation);
    return 1;
}

// Drops a family's objects, so its clients fall back to the baked
// tables. `builtin` is the sentinel for that, and it is now per family:
// a proportional UI face beside a `builtin` monospace one is a legal
// and useful state.
static void drop_family(int family) {
    for (int w = 0; w < FONT_WEIGHT_COUNT; w++) {
        int slot = FONT_SHM_SLOT(family, w);
        char name[SHM_NAME_MAX];
        snprintf(name, sizeof name, FONT_SHM_NAME_FMT, slot);
        sys_shm_unlink(name);
        unpublish(slot);
    }
    g_face[family][0] = '\0';
}

// The settings, as they stand. Returns a BITMASK of the families whose
// face or size moved -- a mask rather than a bool because the size is
// shared and a change to it must republish both, while a face change
// must republish only its own.

static int read_scale(void) {
    char v[16];
    if (usetting_get("display.scale", v, sizeof v) <= 0) return 100;
    int s = atoi(v);
    return s >= 100 && s <= 200 ? s : 100;
}

static int settings_changed(void) {
    static const char *const KEY[FONT_FAMILY_COUNT] = {
        "system.font.face", "system.font.mono",
    };
    char face[FONT_FAMILY_COUNT][FACE_MAX] = {{0}};
    int px = 0;

    for (int f = 0; f < FONT_FAMILY_COUNT; f++)
        if (usetting_get(KEY[f], face[f], sizeof face[f]) <= 0) return 0;
    if (usetting_get_int("system.font.size", &px) < 0 || px <= 0) return 0;

    // THE SIZE IS SHARED -- but for a theme's font, which is the interface
    // family's alone and comes with its own.
    int size[FONT_FAMILY_COUNT] = { px, px };
    // One that is not on this machine is no font: the person's own stays.
    char own[FACE_MAX], file[sizeof FONT_DIR + FACE_MAX + 8];
    int own_px;
    if (utheme_font(own, sizeof own, &own_px) &&
        snprintf(file, sizeof file, "%s%s.ttf", FONT_DIR, own) < (int)sizeof file && access(file, R_OK) == 0) {
        strlcpy(face[FONT_FAMILY_UI], own, FACE_MAX);
        size[FONT_FAMILY_UI] = own_px;
    }
    int scale = read_scale();
    int rescaled = scale != g_scale;
    if (scale != g_scale) {
        g_scale = scale;
        g_scale_moved = 1;
    }
    int mask = 0;

    for (int f = 0; f < FONT_FAMILY_COUNT; f++) {
        int size_moved = rescaled || size[f] != g_px[f];
        g_px[f] = size[f];
        if (strcmp(face[f], "builtin") == 0) {
            if (g_face[f][0]) {
                printf("fontd: %s is `builtin\' -- unpublishing\n", KEY[f]);
                drop_family(f);
                g_generation++;
                beacon_bump();
            }
            continue;
        }
        if (strcmp(face[f], g_face[f]) != 0 || size_moved) {
            strlcpy(g_face[f], face[f], sizeof g_face[f]);
            mask |= 1 << f;
        }
    }
    return mask;
}

// `diag font` -- what is published, for somebody asking why their text
// looks wrong. Registered under the name `font`; see abi/diag_abi.h.
static void answer_diag(void) {
    // STATIC: a diag_msg plus the reply buffer is most of the ring-3
    // frame budget (userland/libs/rt/link.ld), and this is called every tick.
    static struct diag_msg q;
    memset(&q, 0, sizeof q);
    q.type = DIAG_TAKE;
    if (sys_diag(&q) != 1) return;

    static const char *const FAMILY[FONT_FAMILY_COUNT] = { "ui", "mono" };
    static char out[DIAG_CHUNK + 1];
    struct k_text t;
    K_TEXT_OVER(&t, out);
    if (!g_face[FONT_FAMILY_UI][0] && !g_face[FONT_FAMILY_MONO][0]) {
        k_append(&t, "no face published -- the baked tables are in use\n");
    } else {
        k_append(&t, "size %dpx at %d%%, generation %u\n", g_px[FONT_FAMILY_UI], g_scale, g_generation);
        for (int f = 0; f < FONT_FAMILY_COUNT; f++) {
            k_append(&t, "%s: %s\n", FAMILY[f], g_face[f][0] ? g_face[f] : "builtin (baked tables)");
            for (int w = 0; w < FONT_WEIGHT_COUNT; w++) {
                const struct font_shm *h =
                    (const struct font_shm *)g_pub[FONT_SHM_SLOT(f, w)].base;
                if (!h) continue;
                k_append(&t, "  %-8s %ux%u cell, line %u, %u glyphs, %s%s\n",
                         w == FONT_WEIGHT_BOLD ? "bold" : "regular",
                         h->cell_w, h->cell_h, h->line_h, h->count,
                         h->monospace ? "monospace" : "proportional",
                         h->synthetic ? ", synthesized" : "");
            }
        }
    }

    static struct diag_msg r;
    memset(&r, 0, sizeof r);
    r.type = DIAG_REPLY;
    memcpy(r.text, out, t.len + 1);
    r.len = (uint32_t)t.len;
    sys_diag(&r);
}

// Republishes every family the mask names, both weights.
static void publish_mask(int mask) {
    for (int f = 0; f < FONT_FAMILY_COUNT; f++) {
        if (!(mask & (1 << f))) continue;
        publish(f, FONT_WEIGHT_REGULAR);
        publish(f, FONT_WEIGHT_BOLD);
    }
}

// THE SANDBOX, before the first font is read (abi/sandbox_abi.h): the
// fonts to read, the settings that name them, shared memory to publish
// the atlases in and the diag name to answer on. A font that takes over
// the parser gets that and no more -- no network, no spawn, no writing.
static int sandbox(void) {
    // display.scale is the PERSON's (users D3c): their ~/.config/desktop.conf
    // over the machine's. None as `greeter` without a config home.
    char mine[UCONF_USER_PATH_MAX];
    int has_mine = uconf_user_path("/etc/desktop.conf", mine, sizeof mine) == 1;
    // The theme's file, wherever it is, for the font it names.
    static char theme[UTHEME_PATH_MAX];
    for (int i = 0; utheme_dir(i, theme, sizeof theme); i++)
        if (unveil(theme, "r") != 0) return 0;
    return unveil("/usr/share/fonts", "r") == 0 &&
           unveil(USETTING_DECL_SHIPPED_DIR, "r") == 0 && unveil(USETTING_DECL_LOCAL_DIR, "r") == 0 &&
           unveil("/etc/desktop.conf", "r") == 0 &&   // display.scale
           (!has_mine || unveil(mine, "r") == 0) &&
           unveil("shm:" FONT_BEACON_NAME, "r") == 0 && unveil(NULL, NULL) == 0 &&
           pledge("stdio rpath shm publish settings diag", NULL) == 0;
}

// The scale goes into the beacon WITH the bump, after the atlases at the
// new size exist: a client that sees it re-maps once, onto those. A
// `builtin` face publishes nothing and still bumps, for the scale alone.
static void publish_and_bump(int mask) {
    publish_mask(mask);
    if (g_beacon) g_beacon->scale_pct = (uint32_t)g_scale;
    if (g_scale_moved && !mask) g_generation++;
    g_scale_moved = 0;
    beacon_bump();
}

int main(void) {
    for (int i = 0; i < FONT_SHM_SLOT_COUNT; i++) { g_pub[i].fd = -1; }
    // Refused, not run without: a font service with the machine behind
    // it is the thing this exists to avoid. The desktop falls back to
    // the baked tables, as it does with no fontd at all.
    if (!sandbox()) {
        printf("fontd: could not enter its sandbox -- not parsing fonts\n");
        return 1;
    }

    // The diagnostic name, claimed once. A service that cannot be asked
    // what it is doing is one whose failures get guessed at.
    static struct diag_msg c;
    memset(&c, 0, sizeof c);
    c.type = DIAG_CLAIM;
    strlcpy(c.name, "font", DIAG_NAME_LEN);
    sys_diag(&c);

    beacon_init();
    int mask = settings_changed();
    if (mask || g_scale_moved) publish_and_bump(mask);

    // READY EVEN WITH NOTHING PUBLISHED. A machine whose face is
    // `builtin`, or whose font file is missing, still has a working
    // desktop on the baked tables -- so refusing to come up would take
    // the session down over a cosmetic problem.
    sys_notify_ready();

    // ASLEEP UNTIL THERE IS SOMETHING TO DO: the kernel bumps this word on
    // a settings change (SETTING_OP_WATCH) and on a diag request, and the
    // clock page's counter says which. A kernel without the watch is
    // polled every POLL_MS, as before it.
    static volatile uint32_t word;
    int watching = sys_wakeword(&word) == 0 && uchange_settings_watch(1) == 0 && uchange_settings();
    uint32_t seen = 0;   // the first pass reads again: a change since the read above
    for (;;) {
        // The word BEFORE the look, so a bump during it ends the wait at once.
        uint32_t w = __atomic_load_n(&word, __ATOMIC_ACQUIRE);
        uint32_t now = uchange_settings();
        if (!watching || now != seen) {
            seen = now;
            mask = settings_changed();
            if (mask || g_scale_moved) publish_and_bump(mask);
        }
        answer_diag();
        if (watching) sys_futex_wait(&word, w, 0);
        else sys_sleep_ms(POLL_MS);
    }
    return 0;
}

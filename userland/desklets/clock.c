// The Clock desklet: the time, large, and the date under it
// (ui/udesklet.h; its manifest is data/usr/share/desklets/clock.desklet).
#include "ui/udesklet.h"
#include "ui/ugfx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct clock {
    int h24, seconds;
    char date[8];   // long | short | off
};

static void read_settings(struct udesklet *d) {
    struct clock *c = d->state;
    c->h24 = d->host->setting_on(d, "24h");
    c->seconds = d->host->setting_on(d, "seconds");
    snprintf(c->date, sizeof c->date, "%s", d->host->setting(d, "date"));
    // A tick a second shows the seconds; a minute's worth of them is
    // still a tick a second, or the minute would turn late.
    d->host->set_tick(d, 1000);
}

static int create(struct udesklet *d) {
    d->state = calloc(1, sizeof(struct clock));
    if (!d->state) return 0;
    read_settings(d);
    return 1;
}

static void destroy(struct udesklet *d) { free(d->state); }

static void tick(struct udesklet *d) { d->host->redraw(d); }

static void setting_changed(struct udesklet *d, const char *key) {
    (void)key;
    read_settings(d);
    d->host->redraw(d);
}

// The largest of the big faces whose line fits `room`.
static const struct ugfx_font *big_font(int room) {
    const struct ugfx_font *hero = ugfx_font_hero(), *disp = ugfx_font_display();
    const struct ugfx_font *was = ugfx_set_font(hero);
    int h = ugfx_char_h();
    ugfx_set_font(was);
    return h <= room ? hero : disp;
}

static void draw(struct udesklet *d, struct ugfx_surface *s) {
    struct clock *c = d->state;
    time_t now = time(0);
    struct tm tm;
    localtime_r(&now, &tm);
    char hm[16], sec[8] = "", date[96] = "";
    int hour = tm.tm_hour;
    if (!c->h24) { hour %= 12; if (!hour) hour = 12; }
    snprintf(hm, sizeof hm, c->h24 ? "%02d:%02d" : "%d:%02d", hour, tm.tm_min);
    if (c->seconds) snprintf(sec, sizeof sec, ":%02d", tm.tm_sec);
    if (!c->h24) snprintf(sec + strlen(sec), sizeof sec - strlen(sec), " %s", tm.tm_hour < 12 ? "AM" : "PM");
    if (!strcmp(c->date, "long")) {
        char wd[32], mon[32];
        strftime(wd, sizeof wd, "%A", &tm);
        strftime(mon, sizeof mon, "%B", &tm);
        snprintf(date, sizeof date, "%s %d %s %d", wd, tm.tm_mday, mon, tm.tm_year + 1900);
    } else if (!strcmp(c->date, "short")) {
        strftime(date, sizeof date, "%x", &tm);
    }

    const struct ugfx_font *was = ugfx_font_current();
    int date_h = date[0] ? ugfx_char_h() + ugfx_px(4) : 0;
    ugfx_set_font(big_font(d->h - date_h));
    int big_h = ugfx_char_h(), hm_w = ugfx_text_width(hm);
    int top = (d->h - big_h - date_h) / 2;
    if (top < 0) top = 0;
    ugfx_draw_string_elided(s, 0, top, d->w, hm, d->ink, UGFX_TRANSPARENT);
    ugfx_set_font(was);
    if (sec[0] && hm_w < d->w) {
        // The seconds in the ordinary face, on the big digits' baseline.
        int sy = top + big_h - ugfx_char_h() - big_h / 10;
        ugfx_draw_string_elided(s, hm_w + ugfx_px(6), sy, d->w - hm_w - ugfx_px(6), sec, d->ink_muted,
                                UGFX_TRANSPARENT);
    }
    if (date[0])
        ugfx_draw_string_elided(s, 0, top + big_h + ugfx_px(4), d->w, date, d->ink_muted, UGFX_TRANSPARENT);
}

const struct udesklet_plugin desklet_plugin = {
    .abi = UDESKLET_ABI,
    .create = create,
    .destroy = destroy,
    .draw = draw,
    .tick = tick,
    .setting_changed = setting_changed,
};

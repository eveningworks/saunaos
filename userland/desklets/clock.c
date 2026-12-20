// The Clock desklet: the time as digits or on an analog face
// (ui/uclockface.h), and the date (ui/udesklet.h; its manifest is
// data/usr/share/desklets/clock.desklet).
#include "ui/udesklet.h"
#include "ui/uclockface.h"
#include "ui/ugfx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct clock {
    int h24, seconds;
    int face;       // enum uclockface_style, or -1 for digits
    char date[8];   // long | short | off
    // THE TIME SHOWN, read outside draw(): the host draws a frame twice and
    // takes the alpha from the difference, so a second turning over between
    // the two would leave a see-through ghost of the hand.
    time_t now;
};

static void read_settings(struct udesklet *d) {
    struct clock *c = d->state;
    c->now = time(0);
    c->h24 = d->host->setting_on(d, "24h");
    c->seconds = d->host->setting_on(d, "seconds");
    snprintf(c->date, sizeof c->date, "%s", d->host->setting(d, "date"));
    const char *face = d->host->setting(d, "face");
    c->face = !strcmp(face, "minimal")  ? UCLOCKFACE_MINIMAL
            : !strcmp(face, "numerals") ? UCLOCKFACE_NUMERALS
            : !strcmp(face, "station")  ? UCLOCKFACE_STATION : -1;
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

static void tick(struct udesklet *d) {
    struct clock *c = d->state;
    c->now = time(0);
    d->host->redraw(d);
}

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

static void draw_face(struct udesklet *d, struct ugfx_surface *s, const struct tm *tm, int x, int y, int size) {
    const struct clock *c = d->state;
    int light = d->look == UDESKLET_LIGHT;
    struct uclockface f = {
        .style = c->face,
        .hour = tm->tm_hour, .minute = tm->tm_min,
        .second = c->seconds ? (tm->tm_sec > 59 ? 59 : tm->tm_sec) : -1,
        .ink = d->ink, .muted = d->ink_muted,
        .second_ink = c->face == UCLOCKFACE_MINIMAL ? d->accent
                    : light ? ugfx_rgb(216, 52, 44) : ugfx_rgb(255, 107, 96),
        // A dial that reads on the look's ground; on the bare wallpaper it darkens.
        .dial = d->look == UDESKLET_WALLPAPER ? ugfx_rgb(16, 18, 28) : ugfx_rgb(255, 255, 255),
        .dial_alpha = light ? 255 : d->look == UDESKLET_WALLPAPER ? 72 : 20,
    };
    uclockface_draw(s, x, y, size, &f);
}

// "20 December 2026", or as much of it as `room` takes.
static void day_fitting(char *out, size_t cap, const struct tm *tm, int room) {
    char mon[32];
    strftime(mon, sizeof mon, "%B", tm);
    snprintf(out, cap, "%d %s %d", tm->tm_mday, mon, tm->tm_year + 1900);
    if (ugfx_text_width(out) > room) snprintf(out, cap, "%d %s", tm->tm_mday, mon);
    if (ugfx_text_width(out) <= room) return;
    strftime(mon, sizeof mon, "%b", tm);
    snprintf(out, cap, "%d %s", tm->tm_mday, mon);
}

// THE DATE GOES WHERE THE CARD HAS ROOM: beside the dial on a wide one,
// under it on a tall one, nowhere on a square one.
static void draw_analog(struct udesklet *d, struct ugfx_surface *s, const struct tm *tm) {
    const struct clock *c = d->state;
    int shown = strcmp(c->date, "off") != 0, full = !strcmp(c->date, "long");
    int lh = ugfx_char_h(), gap = ugfx_px(14), below = lh + ugfx_px(8);
    int size = d->w < d->h ? d->w : d->h;
    char wd[32], mon[32], day[96], line[160];
    strftime(wd, sizeof wd, "%A", tm);
    strftime(mon, sizeof mon, "%B", tm);

    int room = d->w - d->h - gap;
    if (shown && room >= ugfx_char_advance('n') * 8) {
        int x = d->h + gap;
        draw_face(d, s, tm, 0, 0, d->h);
        if (!full) {
            strftime(line, sizeof line, "%x", tm);
            ugfx_draw_string_elided(s, x, (d->h - lh) / 2, room, line, d->ink, UGFX_TRANSPARENT);
            return;
        }
        day_fitting(day, sizeof day, tm, room);
        if (2 * lh + ugfx_px(2) > d->h) {   // a short card, a large font: one line
            ugfx_draw_string_elided(s, x, (d->h - lh) / 2, room, day, d->ink, UGFX_TRANSPARENT);
            return;
        }
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
        if (ugfx_text_width(wd) > room || ugfx_char_h() + ugfx_px(2) + lh > d->h) ugfx_set_font(was);
        int wh = ugfx_char_h(), top = (d->h - wh - ugfx_px(2) - lh) / 2;
        ugfx_draw_string_elided(s, x, top, room, wd, d->ink, UGFX_TRANSPARENT);
        ugfx_set_font(was);
        ugfx_draw_string_elided(s, x, top + wh + ugfx_px(2), room, day, d->ink_muted, UGFX_TRANSPARENT);
        return;
    }
    if (shown && d->h - d->w >= below / 2) {
        size = d->h - below < d->w ? d->h - below : d->w;
        int top = (d->h - size - below) / 2;
        draw_face(d, s, tm, (d->w - size) / 2, top, size);
        if (full) {
            snprintf(line, sizeof line, "%s %d %s", wd, tm->tm_mday, mon);
            if (ugfx_text_width(line) > d->w) day_fitting(line, sizeof line, tm, d->w);
        } else {
            strftime(line, sizeof line, "%x", tm);
        }
        int tw = ugfx_text_width(line);
        ugfx_draw_string_elided(s, tw < d->w ? (d->w - tw) / 2 : 0, top + size + below - lh, d->w, line,
                                d->ink_muted, UGFX_TRANSPARENT);
        return;
    }
    draw_face(d, s, tm, (d->w - size) / 2, (d->h - size) / 2, size);
}

static void draw(struct udesklet *d, struct ugfx_surface *s) {
    struct clock *c = d->state;
    struct tm tm;
    localtime_r(&c->now, &tm);
    if (c->face >= 0) { draw_analog(d, s, &tm); return; }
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

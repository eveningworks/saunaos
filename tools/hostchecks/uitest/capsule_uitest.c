// uui_capsule -- a quick toggle's capsule with a chevron -- through the real router: the body toggles, the
// chevron does not (and says it was the chevron), Space toggles, a disabled capsule does nothing, an on capsule
// is filled in the accent and an off one is not, the height does not depend on having a status line, and
// a title too long for the room stops short of the chevron.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include "uitest.h"
#include "ui/uui_capsule.h"
#include "ui/uui_focus.h"
#include "ui/utheme.h"

#define NET_ID 3
#define OSK_ID 4

static void oki(const char *name, int got, int want) {
    char d[64];
    snprintf(d, sizeof d, "got %d, want %d", got, want);
    utest_check_detail(got == want, name, d);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("capsule", "a quick toggle with a chevron");
    struct uui_capsule net, osk;
    uui_capsule_init(&net, "A title much too long to fit before the chevron of this capsule", "tray-network");
    net.status = "10.0.2.15";
    net.chevron = 1;
    uui_capsule_init(&osk, "Keyboard", "tray-keyboard");
    struct uui_item items[] = {
        { .ops = &uui_capsule_ops, .widget = &net, .id = NET_ID, .name = "net" },
        { .ops = &uui_capsule_ops, .widget = &osk, .id = OSK_ID, .name = "osk" },
    };
    uui_capsule_set_geometry(&net, 20, 20, 220);
    uui_capsule_set_geometry(&osk, 260, 20, 180);
    struct uitest_win win;
    uitest_window(&win, items, 2, 0, 480, 120);

    oki("the height does not depend on a status line", osk.h, net.h);
    int cx, cw;
    uui_capsule_chevron_rect(&net, &cx, &cw);
    oki("a capsule with a chevron has one at its right end", cx + cw, net.x + net.w);
    oki("...and one without has none", (uui_capsule_chevron_rect(&osk, &cx, &cw), cw), 0);
    uui_capsule_chevron_rect(&net, &cx, &cw);

    oki("a click on the body is the capsule's", uitest_click_at(&win, net.x + net.h, net.y + net.h / 2), NET_ID);
    oki("...and turns it on", net.on, 1);
    oki("...a press on the body", net.pressed, UUI_CAPSULE_BODY);
    oki("a click on the chevron is the capsule's", uitest_click_at(&win, cx + cw / 2, net.y + net.h / 2), NET_ID);
    oki("...and leaves it on", net.on, 1);
    oki("...a press on the chevron", net.pressed, UUI_CAPSULE_CHEVRON);

    uitest_frame(&win);
    oki("on, its body is the accent", (int)uitest_pixel(&win, "net", net.h * 2, 3), (int)UTHEME_ACCENT);
    oki("off, it is not", uitest_pixel(&win, "osk", osk.h * 2, 3) != UTHEME_ACCENT, 1);
    // The title runs past the room: nothing of it may be drawn over the chevron's part, left of its arrow.
    uint32_t face = uitest_pixel(&win, "net", cx - net.x + 3, net.h / 2 - 1);
    int clean = 1;
    for (int y = net.y + 4; y < net.y + net.h - 4; y++)
        for (int x = cx - 3; x < cx + cw / 2 - net.h / 8 - 2; x++)
            if (x != cx && uitest_pixel_at(&win, x, y) != face && uitest_pixel_at(&win, x, y) != UTHEME_ACCENT) clean = 0;
    oki("a long title stops short of the chevron", clean, 1);

    osk.disabled = 1;
    uitest_click(&win, "osk");
    oki("a disabled capsule does not toggle", osk.on, 0);
    osk.disabled = 0;
    // Disabled is the BODY: a chevron still opens its page, and is still lit when pointed at.
    net.disabled = 1;
    int was = net.on;
    oki("a disabled capsule's chevron is still the capsule's", uitest_click_at(&win, cx + cw / 2, net.y + net.h / 2), NET_ID);
    oki("...a press on the chevron", net.pressed, UUI_CAPSULE_CHEVRON);
    oki("...and its body is not: no toggle", (uitest_click_at(&win, net.x + net.h, net.y + net.h / 2), net.on), was);
    uitest_hover(&win, "net", cx - net.x + cw / 2, net.h / 2);
    oki("...and pointing at its chevron lights it", net.hovered, UUI_CAPSULE_CHEVRON);
    uitest_hover(&win, "net", net.h, net.h / 2);
    oki("...but not its body", net.hovered, UUI_CAPSULE_NONE);
    net.disabled = 0;

    struct uui_focusable ring[] = { { &net, &uui_capsule_ops }, { &osk, &uui_capsule_ops } };
    struct uui_focus focus;
    uui_focus_init(&focus, ring, 2);
    uitest_set_focus(&win, &focus);
    uui_focus_set(&focus, 1);
    oki("Space on a focused capsule is taken", uitest_key(&win, ' ', 0), 1);
    oki("...and toggles it", osk.on, 1);

    uitest_window_free(&win);

    // AT ITS NATURAL WIDTH A TITLE IS WHOLE: drawn the same as in a capsule 80 px wider.
    struct uui_capsule nat, wide;
    uui_capsule_init(&nat, "Transparency", 0);
    nat.status = "Off";
    uui_capsule_init(&wide, "Transparency", 0);
    wide.status = "Off";
    struct uui_item two[] = {
        { .ops = &uui_capsule_ops, .widget = &nat, .id = 1, .name = "nat" },
        { .ops = &uui_capsule_ops, .widget = &wide, .id = 2, .name = "wide" },
    };
    uui_capsule_set_geometry(&nat, 10, 10, 0);
    uui_capsule_set_geometry(&wide, 10, 80, nat.w + 80);
    uitest_window(&win, two, 2, 0, 480, 160);
    uitest_frame(&win);
    int same = 1;
    for (int y = 0; y < nat.h; y++)
        for (int x = nat.h; x < nat.w - nat.h / 2; x++)
            if (uitest_pixel_at(&win, nat.x + x, nat.y + y) != uitest_pixel_at(&win, wide.x + x, wide.y + y)) same = 0;
    oki("at its natural width a capsule's title and status are not clipped", same, 1);
    uitest_window_free(&win);
    return uitest_end();
}

// uui_wordview -- a machine word in three bases and in bits -- through the
// real router. What a click asks for: a row its base, a bit itself, on the
// release and only where the press was; nothing on a bit past the word, and
// nothing at all of the bits when there is no word. That the widget changes
// nothing itself. The arrows' way over all of it. Drawn: a lit bit is the
// accent, each of the 64 inside the widget and off its neighbours.
//
// uword_format() too, whose rows these are: C's printf is the second opinion.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uitest.h"
#include "keyboard.h"
#include "ui/uui_wordview.h"

#define W 560
#define H 220

static struct uui_wordview wv;
static struct uitest_win win;
static struct { int x, y, w, h; } cell[64], row[3];

// The cells as the widget describes them, which is what a guest test clicks.
static void line(void *ctx, const char *l) {
    (void)ctx;
    int i, x, y, w, h;
    static const char *const ROWS[] = { "hex", "dec", "oct" };
    if (sscanf(l, "t: layout word.bit %d %d %d %d %d", &i, &x, &y, &w, &h) == 5 && i >= 0 && i < 64) {
        cell[i].x = x; cell[i].y = y; cell[i].w = w; cell[i].h = h;
    }
    for (i = 0; i < 3; i++) {
        char fmt[48];
        snprintf(fmt, sizeof fmt, "t: layout word.%s %%d %%d %%d %%d", ROWS[i]);
        if (sscanf(l, fmt, &x, &y, &w, &h) == 4) { row[i].x = x; row[i].y = y; row[i].w = w; row[i].h = h; }
    }
}

static int click(int bit) {
    uitest_click_at(&win, cell[bit].x + cell[bit].w / 2, cell[bit].y + cell[bit].h / 2);
    return uui_wordview_take(&wv);
}

static void formats(void) {
    int bad = 0;
    srand(3);
    for (int i = 0; i < 20000; i++) {
        uint64_t v = ((uint64_t)rand() << 42 ^ (uint64_t)rand() << 21 ^ (uint64_t)rand()) >> rand() % 64;
        struct uword_type t = { 8 << rand() % 4, rand() % 2 };
        char got[UWORD_TEXT_MAX], want[UWORD_TEXT_MAX];
        long long s = t.bits == 8 ? (int8_t)v : t.bits == 16 ? (int16_t)v : t.bits == 32 ? (int32_t)v : (int64_t)v;
        unsigned long long u = t.bits == 8 ? (uint8_t)v : t.bits == 16 ? (uint16_t)v : t.bits == 32 ? (uint32_t)v : v;
        uword_format(v, t, 16, 0, got);
        snprintf(want, sizeof want, "%llX", u);
        bad += strcmp(got, want) != 0;
        uword_format(v, t, 8, 0, got);
        snprintf(want, sizeof want, "%llo", u);
        bad += strcmp(got, want) != 0;
        uword_format(v, t, 10, 0, got);
        if (t.is_unsigned) snprintf(want, sizeof want, "%llu", u);
        else snprintf(want, sizeof want, "%lld", s);
        bad += strcmp(got, want) != 0;
    }
    utest_checkf(!bad, "20000 words read as C's own types print (%d do not)", bad);
    char t[UWORD_TEXT_MAX];
    uword_format(~0ull, (struct uword_type){ 64, 1 }, 8, 1, t);
    utest_checkf(!strcmp(t, "1 777 777 777 777 777 777 777"), "octal is spaced in threes (%s)", t);
    uword_format(0x12345, (struct uword_type){ 64, 1 }, 16, 1, t);
    utest_checkf(!strcmp(t, "1 2345"), "hex in fours (%s)", t);
}

int main(void) {
    uitest_begin("wordview", "a machine word in three bases and in bits");
    formats();

    uui_wordview_init(&wv);
    struct uui_item it = { .ops = &uui_wordview_ops, .widget = &wv, .id = 1, .name = "word" };
    uitest_window(&win, &it, 1, NULL, W, H);
    int nw, nh;
    it.ops->natural_size(&wv, &nw, &nh);
    it.ops->set_geometry(&wv, 10, 10, W - 20, nh);
    utest_checkf(nw <= W - 20, "it asks for no more than the test gives it (%d of %d)", nw, W - 20);
    struct uui_focusable ff = { &wv, &uui_wordview_ops };
    struct uui_focus focus;
    uui_focus_init(&focus, &ff, 1);
    uitest_set_focus(&win, &focus);
    wv.value = 0x8000000000000011;
    uitest_frame(&win);
    struct uui_describe d = { line, NULL, "t", "word" };
    it.ops->describe(&wv, &d);
    uitest_keep(&win, "word");

    int out = 0, over = 0, wrong = 0;
    for (int i = 0; i < 64; i++) {
        out += cell[i].w < 8 || cell[i].x < 10 || cell[i].x + cell[i].w > W - 10 || cell[i].y + cell[i].h > 10 + nh;
        if (i % 32) over += cell[i].x + cell[i].w > cell[i - 1].x;
        uint32_t px = uitest_pixel_at(&win, cell[i].x + 3, cell[i].y + cell[i].h / 2) & 0xFFFFFF;
        wrong += (px == (UTHEME_ACCENT & 0xFFFFFF)) != (int)(wv.value >> i & 1);
    }
    utest_checkf(!out && !over, "64 cells inside it, none over the next (%d, %d)", out, over);
    utest_checkf(cell[63].x == 10 && cell[32].x + cell[32].w == W - 10 && cell[31].y > cell[32].y, "bit 63 at the top left, 31 under it");
    utest_checkf(!wrong, "the word's own bits, and no others, are the accent (%d wrong)", wrong);

    utest_check(uui_wordview_take(&wv) == UUI_WORDVIEW_NONE, "nothing is asked for at first");
    utest_check(click(0) == 0 && click(63) == 63 && click(40) == 40, "a click on a bit asks for it");
    utest_check(wv.value == 0x8000000000000011 && uui_wordview_take(&wv) == UUI_WORDVIEW_NONE, "...once, and turns nothing itself");
    uitest_press_at(&win, cell[5].x + 4, cell[5].y + 4);
    utest_check(uui_wordview_take(&wv) == UUI_WORDVIEW_NONE, "a press asks for nothing yet");
    uitest_motion_at(&win, cell[6].x + 4, cell[6].y + 4, 1);
    uitest_release_at(&win, cell[6].x + 4, cell[6].y + 4);
    utest_check(uui_wordview_take(&wv) == UUI_WORDVIEW_NONE, "...nor released on the next bit");
    for (int i = 0; i < 3; i++) {
        uitest_click_at(&win, row[i].x + row[i].w / 2, row[i].y + row[i].h / 2);
        int got = uui_wordview_take(&wv);
        utest_checkf(got == UUI_WORDVIEW_HEX + i && wv.base == 16, "a click on row %d asks for its base (%d)", i, got);
    }

    wv.type.bits = 16;
    uitest_frame(&win);
    utest_check(click(16) == UUI_WORDVIEW_NONE && click(63) == UUI_WORDVIEW_NONE && click(15) == 15, "16 bits: 16 and up are dead, 15 is not");

    // The keys: down over the rows, the top live bit, along, and back up.
    uui_focus_set(&focus, 0);
    wv.at = 0;
    static const int DOWN[] = { KEY_ARROW_DOWN, KEY_ARROW_DOWN, KEY_ARROW_DOWN };
    for (int i = 0; i < 3; i++) uitest_key(&win, DOWN[i], 0);
    uitest_key(&win, ' ', 0);
    int top = uui_wordview_take(&wv);
    uitest_key(&win, KEY_ARROW_LEFT, 0);
    uitest_key(&win, ' ', 0);
    int still = uui_wordview_take(&wv);
    uitest_key(&win, KEY_ARROW_RIGHT, 0);
    uitest_key(&win, ' ', 0);
    int next = uui_wordview_take(&wv);
    utest_checkf(top == 15 && still == 15 && next == 14, "Down to the top live bit, no further left, one to the right (%d, %d, %d)", top, still, next);
    uitest_key(&win, KEY_END, 0);
    uitest_key(&win, KEY_ARROW_RIGHT, 0);
    uitest_key(&win, ' ', 0);
    utest_check(uui_wordview_take(&wv) == 0, "End is bit 0, and the last");
    uitest_key(&win, KEY_ARROW_UP, 0);
    uitest_key(&win, ' ', 0);
    utest_check(uui_wordview_take(&wv) == UUI_WORDVIEW_OCT, "Up from the low line of a short word is the rows");
    wv.type.bits = 64;
    wv.at = 3 + 5;
    uitest_key(&win, KEY_ARROW_UP, 0);
    uitest_key(&win, ' ', 0);
    utest_check(uui_wordview_take(&wv) == 37, "...and of 64 bits the line above");
    wv.type.bits = 8;
    uitest_key(&win, ' ', 0);
    utest_check(uui_wordview_take(&wv) == UUI_WORDVIEW_NONE && wv.at == 0, "a word made smaller under the keyboard sends it to the rows, choosing none");
    utest_check(!uui_wordview_ops.key(&wv, '\n', 0) && !uui_wordview_ops.key(&wv, 'a', 0), "Enter and letters are the window's");

    // No word: nothing to turn, the bases still a choice.
    wv.type.bits = 64;
    wv.blank = 1;
    uitest_frame(&win);
    int lit = 0;
    for (int i = 0; i < 64; i++)
        lit += (uitest_pixel_at(&win, cell[i].x + 3, cell[i].y + cell[i].h / 2) & 0xFFFFFF) == (UTHEME_ACCENT & 0xFFFFFF);
    utest_checkf(!lit && click(0) == UUI_WORDVIEW_NONE, "blank, no bit is lit or takes a click (%d)", lit);
    uitest_click_at(&win, row[1].x + 40, row[1].y + 4);
    utest_check(uui_wordview_take(&wv) == UUI_WORDVIEW_DEC, "...a base does");
    wv.at = 2;
    uitest_key(&win, KEY_ARROW_DOWN, 0);
    uitest_key(&win, ' ', 0);
    utest_check(uui_wordview_take(&wv) == UUI_WORDVIEW_OCT, "...and Down stops at the last of them");
    uitest_window_free(&win);
    return uitest_end();
}

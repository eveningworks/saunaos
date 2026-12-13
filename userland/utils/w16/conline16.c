// conline16.c -- a line typed at DOS's console (docs/design/dos-design.md): what INT 21h 0Ah, a read
// of CON and COMMAND.COM's prompt read a line with.
//
// DOS'S TEMPLATE KEYS, EVERYWHERE: the line typed last is the template. F1 (and Right) copies its
// next character, F2 x copies it up to x, F3 the rest, F4 x skips it up to x, Del skips one, Ins
// types without moving through it, F5 makes the line typed so far the template ("@"), F6 types ^Z,
// F7 ^@, Esc starts again ("\"). The cursor stays at the line's end, as DOS's did.
//
// DOSKEY'S KEYS AT THE PROMPT, ALWAYS ON (NT's console shape; DOSKEY was a TSR one loaded): the
// cursor moves in the line (Left, Right, Home, End, Ctrl+Left/Right by word), Ins switches insert
// (the default, as NT's) and overtype (a taller cursor), Up/Down/PgUp/PgDn recall, Esc clears,
// Ctrl+Home/End delete to the start/end, F7 lists the history, Alt+F7 forgets it, F8 finds the last
// line that starts as this one does, F9 recalls by number. A line moving in place is redrawn whole
// from where it starts on the screen, which the teletype may have scrolled up meanwhile.
#include "dos16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BDA(o) (DOS16_BDA_SEG * 16u + (o))
// The history's length: NT's console keeps 50 lines a program, then forgets the oldest -- a policy,
// not a buffer: each line is allocated to its length.
#define HISTORY_KEEP 50

enum { K_F1 = 0x3B, K_F2, K_F3, K_F4, K_F5, K_F6, K_F7, K_F8, K_F9 };
enum {
    K_HOME = 0x47, K_UP = 0x48, K_PGUP = 0x49, K_LEFT = 0x4B, K_RIGHT = 0x4D, K_END = 0x4F, K_DOWN = 0x50,
    K_PGDN = 0x51, K_INS = 0x52, K_DEL = 0x53, K_ALT_F7 = 0x6E, K_C_LEFT = 0x73, K_C_RIGHT = 0x74,
    K_C_END = 0x75, K_C_HOME = 0x77,
};
enum { P_NONE, P_COPY_TO, P_SKIP_TO, P_NUMBER };   // what the next key is for: F2's, F4's, F9's

static void out(struct dos16 *d, uint8_t ch) { dos16_con_out(d, ch); }
static void outs(struct dos16 *d, const char *s) { while (*s) out(d, (uint8_t)*s++); }

// --- what a line takes on the screen ---------------------------------------------------

// The cells s[0..n) take written from column `col`: a control character as ^X, a TAB to the next
// multiple of 8 (con_out()'s), everything else one.
static unsigned span(const uint8_t *s, unsigned n, unsigned col) {
    unsigned at = col;
    for (unsigned i = 0; i < n; i++) {
        if (s[i] == 9) at += 8 - at % 8;
        else at += s[i] < 32 ? 2 : 1;
    }
    return at - col;
}

static void echo(struct dos16 *d, uint8_t ch) {
    if (ch < 32 && ch != 9) {
        out(d, '^');
        out(d, (uint8_t)(ch + 64));
    } else {
        out(d, ch);
    }
}

static unsigned linear(struct dos16 *d) {
    unsigned row, col;
    bios16_cursor_get(d, &row, &col);
    return row * DOS16_COLS + col;
}

static void place(struct dos16 *d, unsigned at) {
    unsigned rows = d->mem[DOS16_BDA_SEG * 16u + 0x84] + 1u;      // the BIOS's: 25, or 50 with the 8x8 font
    if (rows > DOS16_ROWS_MAX) rows = DOS16_ROWS;
    if (at >= DOS16_COLS * rows) at = DOS16_COLS * rows - 1;
    bios16_cursor_set(d, at / DOS16_COLS, at % DOS16_COLS);
}

// DOSKEY's: the whole line written again from its start, what the last drawing took past its end
// blanked, the cursor put at d->ln.cur. The teletype scrolls when the line runs off the bottom; the
// start moves up with it.
static void redraw(struct dos16 *d) {
    struct dos16_line *l = &d->ln;
    unsigned start = l->start, col = start % DOS16_COLS;
    unsigned cells = span(d->line, d->line_len, col);
    place(d, start);
    for (unsigned i = 0; i < d->line_len; i++) {
        if (d->line[i] == 9) {                         // its spaces, from where it is on the line
            unsigned w = span(d->line + i, 1, (col + span(d->line, i, col)) % 8);
            while (w--) out(d, ' ');
        } else {
            echo(d, d->line[i]);
        }
    }
    unsigned blank = l->shown > cells ? l->shown - cells : 0;
    for (unsigned i = 0; i < blank; i++) out(d, ' ');
    unsigned want = start + cells + blank, now = linear(d);
    if (now < want) {                                  // scrolled: the start went up as many rows
        unsigned up = (want - now + DOS16_COLS - 1) / DOS16_COLS * DOS16_COLS;
        start = start >= up ? start - up : col;
        l->start = start;
    }
    l->shown = cells;
    place(d, start + span(d->line, l->cur, col));
}

// --- the cursor's shape ---------------------------------------------------------------

static void cursor_shape(struct dos16 *d, int tall) {
    uint8_t end = d->ln.saved_end, top = d->ln.saved_start;
    if (tall) top = (uint8_t)(end > 7 ? end / 2 : 0);  // overtype: the lower half of the cell
    d->mem[BDA(0x60)] = end;
    d->mem[BDA(0x61)] = top;
}

// --- the history (the prompt's) -------------------------------------------------------

static void remember(struct dos16 *d) {
    if (d->line_len) dos16_hist_add(d, (const char *)d->line, d->line_len);
    else d->typed++;                                   // an empty line is typed too: a prompt's offer goes
}

void dos16_hist_add(struct dos16 *d, const char *line, size_t n) {
    d->typed++;
    char *s = malloc(n + 1);
    if (!s) return;
    memcpy(s, line, n);
    s[n] = 0;
    if (d->nhist && !strcmp(d->hist[d->nhist - 1], s)) { free(s); return; }   // not twice in a row
    if (d->nhist == HISTORY_KEEP) {
        free(d->hist[0]);
        memmove(d->hist, d->hist + 1, sizeof *d->hist * (size_t)(d->nhist - 1));
        d->nhist--;
    }
    char **g = realloc(d->hist, sizeof *g * (size_t)(d->nhist + 1));
    if (!g) { free(s); return; }
    d->hist = g;
    d->hist[d->nhist++] = s;
}

static void forget(struct dos16 *d) {
    for (int i = 0; i < d->nhist; i++) free(d->hist[i]);
    free(d->hist);
    d->hist = 0;
    d->nhist = 0;
}

// History line `i` into the line, the cursor at its end.
static void recall(struct dos16 *d, int i, unsigned max) {
    size_t n = strlen(d->hist[i]);
    if (n + 1 > max) n = max - 1;
    memcpy(d->line, d->hist[i], n);
    d->line_len = (unsigned)n;
    d->ln.cur = d->line_len;
    d->ln.hist_at = i;
    redraw(d);
}

// The prompt again on a new line, then the line: after F7's list or F9's question.
static void reprompt(struct dos16 *d) {
    if (d->ln.prompt) outs(d, d->ln.prompt);
    d->ln.start = linear(d);
    d->ln.shown = 0;
    redraw(d);
}

// --- editing --------------------------------------------------------------------------

static void beep(struct dos16 *d) { bios16_tty(d, 7); }

// A character typed (or copied from the template) where the cursor is: DOS's at the line's end, its
// template position along with it unless Ins is on; DOSKEY's inserted or over the one there.
static void put(struct dos16 *d, uint8_t ch, unsigned max, int from_template) {
    struct dos16_line *l = &d->ln;
    if (!l->doskey) {
        if (d->line_len + 1 >= max || d->line_len + 1 >= sizeof d->line) { beep(d); return; }
        d->line[d->line_len++] = ch;
        if (ch == 9) {                                 // its spaces, from where it falls on the line
            unsigned w = span(&ch, 1, (l->start + span(d->line, d->line_len - 1, l->start % DOS16_COLS)) % 8);
            while (w--) out(d, ' ');
        } else {
            echo(d, ch);
        }
        if (from_template || !l->insert) l->tpos++;
        l->cur = d->line_len;
        return;
    }
    int over = !l->insert || from_template;
    if (over && l->cur < d->line_len) {
        d->line[l->cur++] = ch;
    } else {
        if (d->line_len + 1 >= max || d->line_len + 1 >= sizeof d->line) { beep(d); return; }
        memmove(d->line + l->cur + 1, d->line + l->cur, d->line_len - l->cur);
        d->line[l->cur++] = ch;
        d->line_len++;
    }
    redraw(d);
}

// DOS's Backspace: the last character taken back off the screen, the template position with it.
static void back(struct dos16 *d) {
    struct dos16_line *l = &d->ln;
    if (!d->line_len) return;
    unsigned col = l->start % DOS16_COLS;
    unsigned w = span(d->line, d->line_len, col) - span(d->line, d->line_len - 1, col);
    d->line_len--;
    l->cur = d->line_len;
    if (l->tpos) l->tpos--;
    for (unsigned i = 0; i < w; i++) {
        unsigned at = linear(d);
        if (!at) break;
        place(d, at - 1);
        out(d, ' ');
        place(d, at - 1);
    }
}

static void erase(struct dos16 *d, unsigned from, unsigned to) {
    memmove(d->line + from, d->line + to, d->line_len - to);
    d->line_len -= to - from;
}

// The template from its position: n characters, or up to (not including) `until`.
static void copy_template(struct dos16 *d, unsigned max, int n, int until) {
    struct dos16_line *l = &d->ln;
    unsigned at = l->doskey ? l->cur : l->tpos;
    if (until >= 0) {                                  // F2: up to the next `until` past the first
        unsigned e = at + 1;
        while (e < l->tlen && l->tmpl[e] != until) e++;
        if (e >= l->tlen) return;                      // not there: nothing copied, as DOS did
        n = (int)(e - at);
    }
    for (int i = 0; i < n && at < l->tlen; i++, at++) put(d, l->tmpl[at], max, 1);
}

static int word_char(uint8_t c) { return c != ' ' && c != '\t'; }

// F7: the history, numbered, then the prompt again.
static void list_history(struct dos16 *d) {
    outs(d, "\r\n");
    for (int i = 0; i < d->nhist; i++) {
        char num[16];
        snprintf(num, sizeof num, "%d: ", i + 1);
        outs(d, num);
        for (const char *p = d->hist[i]; *p; p++) echo(d, (uint8_t)*p);
        outs(d, "\r\n");
    }
    reprompt(d);
}

// F8: the latest history line before the one shown that starts with what is left of the cursor.
static void search(struct dos16 *d, unsigned max) {
    struct dos16_line *l = &d->ln;
    unsigned keep = l->cur;
    for (int i = l->hist_at - 1, tries = 0; tries < d->nhist; i--, tries++) {
        if (i < 0) i = d->nhist - 1;
        if (strlen(d->hist[i]) >= keep && !memcmp(d->hist[i], d->line, keep)) {
            recall(d, i, max);
            l->cur = keep;
            redraw(d);
            return;
        }
    }
}

// The next key F2, F4 or F9 was waiting for.
static void pending_key(struct dos16 *d, int ch, unsigned max) {
    struct dos16_line *l = &d->ln;
    int p = l->pending;
    if (p == P_NUMBER) {
        if (ch >= '0' && ch <= '9' && l->numlen < sizeof l->num - 1) {
            l->num[l->numlen++] = (char)ch;
            out(d, (uint8_t)ch);
            return;
        }
        if (ch == 8 && l->numlen) {
            l->numlen--;
            outs(d, "\b \b");
            return;
        }
        if (ch != '\r' && ch != 27) return;
        l->pending = P_NONE;
        l->num[l->numlen] = 0;
        int n = ch == '\r' ? atoi(l->num) : 0;
        outs(d, "\r\n");
        reprompt(d);
        if (n >= 1 && n <= d->nhist) recall(d, n - 1, max);
        return;
    }
    l->pending = P_NONE;
    if (ch <= 0) return;                               // an extended key: no character to look for
    if (p == P_COPY_TO) { copy_template(d, max, 0, ch); return; }
    unsigned at = l->doskey ? l->cur : l->tpos;        // F4: skip to the character
    unsigned e = at + 1;
    while (e < (l->doskey ? d->line_len : l->tlen) && (l->doskey ? d->line[e] : l->tmpl[e]) != ch) e++;
    if (l->doskey) {                                   // DOSKEY's F4 deletes from the cursor up to it
        if (e < d->line_len) { erase(d, at, e); redraw(d); }
    } else if (e < l->tlen) {
        l->tpos = e;
    }
}

static void extended(struct dos16 *d, int scan, unsigned max) {
    struct dos16_line *l = &d->ln;
    if (l->pending) { pending_key(d, -scan, max); return; }
    if (!l->doskey) {
        switch (scan) {
        case K_F1: case K_RIGHT: copy_template(d, max, 1, -1); break;
        case K_F2: l->pending = P_COPY_TO; break;
        case K_F3: copy_template(d, max, (int)(l->tlen > l->tpos ? l->tlen - l->tpos : 0), -1); break;
        case K_F4: l->pending = P_SKIP_TO; break;
        case K_F5:                                     // the line so far becomes the template
            memcpy(l->tmpl, d->line, d->line_len);
            l->tlen = d->line_len;
            outs(d, "@\r\n");
            d->line_len = l->tpos = l->cur = 0;
            l->start = linear(d);
            break;
        case K_F6: put(d, 0x1A, max, 0); break;
        case K_F7: put(d, 0x00, max, 0); break;
        case K_LEFT: back(d); break;
        case K_DEL: if (l->tpos < l->tlen) l->tpos++; break;
        case K_INS: l->insert = !l->insert; break;
        default: break;
        }
        return;
    }
    switch (scan) { // dispatch-ok: bounded by DOSKEY's keys, a fixed set
    case K_F1:
        copy_template(d, max, 1, -1);
        break;
    case K_RIGHT:
        if (l->cur < d->line_len) { l->cur++; redraw(d); }
        else copy_template(d, max, 1, -1);
        break;
    case K_F2: l->pending = P_COPY_TO; break;
    case K_F3: copy_template(d, max, (int)(l->tlen > l->cur ? l->tlen - l->cur : 0), -1); break;
    case K_F4: l->pending = P_SKIP_TO; break;
    case K_F6: put(d, 0x1A, max, 0); break;
    case K_F7: list_history(d); break;
    case K_ALT_F7: forget(d); l->hist_at = 0; break;
    case K_F8: if (d->nhist) search(d, max); break;
    case K_F9:
        if (!d->nhist) break;
        outs(d, "\r\nLine number: ");
        l->pending = P_NUMBER;
        l->numlen = 0;
        break;
    case K_LEFT: if (l->cur) { l->cur--; redraw(d); } break;
    case K_HOME: l->cur = 0; redraw(d); break;
    case K_END: l->cur = d->line_len; redraw(d); break;
    case K_C_LEFT:
        while (l->cur && !word_char(d->line[l->cur - 1])) l->cur--;
        while (l->cur && word_char(d->line[l->cur - 1])) l->cur--;
        redraw(d);
        break;
    case K_C_RIGHT:
        while (l->cur < d->line_len && word_char(d->line[l->cur])) l->cur++;
        while (l->cur < d->line_len && !word_char(d->line[l->cur])) l->cur++;
        redraw(d);
        break;
    case K_C_HOME: erase(d, 0, l->cur); l->cur = 0; redraw(d); break;
    case K_C_END: d->line_len = l->cur; redraw(d); break;
    case K_DEL: if (l->cur < d->line_len) { erase(d, l->cur, l->cur + 1); redraw(d); } break;
    case K_INS: l->insert = !l->insert; cursor_shape(d, !l->insert); break;
    case K_UP: if (l->hist_at > 0) recall(d, l->hist_at - 1, max); break;
    case K_DOWN:
        if (l->hist_at + 1 < d->nhist) recall(d, l->hist_at + 1, max);
        else if (l->hist_at < d->nhist) {              // past the newest: an empty line
            l->hist_at = d->nhist;
            d->line_len = l->cur = 0;
            redraw(d);
        }
        break;
    case K_PGUP: if (d->nhist) recall(d, 0, max); break;
    case K_PGDN: if (d->nhist) recall(d, d->nhist - 1, max); break;
    default: break;
    }
}

// --- the line ------------------------------------------------------------------------------

void conline16_begin(struct dos16 *d, int doskey, const uint8_t *tmpl, unsigned tlen, const char *prompt) {
    struct dos16_line *l = &d->ln;
    d->line_active = 1;
    d->line_len = 0;
    if (tmpl) {                                        // the caller's own (0Ah's buffer)
        if (tlen > sizeof l->tmpl) tlen = sizeof l->tmpl;
        memmove(l->tmpl, tmpl, tlen);
        l->tlen = tlen;
    }
    l->tpos = l->cur = l->shown = 0;
    l->pending = P_NONE;
    l->doskey = doskey;
    l->insert = doskey;
    l->hist_at = d->nhist;
    l->start = linear(d);
    l->saved_end = d->mem[BDA(0x60)];
    l->saved_start = d->mem[BDA(0x61)];
    free(l->prompt);
    l->prompt = prompt ? strdup(prompt) : 0;
}

void conline16_end(struct dos16 *d) {
    struct dos16_line *l = &d->ln;
    if (!d->line_active) return;
    d->line_active = 0;
    d->mem[BDA(0x60)] = l->saved_end;
    d->mem[BDA(0x61)] = l->saved_start;
    free(l->prompt);
    l->prompt = 0;
}

int conline16_key(struct dos16 *d, int ch, unsigned max) {
    struct dos16_line *l = &d->ln;
    if (ch == 0) {                                     // an extended key: its scan code is waiting
        int scan = d->con_scan;
        d->con_scan = -1;
        if (scan >= 0) extended(d, scan, max);
        return 0;
    }
    if (l->pending) { pending_key(d, ch, max); return 0; }
    if (ch == '\r') {
        if (l->doskey) { l->cur = d->line_len; redraw(d); }
        out(d, '\r');
        memcpy(l->tmpl, d->line, d->line_len);         // the template for the next line
        l->tlen = d->line_len;
        if (l->doskey) remember(d);
        conline16_end(d);
        return 1;
    }
    if (ch == 8) {
        if (!l->doskey) back(d);
        else if (l->cur) { erase(d, l->cur - 1, l->cur); l->cur--; redraw(d); }
        return 0;
    }
    if (ch == 27) {
        if (l->doskey) {                               // DOSKEY's Esc: the line cleared where it is
            d->line_len = l->cur = 0;
            l->hist_at = d->nhist;
            redraw(d);
        } else {                                       // DOS's: abandoned, a fresh line below
            outs(d, "\\\r\n");
            d->line_len = l->tpos = l->cur = 0;
            l->start = linear(d);
        }
        return 0;
    }
    put(d, (uint8_t)ch, max, 0);
    return 0;
}

void conline16_free(struct dos16 *d) {
    forget(d);
    free(d->ln.prompt);
    d->ln.prompt = 0;
}

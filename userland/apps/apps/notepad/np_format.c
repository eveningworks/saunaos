// The Markdown buttons' edits. See np_format.h.
#include "np_format.h"

#include <string.h>

#include "ui/utext.h"
#include "ui/uui_undo.h"

static int line_start(const struct utext *t, int i) {
    while (i > 0 && t->buf[i - 1] != '\n') i--;
    return i;
}

static int line_end(const struct utext *t, int i) {
    while (i < t->count && t->buf[i] != '\n') i++;
    return i;
}

static int blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// [s, e) becomes `with`, and nothing is left selected.
static void put(struct utext *t, int s, int e, const char *with) {
    t->ed.sel_anchor = s;
    t->ed.cursor = e;
    t->ed.sel_active = e > s;
    if (with[0]) utext_insert_text(t, with, (int)strlen(with));
    else utext_sel_delete(t);
    utext_sel_clear(t);
}

static void select_range(struct utext *t, int s, int e) {
    t->ed.sel_anchor = s;
    t->ed.cursor = e;
    t->ed.sel_active = e > s;
}

static int has(const struct utext *t, int at, const char *mark, int n) {
    return at >= 0 && at + n <= t->count && !memcmp(t->buf + at, mark, (size_t)n);
}

// `*` beside the text is italic's only when it is not half of bold's `**`:
// a run of three is both.
static int marked(const struct utext *t, int s, int e, const char *mark, int n) {
    if (!has(t, s - n, mark, n) || !has(t, e, mark, n)) return 0;
    if (n != 1 || mark[0] != '*') return 1;
    int run = 0;
    while (has(t, s - 1 - run, "*", 1)) run++;
    return run % 2 == 1;
}

// The selection holds its own marks at both ends -- `*` once or three times,
// since two of them are bold's.
static int holds(const struct utext *t, int s, int e, const char *mark, int n) {
    if (e - s <= 2 * n || !has(t, s, mark, n) || !has(t, e - n, mark, n)) return 0;
    if (n != 1 || mark[0] != '*') return 1;
    int left = 0, right = 0;
    while (s + left < e && t->buf[s + left] == '*') left++;
    while (e - right > s && t->buf[e - 1 - right] == '*') right++;
    return left % 2 == 1 && right % 2 == 1;
}

static void wrap(struct utext *t, const char *mark) {
    int n = (int)strlen(mark), s, e, caret = t->ed.cursor;
    int sel = utext_sel_present(t);
    if (sel) {
        utext_sel_range(t, &s, &e);
        while (s < e && blank(t->buf[s])) s++;       // `** a**` is not bold
        while (e > s && blank(t->buf[e - 1])) e--;
        // The marks themselves selected with the text: taken off all the same.
        if (holds(t, s, e, mark, n)) { s += n; e -= n; }
    } else {
        s = e = caret;
        while (s > 0 && !blank(t->buf[s - 1]) && !strchr("*`~[]()", t->buf[s - 1])) s--;
        while (e < t->count && !blank(t->buf[e]) && !strchr("*`~[]()", t->buf[e])) e++;
    }
    if (marked(t, s, e, mark, n)) {
        put(t, e, e + n, "");
        put(t, s - n, s, "");
        s -= n;
        e -= n;
        caret -= n;
    } else {
        put(t, e, e, mark);
        put(t, s, s, mark);
        s += n;
        e += n;
        caret += n;
    }
    if (sel) select_range(t, s, e);
    else { utext_sel_clear(t); t->ed.cursor = caret; }
}

static void link(struct utext *t) {
    int s = t->ed.cursor, e = s;
    if (utext_sel_present(t)) utext_sel_range(t, &s, &e);
    if (e == s) { put(t, s, s, "text"); e = s + 4; }
    put(t, e, e, "](url)");
    put(t, s, s, "[");
    select_range(t, e + 3, e + 6);
}

// Nothing on the line at `ls`: a CRLF file's lines keep their '\r' here.
static int empty(const struct utext *t, int ls) {
    int e = line_end(t, ls);
    return e == ls || (e == ls + 1 && t->buf[ls] == '\r');
}

// How long the heading marks at `ls` are, their blank included; the level in *level.
static int heading_marks(const struct utext *t, int ls, int *level) {
    int n = 0;
    while (ls + n < t->count && n < 7 && t->buf[ls + n] == '#') n++;
    if (!n || n > 6 || ls + n >= t->count || t->buf[ls + n] != ' ') { *level = 0; return 0; }
    *level = n;
    return n + 1;
}

int np_heading(const struct utext *t) {
    int level;
    heading_marks(t, line_start(t, t->ed.cursor), &level);
    return level;
}

// Each line of the selection (the caret's with none), from the last up, so
// an edit moves nothing still to be done.
static void lines(struct utext *t, int what) {
    int s = t->ed.cursor, e = s, sel = utext_sel_present(t);
    if (sel) utext_sel_range(t, &s, &e);
    if (sel && e > s && t->buf[e - 1] == '\n') e--;   // a line selected to its end is that line only
    int first = line_start(t, s), last = line_start(t, e), count = t->count, on = 1;
    int tail = count - e, caret_tail = count - t->ed.cursor;
    // A list goes off only when every line is an item already.
    for (int i = first; what == NP_FMT_LIST && i <= e; i = line_end(t, i) + 1) {
        if (!has(t, i, "- ", 2) && (!empty(t, i) || first == last)) on = 0;
        if (line_end(t, i) >= t->count) break;
    }
    for (int ls = last;; ls = line_start(t, ls - 1)) {
        int level, marks = heading_marks(t, ls, &level);
        if (first < last && empty(t, ls)) {
            // An empty line among several stays one.
        } else if (what == NP_FMT_LIST) {
            if (on) put(t, ls, ls + 2, "");
            else if (!has(t, ls, "- ", 2)) put(t, ls, ls, "- ");
        } else {
            static const char *const MARKS[] = { "", "# ", "## ", "### " };
            // The level it has already: back to ordinary text.
            put(t, ls, ls + marks, level == what ? "" : MARKS[what]);
        }
        if (ls <= first) break;
    }
    if (sel) select_range(t, first, t->count - tail);
    else {
        int at = t->count - caret_tail;
        t->ed.cursor = at < first ? first : at;
        utext_sel_clear(t);
    }
}

int np_format_room(const struct utext *t) {
    int s = 0, e = 0, n = 32;
    if (utext_sel_present(t)) utext_sel_range(t, &s, &e);
    for (int i = s; i < e; i++) if (t->buf[i] == '\n') n += 4;
    return n;
}

void np_format(struct utext *t, int what) {
    if (t->ed.undo) { uui_undo_break(t->ed.undo); uui_undo_begin(t->ed.undo); }
    switch (what) {
    case NP_FMT_BOLD:   wrap(t, "**"); break;
    case NP_FMT_ITALIC: wrap(t, "*"); break;
    case NP_FMT_STRIKE: wrap(t, "~~"); break;
    case NP_FMT_CODE:   wrap(t, "`"); break;
    case NP_FMT_LINK:   link(t); break;
    default:            lines(t, what); break;
    }
    if (t->ed.undo) { uui_undo_end(t->ed.undo); uui_undo_break(t->ed.undo); }
}

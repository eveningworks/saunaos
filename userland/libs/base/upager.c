// The pager, extracted from /bin/less when /bin/doc wanted the same
// one. See upager.h for the seam; this file is the machinery.
//
// THREE THINGS HERE ARE NOT OBVIOUS, and two of them were paid for by
// less.c before this file existed.
//
// WHERE THE KEYS COME FROM IS THE WHOLE DESIGN. Reading them from fd 0
// is wrong in a pipeline (that fd is the text) and reading the physical
// console is wrong in a window (the compositor holds the keyboard and
// this window's input goes to its own pty, so the pager polled an empty
// console forever and looked like a hang). The rule that is right
// everywhere: THE KEY SOURCE IS THE FIRST OF fd 0 AND fd 1 THAT IS A
// TERMINAL. With a file, fd 0 is the terminal; in `cmd | pager`, fd 1
// is. Unix reaches the same place through /dev/tty, which exists
// because the fd-1 fallback is unreliable THERE -- a process can be
// backgrounded away from its terminal. Neither case applies to a pager
// here: if fd 1 is not a terminal the output is going to a file.
//
// **WIDTH IS MEASURED IN DISPLAY COLUMNS, NOT BYTES.** A line is
// clipped to the terminal rather than wrapped, because a wrapped line
// pushes the status row off the bottom and makes the page height
// silently wrong -- but an ANSI escape occupies zero columns and this
// used to count its bytes, so `ls --color=always | less` lost the tail
// of every coloured line. doc emits styled text by default, which is
// what made a byte count untenable rather than merely wrong.
//
// The terminal itself -- raw mode, the alternate screen, the size, the
// keys -- is base/uscreen.h's, shared with `top`.
#include "base/upager.h"
#include "base/uscreen.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <keyboard.h>  // KEY_* -- specials arrive as these codes
#include <unistd.h>

// An ANSI escape at `s` (`n` bytes left): its length, or 0 if there is
// no escape here. Only CSI is recognised, which is all anything on this
// system emits -- an OSC would need its own terminator scan and nothing
// writes one into paged text.
static int esc_len(const char *s, int n) {
    if (n < 2 || s[0] != '\x1b' || s[1] != '[') return 0;
    int i = 2;
    while (i < n && (unsigned char)s[i] >= 0x20 && (unsigned char)s[i] <= 0x3f) i++;
    if (i < n) i++;   // the final byte
    return i;
}

int upager_width(const char *s, int n) {
    int w = 0;
    for (int i = 0; i < n; ) {
        int e = esc_len(s + i, n - i);
        if (e) { i += e; continue; }
        w++;
        i++;
    }
    return w;
}

int upager_clip(const char *s, int n, int cols) {
    int w = 0;
    int i = 0;
    while (i < n) {
        int e = esc_len(s + i, n - i);
        if (e) { i += e; continue; }   // zero width: never the cut point
        if (w == cols) break;
        w++;
        i++;
    }
    return i;
}

const char *upager_keys(void) {
    return "  space, f, PageDown   forward one page\n"
           "  b, PageUp            back one page\n"
           "  down, Enter          forward one line\n"
           "  up                   back one line\n"
           "  g, Home              first page\n"
           "  G, End               last page\n"
           "  q                    quit\n";
}

// Everything one run needs, so the draw helper takes one argument
// instead of eight and nothing here is a file-scope global -- a pager
// that kept its state in .bss would keep it in every process that links
// libbase.so, whether or not it ever pages anything.
struct pager {
    const char *text;
    int         len;
    const int  *line;      // byte offset of each line
    int         lines;
    const char *label;
    int         truncated;
    struct uscreen *scr;
};

// Draws one screenful starting at line `top`, plus a status line.
static void draw(const struct pager *p, int top) {
    struct uscreen *s = p->scr;
    uscreen_begin(s);
    int page = s->rows - 1;          // one row reserved for the status line

    for (int i = 0; i < page; i++) {
        int ln = top + i;
        if (ln < p->lines) {
            int start = p->line[ln];
            int end = (ln + 1 < p->lines) ? p->line[ln + 1] : p->len;
            if (end > start && p->text[end - 1] == '\n') end--;   // drop the newline
            uscreen_add(s, p->text + start, upager_clip(p->text + start, end - start, s->cols));
        }
        // **ERASE TO END OF LINE BEFORE THE NEWLINE** (uscreen_eol()): a
        // line SHORTER than the one it replaces would otherwise leave that
        // line's tail on screen, and two draws of one page would differ.
        uscreen_eol(s, 0);
    }

    int last = top + page;
    if (last > p->lines) last = p->lines;
    int pct = p->lines ? (last * 100) / p->lines : 100;

    // THE KEYS ARE ON SCREEN, spelled rather than abbreviated. A pager
    // is the one program where "how do I get out of this" is a real
    // question a person has, and `less` on a real system is famous for
    // not answering it.
    //
    // **NO TRAILING NEWLINE.** The status line is the LAST row, so a
    // newline after it scrolls the terminal by one -- which shifted
    // every repaint up a row and let the top of the text creep off the
    // screen. It read as "it will not go all the way down".
    char status[200];
    snprintf(status, sizeof status,
             "%s: %d-%d/%d (%d%%)%s  "
             "space/b page  up/down line  g/G ends  q quit",
             p->label, p->lines ? top + 1 : 0, last, p->lines, pct,
             p->truncated ? "  TRUNCATED" : "");

    // A SOLID BAND, not a run of text: reverse video PADDED WITH SPACES
    // to the full width, so the inversion covers the whole row -- a bar
    // that stops where its text does reads as a label rather than as
    // chrome. `edit`'s status bar is the same construction. Reverse video
    // rather than a hardcoded grey keeps it legible under any theme.
    // One column short of the edge: the last row's last cell scrolls the
    // console (uscreen_eol()).
    int band = s->cols - 1, slen = (int)strlen(status);
    if (slen > band) slen = band;
    uscreen_puts(s, "\x1b[7m");
    uscreen_add(s, status, slen);
    for (int k = slen; k < band; k++) uscreen_add(s, " ", 1);
    uscreen_puts(s, "\x1b[0m");
    uscreen_flush(s);
}

// Write it all through, for a caller with nowhere to page to. This is
// `cat`, which is exactly what was asked for by sending the output
// somewhere that is not a screen.
static int dump(const char *text, int len) {
    int off = 0;
    while (off < len) {
        int64_t n = write(1, text + off, (size_t)(len - off));
        if (n <= 0) return -1;
        off += (int)n;
    }
    return 0;
}

// Byte offset of each line, into `line` (capacity `cap`). Returns how
// many there are. A trailing newline produces a final empty line index;
// harmless, and dropping it would make the last real line unreachable
// at the bottom of the file.
static int index_lines(const char *text, int len, int *line, int cap) {
    int lines = 0;
    line[lines++] = 0;
    for (int i = 0; i < len && lines < cap; i++)
        if (text[i] == '\n' && i + 1 <= len) line[lines++] = i + 1;
    return lines;
}

// How many lines `len` bytes can hold, for the index's capacity.
static int count_lines(const char *text, int len) {
    int nl = 1;
    for (int i = 0; i < len; i++) if (text[i] == '\n' && i + 1 <= len) nl++;
    return nl;
}

int upager_run(const char *text, int len, const char *label, int truncated) {
    return upager_run_src(text, len, label, truncated, 0);
}

int upager_run_src(const char *text, int len, const char *label, int truncated,
                   const struct upager_source *src) {
    if (len <= 0) return 0;
    if (!label) label = "pager";

    struct uscreen scr;
    if (uscreen_open(&scr) < 0) return dump(text, len);
    int rows = scr.rows, cols = scr.cols;

    // **RENDERED AT THE PAGER'S OWN WIDTH FIRST**, so a caller need not
    // measure the terminal itself and then hope the two agree.
    if (src && src->render) {
        const char *fresh = 0;
        int n = src->render(src->ctx, cols, &fresh);
        if (n > 0 && fresh) { text = fresh; len = n; }
    }

    int nl = count_lines(text, len);
    // Sized from the input and freed before this returns.
    int *line = malloc((size_t)nl * sizeof(int));
    if (!line) {
        uscreen_close(&scr);
        return dump(text, len);   // no memory to page with: still deliver it
    }

    int lines = index_lines(text, len, line, nl);
    struct pager p = {
        .text = text, .len = len, .line = line, .lines = lines,
        .label = label, .truncated = truncated, .scr = &scr,
    };

    int page = rows - 1;
    int top = 0;
    int last_top = -1;
    for (;;) {
        if (uscreen_resized(&scr)) {
            int nc = scr.cols;
            // **THE TEXT IS RE-WRAPPED HERE, or not at all.** The pager
            // re-pages on its own -- new rows, new page, redraw -- but
            // the wrapping belongs to whoever RENDERED the text, at the
            // width the terminal was when they asked. Without this a
            // widened window showed the old narrow paragraphs with the
            // rest of the window empty. A caller with nothing to
            // re-render (less) supplies no source and this is skipped.
            if (src && src->render && nc != cols) {
                const char *fresh = 0;
                int n = src->render(src->ctx, nc, &fresh);
                if (n > 0 && fresh) {
                    // The index is sized to the NEW text: a narrower
                    // width wraps into more lines than the old one had,
                    // and re-indexing into the old array would stop at
                    // its capacity and hide the tail of the page.
                    int nnl = count_lines(fresh, n);
                    int *bigger = (nnl > nl)
                        ? realloc(line, (size_t)nnl * sizeof(int)) : line;
                    if (bigger) {
                        line = bigger;
                        p.line = bigger;
                        if (nnl > nl) nl = nnl;
                        p.text = fresh;
                        p.len = n;
                        lines = p.lines = index_lines(fresh, n, line, nl);
                        // WHERE THE READER WAS is a line number in text
                        // that no longer exists. Clamping is all that
                        // can be honestly done -- keeping a byte offset
                        // would need the renderer to map old to new.
                        if (top > lines) top = lines;
                    }
                }
            }
            rows = scr.rows;
            cols = scr.cols;
            page = rows - 1;
            if (page < 1) page = 1;
            // The bottom moved, so where the reader is may no longer be
            // a legal position -- and `last_top` is reset either way,
            // because the page has to be repainted even when `top` did
            // not move. That cache is why a keypress after a resize was
            // not enough to recover on its own.
            int max_top = lines - page;
            if (max_top < 0) max_top = 0;
            if (top > max_top) top = max_top;
            last_top = -1;
        }
        if (top != last_top) { draw(&p, top); last_top = top; }

        int k = uscreen_key(&scr, -1);
        if (k == USCREEN_RESIZE) continue;
        if (k < 0) break;   // the terminal went away -- do not spin on it

        int max_top = lines - page;
        if (max_top < 0) max_top = 0;

        if (k == 'q' || k == 'Q') break;
        else if (k == ' ' || k == KEY_PAGE_DOWN || k == 'f') top += page;
        else if (k == 'b' || k == KEY_PAGE_UP) top -= page;
        else if (k == KEY_ARROW_DOWN || k == '\n' || k == '\r') top += 1;
        else if (k == KEY_ARROW_UP) top -= 1;
        else if (k == KEY_HOME || k == 'g') top = 0;
        else if (k == KEY_END || k == 'G') top = max_top;
        else continue;   // unknown key: do not repaint

        if (top > max_top) top = max_top;
        if (top < 0) top = 0;
    }

    // PUT BACK on every way out, including the terminal disappearing.
    uscreen_close(&scr);
    free(line);
    return 0;
}

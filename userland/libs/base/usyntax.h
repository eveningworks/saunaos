#ifndef ULIB_USYNTAX_H
#define ULIB_USYNTAX_H

// usyntax -- which words of a text are keywords, strings, comments,
// headings: a language's DEFINITION FILE (/usr/share/syntax/<name>.syntax)
// and the scanner that reads a line by it. KSyntaxHighlighting's shape -- a
// new language is a file, not code -- with far fewer kinds of rule. It names
// STYLES; the colours are the drawer's (ui/utext.c).
//
// THE FILE, a line each, `#` first for a comment:
//
//     name C                      what the status bar calls it
//     files .c .h                 the names it is for: endings, or a whole name
//     chars _                     what a word holds beside letters and digits
//     words keyword if else ...   whole words in a style; may repeat
//     number number               words that begin with a digit, in a style
//     line comment "//"           from the token to the line's end
//     span string "\"" "\"" escape open
//     token bullet "- " first     the token alone
//     word preproc "#" first      the token and the word after it
//     upto keyword "=" first      what stands before the token, not itself
//
// and after a rule's tokens any of:
//
//     first    only as the first thing on a line, blanks aside
//     escape   a backslash hides the character after it (span)
//     multi    runs on over line ends until it closes (span)
//     open     unclosed, it runs to the line's end; without this an
//              unclosed span is ordinary text (span)
//     tight    no blank just inside either end, so `2 * 3 * 4` is not italic (span)
//     edge     not in the middle of a word, so `a_b_c` is not either, nor is
//              shell's `a#b` a comment (span, line)
//     once     the opening token does not come again before the closing one:
//              JSON's `"name":` is a name, `"x", "name":` is not (span)
//     mark     the token itself is drawn as a mark, fainter (line)
//
// Rules are tried in the file's order and the first that fits wins. A
// token is written in quotes, with \" and \\ inside.

#ifdef __cplusplus
extern "C" {
#endif

enum usyn_style {
    USYN_TEXT = 0, USYN_KEYWORD, USYN_STRING, USYN_COMMENT, USYN_NUMBER, USYN_PREPROC,
    USYN_HEADING, USYN_BOLD, USYN_ITALIC, USYN_CODE, USYN_LINK, USYN_BULLET, USYN_QUOTE,
    USYN_MARK, USYN_STYLES
};

// A line longer than this is not coloured: drawing scans a line from its
// start, and minified data on one line would cost the whole file a frame
// (VS Code's editor.maxTokenizationLineLength is the same number).
#define USYN_LINE_MAX 20000

struct usyntax;

// A definition out of `text`. NULL, and why in `err`, for a line it cannot
// read: a file with one wrong line is refused whole, so it is noticed.
struct usyntax *usyntax_parse(const char *text, int len, char *err, int cap);
void usyntax_free(struct usyntax *s);

// The shipped definition for a file of this name, or NULL. Read once and
// kept, never freed.
const struct usyntax *usyntax_for(const char *path);
const char *usyntax_name(const struct usyntax *s);

// Scanning ONE LINE, [start, end) of `buf` with no newline in it:
//
//     struct usyn_scan sc;
//     usyntax_begin(&sc, start, end, state);     // state: the line before's, 0 at the top
//     while (sc.pos < sc.end) { int from = sc.pos; int style = usyntax_next(s, buf, &sc); ... }
//     state = sc.state;
//
// Each call moves `pos` past one piece, all of one style.
struct usyn_scan {
    int pos, end;
    int state;            // the open `multi` span, or 0
    int first;            // nothing but blanks so far
    int rest_to, rest;    // OWNED: a piece already decided, and its style
    int start;
};
void usyntax_begin(struct usyn_scan *sc, int start, int end, int state);
int usyntax_next(const struct usyntax *s, const char *buf, struct usyn_scan *sc);
// The state after the line, for a caller that wants only that.
int usyntax_line_state(const struct usyntax *s, const char *buf, int start, int end, int state);

#ifdef __cplusplus
}
#endif

#endif

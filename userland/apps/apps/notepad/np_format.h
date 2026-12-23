#ifndef NP_FORMAT_H
#define NP_FORMAT_H

// Notepad's Markdown buttons: each TYPES the marks into the text -- the file
// stays plain text -- as one step of its history, and pressed again takes
// them off. What it acts on is the selection, else the word at the caret,
// else a pair of marks with the caret between them.

struct utext;

enum np_format {
    NP_FMT_TEXT = 0, NP_FMT_H1, NP_FMT_H2, NP_FMT_H3,          // the caret's line, or the selection's
    NP_FMT_LIST,                                             // each line of the selection
    NP_FMT_BOLD, NP_FMT_ITALIC, NP_FMT_STRIKE, NP_FMT_CODE,  // round the text
    NP_FMT_LINK,                                             // [text](url), the url left selected
    NP_FMT_COUNT
};

void np_format(struct utext *t, int what);
// The most room np_format() may need beyond what the text holds now.
int np_format_room(const struct utext *t);
// The heading level of the caret's line, 0 .. 6; 0 is ordinary text.
int np_heading(const struct utext *t);

#endif

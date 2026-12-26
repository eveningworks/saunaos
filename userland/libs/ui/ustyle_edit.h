#ifndef USTYLE_EDIT_H
#define USTYLE_EDIT_H

// ustyle_edit -- a theme's DRAWING as something to change: the text of its
// `[parts]`, `[metrics]` and `[glyphs]` with a line put in or taken out, and
// a part's line taken apart into LAYERS and put together again. The Theme
// Editor's Parts page is built on it; ui/ustyle.h reads and paints.
//
// THE TEXT IS THE TRUTH, as it is in the file: an edit writes a line, and
// ustyle_work() reads the text. ustyle.c's parser is the one that decides
// what a line means -- this one only has to take every line that one takes
// and give it back unchanged, which tools/hostchecks/uitest/ustyle_edit_uitest.c
// asks of every shipped theme and of each kind of layer.

#include <stddef.h>
#include <stdint.h>
#include "ui/ustyle.h"
#include "ui/utheme.h"

#ifdef __cplusplus
extern "C" {
#endif

// --- the text ------------------------------------------------------------

struct ustyle_doc { char *text; };            // never NULL once set; "" is a theme with no style

int   ustyle_doc_set(struct ustyle_doc *d, const char *text);   // a copy; 0: no memory
void  ustyle_doc_free(struct ustyle_doc *d);
// The line's value, malloc'd, or NULL when the theme has none.
char *ustyle_doc_get(const struct ustyle_doc *d, const char *section, const char *key);
// Writes the line, or takes it out (`value` NULL). 1 when the text changed.
int   ustyle_doc_put(struct ustyle_doc *d, const char *section, const char *key, const char *value);
// The names in a section, each told once (`name@125` is not one).
void  ustyle_doc_names(const struct ustyle_doc *d, const char *section,
                       void (*each)(void *ctx, const char *name), void *ctx);

// Does the line `from` come back to `key` through its `as` layers? One that
// does draws neither: the engine refuses both.
int   ustyle_doc_leads(const struct ustyle_doc *d, const char *from, const char *key);

// "button.default.pressed".
void  ustyle_line_key(enum ustyle_part p, unsigned state, char *out, size_t cap);

// --- a line's layers -------------------------------------------------------

#define ULAYER_COLOURS 5
#define ULAYER_MAX     32      // over the engine's own limit of layers painted, plus the label's
#define ULAYER_CAPSULE (-1)    // `corner`: as round as the part is high

// What a layer has besides its colours.
#define ULAYER_HAS_INSET  0x01
#define ULAYER_HAS_CORNER 0x02
#define ULAYER_HAS_GLYPH  0x04 // `name` and an offset, at[0] right and at[1] down
#define ULAYER_HAS_IMAGE  0x08 // `name` and the border kept: at[] left, top, right, bottom
#define ULAYER_HAS_PART   0x10 // `name`: another line's key
#define ULAYER_HAS_NUDGE  0x20 // `nudge` in pixels

struct ulayer_kind {
    const char *word;                      // the file's
    const char *label;                     // a person's
    uint8_t has;
    uint8_t colours, optional;             // how many; how many of those may be left out
    const char *colour[ULAYER_COLOURS];    // what each is for
};
extern const struct ulayer_kind ulayer_kinds[];
extern const int ulayer_kind_count;
int ulayer_kind_find(const char *word);    // -1: none

struct ulayer {
    int kind;
    int inset, corner, nudge;
    int16_t at[4];
    char name[64];
    char colour[ULAYER_COLOURS][32];       // RRGGBB, `face`, a role's key; "" left out
};

// How many layers a line has, or -1 when it is not one.
int  ulayer_parse(const char *line, struct ulayer *out, int cap);
// The line again; 0 when it does not fit.
int  ulayer_format(const struct ulayer *l, int n, char *out, size_t cap);
// A new layer of `kind`, drawable as it is -- but for the name of a glyph, a
// picture or a part, which only the theme can give.
void ulayer_init(struct ulayer *l, int kind);
// The same layer as another kind: what both have is kept.
void ulayer_change(struct ulayer *l, int kind);
// "Bevel, 1 px in".
void ulayer_describe(const struct ulayer *l, char *out, size_t cap);
// The colour a word means in a theme, `face` being the control's own.
uint32_t ulayer_colour(const struct utheme *t, const char *word, uint32_t face);

// --- what a person is shown ------------------------------------------------

struct ustyle_part_info {
    enum ustyle_part part;
    const char *group, *label;
    uint8_t states;                        // bit n: the control asks for state n
};
extern const struct ustyle_part_info ustyle_parts[USTYLE_PART_COUNT];   // in the order to list them
const char *ustyle_state_label(enum ustyle_part p, unsigned state);

struct ustyle_metric_info {
    const char *label;
    enum ustyle_part part;                 // the one that shows it
    int start;                             // what a theme given one begins at: near what is drawn without
};
extern const struct ustyle_metric_info ustyle_metrics[USTYLE_METRIC_COUNT];   // by enum ustyle_metric

#ifdef __cplusplus
}
#endif

#endif

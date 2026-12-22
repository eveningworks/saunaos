#ifndef CALC_PROG_H
#define CALC_PROG_H

// PROGRAMMER MODE'S SUM: whole numbers in a machine word, as C counts them --
// nothing about windows, so it runs on the host
// (tools/hostchecks/uitest/calc_prog_uitest.c).
//
// A sum is TOKENS, not the text calc_engine.h has: a number is its value,
// so another base or word size is another way to READ the same sum, and
// going there and back loses nothing. As there, a key only makes a sum
// somebody could finish.
//
// C's precedence and its wrapping. What C leaves undefined has an answer
// here: a shift by the word's bits or more leaves none of it (>> of a
// negative number: -1), one by less than 0 is "Not defined", and the least
// number divided by -1 is itself.
#include "base/uexpr.h"
#include "base/uword.h"

// calc_prog_input()'s keys: '0'-'9' and 'A'-'F' where the base has them,
// + - * / ( ) = as themselves, and
enum calc_prog_key {
    PROG_MOD = '%', PROG_AND = '&', PROG_OR = '|', PROG_XOR = '^', PROG_NOT = '~',
    PROG_LSH = '<', PROG_RSH = '>',   // >> keeps the sign of a signed word
    PROG_ROL = 0x80, PROG_ROR,
    PROG_SWAP,                        // the word's bytes the other way round
    PROG_SIGN, PROG_ANS, PROG_BACK, PROG_CLEAR,
    PROG_NEG,                         // a token only: the '-' that is a sign
    PROG_NUM,                         // ...and a number
};

struct prog_token {
    int kind;       // a key above, PROG_SWAP with its bracket
    int whole;      // PROG_NUM: an answer, which a digit typed does not go on
    uint64_t v;
};

// How a sum is read: kept with it in the history.
struct prog_mode {
    int base;       // 16, 10 or 8
    struct uword_type type;
};

struct calc_prog {
    struct prog_token *tok;
    int len, cap;
    struct prog_mode mode;       // calc_prog_set_mode()
    uint64_t last;               // the newest answer, for PROG_ANS...
    int have_last;               // ...once there is one
    int done;                    // `=` was pressed: `result` and `value` answer the sum
    enum uexpr_result result;    // OK, DIVZERO or DOMAIN
    uint64_t value;
};

void calc_prog_init(struct calc_prog *p);
void calc_prog_free(struct calc_prog *p);

// One key. NOT, Swap and the sign take what was last typed, or what is typed
// next when nothing was. 1 when it was the `=` that gave an answer to a sum
// worth remembering.
int calc_prog_input(struct calc_prog *p, int key);

// Another base or word. A sum already worked out is worked out again.
void calc_prog_set_mode(struct calc_prog *p, struct prog_mode m);

// THE WORD ON SHOW, what the bits are of: the answer, the number being typed,
// 0 where one could start. 0 returned when there is none: an error, or a
// bracket just closed.
int calc_prog_word(const struct calc_prog *p, uint64_t *out);
// Turns one of its bits over.
void calc_prog_flip(struct calc_prog *p, int bit);

// `v` as if just worked out: a number brought from another mode.
int calc_prog_set_answer(struct calc_prog *p, uint64_t v);

// The sum as text, to free(): as a person reads it in its base, ...
char *calc_prog_show(const struct calc_prog *p, int group);
// ...and as the history keeps it: C's, every number 0x... and 64 bits wide.
char *calc_prog_plain(const struct calc_prog *p);
// Plain text again, with its answer. 0, nothing changed, when it is not one.
int calc_prog_recall(struct calc_prog *p, const char *plain, struct prog_mode m, uint64_t value);

// An answer as a person reads it.
#define PROG_SHOW_MAX (UWORD_TEXT_MAX + 4)
void calc_prog_show_value(uint64_t v, struct prog_mode m, char out[PROG_SHOW_MAX]);

// Text from somewhere else onto the sum, or over an answer: as Copy writes it
// or as C does -- 0x, 0b and 0o numbers in any base, UL after one, & | ^ ~ or
// their names. calc_paste()'s answers: 0 refused and nothing changed, 1, or 2
// when it ended in a `=`, still to be pressed.
int calc_prog_paste(struct calc_prog *p, const char *text);

#endif

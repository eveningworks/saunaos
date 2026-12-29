// The `gui` console's injected input: the queues the frame loop drains
// one event per pass, the paced drag, and `gui input`'s sequence timed in
// guest time. See wm_debug.c for the layout.
#include "wm_debug_internal.h"
#include "base/ugrow.h"   // `gui input`'s steps
#include "wm_rawin.h"

// ---------------------------------------------------------------------
// Synthetic input queue
// ---------------------------------------------------------------------

struct inject_event { int x, y; uint8_t buttons; unsigned at; };
static struct inject_event g_inject[INJECT_MAX];
static int g_inject_head = 0, g_inject_tail = 0;
static unsigned g_at;   // the next event's place in the order: wm_rawin.c's rule, for these two queues

#define KEY_INJECT_MAX 32
static int g_keys[KEY_INJECT_MAX];
// **BOTH EDGES ARE INJECTABLE**, because some gestures only exist on
// the release: Super alone opens the Start menu when it goes UP having
// modified nothing (wm.c). A queue that could only press could not
// test that at all.
static uint8_t g_key_down[KEY_INJECT_MAX];
static uint8_t g_key_mods[KEY_INJECT_MAX]; // KEY_MOD_* bits, parallel to g_keys
static unsigned g_key_at[KEY_INJECT_MAX];
static int g_keys_head = 0, g_keys_tail = 0;

static int g_wheel[KEY_INJECT_MAX];
static int g_wheel_head = 0, g_wheel_tail = 0;

// Anything queued from the debug console that the frame loop consumes
// ONE OF PER ITERATION. The loop blocks between frames now, and an
// injected press whose release is still in the queue would wait for a
// wake that is never coming -- the queue is ring-3 memory the kernel
// knows nothing about, so pushing to it wakes nobody.
int wm_debug_work_pending(void) {
    return g_inject_head != g_inject_tail ||
           g_keys_head   != g_keys_tail   ||
           g_wheel_head  != g_wheel_tail;
}

// A GESTURE GOES IN WHOLE OR NOT AT ALL: a press whose release found the queue
// full is a button held for good.
int inject_room(int events) {
    return (g_inject_head - g_inject_tail - 1 + 2 * INJECT_MAX) % INJECT_MAX >= events;
}

int inject_push(int x, int y, uint8_t buttons) {
    int next = (g_inject_tail + 1) % INJECT_MAX;
    if (next == g_inject_head) return 0; // full
    g_inject[g_inject_tail].x = x;
    g_inject[g_inject_tail].y = y;
    g_inject[g_inject_tail].buttons = buttons;
    g_inject[g_inject_tail].at = g_at++;
    g_inject_tail = next;
    return 1;
}

int key_push(int code, uint8_t mods, int down) {
    int next = (g_keys_tail + 1) % KEY_INJECT_MAX;
    if (next == g_keys_head) return 0;
    g_keys[g_keys_tail] = code;
    g_key_mods[g_keys_tail] = mods;
    g_key_down[g_keys_tail] = (uint8_t)down;
    g_key_at[g_keys_tail] = g_at++;
    g_keys_tail = next;
    return 1;
}

int cmd_wheel_push(int delta) {
    int next = (g_wheel_tail + 1) % KEY_INJECT_MAX;
    if (next == g_wheel_head) return 0;
    g_wheel[g_wheel_tail] = delta;
    g_wheel_tail = next;
    return 1;
}

// A PACED drag (`gui drag ... STEPS HZ`): one held move every 1/HZ s,
// as a mouse reports, instead of every step queued at once -- frame
// pacing is measured against input that arrives over time. The press
// and the release still go through the queue. THE TRAP: between steps
// the loop reads the REAL mouse, whose button is up, so every iteration
// of the drag re-delivers the held position -- or each step is a click.
static struct {
    int x0, y0, x1, y1, steps, i, x, y;
    uint64_t every_ns, next_ns;
} g_pdrag;

static void seq_feed(void);
static uint64_t seq_due_ns(void);
static int seq_held(int *out_x, int *out_y, uint8_t *out_buttons);

uint64_t wm_debug_paced_due_ns(void) {
    uint64_t d = g_pdrag.steps ? g_pdrag.next_ns : 0, q = seq_due_ns();
    return q && (!d || q < d) ? q : d;
}

static int paced_next(int *out_x, int *out_y, uint8_t *out_buttons) {
    if (!g_pdrag.steps) return 0;
    *out_buttons = 1;
    if (sys_monotonic_ns() < g_pdrag.next_ns) {
        *out_x = g_pdrag.x;
        *out_y = g_pdrag.y;
        return 1;
    }
    g_pdrag.i++;
    *out_x = g_pdrag.x = g_pdrag.x0 + (g_pdrag.x1 - g_pdrag.x0) * g_pdrag.i / g_pdrag.steps;
    *out_y = g_pdrag.y = g_pdrag.y0 + (g_pdrag.y1 - g_pdrag.y0) * g_pdrag.i / g_pdrag.steps;
    g_pdrag.next_ns += g_pdrag.every_ns;
    if (g_pdrag.i == g_pdrag.steps) {
        g_pdrag.steps = 0;
        inject_push(g_pdrag.x1, g_pdrag.y1, 0);
    }
    return 1;
}

int cmd_drag_paced(int x0, int y0, int x1, int y1, int steps, int hz) {
    if (g_pdrag.steps || steps < 1 || hz < 1 || hz > 1000) return 0;
    if (!inject_room(2)) return 0;
    inject_push(x0, y0, 0);
    inject_push(x0, y0, 1);
    g_pdrag.x0 = x0; g_pdrag.y0 = y0; g_pdrag.x1 = x1; g_pdrag.y1 = y1;
    g_pdrag.i = 0;
    g_pdrag.x = x0; g_pdrag.y = y0;
    g_pdrag.every_ns = 1000000000ull / (uint64_t)hz;
    g_pdrag.next_ns = sys_monotonic_ns() + g_pdrag.every_ns;
    g_pdrag.steps = steps;
    return 1;
}

// `gui hold 1`: THE LEFT BUTTON DOWN OVER THE REAL POINTER until `gui hold 0`
// -- a press a test can look at half way, where hardware has no emulator to
// hold one (`gui warp` moves it). Let go by itself after HOLD_TICKS: a test
// that died would leave a person's machine with a button stuck.
#define HOLD_TICKS 3000   // 30 s
static uint64_t g_hold_until;

void cmd_hold(int on) { g_hold_until = on ? sys_ticks() + HOLD_TICKS : 0; }

uint8_t wm_debug_held_buttons(void) { return g_hold_until && sys_ticks() < g_hold_until ? 0x1 : 0; }

// When the loop last TOOK an injected event from a queue: what `gui watch`
// measures a change from. Not a held button's re-delivery, which is no input.
static uint64_t g_taken_ns;

uint64_t wm_debug_input_taken_ns(void) { return g_taken_ns; }
void wm_debug_mark_input(void) { g_taken_ns = sys_monotonic_ns(); }

// Where the last injected event went, for `gui sync`: the REAL pointer, which
// it asks about otherwise, never moved there. Taken once.
static int g_last_x, g_last_y, g_last_new;
static uint8_t g_last_buttons;

int wm_debug_injected_at(int *x, int *y) {
    if (!g_last_new) return 0;
    *x = g_last_x;
    *y = g_last_y;
    g_last_new = 0;
    return 1;
}

// The next key was queued before the next pointer event.
static int key_is_next(void) {
    return g_keys_head != g_keys_tail &&
           (g_inject_head == g_inject_tail || wm_rawin_before(g_key_at[g_keys_head], g_inject[g_inject_head].at));
}

int wm_debug_next_input(int *out_x, int *out_y, uint8_t *out_buttons) {
    seq_feed();
    if (g_inject_head == g_inject_tail)
        return paced_next(out_x, out_y, out_buttons) || seq_held(out_x, out_y, out_buttons);
    if (key_is_next()) {
        // This pass is the key's. A button already down stays down for it,
        // as in seq_held(): the real mouse's is up.
        if (!g_last_buttons) return 0;
        *out_x = g_last_x; *out_y = g_last_y; *out_buttons = g_last_buttons;
        return 1;
    }
    *out_x = g_inject[g_inject_head].x;
    *out_y = g_inject[g_inject_head].y;
    *out_buttons = g_inject[g_inject_head].buttons;
    g_inject_head = (g_inject_head + 1) % INJECT_MAX;
    g_last_x = *out_x;
    g_last_y = *out_y;
    g_last_buttons = *out_buttons;
    g_last_new = 1;
    g_taken_ns = sys_monotonic_ns();
    return 1;
}

// How many injected events (of any kind) are still undelivered.
//
// Exists so a test can WAIT for its input to drain instead of sleeping a
// guessed interval. The guess was wrong: gui_debug.py's settle() assumed
// one event per WM frame at 100Hz, i.e. ~110ms for a drag's eleven, and
// a drag measured at ~800ms -- because `gui damage verify on` renders
// every frame twice and diffs the whole screen, so the loop runs nowhere
// near 100Hz while it's on. A fixed sleep therefore raced: windows moved
// between a test's `gui windows` and its next command, and the damage
// exerciser reported a different bug on each run of the same script.
// Anything derived from frame rate is a guess; the queue depth is a fact.
int wm_debug_input_pending(void) {
    int mouse = (g_inject_tail - g_inject_head + INJECT_MAX) % INJECT_MAX;
    int keys = (g_keys_tail - g_keys_head + KEY_INJECT_MAX) % KEY_INJECT_MAX;
    int wheel = (g_wheel_tail - g_wheel_head + KEY_INJECT_MAX) % KEY_INJECT_MAX;
    return mouse + keys + wheel;
}

int wm_debug_next_wheel(void) {
    seq_feed();
    if (g_wheel_head == g_wheel_tail) return 0;
    int d = g_wheel[g_wheel_head];
    g_wheel_head = (g_wheel_head + 1) % KEY_INJECT_MAX;
    g_taken_ns = sys_monotonic_ns();
    return d;
}

int wm_debug_next_key(void) { return wm_debug_next_key_mods(0); }

int wm_debug_next_key_mods(uint8_t *out_mods) {
    return wm_debug_next_key_full(out_mods, 0);
}

int wm_debug_next_key_full(uint8_t *out_mods, int *out_down) {
    seq_feed();
    if (!key_is_next()) return 0;
    int k = g_keys[g_keys_head];
    if (out_mods) *out_mods = g_key_mods[g_keys_head];
    if (out_down) *out_down = g_key_down[g_keys_head];
    g_keys_head = (g_keys_head + 1) % KEY_INJECT_MAX;
    g_taken_ns = sys_monotonic_ns();
    return k;
}

// --- `gui input`: a sequence the WM times (docs/design/gui-test-sync-design.md) ---
//
// ONE COMMAND, THE GAPS IN GUEST TIME. A tap sent as two `gui key`s is
// timed by the HOST -- two serial round trips -- and under load a tap
// becomes a hold. Here every step is due at the sum of the `wait`s before
// it and is fed into the queues above when it falls due, from the
// consumers themselves; the loop's sleep is bounded by the next step
// (wm_debug_paced_due_ns()).
//
// A HELD BUTTON IS RE-DELIVERED EVERY PASS while a `wait` runs: between
// steps the loop reads the REAL mouse, whose button is up, so a hold
// would otherwise be a click (the paced drag's trap). So a sequence must
// end with every button released, or the held state would outlive it.
enum { SQ_KEY, SQ_MOUSE, SQ_WHEEL };
struct seq_step {
    uint64_t due_ns;
    int kind, code, down, x, y, wheel;
    uint8_t mods, buttons;
};
static struct seq_step *g_seq;      // grown to fit the longest sequence asked for
static int g_seq_n, g_seq_cap, g_seq_at;
static unsigned g_seq_id;
static struct { int active, x, y; uint8_t buttons; } g_held;

static uint64_t seq_due_ns(void) { return g_seq_at < g_seq_n ? g_seq[g_seq_at].due_ns : 0; }

static void seq_feed(void) {
    uint64_t now = sys_monotonic_ns();
    while (g_seq_at < g_seq_n && g_seq[g_seq_at].due_ns <= now) {
        const struct seq_step *st = &g_seq[g_seq_at];
        int ok = st->kind == SQ_KEY ? key_push(st->code, st->mods, st->down)
               : st->kind == SQ_MOUSE ? inject_push(st->x, st->y, st->buttons)
               : cmd_wheel_push(st->wheel);
        if (!ok) return;   // a queue is full: the rest wait a pass
        if (st->kind == SQ_MOUSE) {
            g_held.active = st->buttons != 0;
            g_held.x = st->x; g_held.y = st->y; g_held.buttons = st->buttons;
        }
        g_seq_at++;
    }
}

static int seq_held(int *out_x, int *out_y, uint8_t *out_buttons) {
    if (!g_held.active) return 0;
    *out_x = g_held.x; *out_y = g_held.y; *out_buttons = g_held.buttons;
    return 1;
}

// The sequence `id` has delivered its last event -- fed, and taken from
// the queues -- or is not the one running.
int wm_debug_input_done(unsigned id) {
    return id != g_seq_id || (g_seq_at >= g_seq_n && wm_debug_input_pending() == 0);
}

static int seq_add(const struct seq_step *st) {
    if (!UGROW(g_seq, g_seq_cap, g_seq_n + 1)) return 0;
    g_seq[g_seq_n++] = *st;
    return 1;
}

// `gui input STEP; STEP; ...`. 0 with `why` set when the line is refused.
static int cmd_input(char *line, const char **why) {
    if (g_seq_at < g_seq_n) { *why = "a sequence is still running"; return 0; }
    g_seq_n = g_seq_at = 0;
    uint64_t at = sys_monotonic_ns();
    int x, y;
    uint8_t b;
    wm_rawin_mouse(&x, &y, &b);
    uint8_t buttons = 0;
    for (char *step = line; step && *step;) {
        char *end = step;
        while (*end && *end != ';') end++;
        char *next = *end ? end + 1 : 0;
        *end = '\0';
        char *p = step, *verb = next_tok(&p);
        struct seq_step st = { .due_ns = at, .kind = SQ_MOUSE };
        int n1, n2, ok = 1;
        if (!verb) { step = next; continue; }
        if (!k_strcmp(verb, "wait")) {
            ok = parse_int(next_tok(&p), &n1) && n1 >= 0 && n1 <= 60000;
            at += (uint64_t)n1 * 1000000ull;
        } else if (!k_strcmp(verb, "key") || !k_strcmp(verb, "keyup") || !k_strcmp(verb, "tap")) {
            char *k = next_tok(&p);
            int code, down;
            uint8_t mods;
            ok = key_parse(k, p, &code, &mods, &down);
            st.kind = SQ_KEY; st.code = code; st.mods = mods;
            st.down = k_strcmp(verb, "keyup") != 0;
            if (ok) ok = seq_add(&st);
            if (ok && !k_strcmp(verb, "tap")) { st.down = 0; ok = seq_add(&st); }
            step = next;
            if (!ok) { *why = "a bad key step"; return 0; }
            continue;
        } else if (!k_strcmp(verb, "move") || !k_strcmp(verb, "click")) {
            ok = parse_int(next_tok(&p), &n1) && parse_int(next_tok(&p), &n2);
            x = n1; y = n2;
            st.x = x; st.y = y; st.buttons = buttons;
            if (ok) ok = seq_add(&st);
            if (ok && !k_strcmp(verb, "click")) {
                int btn = 1;
                parse_int(next_tok(&p), &btn);
                st.buttons = buttons | (uint8_t)(1u << (btn - 1));
                ok = btn >= 1 && btn <= 5 && seq_add(&st);
                st.buttons = buttons;
                if (ok) ok = seq_add(&st);
            }
        } else if (!k_strcmp(verb, "press") || !k_strcmp(verb, "release")) {
            int btn = 1;
            parse_int(next_tok(&p), &btn);
            ok = btn >= 1 && btn <= 5;
            uint8_t bit = (uint8_t)(1u << (btn - 1));
            buttons = !k_strcmp(verb, "press") ? (uint8_t)(buttons | bit) : (uint8_t)(buttons & ~bit);
            st.x = x; st.y = y; st.buttons = buttons;
            if (ok) ok = seq_add(&st);
        } else if (!k_strcmp(verb, "wheel")) {
            ok = parse_int(next_tok(&p), &n1) && n1 != 0;
            st.kind = SQ_WHEEL; st.wheel = n1;
            if (ok) ok = seq_add(&st);
        } else {
            ok = 0;
        }
        if (!ok) { g_seq_n = 0; *why = "a bad step"; return 0; }
        step = next;
    }
    if (buttons) { g_seq_n = 0; *why = "the sequence must end with every button released"; return 0; }
    if (!g_seq_n) { *why = "no steps"; return 0; }
    if (++g_seq_id == 0) g_seq_id = 1;
    return 1;
}

int run_input(struct dbg_out *o, char *p) {
    const char *why = "";
    if (cmd_input(p, &why)) wm_debug_wait_input(o, g_seq_id);
    else dbg_out_printf(o, "gui: input refused -- %s\r\n", why);
    return 1;
}

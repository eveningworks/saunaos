// A window asking for attention, and focus stealing prevention -- the
// two halves of one question: may this window have the keyboard now, and
// if not, how does the user learn it wants it? Its own file because
// neither is the taskbar's (which only draws the answer) nor the stack's.
//
// THE SHAPE is Windows' and Wayland's together: a window asks
// (WIN_REQ_ATTENTION, FlashWindowEx's role) or is kept from the focus
// when it opens (Windows' foreground lock, xdg-activation's token), and
// either way its taskbar button flashes, then stays lit until the window
// is focused. A kept-back window opens just below the focused one, as
// KWin places it.
//
// WHO MAY TAKE THE FOCUS ON OPENING (wm_focus_admit()): anyone when
// nothing is focused; the focused window's own process; a process the
// focused one started, at any depth (a Terminal's `notepad`); and a
// process the desktop launched in the last ADMIT_LAUNCH_MS, or one it
// started -- the activation token every desktop launch hands out
// (wm_attention_launched()). Everything else asks instead: an orphan too,
// whose parent is init and so names nobody -- unless the program that
// started it asked for a token to pass on (base/uactivation.h), as `open`
// and runask do, which exit at once. Raising a window that is already open
// is the same question (wm_may_take_focus()).
#include <string.h>
#include "wm_internal.h"
#include "wm_taskbar.h"
#include "wm_log.h"
#include "wm_spawn.h"
#include "base/ugrow.h"
#include "rt/sys.h"

// A launch's token lasts this long: what a slow program needs to open its
// first window under TCG, and short enough that a daemon the desktop
// started at login cannot take the focus an hour later. Strict: the same
// life, but a token is spent by the first window it admits.
#define ADMIT_LAUNCH_MS 30000

static enum wm_attn_look g_look = WM_ATTN_FLASH;
static enum wm_attn_colour g_colour = WM_ATTN_AMBER;
static int g_reveal = 1;
static enum wm_focus_steal g_level = WM_STEAL_NORMAL;

void wm_attention_configure(enum wm_attn_look look, enum wm_attn_colour colour, int reveal,
                            enum wm_focus_steal level) {
    if (look != g_look || colour != g_colour) {
        taskbar_damage();
        WM_REDRAW();
    }
    g_look = look;
    g_colour = colour;
    g_reveal = reveal;
    g_level = level;
}

enum wm_attn_colour wm_attention_colour(void) { return g_colour; }
#define ANCESTRY_MAX 16   // a ppid chain longer than this is not followed

struct token { int pid; uint64_t ns; };
static struct token *g_tok;
static int g_ntok, g_tok_cap;

static uint64_t now_ns(void) { return sys_monotonic_ns(); }

void wm_attention_launched(int pid) {
    uint64_t now = now_ns();
    int w = 0;   // expired ones dropped on the way
    for (int i = 0; i < g_ntok; i++)
        if (now - g_tok[i].ns < (uint64_t)ADMIT_LAUNCH_MS * 1000000ull && g_tok[i].pid != pid)
            g_tok[w++] = g_tok[i];
    g_ntok = w;
    if (!UGROW(g_tok, g_tok_cap, g_ntok + 1)) return;
    g_tok[g_ntok++] = (struct token){ pid, now };
}

// STRICT SPENDS IT: one launch earns one window the focus, xdg-activation's
// single-use token, so a launcher's later windows ask like anyone's.
static int has_token(int pid, uint64_t now) {
    for (int i = 0; i < g_ntok; i++) {
        if (g_tok[i].pid != pid || now - g_tok[i].ns >= (uint64_t)ADMIT_LAUNCH_MS * 1000000ull) continue;
        if (g_level == WM_STEAL_STRICT) g_tok[i] = g_tok[--g_ntok];
        return 1;
    }
    return 0;
}

// A LAUNCHER'S TOKEN, not yet redeemed: redeeming turns it into a launch
// like the desktop's own.
struct grant { char token[WIN_ACTIVATION_TOKEN_LEN]; uint64_t ns; };
static struct grant *g_grant;
static int g_ngrant, g_grant_cap;

static void expire_grants(uint64_t now) {
    int w = 0;
    for (int i = 0; i < g_ngrant; i++)
        if (now - g_grant[i].ns < (uint64_t)ADMIT_LAUNCH_MS * 1000000ull) g_grant[w++] = g_grant[i];
    g_ngrant = w;
}

int wm_activation_grant(int pid, char token[WIN_ACTIVATION_TOKEN_LEN]) {
    uint64_t now = now_ns();
    uint8_t raw[(WIN_ACTIVATION_TOKEN_LEN - 1) / 2];
    expire_grants(now);
    if (!wm_may_take_focus(pid) || sys_getrandom(raw, sizeof raw) != (int)sizeof raw ||
        !UGROW(g_grant, g_grant_cap, g_ngrant + 1))
        return 0;
    for (unsigned i = 0; i < sizeof raw; i++) {
        token[2 * i] = "0123456789abcdef"[raw[i] >> 4];
        token[2 * i + 1] = "0123456789abcdef"[raw[i] & 15];
    }
    token[WIN_ACTIVATION_TOKEN_LEN - 1] = '\0';
    struct grant *g = &g_grant[g_ngrant++];
    memcpy(g->token, token, sizeof g->token);
    g->ns = now;
    return 1;
}

void wm_activation_redeem(int pid, const char *token) {
    expire_grants(now_ns());
    for (int i = 0; i < g_ngrant; i++) {
        if (strcmp(g_grant[i].token, token) != 0) continue;
        g_grant[i] = g_grant[--g_ngrant];
        wm_attention_launched(pid);
        return;
    }
}

static int ppid_of(int pid) {
    struct proc_info p;
    for (int i = 0; sys_proc_info(i, &p) == 0; i++)
        if (p.pid == pid) return p.ppid;
    return -1;
}

// The rule above, for a window of `pid` opening while `focus_pid` (0 for
// a window of the compositor's own) has the focus.
// WITH THE LOOK OFF, NOTHING WOULD SAY a window was kept back, so none is.
static int may_take_focus(int pid, int focus_pid) {
    if (g_level == WM_STEAL_OFF || g_look == WM_ATTN_OFF || !focus_pid || pid == focus_pid) return 1;
    uint64_t now = now_ns();
    int p = pid;
    for (int depth = 0; depth < ANCESTRY_MAX && p > 0; depth++) {
        if (p == focus_pid || has_token(p, now)) return 1;
        int up = ppid_of(p);   // an orphan's is init, whose own is 0
        // THE DESKTOP'S OWN CHILD, its pid still with the spawn thread: a
        // single-instance app asks before wm_spawn_poll() has seen it.
        if (up == sys_getpid() && wm_spawn_pending()) return 1;
        p = up;
    }
    return 0;
}

static int pid_of_window(int i) {
    return i >= 0 && wm_client_is_client_window(windows[i]) ? windows[i]->client_pid : 0;
}

int wm_may_take_focus(int pid) { return may_take_focus(pid, pid_of_window(wm_focus_index())); }

// The window an owned dialog belongs to, else the window itself: a
// dialog has no button, so its owner's lights.
static int marked_index(int idx) {
    const struct window *w = windows[idx];
    if (!w->dialog) return idx;
    for (int j = 0; j < window_count; j++)
        if (j != idx && windows[j]->client_pid == w->client_pid &&
            windows[j]->client_win == w->dialog_owner && wm_can_own(windows[j]))
            return j;
    return idx;
}

void wm_attention_set(int idx, int on) {
    if (idx < 0 || idx >= window_count) return;
    int f = wm_focus_index();
    int m = marked_index(idx);
    if (on && (idx == f || m == f)) return;   // already in front: nothing to ask for
    struct window *w = windows[m];
    // A POPUP NEVER TAKES THE FOCUS, so nothing would end its mark and a
    // hidden strip would stay out for good with no button lit.
    if (w->popup) return;
    if (!!w->attention == !!on) return;
    w->attention = on;
    if (on) w->attention_ns = now_ns();
    wm_logf("wm: window '%s' %s attention\n", w->title, on ? "asks for" : "no longer asks for");
    taskbar_damage();
    WM_REDRAW();
}

void wm_attention_focused(int f) {
    if (f < 0 || f >= window_count) return;
    if (windows[f]->attention) wm_attention_set(f, 0);
    int m = marked_index(f);
    if (m != f && windows[m]->attention) {
        windows[m]->attention = 0;
        taskbar_damage();
        WM_REDRAW();
    }
}

int wm_attention_any(void) {
    for (int i = 0; i < window_count; i++)
        if (windows[i]->open && windows[i]->attention) return 1;
    return 0;
}

int wm_attention_reveals(void) { return g_reveal && g_look != WM_ATTN_OFF && wm_attention_any(); }

// The focused toplevel among windows[0 .. below-1] -- wm_focus_index()'s
// rule, for the stack as it was before windows[below] arrived.
static int focus_below(int below) {
    int hidden = wm_render_hidden_pid();
    for (int i = below - 1; i >= 0; i--) {
        if (windows[i]->state == WIN_MINIMIZED || windows[i]->popup) continue;
        if (hidden && wm_client_is_client_window(windows[i]) && windows[i]->client_pid == hidden)
            continue;
        return i;
    }
    return -1;
}

int wm_focus_admit(int idx) {
    if (idx < 0 || idx >= window_count) return idx;
    int f = focus_below(idx);
    if (f < 0) return idx;
    int focus_pid = pid_of_window(f);
    if (may_take_focus(windows[idx]->client_pid, focus_pid)) return idx;
    // JUST BELOW THE FOCUSED WINDOW, whose popups stay above it too.
    struct window *w = windows[idx];
    for (int i = idx; i > f; i--) windows[i] = windows[i - 1];
    windows[f] = w;
    wm_logf("wm: pid %d's window kept from the focus (pid %d has it)\n", w->client_pid, focus_pid);
    wm_attention_set(f, 1);
    return f;
}

// ---- the flashing ---------------------------------------------------

// Three flashes, then lit for good -- Windows' ForegroundFlashCount; the
// look setting may make it lit at once, flashing for good, or never.
#define FLASH_HALF_MS 500
#define FLASH_COUNT   3
#define FLASH_MS      (FLASH_HALF_MS * 2 * FLASH_COUNT)

// How long a mark flashes: 0 none, UINT64_MAX for good.
static uint64_t flash_ms(void) {
    return g_look == WM_ATTN_FLASH ? FLASH_MS : g_look == WM_ATTN_KEEP ? UINT64_MAX : 0;
}

int wm_attention_lit(uint64_t since_ns, uint64_t now) {
    if (g_look == WM_ATTN_OFF) return 0;
    uint64_t ms = now > since_ns ? (now - since_ns) / 1000000ull : 0;
    if (ms >= flash_ms()) return 1;
    return (ms / FLASH_HALF_MS) % 2 == 0;
}

static uint64_t g_step_ns;   // the last step that redrew for a flash

int wm_attention_wait_ms(void) {
    uint64_t now = now_ns();
    int best = -1;
    for (int i = 0; i < window_count; i++) {
        if (!windows[i]->attention) continue;
        uint64_t ms = (now - windows[i]->attention_ns) / 1000000ull;
        if (ms >= flash_ms()) continue;
        int left = (int)(FLASH_HALF_MS - ms % FLASH_HALF_MS);
        if (best < 0 || left < best) best = left;
    }
    return best;
}

void wm_attention_step(void) {
    uint64_t now = now_ns();
    for (int i = 0; i < window_count; i++) {
        if (!windows[i]->attention) continue;
        uint64_t t0 = windows[i]->attention_ns;
        // A half-period boundary crossed since the last redraw, while flashing.
        uint64_t a = g_step_ns > t0 ? (g_step_ns - t0) / 1000000ull : 0;
        uint64_t b = (now - t0) / 1000000ull;
        if (a >= flash_ms()) continue;
        if (a / FLASH_HALF_MS != b / FLASH_HALF_MS) {
            taskbar_damage();
            WM_REDRAW();
            break;
        }
    }
    g_step_ns = now;
}

// See remote_popup.h. The tray's remote-desktop item: who is on this machine
// and what they did; its card is the desktop shell's.
#include "base/ugrow.h"
#include "wm_internal.h"
#include "remote_popup.h"
#include "wm_tray.h"
#include "wm_cards.h"
#include "kapi.h"
#include "rt/sys.h"
#include "wm_conf.h"   // wm_setting_generation()
#include "net/uremote.h"   // the live sessions



static int g_tray_id = -1;
static uint32_t g_seen_generation;

// The sessions open now, as action rows: the person at the screen can
// end one, and make a remote desktop view only.
static struct query_remotesess *g_live;   // grown to the sessions open
static int g_nlive, g_desktop, g_live_cap;

// What the last poll saw. Kept rather than re-read per draw so the
// panel, its width and `gui remote --json` cannot disagree -- the
// one-geometry rule every flyout here follows.
static struct query_remotelog g_rows[REMOTE_ROWS];
static int g_row_count;
static uint64_t g_last_seq;      // the newest record this has drawn
static uint32_t g_peer;
static int g_sessions;
// What the visibility gate last acted on -- written only there.
static int g_last_present;

// --- reading ----------------------------------------------------------

static void fmt_ip(char *out, unsigned cap, unsigned long long ip) {
    if (!ip) { k_strlcpy(out, "none", cap); return; }
    k_snprintf(out, cap, "%llu.%llu.%llu.%llu",
               (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
}

// HOW MANY SESSIONS ARE OPEN COMES OFF THE NEWEST RECORD, which is the
// kernel's own live count at the moment it was written (query_abi.h).
// Replaying `opened` minus `closed` across the ring was the first
// version and it reported zero as soon as the ring wrapped past an
// `opened` whose `closed` it still held -- the indicator then stayed up
// with nobody connected, which is the one reading this item must never
// produce.
static void read_records(void) {
    struct query_remotelog r;
    int total = 0;
    for (int i = 0; ; i++) {
        if (sys_query_record(QUERY_REMOTELOG, i, &r, sizeof r) < (int)sizeof r) break;
        total = i + 1;
    }

    int first = total > REMOTE_ROWS ? total - REMOTE_ROWS : 0;
    g_row_count = 0;
    for (int i = first; i < total && g_row_count < REMOTE_ROWS; i++) {
        if (sys_query_record(QUERY_REMOTELOG, i, &r, sizeof r) < (int)sizeof r) break;
        g_rows[g_row_count++] = r;
    }

    g_sessions = 0;
    if (g_row_count) {
        const struct query_remotelog *newest = &g_rows[g_row_count - 1];
        g_sessions = (int)newest->sessions;
        // The peer is remembered past the close, so the flyout can still
        // say who the listed records came from.
        if (newest->remote_ip) g_peer = (uint32_t)newest->remote_ip;
    }
    g_last_seq = g_row_count ? g_rows[g_row_count - 1].seq : 0;

    g_nlive = uremote_sessions(&g_live, &g_live_cap);
    g_desktop = 0;
    for (int i = 0; i < g_nlive; i++) g_desktop |= uremote_is_desktop(&g_live[i]);
}

void remote_poll(void) {
    uint64_t before = g_last_seq;
    read_records();

    // **THE GATE TRACKS WHAT IT LAST APPLIED, NOT WHAT THE LAST POLL
    // SAW.** Comparing against the session count at poll entry looks
    // equivalent and is not: `read_records()` also runs when the flyout
    // is OPENED, so a session that ended between two polls was already
    // folded into the count by that click and the next poll saw no
    // change -- leaving the indicator up with nobody connected, which
    // is the one reading this item must never produce.
    // The LIVE list is the present: the records' count is what the
    // newest record said, which is the same answer when nothing is lost.
    int present = g_nlive > 0 || g_sessions > 0;
    tray_set_accent(g_tray_id, g_desktop);
    uint32_t gen = wm_setting_generation();
    if (gen != g_seen_generation || present != g_last_present) {
        g_last_present = present;
        // tray_want_shown() reads /etc/desktop.conf, so it is asked on a
        // CHANGE rather than once a second forever (network_popup.c has
        // the measurement).
        g_seen_generation = gen;
        tray_set_hidden(g_tray_id, !tray_want_shown("remote", present));
    }
    (void)before;
    if (wm_cards_shows() == WIN_CARD_REMOTE && tray_is_hidden(g_tray_id)) wm_cards_close();
}

void remote_tray_init(void) {
    read_records();
    g_tray_id = tray_register_icon("tray-remote");
    g_last_present = g_sessions > 0;
    tray_set_hidden(g_tray_id, !tray_want_shown("remote", g_last_present));
}

int remote_tray_hidden(void) { return tray_is_hidden(g_tray_id); }
int remote_tray_id(void) { return g_tray_id; }
int remote_session_count(void) { return g_sessions; }
void remote_peer(char *out, unsigned cap) { fmt_ip(out, cap, g_peer); }
int remote_row_count(void) { return g_row_count; }
int remote_live_count(void) { return g_nlive; }
int remote_desktop_live(void) { return g_desktop; }

// --- rows -------------------------------------------------------------

// The four kinds, as a word that fits beside the text. A word rather
// than a colour, for the reason the network item carries state by
// shape: a tray flyout is drawn in the panel's ink.
static const char *kind_word(uint64_t kind) {
    switch (kind) {
    // A session row's own text already says "session opened" -- a word
    // in front of it read "session session opened".
    case QUERY_REMOTE_SESSION: return "";
    case QUERY_REMOTE_COMMAND: return "$";
    case QUERY_REMOTE_SPAWN:   return "run";
    case QUERY_REMOTE_XFER:    return "file";
    }
    return "?";
}

void remote_row_text(int i, char *out, unsigned cap) {
    if (i < 0 || i >= g_row_count) { k_strlcpy(out, "", cap); return; }
    const char *kw = kind_word(g_rows[i].kind);
    if (kw[0]) k_snprintf(out, cap, "%s %s", kw, g_rows[i].text);
    else       k_strlcpy(out, g_rows[i].text, cap);
}

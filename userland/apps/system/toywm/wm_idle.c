// See wm_idle.h.
#include "wm_internal.h"
#include "wm_spawn.h"   // the saver starts off the frame
#include "wm_idle.h"
#include "wm_login.h"
#include "wm_priv.h"
#include "base/upriv.h"
#include <pwd.h>
#include <unistd.h>
#include "apps/system/toywm/wm_conf.h"
#include "base/uconf.h"
#include "wm_log.h"
#include "wm_rawin.h"
#include "rt/sys.h"
#include "base/usaver.h"
#include "base/uworker.h"
#include "string.h"
#include <stdio.h>

#define DESKTOP_CONF "/etc/desktop.conf"

static uint64_t g_last_input;      // ticks; 0 until the first poll, which starts the clock
static int g_saver_pid;
// Asked of the worker and not back yet (wm_spawn.h); `g_saver_cancel`: input
// came meanwhile, so the saver that arrives is stopped at once.
static int g_saver_starting, g_saver_cancel;
// Adopted rather than started here: somebody else's child, which
// waitpid() answers with an error rather than "still running".
static int g_saver_adopted;
static uint32_t g_seen_generation;
static int g_idle_minutes = SCREENSAVER_IDLE_DEFAULT;
static char g_saver[64] = SCREENSAVER_DEFAULT;

// THE SCREEN OFF ON IDLE -- a clock of its own beside the saver's, as
// Windows' "Turn off the display after" and KDE's Screen Energy Saving
// are. The kernel's switch is TRANSIENT (SYS_DISPLAY_POWER: the panel's
// power, or the backlight; brightness never written), and the first key
// or motion turns it back on.
#define SCREEN_OFF_DEFAULT 10   // minutes; Windows' on mains power
static int g_off_minutes = SCREEN_OFF_DEFAULT;
static int g_screen_off;        // we turned it off
static int g_waking;            // a screen-on is on the worker
static int g_off_refused;       // the hardware cannot: not asked again until the setting moves

// COARSE_HZ ticks a second (api/timer.h), which is what sys_ticks() counts.
#define TICKS_PER_SEC 100u

static void adopt_settings(void) {
    char v[64];
    if (uconf_get_layered(DESKTOP_CONF, "screensaver", v, sizeof v) && v[0])
        strlcpy(g_saver, v, sizeof g_saver);
    if (uconf_get_layered(DESKTOP_CONF, "screensaver.idle", v, sizeof v) && v[0]) {
        int n = 0;
        for (const char *p = v; *p >= '0' && *p <= '9'; p++) n = n * 10 + (*p - '0');
        if (n >= 0 && n <= SCREENSAVER_IDLE_MAX) g_idle_minutes = n;
    }
    if (uconf_get_layered(DESKTOP_CONF, "screen_off", v, sizeof v) && v[0]) {
        int n = 0;
        for (const char *p = v; *p >= '0' && *p <= '9'; p++) n = n * 10 + (*p - '0');
        if (n >= 0 && n <= SCREENSAVER_IDLE_MAX) g_off_minutes = n;
    }
    g_off_refused = 0;
}

// desktop.lock_on_resume, and only for an account that HAS a password: a
// lock that opens on an empty Enter protects nothing. The worker asked
// privd (UPRIV_PROBE) when the screen went dark or the saver started
// (wm_login_prepare()); only an answer not in yet is asked here.
static int lock_on_resume(void) {
    if (wm_greeter || wm_login_open) return 0;
    char v[8] = "";
    if (uconf_get_layered(DESKTOP_CONF, "lock_on_resume", v, sizeof v) && !strcmp(v, "off")) return 0;
    int has = wm_login_self_has_password();
    if (has >= 0) return has;
    struct passwd *pw = getpwuid(getuid());
    if (!pw) return 0;
    return upriv_has_password(pw->pw_name) == 1;
}

static void stop_saver(void) {
    if (g_saver_starting) g_saver_cancel = 1;
    if (!g_saver_pid) return;
    // KILLED, NOT ASKED. wm_request_close() lets a client refuse, which
    // is right for a document with unsaved work and wrong for this: the
    // user has touched the keyboard and wants the screen back, and a
    // saver that could decline would be a way to lose the machine.
    //
    // The ZOMBIE is wm.c's reaper's, because start_saver() handed it the
    // pid -- one reaper for everything the desktop launches, rather than
    // a second one here racing it for the same child.
    sys_kill(g_saver_pid, 9);
    wm_logf("wm: screensaver stopped (pid %d)\n", g_saver_pid);
    g_saver_pid = 0;
}

// THE SPRITE THAT IS ALREADY ON SCREEN. draw_cursor_at() skips the
// pointer while a saver runs, but skipping is not erasing: the arrow
// drawn before the saver started stays in the framebuffer until
// something repaints that region, and on a quiet machine nothing does.
// So a saver starting damages where the pointer is and asks for a
// frame -- the pair CLAUDE.md insists on, because damage alone does not
// request one.
static void forget_cursor(void) {
    int mx, my;
    uint8_t buttons;
    wm_rawin_mouse(&mx, &my, &buttons);
    wm_damage_rect(mx - 4, my - 4, 40, 48);
    WM_REDRAW();
}

static void saver_started(int pid, void *ctx);

static void start_saver(void) {
    if (g_saver_starting) return;
    char path[128];
    snprintf(path, sizeof path, "%s/%s", SCREENSAVER_DIR, g_saver);
    g_saver_starting = 1;
    g_saver_cancel = 0;
    wm_spawn(path, 0, saver_started, 0);
    wm_login_prepare();
}

static void saver_started(int pid, void *ctx) {
    (void)ctx;
    g_saver_starting = 0;
    if (pid > 0 && g_saver_cancel) {   // the person came back first
        wm_track_launched(pid);
        sys_kill(pid, 9);
        wm_logf("wm: screensaver stopped as it started (pid %d)\n", pid);
        return;
    }
    if (pid > 0) {
        g_saver_pid = pid;
        g_saver_adopted = 0;
        wm_track_launched(pid);   // so wm.c's reaper owns the zombie
        forget_cursor();
        wm_logf("wm: screensaver %s started as pid %d\n", g_saver, pid);
        return;
    }
    // A NAME WITH NO PROGRAM BEHIND IT. The registry enumerates this
    // directory, so it should be impossible -- but a binary deleted
    // under a running machine is not, and a saver that silently never
    // starts is indistinguishable from an idle timer that does not
    // work. Say so once, then stop trying until the setting changes.
    wm_logf("wm: screensaver FAILED to start -- no %s/%s\n", SCREENSAVER_DIR, g_saver);
    g_idle_minutes = 0;
}

static void screen_redraw(void) {
    wm_damage_rect(0, 0, screen_w, screen_h);
    WM_REDRAW();
}

// ON, OFF THE FRAME: a panel's power-up is ~300 ms in the call (the
// ASUS's eDP), so the worker asks and the frame draws on -- what it
// presents meanwhile is what lights up (intel_modeset.c's edp_light()).
// The worker runs jobs in order, and the kernel serialises a screen-off
// asked meanwhile behind it.
static void power_on_run(void *ctx) { (void)ctx; sys_display_power(1); }
static void power_on_done(void *ctx) { (void)ctx; g_waking = 0; }

static void power_on(const char *why) {
    wm_logf("wm: screen on%s\n", why);
    g_waking = 1;
    if (!uworker_call(power_on_run, power_on_done, 0)) {
        sys_display_power(1);
        g_waking = 0;
    }
    screen_redraw();
}

// Input: on again, whoever turned it off. `quiet` is how long nothing
// came before this input -- `display off` from a shell leaves no trace
// here, so after a pause the kernel is asked.
static void screen_wake(uint64_t quiet) {
    if (g_screen_off) {
        g_screen_off = 0;
        power_on("");
    } else if (!g_waking && quiet > 2u * TICKS_PER_SEC && sys_display_power(2) == 0) {
        power_on(" (it was turned off outside the desktop)");
    }
}

static int screen_off_now(void) {
    if (sys_display_power(0) != 0) {
        g_off_refused = 1;
        wm_logf("wm: the screen cannot be turned off on this hardware\n");
        return 0;
    }
    g_screen_off = 1;
    wm_logf("wm: screen off\n");
    wm_login_prepare();
    return 1;
}

void wm_idle_poll(int active) {
    // IDLE SINCE THIS DESKTOP STARTED, not since boot: one started from a
    // shell late in the uptime turned the screen off at its first poll.
    // Its first input still counts as after a long quiet, so a screen
    // turned off from a shell before it started is woken (screen_wake()).
    int first = !g_last_input;
    if (first) g_last_input = sys_ticks();
    uint32_t gen = wm_setting_generation();
    if (gen != g_seen_generation) {
        g_seen_generation = gen;
        char was[sizeof g_saver];
        strlcpy(was, g_saver, sizeof was);
        int was_minutes = g_idle_minutes;
        adopt_settings();
        // ONLY A CHANGE TO THIS FEATURE'S OWN SETTINGS INTERRUPTS A
        // RUNNING SAVER, and the generation cannot say which setting
        // moved -- every setting in the system shares one. Stopping on
        // any change killed the saver whenever anything else was
        // written, INCLUDING the write that selected it, so choosing a
        // saver and starting it in the same breath never worked.
        //
        // The idle clock is deliberately NOT reset here either: writing
        // an unrelated setting from a script is not a person at the
        // keyboard, and treating it as one would keep the screen awake
        // for as long as anything was polling.
        if (g_saver_pid && (strcmp(was, g_saver) != 0 ||
                            (was_minutes && !g_idle_minutes)))
            stop_saver();
    }

    if (active) {
        uint64_t quiet = first ? UINT64_MAX / 2 : sys_ticks() - g_last_input;
        g_last_input = sys_ticks();
        int was_away = g_saver_pid || g_screen_off;
        stop_saver();
        screen_wake(quiet);
        if (was_away) wm_priv_forget();
        // LOCKED ON RESUME (users D2c, Windows' "On resume, display logon
        // screen"): in the same frame the saver goes, so nothing of the
        // session shows between.
        if (was_away && lock_on_resume()) wm_login_show(WM_LOGIN_LOCK);
        return;
    }

    // The saver has gone away on its own -- it crashed, or something
    // killed it. Treat that as the user having woken the screen rather
    // than restarting it in a loop.
    //
    // A pid wm.c's reaper already collected answers here too: waitpid
    // on it is an error, which is not SYS_RETRY, which is "gone". Both
    // readings are the one this wants.
    //
    // AN ADOPTED SAVER IS NOT OUR CHILD, so waitpid() on it is an error
    // from the moment it is adopted -- which read as "exited" the same
    // instant, so `gui idle` reported pid 0 for a Test saver still on
    // screen and nothing stopped it on input. Its liveness is asked of
    // the process table instead.
    int code;
    int gone = !g_saver_pid ? 0
             : g_saver_adopted ? !wm_pid_is_screensaver(g_saver_pid)
             : sys_waitpid_nohang(g_saver_pid, &code) != SYS_RETRY;
    if (gone) {
        wm_logf("wm: screensaver (pid %d) exited on its own\n", g_saver_pid);
        g_saver_pid = 0;
        g_last_input = sys_ticks();
        return;
    }

    uint64_t quiet = sys_ticks() - g_last_input;
    if (g_off_minutes && !g_screen_off && !g_off_refused &&
        quiet >= (uint64_t)g_off_minutes * 60u * TICKS_PER_SEC)
        screen_off_now();

    if (!g_idle_minutes || g_saver_pid || g_saver_starting) return;
    if (quiet >= (uint64_t)g_idle_minutes * 60u * TICKS_PER_SEC) start_saver();
}

int wm_idle_screen_minutes(void) { return g_off_minutes; }
int wm_idle_screen_off(void) { return g_screen_off; }

int wm_idle_force_screen_off(void) {
    adopt_settings();
    // The wait is skipped, not the setting: zero means never (the
    // saver's lever, wm_idle_force_start(), keeps the same rule).
    if (!g_off_minutes) return 0;
    return g_screen_off || screen_off_now();
}

// THE LID (wm_lid.c): closed, the screen goes off whatever the timer says
// -- nobody can see it; opened is input, so the screen comes back and the
// idle clock restarts as for a key.
void wm_idle_lid(int closed) {
    adopt_settings();
    if (!closed) {
        wm_idle_poll(1);
        return;
    }
    stop_saver();
    if (!g_screen_off) screen_off_now();
}

int wm_idle_saver_pid(void) { return g_saver_pid; }

uint32_t wm_idle_seconds(void) {
    if (!g_last_input) return 0;   // not polled yet: this desktop just started
    uint64_t quiet = sys_ticks() - g_last_input;
    return (uint32_t)(quiet / TICKS_PER_SEC);
}

const char *wm_idle_saver_name(void) { return g_saver; }
int wm_idle_minutes(void) { return g_idle_minutes; }

int wm_idle_force_start(void) {
    if (g_saver_pid) return 1;
    // The settings may never have been read: nothing has changed the
    // generation on a machine where nobody has touched a setting, so the
    // adopt in wm_idle_poll() has not run.
    adopt_settings();
    // IT SKIPS THE WAIT, NOT THE SETTING. A timeout of zero means the
    // feature is off, and a lever that started a saver anyway would
    // leave "off" untestable -- which is the half of a setting most
    // likely to be wrong.
    if (!g_idle_minutes) return 0;
    start_saver();
    return 1;   // on its way: `gui idle` callers wait for the saver's window
}

void wm_idle_force_stop(void) {
    stop_saver();
    g_last_input = sys_ticks();
}

void wm_idle_adopt_saver(int pid) {
    if (pid <= 0) return;
    // ALREADY OURS -- the idle clock spawned it and is tracking it, so
    // the window it has just opened is the one we were waiting for.
    if (pid == g_saver_pid) return;
    // Somebody else's. Stop whatever we had, because two savers on
    // screen is not a state with a right answer, and take this one.
    stop_saver();
    g_saver_pid = pid;
    g_saver_adopted = 1;
    g_last_input = sys_ticks();   // it is on screen NOW, not in a minute
    forget_cursor();
    wm_logf("wm: adopted screensaver pid %d (started elsewhere)\n", pid);
}

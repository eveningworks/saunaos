#ifndef WM_WATCH_H
#define WM_WATCH_H

#include <stdint.h>

// What the compositor's config pollers compare, one counter per TOPIC,
// moved by events the kernel PUSHES (WIN_EV_FSWATCH, WIN_EV_SETTING)
// rather than by polling the disk.
//
// **THEY REPLACED sys_fs_generation(), ONE COUNTER FOR EVERY WRITE IN
// THE MACHINE.** Every frame it moved, the WM re-read its wallpaper,
// taskbar, shortcut and effect configs -- so a program writing to
// /var/tmp all day had the render loop reading /etc every frame, each
// read queuing for the filesystem lock behind that program's disk
// wait (0.6-1.7 s frames, measured). A counter here moves only when
// something the topic reads can have changed.
//
// A topic whose watch the kernel refused (an older kernel, a full table)
// FALLS BACK to the fs generation, logged once: slower under load, never
// stale.
enum wm_topic {
    WM_TOPIC_SETTINGS,   // any setting, from anywhere (WIN_EV_SETTING)
    WM_TOPIC_ETC,        // /etc's own files: a hand edit of a .conf
    WM_TOPIC_APPS,       // /usr/wm/applications -- the .desktop entries
    WM_TOPIC_DESKTOP,    // the Desktop folder (base/udirs.h) -- the icons on the desktop
    WM_TOPIC_EFFECTS,    // /etc/effects -- the effects' options
    WM_TOPIC_TRASH,      // <home>/.Trash/files -- the desktop's Recycle Bin picture
    WM_TOPIC_THUMBS,     // $XDG_CACHE_HOME/thumbnails -- the desktop's thumbnails, made
    // The recent-files list's folder (base/urecent.h) -- the jump lists'.
    // DIRECT: its counter moves at the event and starts no refresh, as
    // its one reader re-reads on a worker job of its own (wm_recent.c).
    WM_TOPIC_RECENT,
    // The person's halves of ETC and EFFECTS ($XDG_CONFIG_HOME, and its
    // effects/): never asked for alone -- wm_watch_gen() of ETC or
    // EFFECTS includes them, as a read of either file includes both.
    WM_TOPIC_USER_CONF,
    WM_TOPIC_USER_EFFECTS,
    WM_TOPIC_COUNT
};

// Registers the watches. After the compositor role is claimed: the
// kernel refuses anyone else.
void wm_watch_init(void);

// The event halves, from wm_client_handle_event().
void wm_watch_fired(int id);
void wm_watch_setting(void);

// The topic's counter, as PUBLISHED: it moves a refresh after the event,
// once the worker has re-read the config files the cache holds (wm_watch.c).
// Compare for equality only.
uint64_t wm_watch_gen(enum wm_topic t);
// The folder a topic watches, or NULL for an event; set by wm_watch_init().
const char *wm_watch_path(enum wm_topic t);

// Once a frame, before any config poller: takes a finished refresh and
// publishes, or starts one for counters that moved. wm_setting_generation()
// (wm_conf.h) is published by the same step.
void wm_watch_poll(void);

// Refreshes published since start, and the files the last one read.
void wm_watch_refresh_stats(unsigned long *refreshes, int *last_read);

// 1 once every change seen so far is PUBLISHED: no refresh in flight, and
// the settings registry's generation the one the pollers read. What
// `gui wait settings` decides, for a test that has just set one.
int wm_watch_settled(void);

// The sum a config poller reading SETTINGS and a hand-editable /etc
// file compares -- the usual pair.
static inline uint64_t wm_watch_config_gen(void) {
    return wm_watch_gen(WM_TOPIC_SETTINGS) + wm_watch_gen(WM_TOPIC_ETC);
}

#endif

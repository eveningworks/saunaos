// info.h -- GAME INFORMATION in the launcher (info.c): what /bin/gameinfo keeps of the LaunchBox Games Database
// (common/gameinfo.h), which game a program is, its pictures, and the card on Home that offers the download.
#ifndef RETROLAUNCHER_INFO_H
#define RETROLAUNCHER_INFO_H

#include "common/gameinfo.h"
#include "media/uimg.h"

struct uapp;
struct uui_herocard;

// The card's buttons' codes (its owner's), and the app its worker wakes, by posting `post`.
void rinfo_init(int go_code, int no_code, int post);
void rinfo_open(struct uapp *a);             // from on_open: until then nothing is fetched
void rinfo_end(void);                        // the program is closing: a download is stopped

int  rinfo_gen(void);                        // another number whenever a program may be another game than it was; 0: none kept
const struct ginfo_game *rinfo_at(int i);    // a game by its index, NULL for -1
const struct ginfo *rinfo_db(void);
// Which game `exe` is, an index or -1: the one the person said, else, when `automatic`, the one called `name`
// (ginfo_match(); `maker`: who the program says made it, "" when it does not).
int  rinfo_game(const char *exe, const char *name, const char *maker, int dos, int automatic);
void rinfo_choose(const char *exe, int id);  // the person says: a game's id, or 0: none of them. Kept
char *rinfo_about(int i);                    // its description; free() it. NULL: none

// Is game `i`'s picture (GINFO_*) here? *stamp is its own. Not here yet: it is asked for, once a run.
int  rinfo_picture(int i, int which, long long *stamp);
int  rinfo_picture_load(int i, int which, struct uimg *out);   // 0, or -1; uimg_free() it

// --- the card ---
struct uui_herocard *rinfo_card(void);
int  rinfo_card_shown(void);
void rinfo_offer(void);                      // the menu's: the card, though it was answered before
void rinfo_go(void);                         // its first button: Download, Cancel or Try again
void rinfo_not_now(void);                    // its second; kept
void rinfo_remove(void);                     // everything kept is deleted, and the card offers it again

// What the worker did since: from on_user, and from on_tick in case a post was lost.
enum { RINFO_CARD = 1, RINFO_PICTURES = 2, RINFO_GAMES = 4 };
int  rinfo_tick(void);

// --- "Which game is this?" (askgame.c) ---
// Asks what `exe` (called `name`) is, `now` chosen (-1 none); `done` hears a game's id, or 0 for none of them.
void raskgame_follow(void);                  // the games kept are others now: an open window looks again
void raskgame_open(struct uapp *a, const char *exe, const char *name, int dos, int now, void (*done)(const char *exe, int id));

#endif

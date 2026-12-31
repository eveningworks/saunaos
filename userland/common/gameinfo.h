// gameinfo.h -- WHAT IS KNOWN OF THE GAMES (the LaunchBox Games Database's MS-DOS and Windows 3.x part), kept on this
// machine: /bin/gameinfo downloads and writes it, Retro Launcher and gameinfo read it (docs/design/dos-design/window.md,
// "Game information").
//
// THE KEPT FILE, $XDG_DATA_HOME/gameinfo/games: a line "gameinfo 1 GAMES INDEX-BYTES", then a line per game with its
// fields between tabs, then every description end to end. The index is read whole; a description when it is shown.
#ifndef COMMON_GAMEINFO_H
#define COMMON_GAMEINFO_H

#include <stddef.h>

#define GINFO_HEAD "gameinfo 1"
#define GINFO_FIELDS 15                      // of a line, in struct ginfo_game's order

struct ginfo_game {
    int id;                                  // the database's own
    int dos;                                 // MS-DOS, else Windows 3.x
    const char *name, *alts;                 // `alts`: its other names, a '|' between
    const char *date;                        // "1996-01-29", "1996", or ""
    const char *developer, *publisher, *genres, *players;   // "" where it does not say
    int rating, votes;                       // out of 500; how many rated it
    const char *box, *shot;                  // its box's front and its title screen on the picture server, or ""
    long text_at, text_len;                  // its description, from the descriptions' start
};

struct ginfo_key { const char *key; int len, game, part; };   // ginfo_key(); `part`: only a piece of the name
struct ginfo {
    struct ginfo_game *game;
    int ngame, cap;
    struct ginfo_key *key;
    int nkey, key_cap;
    long text0;                              // where the descriptions start in the file
    char *index, *keys;                      // what all of it points into
};

char *ginfo_file(void);                      // the kept file; allocated, as the next is
enum { GINFO_BOX, GINFO_SHOT, GINFO_PICTURES };
char *ginfo_picture(int id, int which);      // its picture as kept, a QOI: there once it was fetched

int  ginfo_load(struct ginfo *g, const char *file);   // 0, or -1: not there, or not one of these
void ginfo_free(struct ginfo *g);
int  ginfo_by_id(const struct ginfo *g, int id);      // an index, or -1
// A game's description, or NULL. free() it.
char *ginfo_text(const struct ginfo *g, const char *file, const struct ginfo_game *e);

// A name as names are compared: lower case, no punctuation, no "(...)", no the/a/an, "IV" as "4". Its length, `out`
// holding GINFO_KEY_CAP(strlen(name)).
#define GINFO_KEY_CAP(n) ((n) * 5 + 1)       // '&' is " and "
int ginfo_key(const char *name, size_t n, char *out);

// THE GAME CALLED `name`, an index or -1: one of just that name, else one with it on one side of a ':' or " - ", else one
// that begins or ends with it, else the same but for its spaces. Of several, one for the same system, then the one most people rated.
// A program whose `maker` ("" when not known) is Microsoft is only a game of Microsoft's of just that name: what comes
// with Windows is called by everyday words, and Clock was taken for "Animated Clock".
int ginfo_match(const struct ginfo *g, const char *name, const char *maker, int dos);
// Every game with all of `query`'s words in one of its names, into `out` (room for g->ngame): the likest first. How many.
int ginfo_search(const struct ginfo *g, const char *query, int dos, int *out);

#endif

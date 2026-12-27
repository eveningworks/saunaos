// build.h -- the kept game information made from the LaunchBox Games Database's Metadata.zip (build.c).
#ifndef GAMEINFO_BUILD_H
#define GAMEINFO_BUILD_H

// Reads `zip` and writes what is kept (common/gameinfo.h) to `fd`. `progress`, or NULL, hears the XML's bytes read. The
// games kept, or -1 with `err` a sentence: `fd` then holds nothing of use. Opens `zip` alone, so it runs sandboxed.
int build_games(const char *zip, int fd, void (*progress)(unsigned long long done), char *err, int errcap);

#endif

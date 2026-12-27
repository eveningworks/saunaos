# gameinfo

**a `/bin` program.**

**Category:** Graphics and the desktop

## Synopsis

```
gameinfo [OPTION]... COMMAND [ARG]...
```

## Commands

- `update` -- download the LaunchBox Games Database (107 MB) and keep its
  MS-DOS and Windows 3.x games, about 8 MB. The download is deleted after.
- `find NAME` -- the games called something like NAME, the likest first:
  each one's ID, year, name and developer.
- `show NAME|ID` -- what is known of one game: system, date, developer,
  publisher, genre, players, rating, description.
- `picture ID:box|ID:shot...` -- fetch a game's box cover or title screen
  and print where it was put.
- `remove` -- delete everything kept, pictures too.

## Options

- `--from URL` -- fetch from this server instead, both `URL/Metadata.zip`
  and the pictures: a copy on the local network, or a test's.
- `-k`, `--insecure` -- do not check the server's certificate. A machine
  with no certificates in `/etc/ssl/certs` cannot check any.
- `--lines` -- say how far it is a line at a time, for a program to read:
  `downloading PERCENT DONE TOTAL`, `reading PERCENT DONE TOTAL`, then
  `ready GAMES` or `failed WHY`; for pictures `got SPEC` or `none SPEC`.
- `-h`, `--help` -- the options.

## Description

Keeps what the [LaunchBox Games Database](https://gamesdb.launchbox-app.com)
says of MS-DOS and Windows 3.x games in `~/.local/share/gameinfo`
(`$XDG_DATA_HOME`). Retro Launcher runs it when its Home card is answered
with Download, and shows the result on each game's page.

```
/$ gameinfo find day of the tentacle
1547    1993  Maniac Mansion: Day of the Tentacle, LucasArts Entertainment Company
/$ gameinfo show duke nukem 3d
Duke Nukem 3D (3791)

System     MS-DOS
Released   1996-01-29
...
```

**A NAME IS LOOKED UP ON THIS MACHINE.** Nothing says which games you
have until a picture is fetched: that asks the picture server for the one
game's file.

A name is compared without case, punctuation, `(...)` or "the", with IV
as 4; a game's other names count, and so does one side of a colon.

**IT READS WHAT IT DOWNLOADED SANDBOXED** (`pledge`/`unveil`,
`abi/sandbox_abi.h`): a child process reads the .zip with only that file
in view, and another decodes each picture with no file or socket at all.
The kept pictures are QOI, at most 300x380 (a box) or 640x480.

## Files

- `~/.local/share/gameinfo/games` -- the games kept.
- `~/.local/share/gameinfo/pictures/` -- `ID-box.qoi` and `ID-shot.qoi`.

## Exit status

`0` done, `1` nothing is called that, or it failed, `2` a usage error.

## See also

[`w16`](w16.md), which runs the games.

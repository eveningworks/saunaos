# hlpbroker

**a `/bin` program.**

**Category:** Services and the system

## Synopsis

    hlpbroker

## Description

Opens Help Viewer for a Windows 3.x program. It is not something to type:
`w16` starts one for every program it runs and gives it the read end of a
pipe as standard input, and `WinHelp()` writes a line down the other end.

A line is tab-separated fields: `OPEN`, then any of `-c` NUMBER (a
HELP_CONTEXT topic), `-k` KEYWORD (HELP_KEY) and `-m` MACRO
(HELP_COMMAND), then the absolute path of the help file; or `QUIT`
(HELP_QUIT), or `WINHELP`, the path of a program named `winhelp.exe`, an optional `-i`ID (letters) and the help file's path, which starts `w16` on Windows' own Help. A new `OPEN` or `WINHELP` closes the window this started before. A line
that is anything else is ignored. It exits when the pipe closes, and
leaves the window open.

It answers on its standard output, the write end of a second pipe `w16`
reads without blocking, so a program's `FindWindow` can wait for Help's
window to come and go as it can on Windows. Every `OPEN` and `WINHELP` line
is numbered from 1 in the order received (`QUIT` and ignored lines are not);
`CLOSED`, a tab and N says window N is gone -- at once for a line it refused
or a start that failed, otherwise when the window's process ends. A newer N
is the window still open.

It also saves the program's own **screen effect** (`docs/commands/w16.md`),
which `w16`'s sandbox keeps it from writing. The FIRST line is `PROGRAM`
and the program's absolute path, written by `w16` before its sandbox
closes and never taken again; a later `EFFECT` line with `off`,
`subtle`, `soft`, `classic` or `curved` (the CRT presets' words) sets
that program's `effect` and `crt_*` keys in `~/.config/win16/<program>.conf`,
and `custom` turns the effect on with the look the file already holds;
nothing else is written. A `SET` line, a key and its word (`SET`, tab,
`dos_speed`, tab, `486`) keeps what a DOS program's window changed -- its
menu bar, Alt+Enter, "Run with HIMEM only" -- for the keys a DOS window
owns alone: `scale`, `dos_speed`, `dos_sound`, `dos_sound2`, `dos_3d`, `dos_video`, `dos_memory`,
`dos_manager`, `dos_fullscreen`, `dos_fit`, `dos_lock`, `dos_steady` and `jit`, and only a word the key
takes. Any other key, a drive or a path, is refused and logged. A
`DEFAULT` line, a key and its word, keeps one for EVERY program in
`~/.config/win16.conf`: `dos_fps` alone (`on` or `off`, the DOS window's
frame-rate readout). A `DISC` line and a path asks `automountd` to mount a
disc image read-only for a DOS window changing its CD, which `automountd`
does for an unsandboxed asker only: refused (and answered at once, `DISC`,
tab, the errno, on its standard output) for a file that is no disc image,
or one `created` or `modified` since this process started -- an image a
taken-over `w16` wrote is never mounted with nobody choosing it. A
`FLOPPY` line and a path does the same for a FAT12/16 floppy image and
drive A:, by the same rules, but mounts it at `/media/w16-<pid>/<n>` --
the window's own folder, which its sandbox may write -- writable when the
person running the window may write the file; when the window ends (its
pipe closes) this unmounts every floppy there, so their last writes reach
the files, and the folder goes with the last.

It takes no options.

## Why it is a program

`w16` runs a Windows program in a sandbox that gives up spawning, because
the program is untrusted code on an emulated CPU and its F1 key must not
be a way to start anything. A window has to be opened, though, so the
right to do so is split off: this process starts before `w16`'s sandbox
closes, runs exactly one program (`/bin/wm/apps/hlpview`), and checks
the options it passes. A `w16` that has been taken over can open a help
file, change its own program's screen effect and window settings and the frame-rate readout's
one setting, and have a disc image older than itself mounted, and do no more -- not its drive C:,
not another program's settings -- the shape of OpenBSD's
privilege separation rather than a sandbox with a hole in it.

It is **not itself sandboxed**, and that is deliberate: a child inherits
its parent's promises and unveiled paths, so a broker that pledged would
start a viewer with no window. What keeps it harmless is how little it
does. The viewer pledges for itself before it reads a help file.

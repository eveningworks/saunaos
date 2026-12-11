# screenshot

**a `/bin` program.**

**Category:** Graphics and the desktop

## Synopsis

    screenshot [-w] [-r x,y,w,h] [-p] [-s] [-d seconds] [-f qoi|png] [path]

## Description

Writes a picture of the screen to a file. With no arguments it captures
the whole screen into
`/home/user/Pictures/Screenshots/shot-<YYYYMMDD-HHMMSS>.qoi` and prints the path it
chose; give it a path and it writes there and says nothing.

It is an ordinary program with no window of its own. It asks the
compositor for the pixels over the client channel, so it works from a
terminal window, from the physical console with the desktop running, and
over `telnet` on a machine whose screen nobody is looking at -- which is
what makes `tools/dev/remote.py screenshot` possible on the bare-metal
laptop.

## Options

- `-w`, `--window` -- capture the topmost window instead of the whole
  screen, chrome and all. "Topmost" rather than "focused" because the
  program asking is usually the focused one. (The Screenshot app lets
  you POINT at the window instead; a command has no pointer.)
- `-r`, `--region x,y,w,h` -- capture that rectangle, clamped to the
  screen. All four numbers are required; a partial rectangle is refused
  rather than completed with guesses.
- `-p`, `--pointer` -- draw the mouse pointer into the capture. Off by
  default, as `PrintScreen` is on Windows and `XGetImage` is under X11.
- `-s`, `--scanout` -- copy what the display is SHOWING, the buffer
  last presented, instead of rendering a fresh frame and copying the
  compositor's back buffer. For diagnosis: an ordinary capture repaints
  first, which repairs a fault in what reached the screen (a part of a
  window that was never presented) before it can be seen. Slower, since
  the display's memory is uncached. A hardware cursor is not in the
  buffer either way; `-p` draws it.
- `-d`, `--delay seconds` -- wait before capturing, so you can arrange
  the screen first. The wait happens before anything connects.
- `-f`, `--format qoi|png` -- which encoder to use. Otherwise it comes
  from the filename's extension, and from `qoi` for a generated name.

## Which format to use

`qoi` is the default because this system can open it again -- the Image
Viewer decodes QOI, and nothing here decodes PNG. `png` is for a picture
that is LEAVING the machine: a host, a browser, a bug report. Both are
lossless, and on a desktop screenshot both are roughly forty times
smaller than the raw pixels.

## What it deliberately does not do

It does not edit, annotate or scale. It does not put the image on the
clipboard -- the clipboard here carries files and text, so the Screenshot
app's Copy button copies the saved FILE (`docs/conventions/INDEX.md`).

And it cannot capture while a fullscreen program holds the display: that
program is drawing straight into the display's own buffers and the
compositor's frame is not what is on screen, so the answer is `a
fullscreen program has the display` rather than a picture of whatever
was there before.

**Only the desktop's own account may capture it** -- the person signed
in, root, and `remoted` (a remote desktop session); any other account's
`screenshot` is told `only the desktop's own account may capture it`,
and the compositor logs the refusal. A telnet login as the person
captures their desktop; one as somebody else does not.

## Exit status

0 on success. 1 with a sentence on stdout otherwise -- no desktop
running, a refusal from the compositor, or a file that could not be
written.

## See also

`lsdisplay` for what the screen actually is; the Screenshot overlay
(`/bin/wm/apps/screenshot`, or PrtSc) for a region you drag and resize,
a window you point at, a delay, and a card with Open / Copy / Folder /
Save as afterwards; `docs/conventions/INDEX.md` for how the
capture reaches a client at all.

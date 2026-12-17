# clipboardd

**a `/bin` program.**

**Category:** Services and the system

## Synopsis

    clipboardd

## Description

The system clipboard. It owns the shared page that every program copies
into and pastes out of, so text cut in one window can be pasted into
another.

It is a **service**, not something to type: `data/etc/services.d/clipboardd`
starts it at boot and init restarts it if it crashes. Run it by hand
only to see what it says.

**One per session.** init runs it as the account whose session is on,
and as `greeter` on the login screen, restarting it at each sign-in and
sign-out -- Windows keeps a clipboard per session the same way. The page
and its objects open only to that account's programs and to root's
(`SHM_USER`; `lsshm` shows `uid N`), so another account's process --
a telnet login, say -- has no clipboard to read. As it stops it wipes
the page, unlinks its objects and deletes the account's pictures, and
says `clipboardd: the session's clipboard cleared`: what one person
copied is never there for the next.

It takes no options.

A copied picture is a file, not bytes in the page: the program that
copies writes it as QOI under `/tmp/clipboard-<uid>/` -- the account's
own folder, mode 0700, which `clipboardd` makes and refuses (as each
copier does) when someone else owns that name -- and the page names it.
Once a second, `clipboardd` deletes the files there that the page no
longer names and that are more than ten seconds old (a `.part` left by a
copier that died, after a minute).

## Why it is a program and not part of the kernel

The clipboard used to be a buffer inside `kernel/proc/win_server.c`, <!-- path-ok: history -->
reached by a syscall. That put untrusted user data, and a piece of
desktop policy -- what a clipboard is, what a cut means, how big one
may be -- in ring 0. Every system that has thought about it puts the
clipboard in userspace: macOS has `pboard`, Android's `ClipboardManager`
lives in `system_server`, and Windows' copy-into-system-memory design is
the outlier that sat in `win32k.sys` and has been moving out ever since.

The one argument for the kernel was **lifetime**: a clipboard that the
compositor owned would be emptied by a Force Quit, and this desktop kills
its compositor on purpose. Putting it in a *supervised service* answers
that -- the clipboard outlives every program that copied into it, and it
outlives the compositor, which is the case that mattered.

**It does NOT outlive this daemon.** A restart creates a fresh page and
zeroes it, so a `clipboardd` crash empties the clipboard -- and the
history, all but its pinned entries, which are files. That is
honest rather than ideal: making it survive means writing the contents
somewhere that is not this process's memory, and nothing has asked for
a clipboard that survives a reboot either. `Restart=always` keeps the
window small; a crash here is the same class of event as the X server
dying, which loses your clipboard too.

## What it does, which is less than a server

It does **not carry bytes**. Clients read and write the page themselves
(`userland/libs/media/uclip.h`), so a paste costs no syscall and no context
switch, and a program that greys out its Paste item can watch the
serial for nothing. This daemon:

- **creates the page and owns its lifetime**, which is the whole reason
  the clipboard survives every program exiting;
- **makes an object for a copy too large for the page**, on request
  over its channel `clipboard/ctl`, sized to the copy: the copier fills
  it and commits the page naming it, and a paste maps it rather than
  copying it. Made by the daemon, the object outlives the copier, and
  the daemon unlinks it once no page and no history entry names it. One not named yet is a
  copy in flight and is kept -- one per program -- until that program
  asks for another or its channel closes. The memory is the daemon's,
  so a copy is not charged to the program that made it;
- **breaks a lock whose owner died**, and says so in the log. If the
  page was mid-update when that happened the clipboard is emptied
  rather than left as half of something.
- **keeps the history** Super+V lists (below) -- the one place it holds
  bytes of its own.

That is the opposite of X11 and Wayland, where the *source* program
keeps the bytes and serves them on demand -- which is exactly why
closing the window you copied from loses your clipboard there, and why
every desktop ships a clipboard manager to work around it.

## How a program finds it

There are no unix sockets here, so the rendezvous is a **name**: the
shared-memory object `clipboard`. There is no separate beacon -- opening
it either works, or the service is not running. Everything else it
names is under `clipboard/`: the channel `clipboard/ctl` and each large
copy's object `clipboard/<n>`, which `lsshm` lists. So one
`unveil("shm:clipboard", ...)` gives a sandboxed program the whole
clipboard and nothing else.

A program calling `uclip_load()` with no service running gets an **empty
clipboard, not an error**, and `uclip_set_text()` returns 0. That is a
real state on a machine booted with the service disabled, and a program
should say so rather than let a Copy do nothing silently.

## The history: Super+V

Every copy is **kept**: the last 25, and every one pinned, newest first
-- Windows' Clipboard User Service in shape, the compositor showing what
the service holds. Super+V opens the emoji panel on its Clipboard tab,
and a pick goes back on the clipboard and is pasted into the focused
window.

- **How a copy is seen.** Each copier wakes the page's serial as it
  commits, and a thread here parks on that word, so a copy is kept
  however soon the next one follows -- as long as this daemon runs
  before the next copy lands; two copies inside the same instant keep
  the second.
- **What is kept is the payload by reference** where one exists: a large
  copy's object is held rather than copied, and a picture's file is
  spared by the sweep while an entry names it. A copy up to the page's
  64 KiB is copied. A copy over 4 MiB is not kept (Windows' rule). The
  same copy again moves the old entry to the top instead of listing it
  twice.
- **The summaries are the object `cliphist`** -- each entry's kind, size,
  when, the copier's program name and its first bytes -- which the
  compositor reads to draw the list. It is **not** under `clipboard/`, on
  purpose: a sandbox's `unveil("shm:clipboard")` reaches the clipboard
  and must not reach past copies.
- **Requests**, over `clipboard/ctl` like an object's: put entry *id*
  back on the clipboard (always as a copy -- a cut of files pasted twice
  would find them moved), forget it, pin or unpin it, forget every
  unpinned one. Only **the compositor** (`/bin/wm/system/toywm`), or
  root's process with no pledge, may ask; any other gets EPERM -- an
  unveil does not show in a process's record, so its program decides.
- **A pin is a file**, `~/.local/share/clipboard/<id>-<when>.pin` (a
  picture's pixels beside it as `.qoi`), loaded at start, so it outlives
  the session and a restart. Clear all keeps pins, as on Windows.

The rest of the history is RAM, and goes with the session like the
clipboard.

## Three kinds, declared and never sniffed

| Kind | Payload |
|---|---|
| files | `count` NUL-terminated absolute paths |
| text | one NUL-terminated run, `count` 1 |
| picture | the path of its QOI file in `/tmp/clipboard-<uid>/`, `count` 1 |

The copier states its kind and the paster asks (`uclip_kind()`);
`uclip_text()` answers NULL for anything that is not text, which is what
stops a path being pasted into a document as a line of text. There is no
format negotiation: X11 and Wayland need one because the *source* keeps
the data and can render several types on demand, and here the payload is
already a copy.

A **cut** is a promise to move, and it applies to files only -- a paste
is what moves them, as in Explorer and Dolphin. Text has no source left
to move once the page holds a copy, so a program cutting text deletes
its own selection and copies.

## Limits

None but memory, as on Windows. A copy up to 64 KiB is written into
the page itself; a larger one goes into its object, and the daemon logs
any object over 64 MiB (`clipboardd: pid N copies M MiB`), since the
memory stays taken until something replaces it. A copy that cannot be
made -- no memory, or the daemon gone -- is **refused with a message**,
never truncated: half a cut set pasted is files silently left behind,
and half a paragraph is worse than none.

The drag slot, which carries a drag's files beside the clipboard, works
the same way: 8 KiB in the page, a larger drag in an object of its own,
kept while the slot names it.

## See also

`soundd` is the same shape for audio: a ring-3 service owning a
resource the kernel used to hand out directly.

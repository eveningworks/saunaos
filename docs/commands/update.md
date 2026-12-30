# update

**a `/bin` program.**

**Category:** System administration

## Synopsis

    update [-n] [-y] [-v...] [--verify] [--from URL] [--go-back]
      or:  update --server [URL] | --channel [NAME] | --channels | --log

## Options

- *(none)* -- check, show what is new, ask `Install the update? [Y/n]`,
  then download and install.
- `-n`, `--check` -- check and list what differs; install nothing.
- `--verify` -- read every file to compare it, instead of trusting the
  stat cache (below) -- rsync's `--checksum`. Without `-n` it then
  installs whatever differs, which repairs a damaged file.
- `-y`, `--yes` -- install without asking. **Needed when there is no
  terminal to ask on** (a script, `remote.py exec`, output redirected to
  a file): `update` then refuses with `no terminal to ask -- add -y to
  install`, as dnf does, rather than install unasked.
- `-v`, `--verbose` -- say more; give it up to three times:
  - `-v` -- each decision: the server, the counts, each `/etc` file kept,
    and the whole list of files;
  - `-vv` -- one line per file fetched or removed, which is everything
    `/var/log/update.log` holds;
  - `-vvv` -- also each request (`GET <url> -> 200`) and each file found
    different (`here 72 bytes, shipped 73 -> fetch`), on the screen only.
- `--from URL` -- use this CHANNEL'S address (`http://<host>:8080/dev`)
  for this run only; the server's list is not consulted.
- `--go-back` -- install the channel's build even though it is OLDER than
  this machine's (see Channels, below).
- `--server` -- print the server address and the recently used ones.
- `--server URL` -- set it (the `update.server` setting, also on
  System Settings' Updates page) and add it to the recent list.
- `--channels` -- list the server's channels, the one in use marked `*`,
  with each one's version, date and description, `[default]` and
  `[internal]`.
- `--channel` -- print the channel this machine follows.
- `--channel NAME` -- follow that one (the `update.channel` setting);
  `--channel default` follows the server's default again. A name the
  server does not list is refused.
- `--log` -- print the last run's log, `/var/log/update.log`.
- `-h`, `--help` -- the options, in short.

Exit status: 0 done or already up to date, 1 failed, refused or
answered no, 2 bad usage.

## Description

`/bin/update` brings this machine up to date from an **update server**:
a static HTTP server carrying a manifest of files and their checksums,
which `tools/dev/update_server.py` runs on the development host. The machine
PULLS; nothing listens on it. Software's **Updates** page
(`software --updates`, Start > System > Updates) is the same engine with a
progress bar.

    $ update
    Checking for updates... done
    SaunaOS 0.7.0-dev is available (built 2026-11-24 16:15, channel main)
    This machine has 0.6.0 (built 2026-11-24 13:33)

    What's new
      Fixed
      - Boot Manager asks whether to save unsaved changes when it is
        closed, at a restart or shutdown too, instead of silently
        refusing to close.

    16 files to download, 6.1M. The kernel is one: restart to finish.
    5 files in /etc you changed are kept (update -v names them).

    Install the update? [Y/n] y

    Downloading  [=========================>       ]  78% 4.8M/6.1M 1.9M/s eta 1s
    Installing  staged for the restart
    Updated to 0.7.0-dev. Restart to finish: reboot

The bar is drawn only on a terminal; without one the run says
`Downloading and installing... done`. A problem -- a failed download, a
refusal -- is printed whatever `-v` says. **The log is always whole**:
every run writes `/var/log/update.log` at `-vv`'s detail, and `update
--log` prints it.

Run over `tools/dev/remote.py update` it is `update -y -vv`, its output
kept in a file on the machine.

## What's new

When something differs, `update --check` (and `update`) print the
server's **release notes** before the question -- only the ones NEWER than this
machine's build, as apt-listchanges cuts a changelog at the installed
version -- wrapped to the terminal:

    What's new
      Since this machine's build of 2026-10-02 12:51:

      New
      - When a program crashes you get a notice, then a dialog ...

      Fixed
      - Force-quitting System Update while it checked could freeze the
        desktop.

      Under the hood -- 2 changes you won't see: Sound 1, Desktop 1

      Sound
      - The sound path is 32 bits wide, so a 24-bit file reaches a
        24-bit card whole.

      Desktop
      - Say so when a buffer is taken back unreleased

This machine's build is the `# commit` of the manifest it last applied
(`/var/lib/update/installed`), or the commit `/bin/update` itself was
built from when there is no record yet. The notes are the commits'
`Release-note:` lines, or a `refs/notes/release` git note added later
(`docs/conventions/build.md`). A change to the OS that nobody sees is
listed under **Under the hood**, by area -- folded behind one row in the
window, printed open here -- and a commit that is not the OS's (docs,
tools, tests) is not shown at all. A server with no notes -- a build published before
they existed -- prints none, and that is not an error. The System
Update window shows the same text on its **What's new** tab, before and
after an install.

## What decides that a file changed

**Size and crc32, never dates.** A machine whose clock is wrong would
otherwise refuse every update or take every one.

**A file is read only when it may have changed.** Reading every file's
crc is most of a check's time, so `/var/lib/update/statcache` keeps each
compared file's crc with the size, modification time and inode it had
when read -- git's index, rsync's quick check. A file whose three still
match is not read again; one written within a second of the cache itself
is read anyway (git's racy rule). A file's time is matched for equality,
and the racy rule compares two of the filesystem's own times, so a wrong
clock can only make a check read more. What it
cannot see is a file rewritten in place at the same size with its time
set back: `update --verify`, or the Updates page's **Verify all files**,
reads everything. Deleting the file does the same once.

**`/etc` and `/home` follow dpkg's conffile rule.** A file there that
is absent is installed. One that a release CHANGED is replaced only
while it still has the crc the last update shipped -- nobody edited it.
One edited here is **kept**, the run says
`<path>: changed on this machine -- kept`, and the shipped version is
fetched to `/var/lib/update/new<path>` to compare by hand. Not beside
it, as rpm's `.rpmnew` is: init loads every file in `/etc/services.d`,
so a second copy there would start the service twice. A machine that has
never been updated tells an edit by the record its image came with.
`/etc/os-release` is the exception: it names the build that is installed,
so every update replaces it.

**A file REMOVED here stays removed** -- dpkg's rule for a deleted
conffile. An `/etc` file the last applied update listed and this machine
no longer has was taken away on purpose (a `service disable` is a delete
of `/etc/services.d/<name>`), so it is not reinstalled: the run says
`<path>: removed on this machine -- not reinstalled`.

**A file a release stops shipping is removed** -- dpkg's rule. Each
successful run keeps the manifest it applied in
`/var/lib/update/installed`, after a `# from <channel address>` line
that `component add` goes back to; the next run removes what that listed and
the new one does not, from the managed trees only (`/bin`, `/lib`,
`/usr`, `/tests`, `/install`), and only while the
file still has the crc it was shipped with. A file edited here is kept
and the log says so; a file no manifest listed is never touched. The record
a fresh image carries lists its `/etc` and `/home` files alone, so a first
update removes nothing. A stale library waits for the restart like a
changed one.

**An optional component removed here stays removed.** Each manifest
line names the component that holds it (`component=<id>`); the lines of
one `component remove`d are neither compared nor fetched -- `component
demos: removed on this machine -- its 233 files left out` -- and are
never stale either. A manifest from an older server, with no such tags,
is read against the machine's own definitions in
`/usr/share/components`. A removed component the new build no longer
has is dropped from `/var/lib/update/components` once the update is
applied. `component add` brings one back (`docs/commands/component.md`).

## When it waits for a restart

Everything is **downloaded and verified first**, as `<path>.upd`, so a
failed or cancelled download changes nothing. Then:

- **No library and no kernel in the set**: each file is renamed over
  its target, atomically (`SYS_RENAME2`). A program is read whole when it
  starts, so replacing one under a running copy is safe.
- **Any `/lib` file, or the kernel**: the files stay as `.upd` and are
  listed in `/var/lib/update/pending`; the kernel renames them into place
  at the **next soft restart** (`reboot --soft`, the Updates page's Restart
  now) or boot, before anything starts. A running program pages its
  libraries in by path, so replacing one live would mix old code and
  new -- Windows applies in-use files at boot for the same reason.
  A soft restart restarts every program but not the machine; a new
  KERNEL, or a replaced module that is loaded, needs the machine, and
  `update` then writes `/var/lib/update/reboot-required`, which makes
  `reboot --soft` restart the machine instead.

A program installed live keeps running the old version until it is
started again: the Updates page lists those under **Still running the old
version**, each
with its own Restart (`docs/design/update-design.md`).

**The kernel** is downloaded to `/var/lib/update/kernel.upd` on the
root, checked, then copied into `/boot` -- which is writable only for
that copy and two renames -- with the running one kept as `kernel.old`,
the GRUB rescue entry *SaunaOS (previous kernel)*. **After a rescue boot
the running kernel IS `kernel.old`**: GRUB says so with the entry's
`kernel=previous` word (`docs/reference/boot-flags.md`), and `update` then keeps
`kernel.old` and replaces only `kernel.bin`, the kernel that failed. The
first kernel install on a machine whose `grub.cfg` predates this adds the
word and `set fallback=` (the previous-kernel entry), so a `kernel.bin`
that GRUB cannot load -- missing after a power cut mid-swap -- boots
`kernel.old` with nobody at the menu. A kernel that loads and then
panics still needs a person at the menu.

So `update` **refuses to install anything** while GRUB could not offer
the previous kernel: `/boot/grub/grub.cfg` has `set timeout=0` (no menu)
or a timeout that is not a plain number, or has no entry booting
`kernel.old`. A VM built with plain `make iso` has no menu; `make iso
MENU=1` gives it one. `install` gives every target a 5-second one; a
machine installed before it did needs `bootcfg timeout 3` once. The
gzipped kernel is sent instead of the ELF when this machine's GRUB
records `gzio` (`/boot/grub/core.modules`, `docs/commands/install.md`).

**A newer boot loader is said, never written.** An update replaces files
and the kernel, never GRUB's core image -- the one write that decides
whether the machine boots. When the staged boot loader differs from this
disk's, the run ends with

    A newer boot loader is staged (adds videoinfo, GRUB 2.12-1 -> 2.16-1.1) -- `install --bootloader confirm` writes it.

"different" in place of "newer" when the staged GRUB is older or drops a
module (a channel gone back), and on a disk with no record of its GRUB at
all, `This disk's boot loader may be out of date (nothing records
what it carries) ...`. When the update waits for a restart, the payload
in `/install` waits with it, so the line says the boot loader "comes with
this update" and is written "after the restart" -- `install
--bootloader` refuses until then rather than write the old core. The
Updates page offers the same as a bar with its own button.

**Room is checked before anything is fetched**: each volume needs the
new files' whole size free beside the old ones (`/boot` the new
kernel's, less the `kernel.old` it replaces), or the run stops with
`not enough room on /boot: ...`. **One run at a time**: a second
`update` -- or Software updating or adding a component -- while
one runs is refused, naming its pid (a lock on `/var/lib/update/lock`,
dropped when that run exits however it ends).

A second `update` before the restart says an update is already staged
and installs nothing. A boot that cannot apply the list whole -- a line
that fails, or a list cut short by a power cut mid-write -- sets it aside
as `/var/lib/update/pending.failed` for you to read, rather than keeping
it (which blocked every later update); the next `update` compares every
file again and stages whatever is still wrong.

**What a server may name** is bounded, since it is not authenticated: a
path with a control character, an empty or `.` component, `..`, or a
trailing slash is refused, and so is anything under `/boot` but the
kernel.

## Channels: one address, the server's own list

A machine names the SERVER (`update.server`, `http://<host>:8080`) and
follows one of the channels it lists (`update.channel`; empty is the
server's default). `GET <server>/channels` is that list. The development
host runs `tools/dev/update_server.py` as a systemd user service
(`--install-service` sets it up) on port 8080, with three:

| Channel | What it serves |
|---|---|
| `release` | released versions only: a `main` build PROMOTED, never rebuilt |
| `main` | the last build somebody PUBLISHED after its tests (the default) |
| `dev` | the checkout's latest `make iso`, live, before any gate -- `internal` |

`dev` is marked internal: a development build lists it, a released one
only when `update.show_internal` is on. An address from before the list
that names one channel (`http://<host>:8080/stable`) is split into the
server and that channel the first time it is used; `/stable` still
answers as `main` for a machine whose updater predates the list, and a
server without a list is used as one channel, as before.

**A channel BEHIND this machine is not installed silently.** When the
channel's build is older than the one this machine last installed (by
version, then by build date), `update` says so and changes nothing;
`--go-back` installs it -- only the files that differ, `/etc` and `/home`
kept as always. The Updates page asks the same question when
such a channel is chosen: go back now, or wait until it passes this
build. Its Change channel... list says, for each channel, whether its
newest build is newer than this machine's, the same, or older, with the
build's date and time; Change server... has a Test that asks an address
for its channel list without saving anything.

    update --channels
    update --channel release
    update --go-back -y

A build reaches `main` only when it is published, after its tests, and
`release` only when a published one is promoted:

    python3 tools/dev/update_server.py --publish                  # this build -> main
    python3 tools/dev/update_server.py --list                     # M = main, R = release
    python3 tools/dev/update_server.py --promote <name>           # roll main back or forward
    python3 tools/dev/update_server.py --promote <name> --to release

A publish is a COPY (under `~/.local/share/saunaos/updates`), its
unchanged files HARD-LINKED to the build before it, so rebuilding the
checkout never changes what `main` serves, and it is
refused unless `tools/runners/preflight.sh` passed on exactly this tree
(`--force` overrides). `dev` refuses (503) while `seed/sync` is older
than the build or a `make iso` is still writing it, so a machine cannot
install the previous build, or half of the next one, by accident; an
error from the server is printed with its reason.

## What it is not

**Not authenticated.** The crc32 proves a file arrived intact, not who
built it: anyone who can answer on the server's address can install
anything. Use it on a network you trust.

**Not a package manager** -- no packages, no dependencies, no removal.

**Not atomic as a whole.** Each file is replaced atomically; a machine
that loses power while the list is being applied at boot finishes it on
the boot after (the list is idempotent), but a power cut during a live
install leaves some files new and some old.

## See also

`docs/design/update-design.md` for the design, `tools/dev/update_server.py` for
the server (`docs/tools/dev.md`), `reboot` to finish a staged update, `sum` for the checksums
it compares, `component` for the optional components.

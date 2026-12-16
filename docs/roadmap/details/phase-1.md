# Roadmap details: Phase 1 -- the system runs itself

The long form of the open items in [roadmap.md](../roadmap.md)'s **Phase 1 -- the system runs itself**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.


## Service descriptors under `/usr/share/services`; `/etc/services.d` only on/off and key overrides -- systemd's `.wants` and drop-ins

Put on the roadmap 2026-12-16, the same question as the settings
declarations' move (c4afee64b; `docs/decisions/storage.md`, "Settings
declarations: a file per namespace, under /usr/share"). Today a service
that is ON is a full copy of its descriptor in `/etc/services.d`, and
`/usr/share/services` holds every descriptor for `service enable` to
copy (`docs/decisions/shell.md`). So a descriptor is the machine's whole
file once installed: System Update replaces it only while it is
unedited (dpkg's conffile rule, `userland/common/upd.c`), one changed key
freezes the rest against every later update (the shipped version lands in
the staging folder beside it), and `remote.py flash` never sends a changed
descriptor at all, `/etc` being new-files-only -- the `Rights=`/`Sandbox=`
lines of 2026-12-11 among them.

systemd's shape: every unit under `/usr/lib/systemd/system`; ON is a
symlink in `/etc/systemd/system/<target>.wants/`; a local change is a
drop-in `/etc/systemd/system/<unit>.d/*.conf` overriding keys, so the
unit itself keeps updating. The SaunaOS version: init reads the
descriptor from `/usr/share/services`, ON is a line (or an empty file)
in `/etc/services.d`, and a key-level override layers over it the way
`/etc/settings.d` now layers over `/usr/share/settings`. Touches init's
descriptor reader, `service enable/disable`, the updater's conffile rows
for `/etc/services.d`, the Makefile's two seed loops and the docs that
call `/etc/services.d` the descriptors' home.

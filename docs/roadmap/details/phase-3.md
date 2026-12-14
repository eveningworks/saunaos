# Roadmap details: Phase 3 -- the process model

The long form of the open items in [roadmap.md](../roadmap.md)'s **Phase 3 -- the process model**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.

### Multi-user & file permissions

**`docs/design/users-design.md` is the plan now** (four stages, picked
2026-11-23), and stage A -- identity, nothing enforced -- is BUILT
(2026-11-24): a process carries a uid, gids and groups (`SYS_GETCRED`),
`/etc/passwd` and `/etc/group` ship root and `user`, init's `User=` runs
the desktop and the shells as `user`, and `id`, `whoami`, `ps --user`
and Task Manager show it. No file has an owner yet. The rough breakdown
below predates the design and is kept for its notes:

- A minimal user/group model -- DONE as stage A: the real `/etc/passwd`
  and `/etc/group`, read by `<pwd.h>`/`<grp.h>`, because ported programs
  parse them.
- Per-file owner + permission bits -- on TFS3 the inode already
  RESERVES the room (bytes 92-95, earmarked uid u16 + mode u16 at
  TFS3: an inode layer), so filling it is not even a format bump; TFS2 would
  need a record-layout version bump and is the awkward case, probably
  answered with "permissions are a TFS3 feature" + a caps bit.
- Permission checks in `fs_ops` calls -- `vfs.c`'s dispatch layer is the
  natural enforcement point (one place, every backend benefits), rather
  than duplicating checks in `tfs.c`.
- A login prompt -- even if the default (and only) account needs no
  password yet, having the concept in place makes every later step of
  this milestone meaningful instead of theoretical.

### The other daemons off root -- soundd, logd, netheal, snddrv, automountd, kdfiled (users stage E)

Stage E (`docs/design/users-design.md`) moved the network's daemons to
their own accounts, `remoted` among them (the compositor brokering the
clipboard, `docs/decisions/kernel-processes.md`); each of these still
needs something only root has:

- **soundd** opens every client's private audio ring by name, which only
  root may (`kernel/mm/shm.c`). Either clients grant soundd's pid their
  ring, or -- PipeWire's shape -- the mixer runs in each person's session.
- **logd** clears `kernel.panic_record` after saving it, a root setting;
  `/var/log` would be its home.
- **netheal** reboots the machine (a seat row) and writes
  `/var/lib/netheal`.
- **snddrv** claims a PCI device (`dev_claim.c` asks for root): a
  `device` right, scoped to the device it binds.
- **automountd** and **kdfiled** mount and unmount: `automountd` fits
  the `mount` right as it is (`/media/`); `kdfiled` mounts elsewhere.

None of them parses input from the network, which is why they waited.

### Meltdown/Spectre mitigations (KPTI, retpolines), or a written decision -- the ASUS's Broadwell lets ring 3 read the kernel

Put on the roadmap 2026-10-06 (not scheduled). Every address space shares the kernel's mapping
(`vmm.c`: PML4 entry 0), so on a CPU affected by Meltdown -- every Intel
core before Coffee Lake's refresh, the ASUS's Broadwell included -- a
ring-3 program can read kernel memory speculatively, which voids what
KASLR and SMAP promise there. Linux answers with PTI (a second, user
page table carrying only the entry stubs; PCID keeps the switch cheap)
and retpolines or IBRS for Spectre v2; Windows with KVA Shadow. Nothing
in the tree does either -- `cpu_features.h` only names the CPUID bits.
Until there is more than one user the attacker is already the owner, so
this lands with the user model -- except that a SANDBOXED process (the
browser's engine, since 2026-10-16) is an attacker who is not the owner,
and on such a CPU it can still read kernel memory; the honest alternative is a decision in
`docs/decisions/` saying why not, and what that leaves exposed.


## Multi-user & file permissions

*Wants the TFS3 inode layer's inode layer first -- per-file owner/mode bits
belong on an inode, not on a path-keyed record.*

- [ ] **`service start`/`stop` and Task Manager's Services page reach init
  as any account -- gate them through privd.** Found building stage B
  (2026-11-24): init's control channel (`base/uinitctl.h`) answers START
  and STOP from whoever connects, so `user` -- and a telnet shell -- can
  stop `netd`. systemd asks polkit for `manage-units`. The shape here: init
  refuses both from euid != 0 (`-EPERM`), `sudo service stop netd` works,
  and Task Manager's Services page asks privd for a new `service` action.
  Shutting down stays the seat's.

- [ ] **A memory limit for the other parsers of untrusted input.** The
  Web Browser's engine takes `RLIMIT_DATA` from the app's `--memory`
  before its sandbox (`utils/webcontent/webcontent.c`); `/bin/fontd` and `/bin/thumb`
  parse hostile files too and take none, and a service has no way to be
  given one. systemd's `MemoryMax=` is a cgroup; here the line in
  `services.d` would be `setrlimit()` in the child before its exec,
  which init can do because it spawns it.

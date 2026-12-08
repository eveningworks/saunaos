# Storage, the filesystem, and /etc

The block layer, TFS3, the VFS, and the settings/config registry that
lives on top of `/etc`.

These are the conventions indexed by headline in
`docs/conventions/INDEX.md` but not carried in full there -- the index
holds the rule and this file holds the reasoning and the trap. **The
headline of every entry here also appears in that index**, so a session
can see the warning without loading the body; come here when you are
actually working in this area, or when a headline there tells you
something you did not know. CLAUDE.md itself carries only the
conventions that fire UNANNOUNCED.

Same bar as `docs/decisions.md`: an entry earns its length from the
INVARIANT (what must stay true) and the TRAP (what breaks if you edit
this the obvious way), not from how much history it accumulated.

---

- **ASK FOR A SCRATCH PATH, NEVER SPELL ONE: `tmppath(buf, sizeof buf,
  TMP_VOLATILE | TMP_PERSISTENT, "name")`** (`api/tmppath.h`, and
  `utest_path()` in ring 3 when a path is wanted in one expression).
  Both directories are SETTINGS -- `storage.tmpdir` and
  `storage.vartmpdir` -- and the same registry answers in both rings, so
  a KTEST and a ring-3 program cannot disagree about where scratch is.
  Three things follow. A literal is now a BUG rather than a shortcut: it
  keeps working on a default machine and silently ignores the setting on
  any other. **A path built at runtime cannot be concatenated with a
  literal**, so `PATH "/child"` becomes an argument
  (`PROBE_UNDER("/child")`) -- that conversion is most of what adopting
  this costs. And a service descriptor says **`%T`** or **`%V`**, which
  init expands: systemd's own letters for these two categories.
- **`/tmp` IS IN RAM AND `/var/tmp` IS THE DISK, AND PICKING THE WRONG
  ONE FAILS SILENTLY.** The `tmpfs` service mounts a ramfs over `/tmp` at
  boot (`data/etc/services.d/tmpfs`), so it is fast, capped and gone on
  the next boot. `/var/tmp` is the FHS's other half: scratch that must
  SURVIVE and must be REAL STORAGE. Two things belong there and get a
  plausible wrong answer from `/tmp` rather than an error -- **anything
  measuring the disk** (`diskbench`, Disk Benchmark, the shell's
  `stress`, and the KTESTs that assert what the DEVICE did, six of which
  were quietly relying on `/tmp` being a disk), and **anything expected
  to be there next boot** (`remote.py`'s sync checksums). Runtime state
  is a third place again: `/run`, where init's control file and status
  live, because init's own channel cannot sit under a filesystem one of
  init's services mounts.
- **A RAMFS MOUNT'S SIZE HAS THREE SOURCES, MOST SPECIFIC FIRST**:
  `mount -o size=`, then `storage.ramfs_size`, then half of free memory.
  **The setting's default MUST stay 0**, which is what selects the last
  one -- a diskless boot mounts its ROOT ramfs from `fs_init()`, before
  `/etc` is readable and before `storage_config_init()` runs, so
  whatever is compiled in as the default is what that root gets. A
  non-zero default would silently shrink a diskless root to a
  `/tmp`-sized cap. The kernel log names the source that decided, which
  is how you tell the three apart without reading any of this.
- **THE CURRENT DIRECTORY IS THE KERNEL'S, and every path syscall
  resolves against it.** `struct sched_cwd` in the process slot beside
  `struct sched_heap` (`api/scheduler.h`), reached by `SYS_CHDIR`/
  `SYS_GETCWD`, INHERITED across `SYS_SPAWN`, starting at `/`. A
  `char cwd[]` per shell broke the moment a filesystem command became a
  `/bin` program, because `SYS_SPAWN` passes its argument string
  VERBATIM: `mkdir docs` typed in `/tmp` created `/docs`, silently,
  exiting 0. Three things to know. **`open`, `unlink` and `listdir`
  resolve too**, through the same `resolve_user_path()` in
  `kernel/fs/fs_syscalls.c` -- an absolute path is unchanged by
  resolution, so nothing that already worked behaves differently.
  **AND SO DO `SYS_SPAWN` AND `SYS_EXEC`, which for a long time did
  NOT**: they copied the program's path raw, so `./prog` was looked up
  from the ROOT and failed from the very directory holding it. A shell
  answers a failed exec by trying the file as a SCRIPT, so the symptom
  was `Syntax error: ")" unexpected` from a perfectly good ELF rather
  than anything mentioning the path. The helper is shared now, declared
  in `kernel/include/kernel/syscalls.h`; a syscall that takes a path and does not call
  it is the bug.
  **`tosh` no longer resolves anything**: `k_path_resolve()` handles
  `..` and `.` below the syscall where every caller reaches it. And
  **`getcwd` REFUSES rather than truncating** -- a shortened path names
  a different directory.
- **Six filesystem syscalls exist**: `SYS_MKDIR`, `SYS_RENAME`,
  `SYS_TRUNCATE`, `SYS_STAT`, `SYS_LINK`, `SYS_SYNC`, with `/bin/mkdir`,
  `rm`, `mv`, `ln`, `stat`, `truncate`, `touch`, `sync` and `df` as
  programs over them. Two conventions they set. **A handler checks what
  it CAN distinguish before falling back to `-EIO`** -- `fs_mkdir()`
  returns one 0 for three different reasons, so the handler tests
  existence itself and says `-EEXIST`. And **a small `/bin` command
  prints its errors through `userland/libs/base/cmd.h`**
  (`cmd_fail`/`cmd_usage`), which writes to STDOUT and not stderr --
  chosen when fd 2 was the kernel log for every process. It is now the
  terminal's wherever there is one, so flipping is one line in one
  file; what holds it is that services include the header too, and
  their failures would move out of `log -u <name>` (the header says so).
- **The disk has a WRITE-BACK CACHE, and its flush can fail**
  (`kernel/drivers/ata_cache.c`, under `ata_read_sectors()`/
  `ata_write_sectors()` rather than in the block layer -- TFS2 and
  `partition.c` bypass the block layer, and a bypass past a write-back
  cache is a silent correctness hole in both directions). The
  consequence that matters: a write that returned success can be refused
  LATER, at the flush, so `blkdev_flush()`, `ata_flush_now()` and the block
  device's flush op all RETURN A STATUS and TFS3's `txn_commit()` checks
  it -- barrier 1 failing ABANDONS the transaction rather than
  overwriting targets, and ANY failed barrier then takes the volume
  read-only and fails every later sync (a drive may drop its cache on a
  failed flush; `txn_barrier()`). A failed write-back keeps its line dirty rather
  than dropping it. **Fault injection sits at the public entry AND on
  the write-back path**, because with a cache in front "the drive
  refused this write" no longer happens during the caller's `write()` at
  all.
- **WALKING A LIST CLASS IS `QUERY_FOREACH(cls, var, idx)`
  (`userland/libs/rt/sys.h`), AND THE LOOSE LOOPS BESIDE IT ARE NOT A
  DIALECT -- THEY ARE A DIFFERENT DECISION.** The macro stops on the
  first SHORT read, which is how a list ends: there is no count to ask
  for, deliberately, because a count read separately from the records
  can disagree with them by the time they are read. Eleven programs use
  it. **What is NOT converted, and must not be**: `/bin/df`, `/bin/mount`
  and `/bin/dmesg` break on `<= 0` instead, which ACCEPTS a record
  shorter than this build's struct -- the ABI promises `min(len,
  record)`, so a kernel whose struct is older leaves the tail reading as
  zeroes and those three tolerate that on purpose. Folding them into the
  strict macro would silently delete a compatibility allowance one of
  them has a comment about. The survey that found "three dialects"
  across twenty programs was counting those two intents as one.
- **A FACT IS READ THROUGH `SYS_QUERY`, AND ADDING ONE IS A PROVIDER,
  NOT A SYSCALL.** `api/query.h` + `abi/query_abi.h`: one syscall, an
  information CLASS, a typed record, and a registry a subsystem
  announces itself to -- the same pattern as `display_driver`,
  `block_device`, `clocksource` and `struct setting`. NT's
  `NtQuerySystemInformation`, deliberately not Linux's `/proc` (see
  `docs/decisions.md`). Adding a fact is a record in `abi/`, a
  `struct query_provider` in the subsystem that owns the numbers, and a
  `query_register()` call -- `kernel/mm/mem_query.c` is the worked
  example. Six things to know. **Class 0 is the registry describing
  itself**, so a program needs exactly one number to discover every
  other class. **`len` is version tolerance**: the kernel writes
  `min(len, record)` and reports `returned`, so a record may GAIN fields
  but existing ones never move. **`count` is a HINT, not a bound** -- a
  list's length is itself a fact, so an enumerator ends on `-ERANGE`,
  not on a count it read earlier. **A provider is stored BY POINTER**,
  so it must be static; a stack local leaves a dangling pointer reading
  as plausible garbage. **Field OFFSETS never cross the syscall
  boundary** -- names and values do (`config get mem.frame.free`), which
  is what keeps a record free to grow. And **a LIST class has no field
  table on purpose**: `-ENOTSUP`, distinct from `-ENOENT`, because "that
  fact is a table" and "no such fact" send a reader to different places.
  **There is ONE READER** -- `query_read()` -- so every consumer of a
  fact, in either ring, cannot report different numbers.

  Three more, learned adding `QUERY_FSINFO`/`QUERY_MEMMAP`/
  `QUERY_MMAUDIT` (`docs/design/query-design.md`'s stage 2). **A STRING CANNOT
  BE A NAMED FIELD**: every `struct query_field` is 64 bits, so the
  filesystem's name lives in the RECORD and `config get fs.backend`
  cannot print it while `config get fs.used_bytes` works. That is the
  right trade -- the field facility exists to make NUMBERS addressable,
  and widening it would put a length and an encoding in the ABI for one
  caller. **PUT EVERYTHING ONE COMMAND NEEDS IN ONE RECORD**: `df` reads
  the name and the byte counts together because a `used` sampled at one
  moment beside a `total` sampled at another describes no filesystem
  that ever existed. And **REGISTER A PROVIDER EARLY, even before the
  thing it describes exists** -- `fs_query_init()` runs before anything
  is mounted and simply reports "not mounted" until something is.
  Registering it late is the bug: a fact absent from the registry cannot
  be asked for at all, and "nothing is mounted" is an answer a caller
  needs to be able to receive.
- **THERE ARE THREE WORDS FOR SYSTEM STATE AND THEY ARE FIXED: FACT,
  SETTING, TUNABLE.** A **fact** is read-only and computed fresh on
  every read (`mem_free`, the process list) and has NO stored form. A
  **setting** is read/write and persisted to `/etc`. A **tunable** is a
  SETTING whose `apply` also writes a live kernel variable -- a kind of
  setting, not a third registry. Facts live in the query registry
  (`docs/design/query-design.md`); settings and tunables live in the setting
  registry (`api/setting.h`) when the KERNEL applies them and in a
  declaration file when it does not (see below), and all three are
  BUILT. A
  tunable says "do not persist me" by naming `CONFIG_PATH_RUNTIME` as
  its file rather than by a flag -- which also gives it the `kernel`
  namespace, since identity is (namespace, name) and one without a
  namespace would be addressable only bare. `setting_persists()` is
  the predicate; a tunable with no `apply` is refused at registration,
  because with no file either it would hold its value nowhere.
  **Do not invent a fourth word** -- "property", "metric", "reading",
  "parameter". A codebase with four names for two concepts is one nobody
  can grep. `docs/reference/settings-and-queries.md`'s "The vocabulary" is the
  definition and the only copy of the table; point at it rather than
  restating it. The distinction that is easy to get wrong: a fact is NOT
  a setting with the write refused, which is why the two are separate
  registries rather than one with a read-only flag -- "reset it to the
  default" is meaningless for a fact, and `config diff` has nothing to
  compare.
- **Setting a setting to the value it already has does NOTHING** --
  `setting_set()` compares the live value AND the file first, and skips
  the write and the generation bump. This is not micro-optimisation:
  everything watching `setting_generation()` does real work when it
  moves (the desktop re-reads every `.desktop` file), so a UI that
  over-reports a change turns into disk I/O and a desktop-wide reload.
- **A SETTING THE KERNEL DOES NOT APPLY IS DECLARED BY A FILE, NOT
  REGISTERED IN C.** A file in `/etc/settings.d` carrying `Type=`
  declares a setting outright -- its type, file, category, bounds and
  choices -- and `userland/libs/base/usetting_schema.h` validates and persists
  it from ring 3. One without `Type=` only describes a setting the
  kernel registered, which is what that directory did before. The test
  for which kind a new setting is: **does ring 0 do anything with the
  value?** `system.font.size` does (the kernel rasterises with it), so
  it stays a `struct setting` with an `apply`. The wallpaper does not --
  the compositor reads it on its generation poll -- so registering it in
  the kernel bought a validator and a file write, which is exactly what
  a declaration gives without the C. `data/etc/settings.d/README.md` is
  the format; `docs/reference/settings-and-queries.md` says which half owns what.
  **Do not add a persist-only `struct setting`** (an `apply` of 0): that
  is the shape this replaced, and twelve files of them were deleted at
  once.
- **A SETTING'S NAME FITS THE ABI: `<namespace>.<name>`, under
  `SETTING_ABI_NS_MAX` (23 bytes) and `SETTING_ABI_NAME_MAX` (47).** The
  descriptor's FILE NAME is that identity, and an over-long one fails
  quietly -- the declaration still shows, but its text never matches it,
  so the row arrives without its label, choices or `Widget=`, sorted
  first on its page. `tools/checks/check_config_size.py` refuses it.
  `desktop.transparency_window_opacity` (as it was named then) did
  exactly that under the old 24-byte cap, which is why the cap is 48 now.
- **A SETTING'S NAME IS A PATH: A FAMILY SHARES A BRANCH, AND A BRANCH
  MAY HOLD A VALUE.** `desktop.transparency.taskbar`, not
  `desktop.transparency_taskbar`: dots after the namespace make the tree
  `config get desktop.transparency` lists, and the family's switch keeps
  the branch's own name (`desktop.transparency` = on/off). A word pair
  that is one idea is one key (`browser.user_agent`). **A RENAMED KEY
  HAS NO ALIAS**: the old name stops reading, and the test machines'
  files are moved by hand (`docs/decisions/build.md`, "No migration code
  for a machine nobody runs"; the old-name table, `api/etc_renamed.h`,
  went in the aliases' removal, db305cd2). A fact's field takes a dotted
  name with `QUERY_FIELD_AS()`, which keeps
  the member's name as the old one. `docs/reference/settings-and-queries.md`,
  "Names", has the rest.
- **A CLIENT SIZES ITS SETTINGS TABLES FROM `SETTING_OP_COUNT`, AT EVERY
  READ -- THERE IS NO CAP TO MIRROR.** System Settings grows its tables
  in `reload_settings()` and the declared-settings list grows as the
  directory is read. A fixed `SETTING_ABI_MAX` ran out three times, each
  time dropping the LAST settings without a word (a category reduced to a
  heading, a page to nothing); it was removed on 2026-10-03. The
  kernel's `SETTING_MAX` bounds only the kernel's own registrations.
- **A RING-3 WRITE TO A SETTING'S FILE MUST ANNOUNCE ITSELF**, with
  `SETTING_OP_TOUCH`. The generation counter every consumer polls lives
  in the kernel and is bumped by `setting_set()`; a library writing
  `/etc` itself bypasses that, so the value reaches the disk and the
  desktop never notices -- a wallpaper that changes only at the next
  reboot. `usetting_dispatch()` does it, and only when something
  actually CHANGED: announcing a write of the value already there wakes
  every consumer for nothing, which is the freeze the entry above is
  about. ONE counter for the machine, deliberately -- a second, ring-3
  one would have to be polled beside this one, and a consumer reading
  only the old one would silently stop noticing half the settings.
- **A `Scope=user` SETTING IS THE PERSON'S, AND A PROCESS WITH NO
  `XDG_CONFIG_HOME` NEVER SEES IT.** Its value is read from
  `$XDG_CONFIG_HOME/<File's name>` first and `/etc/<file>` second, and
  written there alone (`base/usetting_schema.h`); a reader of the raw file
  asks `uconf_get_layered()` or `uconf_load_layered()`, never
  `uconf_get("/etc/...")`, or the person's choice is invisible to it. A
  root process -- a service, the debug console's `sh`, an app `sh`
  started, and one `sudo` or privd started WITH the person's environment
  (the rule is the euid, not the variable) -- sees the MACHINE's value, so
  First-boot setup started by `sh fbs now` follows `config --machine`'s
  values, not the desktop's. The GUI harness runs `sh config ...` as the
  desktop's account for this reason (`gui_debug.py`'s
  `_as_desktop_config()`); `sh config --machine ...` stays root's, and so
  does a machine setting, which the desktop's account is refused.
- **A MACHINE SETTING IS ROOT'S TO CHANGE, AND A FRONT END ASKS PRIVD FOR
  IT** (users D3b). A SET or UNSET of a setting that is neither a person's
  nor the seat's fails with EACCES for any other account -- in the kernel
  at `SYS_SETTING`, in `libbase` for a declared one. A program that offers
  one asks `usetting_needs_admin()` (or `_flags()` on an INFO's `sflags`)
  to mark it, and makes it with `usetting_apply_admin()` OFF THE FRAME
  (`uapp_run_then()`): it blocks until the person answers the prompt. A
  new setting a person or the seat should change freely says so -- the
  kernel's `.who`, a schema's `Scope=user` or `Scope=seat` -- or it asks.
  A kernel `.who = SETTING_WHO_PERSON` setting is APPLIED for the session
  and kept in `~/.config/<file>` by libbase (users D3c), so its `apply`
  must persist only through `etc_config_set()` of its OWN key in its own
  `.file` -- the one write the registry holds back.
- **NOTHING THE DESKTOP'S ACCOUNT RUNS WRITES `/etc` OR `/var/lib`** (users
  D3b2a: both root's, 0755). A new file a GUI app or a person's command
  keeps goes one of three ways: the PERSON's own -- a bare name for
  `uconf` (`~/.config/<name>`), `base/udatadir.h` for data and state --
  the SEAT's, through a privd action `seat_action()` grants without a
  prompt, or the MACHINE's, through a NAMED privd action that asks and
  says in its rows what changes. privd checks every argument itself
  before anyone is asked. A ROOT service never writes into a home on a
  person's behalf: it hands what the person keeps back to the person's
  own program (smbfsd's hash, through USERFS_CTL's answer) -- a root
  write there leaves a root-owned file in the home. A command-line tool
  whose job is root's refuses up front, "needs administrator rights --
  run it with sudo", before touching anything; a GUI tool asks through
  privd off the frame. The compositor, privd's agent, sends a seat
  action on its agent channel (`wm_priv_seat_action()`), never through an
  `upriv_*()` call, which BLOCKS until the person answers.
- **A RING-3 PROGRAM READS AND WRITES ONE SETTING THROUGH
  `userland/libs/base/usetting.h`, AND `usetting_set()` RETURNS THE REGISTRY'S
  THREE-WAY ANSWER.** `usetting_get()`/`_get_int()`, `usetting_set()`/
  `_set_int()` and `usetting_find()` (the INFO record by qualified name,
  which is also the index `SETTING_OP_CHOICE` takes) build the
  `struct setting_msg` so a caller does not. Seven programs had their
  own dozen lines for this, and they disagreed about what a successful
  SET was: Image Viewer demanded `SETTING_SAVED`, the tray popups and
  `kbd` accepted anything but `SETTING_INVALID`. Both are right for
  their caller -- a dragged slider wants the LIVE change, a preference
  wants the persisted one -- so the wrapper returns
  `enum setting_result` (or -1 when the syscall failed) and the caller
  says which it means: `> 0` is live, `== SETTING_SAVED` is on disk.
  **Do not collapse that to a boolean in a new caller**: `SETTING_UNSAVED`
  reported as success is the lie `enum setting_result` exists to stop.
  **ENUMERATION GOES THROUGH `usetting_dispatch()`, NEVER `sys_setting()`
  directly.** It serves the same ops over the MERGED registry -- the
  kernel's settings, then the ones declared by files -- in the same
  message shape, so a client sees one list. A client calling the syscall
  sees only the kernel half, which today is a minority of the machine's
  settings; and two clients each merging for themselves is the second
  source of truth this registry exists to remove. System Settings and
  `config` want the whole record rather than a name, and they get it
  from there.
- **A SETTING IS LOOKED UP BY NAME; WALKING THE REGISTRY IS FOR LISTING
  IT.** `usetting_info()` gives one setting's record, `usetting_find()`
  the record and its index (what CHOICE takes), `usetting_has_under()`
  whether a name has children, `usetting_each_name()` a names-only walk
  for matching a bare name -- each a few syscalls or one file. A loop of
  INFO over every index reads every declaration and value file: one
  `config set` made 2,968 syscalls that way, and a GUI test timed out on
  it. `tests/settingcost_test` holds the ceilings.
- **A CONFIG FILE CAN HAVE `[SECTIONS]`, THE SECTION IS AN ARGUMENT, AND
  A NEW KEY LANDS AT THE END OF ITS OWN SECTION.** `etc_config_get_in`/
  `_set_in`/`_unset_in` and their `_buf_`/`uconf_` twins take a section;
  a NULL or empty one means TOP LEVEL, which is what the unsuffixed
  calls pass and what every file written before sections is made of.
  **Do not flatten it into the key** -- `section.key` collides with the
  dotted names `/etc/settings.d` already uses (`Choice.losangeles`), and
  identity here is `(section, key)`, GKeyFile's shape. Five things to
  know. **A repeated header is ONE section** -- both runs answer a
  lookup, and `etc_config_section_count/_name` reports the name once, so
  a walk cannot hand the same card back twice. **A new key goes after
  its section's last `key=value` line**, before any trailing comment
  block (a comment above a header belongs to the section below it) and
  before the next header -- never at EOF, which would file it under
  whatever section is last. **A missing section is appended with its
  header; a top-level key goes ABOVE the first one.** **Removing a
  section's last key leaves the header** and its comments. And **a
  section name the parser could not read back is refused at the write**
  (`[`, `]`, `#`, a newline, over `ETC_CONFIG_SECTION_MAX`), because the
  key would otherwise land in the section before it. The cases live in
  `api/etc_config_cases.h` and are asserted in BOTH rings; add one there
  and both gain it. See `docs/decisions/storage.md`.
- **A `.desktop` OR `mimeapps.conf` FILE READS WITH ITS HEADER OR
  WITHOUT.** `etc_config_buf_get_in_or_top()` asks `[Desktop Entry]` /
  `[Default Applications]` and then the top level, so an entry copied
  off a Linux box -- where freedesktop makes the header mandatory --
  drops in unchanged while ours carry none. The WRITER still emits the
  flat form (`open -s`), deliberately: writing sectioned would leave
  every existing machine with a sectioned duplicate of each key it
  already holds, correct to read and untidy forever.
- **`etc_config.c` is SPLIT: the parser is shared, the file I/O is
  kernel-only.** `kernel/lib/etc_config.c` holds the `name=value` parser
  plus the buffer accessors, is freestanding, and is compiled a second
  time into `libbase`; `etc_config_file.c` holds the entry points that
  reach for `fs.h`. Same shape as `kfmt.c`/`kfmt_print.c` and for the
  same reason -- the ring-3 WM reads `.desktop` files and writes its own
  icon positions, and a second `name=value` parser drifts from the
  first, surfacing as the system and `config` disagreeing about a file.
  **If you add an entry point, ask which half it belongs in: does it
  look at a buffer, or at a file?**
- **THE ROOT DISK IS THE BOOT DISK, THEN THE FIRST BOOTABLE ONE --
  NEVER WHICHEVER DRIVER PROBED LAST.** `choose_root_disk()` in
  `kernel/fs/mount.c`: `root=` if given; else the disk carrying
  `bootpart=`, the PARTUUID grub.cfg passes for the partition GRUB
  loaded from (`probe --part-uuid`), AUTHORITATIVE even when that disk's
  partitions hold nothing; else by content, in `ROOT_PRECEDENCE`
  (virtio-blk, NVMe, AHCI, ATA): a disk with a boot partition, then one
  with any table, then the first. `blk_register()` is still
  last-writer-wins, which is exactly why it must not be what decides:
  a blank disk on a faster controller took the root that way.
  **COPIES of one image share PARTUUIDs** (`seed_disk.py` and the in-OS
  `install` write random ones, `cp` copies them), so two copies are told
  apart by precedence, not by `bootpart=` -- `mkpart_test.regenerate_guids()`
  is `sgdisk -G` for a test. **An older install gains `bootpart=` only from
  `install --bootloader confirm`**: it needs `probe` in the core image AND
  the grub.cfg lines, and System Update writes neither.
  `novirtio`, `nonvme` and `noahci` still step down a rung each and keep
  the lower rungs reachable. **`noahci` is not a driver kill switch** --
  the driver still finds the HBA, brings up the ports and reports them
  through `/bin/ahci`; only `blk_ahci_init()` reads the word, so a test
  can assert "the driver ran" and "the block layer did not take it" at
  once. `tools/tests/sweep/rootdisk_test.py` boots the cases.
- **AHCI DRIVES EVERY SATA DISK ON EVERY HBA, EACH WITH ITS OWN
  COMMAND LIST, BUFFER AND LOCK.** `kernel/drivers/ahci.c` is libahci's
  host/port split: a `struct hba` per controller (up to
  `AHCI_MAX_HBAS`), a `struct drive` per port with a disk, numbered
  across HBAs in probe order and registered as `ahci0`, `ahci1`, ...
  Ports without a disk are still scanned and reported (link state,
  speed, signature -- an ATAPI drive or a port multiplier answers the
  link and is not a disk). **ONE INTERRUPT HANDLER FOR EVERY HBA**
  (neither `irq_register_handler()` nor `pci_msi_request()` passes
  context), demultiplexed by `HBA_IS`; **acknowledge only your own
  port's `HBA_IS` bit** -- writing the whole register back clears
  another drive's pending completion and its waiter sleeps out its
  deadline. One request at a time per drive goes through slot 0 with one
  transfer
outstanding. **NCQ and 64-bit addressing are REPORTED, not used**, and
  `/bin/ahci` prints that rather than leaving a reader to infer queuing
  from `CAP.SNCQ`: what NCQ needs is an asynchronous block interface,
  not more AHCI code. **There is no sector cache under it** -- unlike
  ATA and like virtio-blk -- which is what makes its `BLK_CAP_FLUSH` a
  real FLUSH CACHE EXT rather than a write-back queue. Three traps in
  the driver: the command engine is started only after `PxCLB`/`PxFB`
  point at real memory and the INTx line unmasked only after the handler
  is registered (a level-triggered line asserted with nobody to clear
  `PxIS` is a hang, not a lost completion); the interrupt is
  acknowledged **port first, then the HBA**, for the same reason; and
  `CFL` in a command header is the FIS length in DWORDS -- five for a
  Register H2D FIS, not the 64-byte slot it sits in. The PRDT carries
  **one entry per 4 KiB page**, which is what Linux's `ahci_fill_sg()`
  produces and what keeps the multi-entry path ordinary rather than dead
  code; `tools/tests/sweep/ahci_test.py` is the only thing that runs any of it,
  because every `ahci` KTEST skips without a controller.
- **ALL THREE DISKS DISCARD NOW, AND THE CAPABILITY IS THE DEVICE'S
  ANSWER RATHER THAN ITS FEATURE BIT.** ATA has DSM/TRIM, AHCI has the
  same command through `run_command()`, and virtio-blk has
  `VIRTIO_BLK_F_DISCARD`. Two things to know. **A virtio device may
  negotiate DISCARD and advertise a `max_discard_sectors` of ZERO**,
  which means it cannot take one -- QEMU does exactly that unless the
  drive was given `discard=unmap` -- so `block_virtio.c` declares
  `BLK_CAP_TRIM` from the MAXIMUM, and `block_ahci.c` declares it from
  IDENTIFY word 169, both at registration where the answer is already
  known (`block_ata.c` still advertises blind, and says why). And **a
  TRIM that acknowledges and discards nothing is invisible from inside
  the guest** -- that shipped once in `ata.c`, where the range list went
  out over PIO and never arrived -- so the KTESTs cover the REFUSALS
  only and the real proof is the host's: write 40 MiB, delete it, and
  require the sparse image's allocated size back at baseline.
  **`notrim` on the boot line turns discards off for EVERY backend**,
  gated once in `blkdev_trim_supported()` rather
  than per driver. It is a diagnostic A/B rather than a preference: a
  discard punches a hole in the host image and a flush after one is far
  slower on some host filesystems than others, so "is it the trims?"
  is answerable in one boot instead of a kernel rebuild.
- **VIRTIO-BLK IS THE PREFERRED DISK; ATA IS THE LEGACY PATH.** When a
  virtio disk is attached it carries the filesystem, and `novirtio` on
  the boot line forces ATA back (which is what keeps that path
  reachable, and therefore tested -- same reason as `nopat`/`notsc`).
  The reversal was measured, not preferred: ~10x ATA's write throughput
  under KVM, and 3 clean runs in 3 where ATA managed 2 in 3. **Fault
  injection moved to the BLOCK LAYER because of this**
  (`fault_should_fail_block_read/write()`, consulted in the block
  layer's `io_read()`/`io_write()`): four filesystem
  error-path KTESTs armed the ATA-specific injector and stopped testing
  anything the moment the filesystem was not on ATA. **Use the
  `fault_fail_next_block_*` pair for anything testing a FILESYSTEM**;
  the ATA pair stays for ATA's own write-back cache, which sits below
  the block layer and cannot be reached from it.
- **A filesystem talks to a `block_device`, not to a disk.**
  `kernel/include/kernel/block.h` -- five required ops, each handed
  its device, optional ones behind capability bits, registered like
  `display_driver`. TFS3 uses it (that is what lets a live image mount
  from RAM); **TFS2 deliberately still calls `ata_*` directly**, since a
  live image is always TFS3. Two things to know: capabilities are
  checked at registration (claim FLUSH with no `flush()` and you are
  refused), and **`persistent` is a field on the DEVICE** -- a backend
  cannot tell RAM from disk, so `fs_is_persistent()` is
  `fs->init() && blk_root_persistent()`. Getting that wrong makes a live
  session tell the user their files are saved.
- **TFS3's last block group may be PARTIAL** (ext2/3/4's rule), so a
  volume need not be a multiple of 128 MiB. `group_span(g)` is the one
  place that answers "how big is group g"; `T3_BPG` still means the
  STRIDE between groups. Blocks past the volume's end are marked used in
  the last group's bitmap at format time, which is why nothing else
  needed special-casing. The host writer must agree exactly or an image
  will not mount.
- **A TFS3 BITMAP IS READ THROUGH ITS CACHE, AND A DIRTY ONE IS NEVER
  EVICTED.** `t3_bbm_test()`/`t3_ibm_test()` and their `_set()`s go
  through a per-mount cache (`tfs3_alloc.c`'s `bmap()`), on every format
  version: 32 clean bitmaps kept, a dirty one pinned until
  `t3_flush_alloc_state()` writes it -- the one writer, because
  set-before-use and clear-after-persist hold only across the barrier
  before a commit. A bitmap that cannot be read tests as ALL IN USE:
  nothing is allocated from it, and a free becomes a leak for fsck. Never
  hold the returned pointer across anything that can look up another
  bitmap. Only the descriptors (`sbi->gd`) are resident, 16 bytes a
  group.
- **A v3 GROUP MAY BE UNINITIALISED, AND AN INODE SLOT AT OR PAST ITS
  `itable_used` IS NO INODE.** `T3_BG_BLOCK_UNINIT` means the block
  bitmap on disk is garbage and `t3_bbm_default()` -- the SAME function
  the format writes group 0 from -- derives it; `T3_BG_INODE_UNINIT`
  means all inodes free. The flush clears the flag once the bitmap is
  written. A new inode comes only from `t3_alloc_inode()`, which zeroes
  the table up to the slot (`t3_itable_reserve()`) before marking it;
  `read_inode_uncached()` refuses anything past the mark, which may hold
  a previous filesystem's inode, checksum and all.
  `docs/design/tfs3-spec.md` has the format.
- **AN IN-PLACE WRITE A TFS3 COMMIT DEPENDS ON IS FENCED BEFORE IT, AND
  ORDERING IS PROVEN BY `tfs3crash`.** A data write whose bytes a later
  size or pointer commit makes file data calls `data_unfenced()`, so that
  commit takes barrier 0 (ext4's `data=ordered`) -- a write into an
  already-mapped block allocates nothing, so no bitmap write fences it.
  Nothing is zeroed in place ahead of the commit that shrinks a file: a
  crash between them damaged synced data. After touching write ordering,
  the journal or a barrier, run the `tfs3crash` KTEST suite
  (`kernel/fs/tfs3_crash_test.c`): it mounts every crash state a
  reordering disk allows and checks each against the last honoured sync.
- **A new TFS3 operation must COUNT ITS JOURNAL CREDITS, and the count
  is the design.** `txn_begin(n)` reserves `n` distinct metadata blocks
  up front (jbd2's discipline in miniature) and refuses before anything
  changes if the volume's journal can't hold them; `txn_stage()` past
  the reservation fails rather than tearing. Count the worst case, not
  the common one -- rename needs five for a cross-parent DIRECTORY move
  (both dirent blocks, the child's `..`, both parents' link counts) and
  three or four for everything else, which is why v1 images (four
  slots) refuse exactly that one operation and nothing else. Two rules
  around it: the reservation is a MAX, so dedup via `txn_stage()`
  returning the same image is free; and an insert that may GROW a
  directory has to be staged FIRST, because the grow commits its own
  transaction and can only do that while nothing else is staged.
- **Shrinking a file, or anything else that stops referencing a block,
  commits the pointer change BEFORE freeing the bit.** A crash between
  costs a leak (fsck reclaims); the other order hands a live file's
  blocks to the next allocation. That forces a commit into the middle
  of truncation, which is why both backends keep the straddling pointer
  tables' original images in memory across it -- see
  `docs/decisions.md`'s truncation entry before touching either.
- **`/etc` on the persistent filesystem is the config-file convention.**
  `vfs.c`'s `ensure_layout()` creates it, and `/tmp`, after EVERY mount
  -- at boot and when `fsformat` reformats a live disk, because two
  `fs_mkdir()` calls in `kernel_main()` are correct exactly once per
  boot and left a reformatted disk with neither directory. **Anything
  that belongs to "having a filesystem" rather than "booting" goes
  beside the mount.**

  **A NEW SETTING REGISTERS ITSELF** (`kernel/include/api/setting.h`) --
  a `struct setting` with a name, label, type, file, a choice
  enumerator, a getter and one `apply` that validates, applies AND
  persists, announced from `settings_init()` the way a `display_driver`
  announces itself. That is what lets `SYS_SETTING` hand ring 3 the
  whole list, so System Settings is GENERATED and a setting added
  anywhere in the kernel gains a row there and a `config` entry with no
  edit to either. **`docs/reference/settings-and-queries.md` is the reference** --
  the vocabulary, names, `config`'s verbs, and the worked "Adding a
  setting". Five things worth knowing before you open it:
  - **Don't add a setting as a bare `etc_config_get`/`_set` pair** --
    that is the shape the registry replaced, and it leaves nothing able
    to answer "what settings exist". Don't hand-roll a parser either:
    `kernel/include/api/etc_config.h` is the one `name=value` reader.
  - **A setting says whether it actually PERSISTED** -- the `apply`
    path returns `enum setting_result`
    (`SETTING_INVALID`/`SAVED`/`UNSAVED`) and shell commands print
    `(NOT saved -- ...)` rather than an unqualified success, because
    reporting "applied" as "saved" is a lie the user only finds after a
    reboot.
  - **A setting's identity is (NAMESPACE, name), and the namespace is
    the registered name of its FILE** -- `system.font.size` for
    `font.size` in `/etc/saunaos.conf`. Derived, not declared. **A bare
    name works only when exactly one setting has it and is REFUSED when
    several do** -- never resolved by registration order, which would
    make the answer depend on boot sequence.
  - **`/etc/config.d` is how a config FILE declares itself** -- one
    `Name`/`Path`/`Description` descriptor each, so a ring-3 program can
    register its config with no kernel change (`api/config_file.h`).
  - **Put a new key in the shared `/etc/saunaos.conf` by default**;
    nothing forces one file, and a setting with enough of its own keys
    to be unwieldy there should get its own `/etc/<name>.conf` rather
    than cramming in to match convention.

## A RESOLVED PATH IS CACHED, AND `ncache_flush()` IS WHAT INVALIDATES IT

tfs3's `lcache` holds whole path -> inode so a read or write does not
walk from the root again. **If you add an operation that changes which
inode a path names, it must call `ncache_flush()`** -- create, delete,
link, rename and unmount already do, and the cache rides that call
precisely so a new one cannot forget half of it.

**Only the NUMBER is cached, never the inode's contents**, which change
on every write. A negative result is not cached either.

**And if you write a test for it, it needs a decoy.** Delete-then-
recreate hands the new file the inode the old one just freed, so a stale
entry is accidentally correct and the obvious test passes with the
invalidation disabled. Create a second file in between to claim that
inode first. See `docs/decisions.md`.


## A FOLDER'S OWNER AND MODE ARE CACHED BY PATH, AND A NEW WAY TO CHANGE ONE MUST FORGET IT

The permission walk (`kernel/fs/fsperm.c`) asks `fs_perm_attrs()`, which
answers a folder from the VFS's directory-attribute cache
(`kernel/include/kernel/dirattr.h`) with no lock. **An operation you add
that changes a folder's mode, owner or path calls `dirattr_forget_all()`
-- or `dirattr_forget(path)` when only that path's own entry can be
wrong, as for a delete -- AFTER the change lands.** `fs_chmod`,
`fs_chown`, `fs_rename*`, `fs_delete` and `fs_exclusive_end()` do; a
mount or unmount moves the epoch every entry is stamped with.

**A backend something else can change under the kernel, or whose names
fold case, leaves `fs_ops.attrs_local` 0** -- userfs, whose server
answers for a share; FAT32 and exFAT, where one folder has several
spellings -- and is asked every time. A forget runs whether the
operation succeeded or not: a failure may have half landed. A fill reads the counters BEFORE asking the
backend (`dirattr_stamp()`), so a change that lands while it waits on
the disk leaves its entry stale on arrival; a new fill path keeps that
order. A hit fills only mode, uid, gid and `is_dir`: it is no `stat()`.

## `sync` IS `fs_sync()`, IT FLUSHES EVERY MOUNT, AND ZERO SECTORS IS NORMAL

Two stages: write back a driver's software cache (only ATA has one),
then `blkdev_flush()` every mounted volume. The reported sector count is
stage 1 only, so **zero means "no software cache", not "nothing
happened"**.

**Do not reach for `ata_*` in anything that means "the disk".** That is
how `sync` came to be a no-op on AHCI and virtio-blk for months while
returning success. The block layer is the disk-agnostic seam.

**And remember what the matrix does not cover: nothing automated boots
AHCI.** `ktest_run.py` defaults to ATA, CI adds virtio-blk. A defect on
the backend real hardware actually uses has no coverage -- test it with
`vm.py --disk-kind ahci` by hand.


## `fsync(fd)` IS SCOPED TO THE VOLUME, NOT THE FILE

`SYS_FSYNC` commits the backend holding that file's path and flushes the
device under it. Narrower than `sync` (other mounts are untouched),
wider than POSIX describes -- nothing here is held per FILE, so there is
no narrower thing to flush: a deferred transaction may carry several
files' inodes and a device flush is a whole-drive operation anyway.

**`fdatasync()` is the same call.** What a deferred write holds back IS
the inode, so the metadata fdatasync may skip is exactly what has to
land for the data to be findable.

**It flushes the device, following Linux.** macOS's `fsync()` does not,
which is why `F_FULLFSYNC` exists and every database there works around
it.


## `storage.sync = batched` HOLDS A TRANSACTION OPEN, AND THESE THINGS MUST KEEP IT HONEST

**It is the DEFAULT since 2026-09-04.** The transaction covers the
INODE BLOCK only -- data and bitmaps are on disk before it opens -- so
deferring the commit risks a lost size update and a leak `fsck`
reclaims, not an unreplayable journal. `storage.sync = strict` restores
commit-per-write.

If you touch this, know these:

- **AN APP'S OWN FILE IS NAMED BY ITS BARE NAME, AND A PERSON'S STATE
  BY `base/udatadir.h` -- NEVER AN `/etc` OR `/var/lib` PATH** (users
  stage D1c, `docs/design/users-design.md`). `#define FOO_CONF "foo.conf"`, not
  `"/etc/foo.conf"`: `uconf_*()` then reads the person's keys over the
  machine's and writes `~/.config/foo.conf`, and root -- no person's
  layer -- uses `/etc`'s. A line-list file asks
  `uconf_own_read_path()`/`uconf_own_write_path()` for its path; a file
  watched for change compares `uconf_generation()`, which moves with
  either layer. A history, a recent list or a session is
  `udatadir_state_file("app/x", "/var/lib/app/x")` -- the second argument
  is ROOT's, which never writes into a home. Only what describes the
  MACHINE keeps an `/etc` path (`net.conf`, `devices.conf`, the
  services). **An unset of a key `/etc` also has writes a TOMBSTONE**,
  `<key>[$d]=1`, into the person's file -- a reader that walks the
  person's file whole sees it, so enumerate through `uconf_load()`, which
  takes tombstones out.

- **`txn_begin()` commits any deferred transaction first.** It zeroes
  `txn_count`, so an operation opening its own would discard every
  staged inode -- writes reported as succeeded, gone. Forced there so no
  call site has to remember.
- **The deferred transaction is the MOUNT's own.** The journal staging
  lives in `struct t3_state` (fslock stage 2), so there is no owner to
  compare and no other volume that could find it half-staged. It was
  file-scope before, and a mount switch had to commit it.
- **Reads consult the staged image at `vol_read_sectors()`**, not at
  `read_block()` -- `read_inode()` reads one SECTOR, so a block-level
  overlay misses the only read that matters.
- **A commit that FAILS keeps earlier ops' staged work, and
  `t3_txn_reset()` unwinds only its own handle.** The running
  transaction holds OTHER operations' completed writes, so when the
  operation that happens to trigger the next commit fails its journal
  write, dropping the staging area discards them: blocks allocated,
  inodes never updated, five leaked blocks at the next `fsck` and a log
  file missing its tail. An aborted `t3_txn_commit()` takes the failing
  handle's work back out (its undo copies) and leaves the rest staged;
  a `t3_txn_begin()` whose credits forced that commit refuses its op;
  the next commit retries. Found because logd's appends shared the transaction with
  the fault-injection KTESTs (2026-09-11); `fs_test.c`'s "a failed
  operation keeps another write's deferred inode update" is the check.
- **AN OP'S LAST COMMIT MAY DROP THE LOCK (`t3_txn_commit_last()`), SO
  NOTHING PER-MOUNT IS READ AFTER IT, AND A WAIT WITH A HANDLE OPEN --
  OR WITH NO INODE LOCK HELD -- KEEPS THE LOCK.** Under it an op holding an inode lock commits with
  the volume lock dropped (fslock 5c-2), and other ops run meanwhile --
  they reuse the per-mount scratch, the path buffers and the rollback
  log. A caller of `t3_txn_commit_last()` touches only its own locals
  afterwards (a delete's `node`, a truncate's `tr`); a mid-op commit (a
  directory growing in `dirent_insert()`) stays `t3_txn_commit()`. An
  op that drops the lock with its rollback log armed parks it
  (`t3_alog_park()`), and one that must wait with its handle open waits
  holding the lock: the handle is the mount's one, and another op's
  `t3_txn_begin()` -- which does NOT wait for a commit in flight --
  unwinds it (93d11685). **A commit wait drops the lock only for a
  caller holding an inode lock** (`commit_wait()`): exclusion waits
  those out, so the mount cannot go meanwhile. fsck, a sync and the
  idle path hold none, and an unmount let in by their wait freed the
  state they read next. KTEST: "fsck that meets a commit in flight
  waits for it holding the volume's lock".

- **A DELETE'S FREES BELONG TO THE TRANSACTION IT STAGED INTO.** A
  batched delete stops and queues what it frees on `pf` (`struct
  t3_pfree`); every commit path releases its own list once durable, a gap
  commit moves `pf` to `cpf` with the images, an abort splices it back, and
  anything that stops the volume or discards the transaction DROPS it. A
  new commit path that empties the running transaction must do one of
  those three, or freed blocks are lost (a leak) or released before their
  delete is durable (a double allocation after a crash). An allocation
  that fails while frees wait has its op run again once they are
  committed (`t3_alog_rollback()`; the section on rollbacks below).

- **The idle path is what bounds how LONG a commit can sit.**
  `fs_ops.idle` -> `tfs3_idle()`, from `scheduler_idle()` beside
  `atac_idle()`, `storage.writeback_interval` seconds after the first
  stopped write the running transaction took -- NOT after the last: a
  writer appending to one file re-stages the same blocks, and a quiet
  timer it kept resetting never committed.
  Without it `batched` can hold an inode update indefinitely on a
  machine nobody is touching.

**And a test here needs to EXTEND a file**, not re-write one: if the
size never changes, a stale inode looks exactly like a current one.
**A test for the idle path must count the IDLE path's own commits**
(`tfs3_idle_commits()`), because anything opening a transaction commits
the deferred one anyway -- "a commit happened" passes with the idle path
disabled entirely.


## `storage.sync = lazy` TURNS OFF THE JOURNAL'S BARRIERS, AND THAT IS ext4's `nobarrier`

Every `fs_write*()` call is one TFS3 transaction ending in two real
device flushes. `storage.sync` (default `batched`, above) is the switch;
`txn_barrier()` in `tfs3_journal.c` is the one place both barriers go through.

**`lazy` risks corruption, not just lost writes.** Both barriers order
the journal against the targets and the targets against the commit
flag, so without them a crash can leave a state replay cannot repair.
Say that, not "faster", whenever it is offered to anyone.

**A QEMU measurement of this is worthless, and here is the ratio.** One
flush costs ~95 us emulated and **659 us on a real SATA SSD -- rising
to ~3 ms under sustained writing**, as the drive's SLC cache fills. So the
flushes are under 5% of a sequential write in QEMU and **53% on the
laptop** -- 67% at 4 KiB, where the cost is per transaction and the
transactions are smallest. `strict` -> `lazy` on that machine is 14.7 ->
36.6 MB/s sequential and 1.09 -> 4.01 MB/s at 4 KiB. Take the
measurement on the machine in question; `/bin/diskbench`'s `io ... flush`
line is it.


## A READ THAT CROSSES BLOCKS COALESCES, AND A POINTER TABLE IS CACHED PER LEVEL -- BUT ONLY UNTIL THE NEXT WRITE

`read_range_impl()` gathers the contiguous on-disk run of whole blocks a
read covers and issues it as ONE transfer straight into the caller's
buffer, the mirror of what the write path has done since TFS2. Beside
it, `rcache_get()` holds one indirect-table image PER LEVEL (leaf, mid,
top -- numbered from the leaf), so a sequential read walks the tables
once rather than re-reading them for every 4 KiB block.

**The invalidation is the part you can break.** `vol_write_sectors()`
drops the whole cache on EVERY write, unconditionally, and that bluntness
is the safety argument: an entry may only hold what is on the device,
and a cache that tried to be selective would need to know which blocks
are pointer tables. Get it wrong once and a read served from a stale
table returns another file's data -- silently, as a hole full of zeros.

**If you touch this, know that the suite did not cover it.** Disabling
the invalidation left all 640 KTESTs green. Catching it needs a file
past the twelve direct pointers, READ BACK first (that is what caches
the table), then appended to, then read again -- `fs_test.c`'s "appended
blocks are visible after the pointer table is re-read". The general
shape is the one the truncate tests already learned: a fixture too small
to reach the branch tests nothing. See `docs/decisions.md`.


## THE BLOCK LAYER TIMES EVERY OPERATION, AND `clock-granularity-ns` SAYS WHETHER TO BELIEVE IT

`QUERY_BLKSTAT` carries calls, sectors, nanoseconds and failures for
read, write, flush and trim; `/bin/diskbench` prints the delta per
profile as its `io` lines. Reach for it before theorising about disk
performance -- it is what showed a sequential WRITE spending 79% of its
time in READS.

**The reading is worthless on the default QEMU clocksource.** A guest is
not offered an invariant TSC unless the CPU model says `+invtsc` (QEMU
masks it because it blocks migration), so SaunaOS falls back to the PIT,
which cannot resolve a single driver call -- every duration reads as
zero and the profiler reports that nothing costs anything. Measure with
`vm.py --kvm --cpu host,+invtsc`, and check the `clock-granularity-ns`
line before quoting any microsecond figure.

## THE DISK CACHE ANSWERS MOST READS: SECTORS ARE WRITTEN THROUGH `blkdev_*()`, NEVER A DRIVER'S OPS, AND A DISK MEASUREMENT SAYS WHETHER IT WAS ON

`block.c`'s `io_*()` consult a write-through cache of whole-disk pages
(`kernel/include/kernel/block_cache.h`). Three consequences:

- **A write or discard that calls `dev->write_sectors`/`dev->trim`
  directly leaves the cache serving the old bytes.** Go through
  `blkdev_write_sectors()`, `_partial()`, `blkdev_submit_batch()` or
  `blkdev_trim*()`; a NEW path inside `block.c` brackets its device call
  with `cache_write_begin()`/`cache_write_end()`. Reads through a driver's
  op are merely uncached. `swap.c` was the one bypass, and moved.
- **`QUERY_BLKSTAT`, `QUERY_PROCIO`'s disk counters and `cachesim`'s
  `block` level count only what REACHED the device.** A cache hit is
  none of them. A read benchmark that re-reads a file measures memory --
  `diskbench` writes its file first, then reads it back, so its read
  phase is mostly hits unless the file outgrows the cache. Boot with
  `nodiskcache` to measure the disk, and say which you measured.
- **`diskcache=verify` is the oracle** when anything looks stale: every
  hit is re-read from the device and a difference logged with its sector.


## A PARTITION IS A BLOCK DEVICE, AND THE FILESYSTEM NEVER LEARNS ITS OFFSET

`kernel/drivers/block/block_part.c` wraps a parent `struct
block_device` and shifts every LBA by `base_lba`, so what mounts on it
sees a device starting at sector 0. TFS3 needed no change: its volume is
`{0, blkdev_sector_count(dev)}` as always, and that now *means* the
partition.

This is Linux's `bd_start_sect` and Windows' `partmgr`. The alternative
— each filesystem adding its own offset — is the layering both moved
away from, and it is work every future backend would repeat. See
`docs/decisions.md`.

Four things to know.

**Every mount holds its own device**, and every read and write names
it (`blkdev_*`). The one device the block layer singles out is the
ROOT's -- `blk_root()`, and `blk_root_disk()` for the disk under it --
which is a name, not an I/O path.

**A partition's device is the VOLUME; its parent is the DISK.** Sector
0 of a partition is the volume's first sector. The MBR is at the
*disk's* sector 0, so anything reading a partition table must read the
whole disk (`blk_root_disk()`, or `blk_part_parent()` for a partition
it holds) -- a parser reading through its own partition window finds
no table at all.

**Capabilities are INHERITED, both the bit and the pointer**, so
`blk_register_over()`'s both-directions honesty check keeps holding. The
one operation that must be *clamped* as well as offset is TRIM: a count
running past the window's end would discard the next partition's data,
and TRIM is unrecoverable, so it refuses rather than truncates.

**A backend declares whether it can live in one: `fs_ops.volume_relative`.**
Not an `FS_CAP_*` bit — those describe a FORMAT and are reported to
userland — but a fact about how the driver is wired.

**Every backend that exists today declares 1, and the field still earns
its place.** TFS2 declared 0 and was the reason it exists: it made 24
direct `ata_*` calls that bypassed the block layer, so a partition
device under it was simply ignored and its probe read the DISK's LBA 0
— claiming a partition it had never looked at. TFS2 is gone, but the
hazard is a property of *any* backend that reaches past `blk_*`, and
FAT32 is next (`docs/roadmap/roadmap.md`). A guard whose only cost is one `int`
and one `continue` is worth keeping ahead of the backend that needs it;
what is not worth keeping is a guard nobody consults, so
`try_partitions()` reads it on every candidate.

## AN LBA IS 512 BYTES ON EVERY DISK, AND A SUB-BLOCK TRANSFER GOES THROUGH `blkdev_*_partial()`

A device reports its logical block (`blkdev_block_size()`: 512 or 4096),
but every LBA and count the block layer takes stays in 512-byte sectors
-- Linux's `sector_t`. On a 4K-sector disk a transfer that is not whole
blocks is **refused and logged** (`block: read refused on virtio0 -- 1+1
is not whole 4096-byte blocks`), never shortened or padded.

**So a one-sector read into a 512-byte buffer is a bug on such a disk**,
and the fix is `blkdev_read_partial()`/`blkdev_write_partial()`, not a
bigger buffer at the call site. The write is a read-modify-write of the
whole block: call it only on a block whose other sectors are yours under
the lock you hold. Bulk data stays on the aligned calls, and a split
must use `blkdev_max_sectors_per_xfer()`, which is rounded down to whole
blocks.

**A format defined in DEVICE blocks is scaled where it is parsed**: GPT
and MBR in `partition.c`, the FAT32 BPB in `fat32_parse_bpb()`. Everything a
query or syscall reports stays in 512-byte units, like Linux's sysfs.
Why this and not device-native LBAs: `docs/decisions/storage.md`.

**`tools/tests/sweep/sector4k_test.py` is the check** -- a QEMU virtio disk with
`logical_block_size=4096`, which answers a misaligned request with IOERR
the way hardware does. `block_4k_test.c`'s RAM device COUNTS misaligned
requests that reach it; keep that assertion in anything new.

## A DRIVE'S ROOT IS A PARTITION, OR IT IS RAMFS

`probe_and_mount()` (`kernel/fs/vfs.c`) is a table of situations, not a
fallthrough:

| what is on the machine | root |
|---|---|
| a live module, and (`live` on the cmdline or no disk) | TFS3 on `block_ram` |
| a drive with a table, and a partition a backend claims | that backend |
| a drive with a table, nothing claimable | **ramfs** |
| a drive with **no table** | **REFUSED** — say so, then **ramfs** |
| no drive at all | **ramfs** |

**A whole-disk volume is refused, by name, and nothing is written to
it.** That shape is legal and no installed system has had it in twenty
years: Windows will not boot one, and no Linux installer produces one.
Supporting it meant a second probe path through the code that decides
what to mount — untested, on the one decision where being wrong in the
permissive direction destroys data. An image from before the rule is
told what to run (`make clean-disk && make iso` on the host, or
`mkpart` then `fsformat` on the machine).

**And nothing is auto-formatted any more.** The old blank-disk policy
wrote a fresh filesystem over any readable disk nobody claimed; with
the whole-disk shape gone there is nowhere left for it to write, so
`probe_and_mount()` lost its `allow_format` parameter. The rule that
flag carried — an unrecognised disk is not an invitation — is now true
by construction rather than by a branch remembering it.

**ramfs (`kernel/fs/ramfs.c`) is a real filesystem in the kernel
heap**, not TFS3 on a RAM disk: no superblock, no journal, no fixed
size. Three things to know before editing it. **A node knows its
parent and nothing knows its children**, so create, delete and rename
are each one field write that cannot leave a dangling link. **File data
is chunked at 4 KiB**, because `heap_os_alloc()` asks
`pmm_alloc_contiguous()` and one buffer per file fails on a fragmented
machine while `meminfo` still shows memory free. And **it has a budget,
half of free memory at mount** (tmpfs's default), because this kernel
has no OOM killer and ramfs draws from the same frames as everything
else.

**It is deliberately NOT in `g_backends`.** That table is the on-disk
registry, and `fs_format_backend()` wipes every other backend's
signatures before formatting with the named one — so `fsformat ramfs
confirm` would erase a working TFS3 superblock and then fail its own
persistence check. A registry is not a neutral place to put something.

See `docs/design/rootfs-design.md`.

## `init()` IS THREE-VALUED, AND -1 IS WHY THE LOG STOPPED LYING

`fs_ops.h`: 1 = mounted and persistent, 0 = mounted but not, **-1 =
could not mount** — the same shape `probe()` has used all along.

Before -1 existed the value was two-way, TFS3 had no RAM-only mode, and
so every 0 it returned meant "did not mount" while `vfs.c` read it as
"mounted, not persistent". A diskless boot printed `fs: active backend:
tfs3 (RAM-only)` over a machine where `write` failed, `ls` failed and
`g_mounted` was 0. A backend that cannot mount now leaves NO active
backend and says exactly that.

## REMOVING A FILESYSTEM BACKEND SILENTLY REFORMATS EVERY DISK IN THAT FORMAT

The probe treats a disk no backend claims as "readable but unclaimed",
which is the blank-disk case, which FORMATS. So deleting a backend from
`g_backends` does not make its disks unreadable -- it makes them
**blank**, and the next boot writes over them.

TFS2's removal needed a recognise-and-refuse guard for exactly this: a
stub that claims the signature and declines to mount, so the disk is
never mistaken for empty. The guard was then removed on the
maintainer's word that no such disks exist, so **a TFS2 disk booted
today IS reformatted.**

Make that call deliberately for the next format rather than inheriting
it. The guard is ~15 lines and the failure it prevents is
unrecoverable. `struct fs_ops` stays a registry with one row on disk
because FAT32 is next.

## A PARTITIONED DISK IS NEVER AUTO-FORMATTED, AND THE FIRST PARTITION THAT IS OURS IS LEFT ACTIVE

Boot treats an unclaimed readable disk as blank and formats it. Once a
table exists that is wrong: the partitions were probed and none held a
filesystem, which means empty partitions, not free space.

The failure mode is why this is a rule rather than a nicety. A flat TFS3
format **survives** a GPT — TFS3 reserves volume blocks 0–7 so a table
can coexist — so `parttable` would keep printing both partitions
correctly while a whole-disk filesystem lay across their data. A
corruption that passes its own diagnostic.

So `vfs.c` mounts RAM-only and says so, **and leaves the first partition
that is OURS as the active block device**. `fsformat` formats whatever is
active, so that is what makes `mkpart` → reboot → `fsformat` put a
filesystem inside a partition rather than flat across the table.

**"Ours" is doing real work in that sentence.** The stock `disk.img`
starts with a 1 MiB BIOS boot partition holding GRUB's `core.img` and a
64 MiB FAT32 `/boot` — see the boot convention below — and
`partition_is_firmware()` (GPT BIOS-boot or ESP type, MBR `0xEF`) is what
keeps both of them out of this loop entirely. Without it the fallback
hands `fsformat` the bootloader, which is a command that has always been
destructive pointed at a partition where it is unrecoverable. Real
installers make exactly this distinction: an ESP is never offered as a
root filesystem target.

## THE INSTALLER WRITES GPT BY DEFAULT AND MBR ON REQUEST, AND A LEGACY BIOS IS WHY

`install` produces GPT with a BIOS-boot partition. **That is a legacy
BIOS booting a GPT disk, and it is the combination consumer firmware
most often refuses** -- the machine can be in CSM mode, with the disk in
its boot order, and simply not touch it. `install --mbr` writes the
other layout for those machines. Four things to know.

- **EVERYTHING SHIFTS DOWN ONE.** MBR has no BIOS-boot partition type,
  so the core image goes in the GAP at sectors 1..2047, the FAT32 boot
  partition is p1 and the root is p2. `install.c` derives the partition
  names from the flag; hard-coding `p2`/`p3` is how the first version
  formatted the wrong things.
- **THE CHOICE IS BAKED INTO `core.img`, NOT MADE AT INSTALL TIME.** A
  core image carries its prefix -- the table format AND the partition
  number -- from `grub-mkimage`, and the target has no `grub-mkimage`.
  So the build stages TWO (`core.img` at `(hd0,gpt2)`, `core-msdos.img`
  at `(hd0,msdos1)`) and the installer picks. A build staged without the
  second refuses `--mbr` before erasing anything.
- **THE BOOT PARTITION KEEPS THE ESP ROLE, AND THEREFORE MBR TYPE
  0xEF** -- which is also what lets a UEFI boot it. The type is what
  `partition_is_firmware()` reads to keep a partition OUT of the root
  scan; typing it 0x0C instead made the boot scan mount `/boot` as the
  root. Measured, not reasoned -- and it costs nothing, because a BIOS
  boots this disk through `boot.img` in the MBR, which never reads a
  partition's type.
- **THE ACTIVE FLAG IS NOT DECORATION.** `partition.c` writes 0x80 on
  the ESP-role entry of an MBR table now; before, no partition was ever
  marked, and a number of BIOSes refuse a disk on which nothing is.

**BOTH LOADERS, ONE ESP.** `install_grub.py` writes GRUB's i386-pc core
image to the embed area AND its x86_64-efi build to the ESP's
removable-media path, `EFI/BOOT/BOOTX64.EFI`; `/bin/install` and `install
--bootloader` write the same file from `/install/bootx64.efi`. ONE EFI image
serves GPT and MBR because its prefix is `/grub` with NO device -- GRUB
fills in the partition the firmware loaded it from -- where the BIOS core
images need a prefix per table format. No NVRAM entry is written
(`efibootmgr`'s job), so nothing depends on the firmware keeping one.

## THERE IS AN INSTALLER, AND IT IS FIVE ORDINARY OPERATIONS

`/bin/install --disk <name> confirm` partitions, formats, mounts, copies
and writes a bootloader -- each through the syscall the matching command
already uses (`SYS_MKPART`, `SYS_MKFS`, `SYS_MOUNT`, `ufileop`,
`SYS_INSTALL_BOOT`). Nothing in it is a special path into the kernel,
which is deliberate: every step can be typed at a shell and watched.

Five things:

- **IT REFUSES THE DISK THE MACHINE IS RUNNING FROM.** There is no
  reading of "reinstall over myself" that ends with a working machine.
- **THE LAYOUT IS A CONSTRAINT, NOT A PREFERENCE.** `core.img` carries
  its prefix baked in at the host's `grub-mkimage` time --
  `(hd0,gpt2)/grub` -- so the copy it installs only finds its config
  if the ESP is PARTITION 2 on the target too. Anaconda and the Debian
  installer generate a fresh core image per target; SaunaOS has no
  `grub-mkimage`, so it reproduces the layout the image it copies
  expects.
- **THE PAYLOAD IS `/install`, IN THE ROOT, NOT `/boot`.** `kernel.bin`,
  `grub.cfg`, `boot.img`, `core.img` -- staged by `tools/build/install_grub.py
  --stage-payload` into every SaunaOS filesystem. A LIVE boot has no
  `/boot` at all (GRUB loads the kernel and a filesystem image into RAM
  and nothing drives the medium afterwards -- there is no USB
  mass-storage driver), and installing from live media is how a real
  machine gets SaunaOS. One path on every medium beats one path per boot
  kind, which is the shape that rots. GRUB's 305-file module directory
  is NOT in it: `core.img` already carries every module `grub.cfg`
  insmods.
- **`SYS_INSTALL_BOOT` IS HANDED THE BYTES AND KNOWS NOTHING ABOUT
  GRUB.** It applies the two patches that depend on WHERE the images
  land -- the core image's LBA at 0x5c of the boot sector, and the block
  list at 0x1f4/0x1fc of the core image's first sector -- keeps the
  disk's own bytes at 0x1b8-0x200, and writes the boot sector LAST. Where
  the core image goes is the KERNEL's answer, read from the target's own
  table, for the reason `SYS_MKPART` takes a table rather than a sector.
  `tools/build/install_grub.py` stages `boot.img` and `core.img` into the ESP
  so ring 3 has files to read; there is no raw-sector-read syscall and
  there should not be one.
- **IT UNMOUNTS BEFORE WRITING THE BOOTLOADER**, which flushes the ESP's
  write-back cache before the disk is told to boot from it -- and which
  is also the refusal the kernel makes for a disk in use, taken rather
  than talked past.
- **WHAT IT LEAVES OUT, IT WRITES DOWN ON THE TARGET.** An optional
  component left out (`--without`, the window's Software step) is not
  copied AND gets `removed <id>` in the target's
  `/var/lib/update/components`; skipping the files alone would hand the
  new machine's first update a component to fetch back. An install
  that cannot write the line fails (`docs/design/software-design.md`).

`tools/tests/sweep/install_test.py` runs BOTH media and boots each installed disk
with NOTHING ELSE ATTACHED, because a guest with the ISO still in the
drive boots the ISO's kernel and mounts the target's root, which reads
exactly like a successful install.

## `tools/build/tfs3_writer.py` WRITES THE WHOLE BLOCK MAP NOW, AND THE CAP IT HAD WAS A SECOND IMPLEMENTATION DRIFTING

TFS3 grows a file's block map through direct -> single -> double ->
triple indirect automatically, and always has (`kernel/fs/tfs3.c`'s
`block_of()` and `map_get_or_alloc_tables()`). The HOST seeding tool is
a separate implementation of the same on-disk format, and it stopped at
single-indirect -- ~4.05 MB -- with its own docstring calling that "a
deliberate cap".

It was, right up until something staged got big: `/install/kernel.bin` is
~4.7 MB, so a live image could not carry the payload it installs from.
**Adding one level would have moved the cliff to 4 GiB rather than
removing it**, so all three are there now, behind one recursive
walker/builder pair. The triple level is UNEXERCISED and says so where
it is defined.

**AND THE FREE PATH HAD THE SAME HOLE, ONE LEVEL DEEPER.**
`delete_path()` freed `file_blocks()` -- DATA blocks only -- plus
`ptrs[12]` by hand, so the double- and triple-indirect TABLES were never
returned. An overwrite is delete-then-write, and exactly one seeded file
is over the single-indirect ceiling, so every re-seed leaked that file's
two double-indirect tables and `fsck` counted them. It walks the
pointers now, mirroring the kernel's `free_tree_level()`.

**The general shape:** a second implementation of a format is only as
complete as the biggest thing anyone has fed it, and nothing tells you
which part is missing until something does. **Fixing one direction does
not fix the other** -- the write side grew all three levels and the free
side kept one, which is invisible until a file crosses the ceiling AND
is written twice. `tools/tests/gate/tfs3_writer_test.py` now writes one file per
level and rewrites it, which is the fixture the earlier work lacked.

## A LISTING GOES THROUGH `base/ulistdir.h` OR `uwalk.h`, OVER `SYS_GETDENTS`

`SYS_GETDENTS` is Linux's getdents64 shape: variable-length records
(`struct sys_dirent64`, a name as long as the filesystem keeps), packed
into the caller's buffer from a `start` index, each with the `d_off`
that resumes after it. SaunaOS has no directory handle, so the position
is an argument, as `SYS_LISTDIR_AT`'s was. Nothing in ring 3 reads the
records by hand but the two helpers and `libc`'s `opendir()`:

- **`ulistdir()`** -- a whole listing as an array of `struct
  ulist_entry`, whose name is a FIXED 256 bytes (glibc's `struct dirent`
  over Linux's records): entries copy by value and outlive nothing.
  `ulistdir_page()`/`ulistdir_next()` page a directory too big to hold;
  `ulistdir_first()` and `ulistdir_any()` are the short looks.
- **`uwalk`** -- a tree, depth-first, paging each level. Its path and
  page are ALLOCATED: a walk that finishes frees them, and one stopped
  early needs **`uwalk_end()`** -- every caller ends its walk.
- **A loop that deletes or moves while it lists takes ONE SNAPSHOT
  (`ulistdir()`), then acts** -- an index into a live listing shifts
  under every delete, which is what `ufileop`'s old "advance only past
  what stayed" arithmetic existed to dodge.
- **A name longer than 255 bytes** (exFAT and SMB: 255 UTF-16 units are
  up to 765 bytes of UTF-8) is LEFT OUT of a `ulist_entry` listing and
  said once on stderr -- never cut; `readdir()` returns it whole.

`SYS_LISTDIR`/`SYS_LISTDIR_AT` and their 64-byte `struct sys_dirent`
remain for the two tests that exercise them; nothing else lists with
them.

## A LISTING'S STATE GOES IN `fs_list()`'s CONTEXT, NEVER IN A GLOBAL

`fs_list(path, cb, ctx)` hands `ctx` back to `cb` for every entry --
Linux's `dir_context`. Whatever a walk accumulates (a count, an output
pointer, the names it wants) lives in a struct the CALLER owns, on its
stack or its heap. **A file-scope global is wrong even where nothing
seems to run concurrently**: the walk can sleep in a disk wait, and it
waits for a busy inode with the mount lock DROPPED (`mount_wait()`), so
another process's listing runs in the gap. `SYS_LISTDIR` kept its state
in globals and did exactly that -- init's listing of `/etc/services.d`
came back holding the desktop's app entries, 1 boot in 10 on `main`.
`tests/listrace_test` forces the gap. A CACHE that a scan refreshes
(`font_faces.c`) scans into the call's struct and publishes in one copy
that does not yield.

## `mkpart` CAN WRITE ANY DISK, AND A DISK NOTHING IS MOUNTED FROM IS RE-READ AT ONCE

`struct mkpart_request` carries a `device` name (empty = the boot disk,
so a caller that predates the field is unchanged) and
`partition_write_table_of()` takes the disk. A **partition** name is
refused: a table written inside a partition describes windows into
itself.

Two things follow, both of them Linux's rules:

- **`confirm` is demanded for a disk in USE** -- the boot disk, or one
  carrying a mount -- and not for a second disk nothing is running from.
  Making somebody type it for a disk the command is not touching is how
  the word stops meaning anything, and a zeroed request names no disk,
  which is the boot disk, so the accident it exists for is still covered.
- **The table is RE-READ on a disk nothing is mounted from**
  (`mount_rescan_disk()`, Linux's `BLKRRPART`), so `<disk>p<n>` become
  devices immediately. A busy disk still waits for the next boot,
  because handing out windows over a filesystem in use is worse than
  making the caller reboot. This is what lets one program partition,
  format and mount a target.

**THE RESCAN REPLACES A DISK'S WINDOWS, and adding was wrong in a way
that booted.** `blk_part_create()` reuses a slot only when the base AND
the size match, so a partition that CHANGED SIZE got a second window with
the same name -- and `blk_device_by_name()` answers with the first, the
stale one. `install` onto a disk that already had a table therefore
formatted the OLD window: a 119 GB partition holding a 441 MB filesystem,
on a machine that booted perfectly and used 0.4% of its disk. Found on
real hardware, not in QEMU, because every test reinstalled onto a disk
whose existing layout already matched the new one. `mount_rescan_disk()`
releases the unmounted windows first now -- Linux's BLKRRPART deletes and
re-adds partition devices for the same reason.

## WRITING A TABLE IS A SYSCALL THAT TAKES A TABLE, NOT A SECTOR

`SYS_MKPART` takes a `struct mkpart_request` (`abi/partition_abi.h`) and
the kernel encodes it. There is deliberately no raw sector-write
syscall: this kernel has no privilege model, so such a primitive would
let any process destroy any filesystem for the convenience of one rare
command. Linux's `BLKPG` is shaped the same way.

**`MKPART_CONFIRM` is a speed bump, not a permission check** — any
process can set it. It stops the accident, not the attacker, and
`abi/partition_abi.h` says so out loud so nobody mistakes it for
security. `/bin/mkpart` sets it only when the user typed `confirm`, the
same shape as `fsformat tfs3 confirm`.

**GPT is written backup-first and protective-MBR-LAST**, so an
interrupted write leaves a disk that reads as unpartitioned rather than
one advertising a table that is not there — the same publish-last
discipline the virtio drivers follow with their interrupt enables.

**`SYS_MKPART` does not remount anything.** The new table takes effect at
the next boot; Linux is the same, and refuses to re-read a table on a
busy disk.

## SAUNAOS BOOTS FROM ITS OWN DISK, AND `/boot` IS FAT32 BECAUSE GRUB CANNOT READ TFS3

`disk.img` carries the kernel now. A blank image gets three partitions:

    p1   1 MiB   BIOS boot   GRUB's core.img, embedded, no filesystem
    p2  64 MiB   ESP/FAT32   /boot/kernel.bin + /boot/grub
    p3  rest     data        TFS3, the OS's own filesystem

An MBR image (`seed_disk.py --partition mbr`) gets two: there is no BIOS
boot partition because an MBR leaves a GAP between the boot sector and
the first partition, and that is where `core.img` has been embedded
since GRUB 2 shipped. GPT has no gap, which is the entire reason its own
partition type exists.

**The separate `/boot` is not a workaround, it is what every system that
hits this does.** GRUB has no TFS3 driver, and writing one means a third
implementation of the format inside GRUB's GPLv3 source tree. Linux gets
`/boot` on ext4 only because GRUB ships an ext4 driver; where it does not
(early btrfs, ZFS, an encrypted root) the answer is a small separate
`/boot` in a filesystem the loader understands, and UEFI made that
universal — the ESP is FAT32 because firmware speaks only FAT. Windows
does the same with its System Reserved volume.

`tools/build/install_grub.py` writes all three pieces on every `make iso`, and
its docstring carries the traps (the boot sector must keep the existing
partition table; `core.img`'s first sector needs its own block list).
**It never partitions and never reformats an existing `/boot`** — an
image predating this layout has nowhere to install to, so nothing is
installed and it keeps booting off the ISO. `make clean-disk && make
iso` is the opt-in.

**The ISO is still a boot medium** — the live image boots with
NO disk, and a release is an ISO. What changed is which medium the
ordinary path uses.

**`/boot` IS visible from inside SaunaOS now** — there is a FAT32 driver
(`kernel/fs/fat32.c`) and a mount table (`kernel/fs/mount.c`), and the
ESP is mounted at `/boot` read-only at boot. `install_grub.py` writes
`kernel.bin` and `grub/` at the volume's ROOT, so the running kernel is
`/boot/kernel.bin` and GRUB's prefix is `(hd0,gpt2)/grub`. The ISO keeps
its kernel at ITS root too, so ONE `grub.cfg` (`multiboot2 /kernel.bin`)
serves both media. **A path in grub.cfg is relative to the boot volume,
never to SaunaOS's `/`** -- `/kernel.bin` there is `/boot/kernel.bin`
here (`ubootcfg_check()` adds the `/boot`). Do not create a TFS3 `/boot`
beside it; see `docs/reference/filesystem-layout.md`.

## NEVER LEAVE THE BOOT ORDER OUT OF A QEMU LINE, AND ASK `boot_medium()` WHICH ONE

SeaBIOS decides a hard disk is bootable from `0x55AA` at LBA 0 — which
every MBR has, protective ones included. So with no explicit order it
boots any partitioned disk, and if nothing installed a bootloader on
that one it jumps into 446 bytes of table and stops **with no serial
output at all**, which reads exactly like a kernel that died before its
first print.

Which order is right is a property of the IMAGE, so it is derived rather
than fixed: `install_grub.boot_medium()` asks whether GRUB is on the
disk, and the Makefile's `QEMU_RUN`, `tools/lib/vm.py`,
`qmp_test.py`'s `launch_qemu_cmd()`, `boot_smoke_test.py` and
`serial_console.py` all ask that one function. `BOOT=disk`/`BOOT=cd` and
`--boot` override it.

**The error is asymmetric**, which is why the predicate looks for GRUB's
own stamp in the boot sector rather than for a partition table: guessing
CD when the disk was bootable costs a slower boot, and guessing DISK
when it was not is the silent hang above.

A tool that builds its OWN image hardcodes `-boot order=d`, because
nothing put a bootloader on it — `partition_test.py`,
`virtio_boot_test.py` and `run_release.sh`, each of which says so where
it launches.

## A ROOT IS ONE FILESYSTEM, BUT A PATH TREE IS SEVERAL: THE MOUNT TABLE

`vfs.c` dispatched every `fs_*` call to one active backend (`g_fs`), and
`fs_ops.h` said in as many words that a mount-point scheme was out of
scope. `/boot` ended that: a FAT32 partition GRUB wrote, on the same
disk as a TFS3 root, which no amount of single-backend dispatch can make
readable.

**The split is by concern.** `kernel/fs/mount.c` holds the table, the
backend registry and the boot policy; `kernel/fs/vfs.c` implements
`api/fs.h` by resolving a path to a mount and forwarding. Neither half
wants to be read while working on the other.

**FIVE RULES, and they are in `kernel/include/kernel/mount.h` in full.** Summarised,
because getting any of them wrong is silent:

1. **Longest prefix wins, at a COMPONENT BOUNDARY.** `/boot` claims
   `/boot` and `/boot/grub/x`; it does not claim `/bootloader`. A bare
   `k_strncmp` here hands one filesystem another's files, which is why
   `under()` is not one.
2. **The backend is handed a ROOT-RELATIVE path.** `/boot/grub/x`
   arrives at the FAT driver as `/grub/x`, and the mount point itself as
   `/`. A backend never learns where it is mounted, which is what lets
   one driver serve the root and a partition at once.
3. **Mounting over a non-empty directory is allowed and HIDES it**
   (Unix), and the point must already exist and be a directory (Linux).
   That is why `ensure_layout()` creates `/boot` and `/mnt`.
4. **An operation may not cross a mount.** `rename()` and `link()` take
   two paths; if they land on different mounts the call is REFUSED, not
   half-done — Unix's `EXDEV`, and the reason `cp` exists.
5. **`..` cannot escape a mount root, and it costs no code.** Every path
   reaching `fs_*` is already normalized with no `.`/`..` (see
   `api/fs.h`), so `/boot/..` is `/` before any mount is consulted. That
   is a property to keep, not a check to add.

**A BACKEND DECLARES HOW MANY TIMES IT MAY BE MOUNTED**
(`fs_ops.max_mounts`), and all three declare `FS_MOUNTS_ANY` now. The field
is not decoration: a backend without per-mount state that declared 2
would let `mount 3 /mnt` on a second TFS3 partition repoint one set of
statics, and the ROOT would start reading the other volume with no error
anywhere. `mount.c`'s `caps_are_honest()` refuses `max_mounts > 1`
without the state ops for exactly that reason.

## A BACKEND'S VOLUME STATE IS PER MOUNT, AND EVERY OP IS HANDED IT

Every per-volume field lives in one heap struct — `struct t3_state`,
`fat32_state`, `ramfs_state` — that `fs_ops.state_alloc`/`state_free`
manage and `mount_add()` allocates per mount. **Every op takes it as
`void *st`**, Linux's `sb->s_fs_info`; `vfs.c`'s `FS_OP(m, op, ...)`
passes `m->state` itself, and a probe/format/wipe on an unmounted
volume gets a scratch one from `mount_scratch_begin()`. Inside a
backend it travels as `sbi`. There is NO "current mount" global, and a
backend must not grow one: it would be wrong the moment a caller slept
with the lock dropped (`docs/decisions/storage.md` has why this
replaced activating a current state).

Four things to know:

- **A helper that touches the volume takes `sbi` as its first
  parameter**, and so does everything that calls one. A macro that
  reaches the state hides the dependency -- tfs3's `T3_WALK` passes
  `sbi` to `rcache_get()`, so any function using it needs `sbi` in
  scope.
- **The per-call SCRATCH is per mount too** -- tfs3's journal images,
  pointer caches, `blk`/`ptr_blk` and one path buffer per function
  (`t3_state.pb`), fat32's three sector buffers. That is correct only
  because ONE call runs per volume at a time. **Anything that drops the
  mount's lock mid-operation must not hold any of it across the gap**
  -- the first question for stage 3 of `docs/design/fslock-design.md`.
- **Nothing checks that a state struct is COMPLETE.** A per-volume field
  left outside it is shared by every mount, and the symptom is
  cross-volume corruption with no error anywhere. It has happened:
  tfs3's read-side pointer cache was file-scope and served one volume's
  table for another's block (`tfs3_test.c` reproduces it). Only
  statistics counters stay file-scope now.
- **A backend call from OUTSIDE `vfs.c` must bring its own state.** That
  is what `mount_scratch_begin()`/`_end()` are for, and every KTEST that
  drives a backend directly passes `sc.st` (or, for ramfs, the test
  seam's `ramfs_test_state()`).

## ONE LOCK PER MOUNT, TAKEN PARENT BEFORE CHILD, AND A SLOT IS NEVER ZEROED

`vfs.c`'s `FS_OP(m, gen, op, ...)` takes `struct mount`'s own `lock`
around the backend call (stage 2 of `docs/design/fslock-design.md`), so a
`/tmp` call does not wait behind a disk wait on `/`. Inside one volume
it is still one call at a time. Four things to know:

- **Parent mount before child is the only lock order.** It is the
  order calls nest in: an `fs_list()` callback on `/` may stat `/boot`,
  never the reverse, because a path under a mount point resolves to
  that mount or a deeper one. Anything that takes a second mount's
  lock while holding one must keep to it.
- **`fs_exclusive_begin()` takes EVERY slot's lock, used or not**, in
  that order, after a small `g_excl` that keeps two exclusive holders
  from ordering against a table the other is changing. Every mount
  table change (`mount_add`, `mount_remove`, the reprobe after a
  format) runs under it, and so do scratch operations.
- **A slot is emptied by `slot_clear()`, never a memset.** A caller
  may be queued on its lock; zeroing a held kmutex corrupts it. `gen`
  goes up instead, and FS_OP compares the resolve-time `gen` once it
  holds the lock -- an unmount, or an unmount and a new mount in the
  same slot, fails the call rather than running it on the wrong
  filesystem.
- **A DEVICE FLUSH BELONGS UNDER THE LOCK OF THE MOUNT IT SERVES**
  (`fs_sync_path()`), and `fs_sync()` runs under `fs_exclusive_begin()`.
  A flush sleeps holding the driver's lock (`g_ata_lock`), and exclusion
  promises its holder nothing is at the disk -- the legacy loader (a KTEST's)
  then freezes rotation and spins on any lock it meets. fsync's flush used to
  follow the unlock, and logd's periodic fsync hung `usertest_run.py`
  that way. `tfs3_test.c` asserts the lock is held at the device.
- **A BACKEND MAY DROP ITS LOCK ONLY FOR PURE DEVICE I/O**
  (`mount_io_begin()`/`_end()` in `mount.h`): copy out everything the
  transfer needs first, touch NO per-mount state in the gap, and if
  `_end()` returns 0 the mount is gone -- return without touching the
  state at all. Anything that would make an open gap's I/O wrong waits
  for it with `mount_io_drain()`: a block free (tfs3's
  `free_block_bit()`), and `fs_exclusive_begin()`. A gap is declined
  when the lock is nested or held under exclusion, so the legacy loader
  never sees one.
- **A WRITE MAY DROP IT ONLY AS AN OVERWRITE** (tfs3's `do_overwrite()`):
  every block in range already the file's, all of it inside the size,
  so nothing is allocated and no pointer changes. And it must not
  commit the inode COPY it holds -- re-read, change the time only. An
  allocating write that dropped the lock would lose another writer's
  update to the same file; that needs stage 4's inode lock.
- **A DELETE READS ITS TABLES IN THE LOCK'S GAPS, AND EVERY ALLOCATOR
  MUST EMPTY THE TRIM QUEUE BEFORE HANDING OUT A BLOCK** (tfs3's
  `free_all_blocks()`, `t3_alloc_block()`/`alloc_block_at()`). The gap
  is safe because the file's inode is locked and its blocks still
  allocated until freed, so nobody writes a table meanwhile -- a strict
  delete reads them after its commit, a batched one (`collect_frees()`)
  before it, and then re-derives its path from the caller's argument,
  since another op reused the per-mount path buffer in the gap.
  Its queued discards cross the gaps -- which keeps a big delete one
  TRIM list -- and are safe ONLY because an op allocating in a gap
  flushes them first: an allocator that skipped the flush would let a
  late discard wipe a block just reused and written. `tfs3_test.c` runs
  a write inside the delete's gap on a disk whose TRIM really zeroes,
  and removing the allocators' flush turns it red.
- **A TFS3 INODE CHANGES ONLY THROUGH `t3_txn_stage_inode()`**, because
  the directory inode cache (`t3_read_inode()`) is kept coherent by that
  rule rather than by watching writes: staging forgets the inode and the
  transaction forgets every directory it staged again when it ends, since
  a read while it was open saw the old disk copy. A new path that writes
  an inode table block directly -- a repair, a format step on a live
  mount -- must call `t3_icache_drop()`, or a stale directory keeps its
  old size and a listing silently stops short. `tfs3_test.c`'s cache
  KTEST goes red on the link count when the forgets are removed, and
  ordinary file writes across the suite fail with it.
- **TFS3 LOCKS THE INODES AN OP TOUCHES, BEFORE IT CHANGES ANYTHING**
  (`t3_lock()`, fslock stage 4): shared to read a file or directory,
  exclusive to change a file, and the PARENT exclusive for any namespace
  change. Every call site is `if (!t3_lock(...)) return <failure>;` and
  must come before the first mutation: a 0 means the op waited (and
  FS_OP will run it again from the top) or the mount is gone. Never
  unlock by hand -- `op_end` releases an op's locks when it returns --
  and never hold one lock while waiting for another; t3_lock() already
  releases this op's before it waits.
- **A STEPPED WRITE LOCKS PER STEP, NEVER ACROSS STEPS** -- a lock held
  between syscalls outlives a process that dies mid-stream. So each step
  checks the inode is the one the stream began from (`inode_same()`,
  field by field: the struct has padding) and FAILS otherwise, and lands
  the pointer cache before returning PENDING.
- **Anything global in `vfs.c` needs its own lock now.** The step
  table (`g_steps0` and the chunks it grows by, never freed: a handle
  points into it) was covered by the one fs lock by accident and has
  `g_steps_lock`; `record()` publishes `used` last because
  `mount_resolve()` reads the table unlocked.

## A PROBE MUST NOT DISTURB A MOUNT, AND THAT ONLY BECAME TRUE WHEN IT MATTERED

`fs_ops.h` has always said `probe()` is detection only, with no side
effects beyond the read. That was true in EFFECT while probing only ever
happened before anything was mounted — and both backends here record the
device they are handed, because `set_flat_volume()`/`fat32_parse_bpb()` write
the same state a mount uses.

Mount points made it false the same day. Mounting `/boot` probes every
backend against the ESP, so a TFS3 already serving `/` was repointed at
partition 2: `df` still reported the right numbers (they come from the
cached superblock) and every path lookup failed, so the root went
**silently empty**. A probe runs on a SCRATCH state now
(`mount_scratch_begin()`), so what it fills belongs to nobody and there
is nothing of anybody's to restore; `mount.c` additionally declines to
probe a backend that is already at its mount limit.

**The general shape, which is this repo's recurring one:** a contract
that nothing enforced was being honoured by accident, and the accident
was "this only ever runs at one point in the boot". When you make
something happen at a second time, re-read what it promised.

## THE BLOCK LAYER NAMES ONE ROOT DEVICE AND CREATES MANY

`blk_root()` is singular -- the volume the root is mounted from, and
`blk_root_disk()` the disk under it, which is what `parttable`, `mkpart`
and `fsformat` mean by "the disk" when not told another. It is a NAME,
not an I/O path: there is no I/O call that answers for "whatever is
active" any more (they were removed, unused, 2026-10-07). Creating a
partition device is separate from making it the root:
`blk_part_create()` hands one back, `blk_part_register()` does that and
makes it the root. A mount holds its own device and reads it through
`blkdev_*`, which is the whole reason `fs_ops.init()` takes a device.

Asking twice for the same window returns the SAME device, so pointer
identity answers "is this volume already mounted?".

## A FAT32 FILE THAT GROWS ZEROES THE TAIL OF ITS LAST CLUSTER FIRST

Two holes, two rules. The clusters a write past the end (or a truncate
up) ADDS are zeroed as they are allocated (`chain_write()`,
`fat32_truncate()`). The bytes past EOF inside the LAST cluster it
already had are NOT zero -- a shrink leaves the file's old data there,
and a write that ended mid-cluster leaves what the sector held -- so
`zero_past_eof()` writes zeros over `[size, new end)` there before the
file grows, Linux vfat's `cont_write_begin()`. A growth path that skips
it shows a hole full of stale bytes: `/tests/fstorture` found exactly
that (a byte past an earlier write's end read 0x28), and the `fat32`
KTEST "growing over the last cluster's tail" holds it.

## FAT32 IS A GENERIC DRIVER, AND NOTHING IN IT KNOWS IT HOLDS A BOOTLOADER

`kernel/fs/fat32.c` mentions no bootloader. That separation is Linux's
(`fs/fat/` is generic; the ESP is an ordinary mount) and Windows'
(FASTFAT likewise), and the policy that makes `/boot` **read-only by
default** lives in `mount_boot_auto()` where a policy belongs.

**FAT12 and FAT16 are the same driver under their own backend, `fat_ops`
("fat")**, each probe claiming only its own widths. The differences are
kept at the edges: a FAT12/16 entry is read and written in a WHOLE
IN-MEMORY COPY of the first FAT (a FAT12 entry straddles sectors) and
WIDENED to FAT32's numbers there, so no chain test names a width; the
fixed root is the pseudo cluster `FAT_ROOT_FIXED`, which only
`walk_load()`, `dir_step()` and `dir_find_run()` know -- **a new directory
walk goes through those three, or it walks the FAT as a root**. Neither is
formatted nor resized here.

What the driver deliberately is not: **not addressed in its own sectors** (`fat32_parse_bpb()` scales every BPB
field to the block layer's 512-byte units, so a 4096-byte-sector volume
runs the same code -- correctly and slowly, one 512-byte sector per
transfer); **not
case-folding past ASCII** (long names are UTF-16 on the disk and UTF-8
here through `api/kutf8.h`, shared with exFAT and SMB; invalid UTF-8 is
refused on create, and lookups fold ASCII case only -- a partial Unicode
fold would make two names equal on one side and different on the
other); and **not journalled, because FAT is not** — an
interrupted write leaves whatever the last completed sector left, which
is a real reason to prefer TFS3 for anything that matters and a real
reason `/boot` is read-only unless asked otherwise.

**The ordering rule is the same one TFS3 follows.** Growing a file
extends the FAT chain and FLUSHES it before the directory entry's size
grows — the other order publishes a length reaching into clusters the
FAT does not link yet. Shrinking reverses it: the entry stops
referencing the clusters before they are freed.

**FAT32 is told by its LAYOUT, FAT12/16 by the cluster count.** A BPB
with no root entry count and a 32-bit FAT size is FAT32 whatever its
cluster count (a 512 KiB KTEST volume is 976 clusters); one with a root
entry count is FAT12 below 4085 clusters, FAT16 below 65525, and refused
above. `format()` still picks a cluster size that clears the floor
wherever the volume is big enough.

**A BACKEND THAT HOLDS ITS LOCK ACROSS A READ NEVER READS A FILE
SYNCHRONOUSLY.** The file is usually on `/`, its parent mount, and
`fs_exclusive_begin()` takes parent before child: FAT over a loop device
reads the image from MEMORY and a kernel thread (`loopd`) writes it back
(`kernel/fs/loop.c`); iso9660 drops its lock around each read instead
(`mount_drop_begin()`), which only a backend holding no state across a
read may do.

**The LFN set is stored in REVERSE** — highest index first on disk,
carrying the `0x40` "last" bit — and writing it forwards produces a name
every other driver reads backwards. This driver shipped that for one
build; a short-named file cannot show it, which is why
`kernel/fs/fat32_test.c` asserts a long name specifically.

**Verify FAT32 against an INDEPENDENT implementation**, the same rule
`tools/hostchecks/regex_hostcheck.py` and `tools/hostchecks/uimg_hostcheck.py` follow:
`tools/tests/sweep/fat32_test.py` has the guest write into the ESP and then reads it
back on the HOST with `mtools`, and runs `fsck.fat` over the result. A
self-test cannot catch an expectation being wrong, because the same
person wrote both halves.

## EVERY DISK DRIVER RUNS, AND THE ROOT IS A SEPARATE CHOICE.

`kernel/fs/mount.c` calls every `blk_*_init()` unconditionally, and
each registers what it finds into **block.h's device table**. What
carries the root is decided afterwards by `choose_root_disk()`:
`root=` on the boot line, else the disk GRUB booted from
(`bootpart=`), else the first disk with a boot partition in driver
precedence -- NOT registration order, which let a blank disk on a
faster controller take the root.

**It used to be one line, and the short circuit was the bug**:

    if (!blk_virtio_init() && !blk_ahci_init()) blk_ata_init();

A machine with a virtio disk never ran the AHCI driver at all, so its
SATA disk did not exist — unmountable, invisible to `parttable`, absent
from every tool. A live boot was worse: it registered the RAM image and
skipped disk init entirely, so a live session could not see the
machine's own drives, which is most of what a live CD is for.

Enumeration is READ-ONLY — identify, read a table — so running every
driver costs a probe and claims nothing.

**NAMES ARE `<driver><index>`, PARTITIONS `<disk>p<n>`**: `ata0`,
`ahci0`, `virtio0`, `ram0`, `ahci0p3`. The partition number is the
**partition table's**, not a count of slots in use, so `ata0p3` is the
third table entry even when the two ahead of it are the firmware's and
were skipped — that is the number `parttable` prints and the one a
person will type. It is the entry's SLOT, so deleting `p1` leaves `p2`
named `p2` (`partition_entry.slot`). Named after the driver rather than Linux's sd/vd/nvme
split, because the driver is a real lever here (`novirtio`, `noahci`)
and this OS's `/dev` holds no disks for a path to lead into.

**THREE THINGS THAT ARE EASY TO GET WRONG.**

**A device that is CREATED but never made active still has to be in the
table**, because the table is what NAMES it and an unnamed device cannot
be mounted. `blk_part_create()` calls `blk_track()` for exactly this:
`/boot`'s partition never goes through `blk_register()`, and
`mount ata0p2 /mnt` failed while that very partition was mounted.

**Every disk's partitions are named, not just the root's**
(`name_all_partitions()`), through `partition_read_table_of(dev, ...)`
rather than the active-device reader. Without that pass a second drive
is enumerated and still unreachable — listed and unusable, which is the
worse half of not enumerating it.

**A second volume of the same format still will not mount**, and that is
`fs_ops.max_mounts` (every backend says ONE), not a gap here. So the
test for reachability is WHICH refusal comes back: "nothing recognises
the filesystem" means the name resolved and the window was read, where
an unknown name is refused by name.

`/bin/lsblk` is how a person sees any of this.

## FORMATTING A VOLUME IS `SYS_MKFS`, AND A BACKEND MUST PUT ITS OWN VOLUME STATE BACK

`mkfs [-t <type>] <partition> confirm` writes an empty filesystem onto
ONE named partition. Four things:

- **IT IS NOT `fsformat`.** That reformats the volume this machine is
  RUNNING FROM -- it unmounts everything, formats, re-probes -- which is
  right for "wipe this machine" and wrong for "put a filesystem on that
  other partition". An installer must not do the first to the system it
  is running from.
- **`format()` AND `wipe()` RUN ON A SCRATCH STATE.** Both repoint a
  backend at the device they are handed, and `mount_wipe_others()` calls
  `wipe(dev)` on every OTHER backend -- so the damage used to arrive
  through tfs3 even when the target was FAT32, crashing twice and taking
  `/bin` with it each time. Their callers now bracket them with
  `mount_scratch_begin()`/`_end()`, so there is no mounted volume to
  repoint. A backend that reaches its own state some other way will
  still do the old damage, and nothing catches that at build time.
- **THE TARGET MAY NOT BE MOUNTED, and that rule is permanent** --
  unlike the one above, it is not something a backend can fix.
- **`confirm` IS A WORD YOU TYPE.** There is no privilege model to gate
  a destructive storage operation with, so the stand-in is that the
  person asking spells it out -- as `fsformat` and `mkpart` already do.
  A speed bump, not a permission check.

**A TARGET CAN BE MOUNTED NOW TOO** -- `fs_ops.max_mounts` is
`FS_MOUNTS_ANY` on all three backends since per-mount state landed, so an
installer can format a volume and then mount it to copy the system
across. `mount` still distinguishes "already at its mount limit" from
"nothing recognises this volume", because saying the wrong one costs an
hour.

## A BLOCK-KEYED CACHE THAT OUTLIVES ONE OPERATION MUST BE FORGOTTEN WHEN ITS BLOCK IS FREED

TFS3's write-side pointer-table caches (`pcache` for the leaf table,
`mcache` for the middle levels) are keyed by BLOCK NUMBER. They used
to be dropped at the start and end of every `do_write_inner()`, which
made the key irrelevant: nothing survived one operation, so nothing
could go stale. They survive now, because re-reading them was about
half the metadata read traffic of a sequential write.

Three rules come with that, and each one is a real failure:

- **A freed block must be forgotten** (`map_cache_forget()`, called
  from `free_block_bit()`). A table block that is freed and reallocated
  as something else would otherwise still be cached under its old
  number.
- **A block written behind the caches' backs must be forgotten too.**
  Two places write a pointer table directly rather than through the
  cache -- `trunc_detach()` editing a straddling table, and the
  directory-grow path recording a new dirent block. Both forget now.
- **The cache belongs to ONE MOUNT.** `pcache` and `mcache` live in
  `struct t3_state`: a block number is volume-relative, and two TFS3
  mounts number their blocks the same way.

The read-side cache (`rcache`, per mount) takes the blunter rule instead -- ANY
write drops it, unconditionally -- because it cannot tell which blocks
are tables. That asymmetry is deliberate: the write side already knows.

**The test for this class is a WRITE AFTER a truncate, into the CUT
region.** A write to a KEPT index reuses the pointer already in the
table, never dirties it, and a stale cached image is then never
consulted -- a version of the KTEST that poked a kept block passed with
the invalidation removed entirely. The symptom of the real bug is data
written into a freed block with the pointer never recorded, so it reads
back as a hole; `fs_test.c`'s "a write after a truncate does not
resurrect the cut blocks" is that case.

## A POINTER TABLE THE FILE ALREADY HAS IS JOURNALED, NEVER WRITTEN IN PLACE

**A table the file had is reachable on disk now**, so written in place
it could land seconds before the bitmap bits for the blocks it newly
names -- the bitmaps ride the commit -- and a crash between left it
naming free blocks: the next write took one as `existing`, and the
file's delete freed it from whoever got it next. ext3/4 journal their
indirect blocks for this; so does tfs3 now. **When a dirty table
leaves the write caches (`table_write()`):**

- **one THIS op allocated** (its cache entry's `fresh` is the current
  `alog_epoch`) is named by nothing on disk yet: written in place, and
  `alloc_unfenced` makes the commit that makes it reachable fence it;
- **one the file had** is staged into the running transaction
  (`t3_txn_stage_table()`), and lands only with a commit, which writes
  and fences the bitmaps first. The op's handle opens there if it has
  none, WITHOUT committing to make room (the op is mid-walk), and always
  keeps one credit for the inode, which `t3_txn_begin_or_join()` hands
  to the op's last stage. `do_write()` and each stepped write's step make
  the room BEFORE the walk, committing early when the running
  transaction is nearly full; between two steps the stream stops its
  handle, and its inode waits for the last step;
- **one that does not fit** is ordered by hand -- the tables this op
  made (one may be a child it names), the bitmaps, a barrier, then the
  table -- unless it is staged anywhere already (`t3_txn_has()`), when
  the op fails instead.

**A TABLE NAMES ITS CHILDREN, SO THEY LAND FIRST.** The walk caches a
fresh child (zeroed, dirty) BEFORE it writes the child's number into the
parent -- loading it flushes what it evicts, which can write the parent
in place -- and the flushes go leaf first. A fresh table written in place
writes this op's other fresh tables first too: one may already be
reachable, named by a parent written in place earlier. A parent on the
media naming a child not there yet reads that block's old life as
pointers after a crash. KTEST: "a table written in place lands after the
fresh table it names".

**The rule that follows: an existing pointer table changes only through
the journal.** A truncate stages its boundary tables in its own handle
(`trunc_detach()`), and a directory's grow its single-indirect table: a
table staged by an earlier batched write would otherwise come back with
that write's commit, naming the blocks the in-place edit freed -- the
double allocations fstorture found the first time round. fsck's repair
clears a table's out-of-range words in a handle of its own too. And **staging
must `t3_rcache_drop()`**: the read side caches tables too, and only a
device write drops it. KTESTs: "a table the file had never reaches the
disk ahead of its bitmap", "a truncate after a batched append cuts the
table the append journaled".

## A ROLLBACK CLEARS WHAT A WRITTEN-BACK TABLE NAMES, AND RUNS THE OP AGAIN WHEN DELETES' FREES WAIT

**A failed allocating op may already have put its new blocks in a
table written in place** -- a fresh one, or one ordered by hand -- when
the walk moved on to the next (`pcache_load()`). Its rollback first
resets the op's handle, which takes the tables it JOURNALED back with
it; for the rest, **every table written in place while the log is armed
is noted first** (`t3_alog_note_table()`, in `table_write()`), and the
rollback clears, in each noted table the op did not allocate itself,
every pointer into the blocks it is freeing -- before freeing them. A
table that cannot be read or written back leaks the whole log (fsck
reclaims) rather than free a block still named. **A new path that
writes a pointer table in place under an armed log notes it** --
`dirent_insert()`'s grow does, for a fresh table.

**Out of space with a batched delete's frees still waiting is a RE-RUN,
not a failure.** The rollback sees the op's allocation failed
(`nospace_gen` moved since `t3_alog_begin()`), commits the running
transaction (`t3_pf_reclaim()`) and, if that released anything, calls
`mount_op_restart()`: FS_OP runs the op again from the top, so every
allocating op -- a write, a create, a link, a rename's directory growth,
a stepped write's step -- gets it by rolling back, with no loop of its
own. ext4_should_retry_alloc()'s shape, which ext4 caps at three tries;
here each run needs a commit that freed something. **A caller that
frees state on failure checks the rollback's return** -- it is 1 when
the op will be run again; the stepped write keeps its handle and puts
its inode copy back (`step_fail()`). The commit may open a lock gap, so
nothing the op looked up is trusted across it, which the re-run gives
for free. Not under a scratch state (no mount, so nothing to re-run).
KTESTs: "a write that runs out of space leaves no table naming a block
it freed", "a stepped write on a full volume runs its step again after
a batched delete's commit".

## AN FSCK THAT COULD NOT READ PART OF THE TREE TAKES NOTHING BACK

**What the walk could not read looks leaked, and its names look
missing.** A table or directory block that will not read, a directory
inode that will not, a name whose inode will not read (an I/O error and
a failed checksum look the same, and behind a folder's is its whole
subtree), the rest of a directory block after a broken record (or a
live one with no name), a directory's out-of-range pointer, a folder
block past what its size claims (marked, its names never read), a
pointer table reached a second time (it is not walked again, so what it
maps was marked by nobody), or nesting past 32 (the walk is a loop over
a heap stack, not recursion: a frame per level was most of a kernel
stack) marks the pass PARTIAL: it still reports, and a repair still
marks referenced blocks allocated (safe), but it reclaims no block or
inode and changes no link count -- reclaiming a block an unread table still
names hands it out twice. What it left counts as unfixed
(`fs_check_unfixed()`). A failed allocation during the walk is `nomem`,
and the pass is not believed at all; a bitmap that will not read ends
the pass the same way, since every bit of it answers "allocated" -- and
a REPAIR reads every group's bitmaps before it starts, so it never stops
with the groups ahead already reclaimed.

**An out-of-range pointer is cleared in a FILE only**: in a directory
the names in the block it lost would look leaked, and the next pass
would free them, so it stays reported and unfixed. **WHAT A REPAIR WRITES
WAITS FOR THE WALK**: a table's out-of-range words and a wrong `..` are
noted, then written after it, and not at all on a partial pass or while
any block is double-allocated -- a "table" cross-linked with another
file's data block is that file's bytes, a `..` block shared with another
folder is that folder's, and a pass that missed part of the tree cannot
know what it shares. A `..` put right counts in `dirs_fixed`, so it is
not reported as left. **`.` and `..` count as names of what the walk
knows they name** (the folder, its parent): one pointing away is
reported, and never "repairs" the link count of the inode it wrongly
names. **A folder reachable by two names** is reported, and its `..`
and link count are left alone: its parent is whichever name the walk met
first. **A hole in a folder** is a directory error (unfixed): every other
walk of the folder stops there, so the names past it are fsck's alone.

**A RECLAIM IS A FREE**: behind the last commit's fence
(`t3_jlast_fence()`), and with any cached copy of the block's old life
forgotten (`t3_map_cache_forget()`), as `t3_free_block_bit()` does.

**A pass runs alone on its volume, and sees open writes.** It first
waits until no other op holds one of the volume's inodes -- a read-only
check too, or a delete between its unlink and its frees reads as leaks
(`tfs3_locks_held()`, waited like `t3_lock()` and run again; checked
AFTER its flush of deferred work, which can wait out a commit with the
lock dropped and let such an op in) -- every op
that drops the lock mid-way holds one, so no delete is between freeing
its blocks under it. And an open stepped write holds nothing between
two steps while its finished steps' blocks are named only by its inode
copy, so the walk marks each open stream's copy too (`t3_steps_each()`),
marking only (and counting nothing: the file's own walk did) -- but not
a stream that will fail, its file deleted or changed under it: what its
copy names may be free by now.

**fsck lands the running transaction first, and refuses when it cannot
while deletes' frees wait** (`t3_pf_pending()`): those blocks are
allocated and named by nothing, so they look leaked, and reclaiming
them lets the delete's own commit free them a second time. KTESTs:
"fsck that cannot read a table reclaims nothing beneath it", "fsck
refuses a pass when a delete's commit cannot land first".

## A CRAFTED TFS3 IMAGE IS WALKED THROUGH `t3_dirent_bad()` AND `t3_dir_blocks()`

A USB stick can carry any bytes, so every number read off one is bounded
before it drives a loop or an offset:

- **a dirent** is walked only while `t3_dirent_bad()` says no -- a record
  shorter than its header, one past the block, one not a multiple of 4
  (an insert rounds the name up inside it, and wrote past the block), or
  a name longer than its record (which read past the block and into a
  listing's result); a name holding `/` or NUL (`t3_name_bad()`) is never
  listed -- a caller joining it to a path would leave the folder;
- **a directory's length** is `t3_dir_blocks()`, capped where the write
  side stops growing one (12 + 1024 blocks): a crafted size over a table
  whose every slot names one leaf walked ~10^9 blocks with the lock held;
- **the superblock**: the group count against the descriptor table on
  every version (v1/v2's is a fixed 16 blocks), and whole inode-table
  blocks (`ipg` a multiple of 32), or the table's last slots land in the
  group's first data block.

**And the geometry's own arithmetic**: group counts round up in 64 bits
(`t3_groups_over()`; a 16 TiB volume is 0xFFFFFFFF blocks, and the
32-bit sum wrapped to no groups at all), and a volume never ends in a
group shorter than `t3_min_last_group()` -- its metadata, a backup
region and some data. Format and resize leave a shorter one out, as
mke2fs does, and both allocators skip a group too short to use, for a
volume formatted before the rule. **So a volume can end before its
device does**, and a primary superblock that fails is looked for behind
both ends (`backup_candidates()`). KTEST: "a dirent whose name runs past
its record is not read past the block", "group counts on a 16 TiB
volume do not wrap", "a volume whose short last group was left out
mounts from its backup".

## A BLOCK THE LAST COMMIT WROTE IS FREED ONLY BEHIND A FLUSH -- THERE ARE NO REVOKE RECORDS

**The cleared journal header goes out with no barrier**, so after a
crash the last commit can replay -- harmless while its targets are what
it wrote, and not once one was freed and reused: a pointer table or a
dirent block journaled and freed in one commit, then written as another
file's data, gets the old image back. ext3/4 write revoke records; tfs3
keeps the last commit's targets (`jlast`, set before its frees are
released) and, while its cleared header may still be in the device's
cache (`jclear_gen != jclear_fenced`), **`t3_free_block_bit()` flushes
before freeing one of them** (`t3_jlast_fence()`). At most one flush a
commit, and only for a commit that both staged and freed a block.

**A cleared header that did not write keeps them all, in every mode**:
the media still says committed, which no flush changes, so a free of one
leaks it (`jclear_lost`) until a later header lands -- under `lazy` too,
since that is no ordering risk but a header that will replay. **A mount that replayed
flushes its clear** before anything can be freed (one that wrote its
targets but cannot clear them mounts read-only, from the superblock
read again after the replay), and fsck's reclaim
goes through the same fence. Clears are counted in every mode and the
fence is skipped under `lazy` (no barriers), so a switch to `strict`
still fences the last lazy commit.

**And a header is taken back when the commit fails after sending it**,
if that commit carries an op's OWN work (`header_back()`): the op is
about to free its blocks, and replay would name them again. A cleared
header that cannot be written and flushed stops the volume instead.
Stopped work replays harmlessly -- it is kept and committed again.
KTESTs: "a block the last commit journaled is not freed before its
cleared header is flushed", "a commit whose barrier fails after its
header stops the volume", "a block the last commit journaled is kept
when its cleared header fails to write", "under lazy, a block the last
commit journaled is kept when its cleared header fails to write", "a
mount that replays the
journal flushes its cleared header", "fsck reclaims a block the last
commit wrote only behind a flush", "after a switch from lazy to strict,
the last lazy commit's blocks are freed behind a flush".

## AN INODE NUMBER IN USE IS NOT HANDED OUT -- AN OPEN STREAM'S, OR ONE AN OP HOLDS

A stream holds no lock between steps, and the inode has no generation
number on disk, so a delete and a create between two steps could give
the new file the same number -- and `created`, in seconds, the same
value: a read carried on into the new file, a write finished into it.
**`t3_alloc_inode()` skips a number an open read or write stream names**
(`sbi->rsteps`, `sbi->wsteps`), so the step's re-read finds the inode
free and fails -- **and one an op holds locked** (a delete still freeing
its blocks), all in `t3_ino_busy()`. That is what lets **a create lock
the inode it makes** across its commit's gap without waiting
(`t3_lock_room()` first): an op let in there finds the new file through
the committing overlay, and one that staged into a new folder's block
built on work a failed commit takes back. KTESTs: "a stepped read does
not carry on into a new file given the deleted one's number", "a stepped
write does not finish into a new file given the deleted one's number",
"a folder being made is locked across its commit".

## A FOLDER MOVING BETWEEN PARENTS TAKES `T3_LOCK_DIRMOVE`

The "not into itself" check (`path_is_within()`) reads the tree's shape
once, before the rename's lock gaps, and a second move let in by one of
them could put the destination under the source -- a loop cut off from
`/`. **A directory changing parents takes `T3_LOCK_DIRMOVE`**, a
lock-table entry no inode can name, with its other locks: release and
restart like any (`t3_lock()`), so it orders nothing and cannot
deadlock, but no two such moves overlap -- Linux's
`s_vfs_rename_mutex`, which it holds for the same reason. A file move
or a rename within one folder changes no ancestry and takes none.
KTEST: "two folder moves at once cannot make a loop".

## BLOCKS CAN BE MAPPED PAST END-OF-FILE, AND A GROW CUTS THEM

A stepped write's pointer tables ride other ops' commits before its
inode does, so one abandoned -- or cut short by a crash -- leaves blocks
mapped past the size. Harmless while unread; a grow that does not write
them would read them back as the file's data. **A truncate that grows,
and a write that starts past the end-of-file block, first cut what is
mapped past the old end** (`cut_past_eof()`, `trunc_to()`; a cheap
look, `mapped_from()`, and a commit only when something is there).
ext4 truncates a failed extending write instead -- it holds the inode
across the write, which a stream may not. Those blocks are the file's
until then, so fsck neither reports nor reclaims them, and a delete
frees them. **Two streams on one file**: a cut takes what an open
stream mapped past the end, so it fails that stream at its next step
(the cut can leave its inode unchanged), and a stream's last step fails
when anything is mapped between the old end and its own range -- a
stream that began since put it there (`mapped_in()`). KTESTs: "an
abandoned stepped write's blocks do not come back on a grow past them",
"a stream that grows a file over another stream's blocks fails", "a
stream whose blocks a grow cut fails rather than finish with a hole".

## `SYS_WRITE_MAX` SETS THE TRANSACTION COUNT, NOT THE COMMAND SIZE

Its value is in `abi/syscall_abi.h`; the last raise, 256 KiB to 1 MiB,
was for a quick-removal USB stick, where every call also ends in a
device flush. Each `fs_write_range()` is one complete TFS3 operation
that flushes its own pointer tables, bitmap and group descriptors
before staging the inode, so the cap decides how many times that
happens per megabyte -- measured on a SATA SSD, 64 MiB of sequential
writing at a 64 KiB cap issued 8311 block-layer write commands for 1024
syscalls, and at 256 KiB issues ~2180 for 256. Write amplification fell
from 1.33x to 1.086x with no change to the filesystem at all.

**It is NOT a promise of a bigger disk command.** Each driver reports
its own per-transfer ceiling through `blkdev_max_sectors_per_xfer()`
and TFS3's and FAT32's run coalescing ask rather than assuming: AHCI
carries 256 KiB (64 PRDT entries, one per page), a SuperSpeed USB stick
1 MiB (Linux's max_sectors 2048 there), while legacy ATA is still
64 KiB because a single PRD's byte count is 16-bit and `ata.c` has no
scatter-gather. A big syscall on ATA becomes several commands inside
ONE transaction, which is where most of the win is anyway.

Raising it is safe because `fd_bounce_alloc()` HALVES to a 1 KiB floor
rather than failing, so a fragmented heap costs throughput and not
`-ENOMEM`, and because a pipe write is clamped to `PIPE_BUF_SIZE`
separately -- without that clamp this constant would park a writer on a
request the pipe could never satisfy.


## THE WRITE PATH RESOLVES THROUGH THE PATH CACHE, BECAUSE `resolve()` CACHES AND NOT `lookup()`

TFS3 has a full-path cache (`lcache`) and a per-component one
(`ncache`). The full-path cache used to live inside `lookup()`, which
only the READ path went through -- `tfs3_write_range()` called
`resolve()` directly, so every write syscall walked the path from the
root, reading a directory inode per component.

**The measurement that named it:** sequential READ was completely
insensitive to path depth while random 4 KiB WRITE lost 34% of its
throughput on a three-component path. A cache one direction uses and
the other does not produces exactly that asymmetry, and it is worth
reaching for whenever two paths that should cost the same do not.

The cache sits in `resolve()` now, so every door into the filesystem
gets it and there is no second function to remember. `resolve_walk()`
is the uncached walk. Only resolutions that SUCCEEDED are cached, and
`ncache_flush()` clears both caches on exactly the operations that can
change which inode a path names -- create, delete, link, rename,
unmount.

**Removing any one of those flushes now reddens a large part of the fs
suite**, where before this change it would only have broken reads.

## UNDER `batched`, THE ALLOCATION BITMAP RIDES THE DEFERRED COMMIT

`do_write_inner()` used to `flush_alloc_state()` on every write --
bitmap and group descriptors -- before staging the inode. Under
`storage.sync = batched` it does not; `t3_txn_commit()` does it
once per batch, before a commit that carries earlier ops' staged work,
keeping the set-before-use order.

**Deferring it is SAFER, not a trade.** A crash mid-batch now leaves
the bitmap saying `free` and the inode unchanged, which is consistent.
Flushing per write left blocks marked used by an inode update that
never landed -- the leak `fsck` exists to reclaim.

**`fsck` CANNOT SEE A MISSING FLUSH**, and this is the trap. It
compares the inode tree against the RAM bitmap (`bbm_test()`), so a
batch whose bitmap never reached the device looks perfectly clean until
the next mount re-reads it. A positive control that removed the flush
entirely passed the whole fs suite. The KTEST that catches it lives in
`tfs3.c` rather than `fs_test.c` and reads the bitmap block back off the
device -- from the ROOT's state (`mount_root()->state`), taken under
`fs_exclusive_begin()`. Its first version tested a state pointer that
was NULL between operations, and skipped on every boot, which reads
exactly like a pass.

## **A PATH HAS THREE BOUNDS AND THEY ARE NOT INTERCHANGEABLE: `FS_PATH_MAX` (4096) is what a CALL may be handed, `FS_PATH_STORED_MAX` (256) is what a STRUCT may remember, `FS_NAME_MAX` (255) is one COMPONENT**

They were one number (64) until 2026-09-15, and spelling all three with
the same constant is what stopped a deep path being openable at all.
Pick by what the buffer is FOR, not by the fact that it holds a path:

- Passing a path into a call, or receiving one from ring 3 ->
  `FS_PATH_MAX`. **And it may not be a stack local** (below).
- A field in a struct that outlives the call -> `FS_PATH_STORED_MAX`.
  These get MULTIPLIED: an `mmap_region` path at 4096 is 8 MB of kernel
  `.bss`. Refuse what does not fit; never truncate.
- A single filename, with no '/' in it -> `FS_NAME_MAX` (255), which a
  listing reports whole since `SYS_GETDENTS` (above).
- A path you BUILD from known parts (`/etc/settings.d/<ns>.<name>`) ->
  a named constant of its own, in the file that builds it. It is bounded
  by its own shape, so it stays a small stack local.

`docs/decisions.md` has the measurement behind each number.

## **A PATH BUFFER IS NOT A KERNEL LOCAL -- `kpath_get()`/`kpath_put()` -- AND `kpath.c` CANNOT ALLOCATE ONE FOR YOU**

A kernel stack is 16 KiB with one guard page; two 4096-byte path locals
is half of it. `api/kpath_buf.h` is Linux's `getname()`/`putname()` pair,
and **a `get()` can fail, so every caller grows an `-ENOMEM` path** --
that is the cost of the move off the stack, and it is deliberate.
`-Wframe-larger-than` is what finds the sites: it named all 47 of them
when the constant moved, and a clean build is the check that they are
gone.

**`k_path_normalize()`/`k_path_resolve()` take the scratch from the
CALLER** (`struct kpath_scratch`, sized `KPATH_SCRATCH_FOR(n)` -- a
resolve joins before it collapses, so the working string outgrows its
own result). `kernel/lib/kpath.c` is on the shared-source path, where the
build strips the C library from its include path, so it can name neither
`kmalloc` nor `malloc` -- the identical constraint `klineedit.c` answers
with `struct kline_mem`.

Three places deliberately do something else, and each is right for its
reason: `mount_resolve()` BORROWS (the backend-relative path is a suffix
of the caller's string, so there is nothing to copy); `tfs3.c` uses one
STATIC per function (the backend is non-reentrant under `FS_OP()`, and
one-per-function means no push/pop to leak down an early return); and
the kernel shell uses statics too (one command runs at a time).

## **A CONSTANT BORROWED TO MEAN SOMETHING IT DOES NOT NAME BREAKS THE FIRST TIME THE THING IT NAMES MOVES**

`elf_run.c` reserved `4096 - FS_PATH_MAX` bytes at the top of the argv
page as never-written margin. At 64 that was a 64-byte margin; at 4096 it
was the whole page, every spawn failed its size test, and the machine
could not start `/bin/init` -- while the filesystem, the shell and `ls`
all still worked, so nothing pointed at paths. It is `ARGV_TAIL_MARGIN`
now. When you move a constant, grep for ARITHMETIC on it, not just for
its use as a size: `4096 - X` and `X * 2` are the shapes that change
meaning rather than merely changing value.

## A FILE OTHER PROCESSES READ IS PUBLISHED, NEVER REWRITTEN IN PLACE

`open(O_TRUNC)` then `write()` leaves a window in which a reader finds
the file EMPTY -- and a reader that parses "empty" as "nothing there"
reports a falsehood rather than an error. It became a real window once
a disk write could sleep: `service` read init's status file mid-rewrite
and said `init supervises no service called toywm` about a running
desktop, which took the kernel suite's desktop stop with it. Write
`x.new`, then `rename("x.new", "x")`: libc's `rename()` REPLACES, and on
TFS3 it is one journal transaction, so a reader sees the old file or the
new one and never neither. (Before 2026-09-30 it refused an existing
destination, which is why `tftpd.c` and `init_control.c`'s `write_status()` move
`x` aside to `x.old` first; that still works, with an instant of "none"
a reader already retries.)

## `rename()` REPLACES; `sys_rename()` REFUSES; ONLY TFS3 AND RAMFS CAN SWAP

Two calls, on purpose. libc's `rename()` is POSIX -- an existing FILE at
the destination is replaced -- through `SYS_RENAME2(RENAME2_REPLACE)` and
the VFS's `fs_rename_replace()`. `sys_rename()` (`SYS_RENAME`) still
REFUSES an existing destination, and that is what `mv` and the File
Manager reach through `ufileop`, because a file manager that silently
destroyed a file the user forgot about is the failure the refusal
exists for. The reverse of Linux, where `rename(2)` replaces and
`renameat2(RENAME_NOREPLACE)` opts out.

A replace is ATOMIC or it is REFUSED: TFS3 does it as one transaction
(`FS_CAP_REPLACE`), ramfs under the mount lock, and FAT32 returns
`-ENOTSUP` rather than emulating it with delete-then-rename -- a caller
that accepts that window (`/bin/update` rotating `/boot`'s kernel) does
the two steps itself and says so. A directory on either side is
refused (`-EISDIR`).

## A LIBRARY IS NEVER REPLACED UNDER A RUNNING SYSTEM

An mmap region names a PATH, not an inode (`struct mmap_region.path`),
and libraries are demand-paged -- so a `/lib` file replaced while
programs run feeds their not-yet-touched pages from the NEW file, and a
process ends up executing two builds at once, with nothing reported.
Linux avoids this because a mapping pins the old inode; SaunaOS does not.
So `/bin/update` STAGES a set that touches `/lib` (or the kernel) as
`<path>.upd`, lists the targets in `/var/lib/update/pending`
(`abi/update_abi.h`), and the KERNEL renames them into place at the next
boot, before it spawns init -- Windows' `PendingFileRenameOperations`.
`remote.py flash` replaces `/lib` live and reboots at once, which keeps
the window short rather than closing it.

## A FILESYSTEM SERVED BY A PROCESS (userfs) NEVER WAITS HOLDING THE MOUNT LOCK, BOUNDS EVERY WAIT, AND REFUSES ITS OWN SERVER

`kernel/fs/userfs.c` turns each backend call into a request a daemon
answers (`abi/userfs_abi.h`; `/bin/smbfsd` serves network shares). A
backend op runs under the mount's lock, and a network wait is seconds,
so the op drops the lock while it waits (`mount_wait_until()`) -- held,
it would stall `fs_exclusive_begin()`, which is `sync`, every mount
change and a partition write. A nested call (a listing callback) cannot
drop it and waits holding it, still bounded. Every wait gives up after
`USERFS_WAIT_MS` and re-checks the daemon each half second, so a crashed
one costs its callers half a second. The daemon calling into its own
mount would wait on itself: refused at once with `-EDEADLK`. A request
belongs to its CALLER (allocated, waited on and freed there); whoever
finishes it -- a reply, an unmount, a dead daemon noticed -- does so under
userfs's lock, which is what lets an unmount free the mount's state while
requests are still outstanding.

**ITS READ-AHEAD WINDOW IS TOUCHED ONLY UNDER THE MOUNT'S LOCK.** A small
`read()` fetches a window (128 KiB, doubling to 1 MiB while sequential)
into a fresh buffer and installs it only once `call()` returns with the
lock retaken AND the mount still there (`*gone` is 0) -- the lock was
dropped for the wait, so another reader may have used the window
meanwhile, and an unmount may have freed the state.

## A LISTING STATS EVERY ENTRY IT RETURNS, ON THE SAME MOUNT

`listdir_collect()` (`kernel/fs/fs_syscalls.c`) calls `fs_stat()` on each
entry for its date, from inside the backend's `fs_list()` callback. On a
disk that is a cache hit; on a backend whose stat is a round trip it is
one request per entry, made while the listing holds the mount's lock.
`smbfsd` answers those from the listing it just fetched (`from_list()`);
another remote backend has to do the same or a big folder crawls.

## A PERSONAL FOLDER IS ASKED FOR BY NAME: `udir_path(UDIR_MUSIC)`, NEVER `"/home/user/Music"`

Desktop, Documents, Music, Pictures, Videos, Downloads and Screenshots
are `base/udirs.h`'s: `/home/<Name>` unless `~/.config/user-dirs.conf` moves
one, read once per process. A path spelled out in an app is one a moved
folder leaves behind -- XDG's `xdg-user-dir` and Windows' Known Folders
exist for the same reason. The one exception is a constant that must be
a string (a preference's default): `UDIR_DEFAULT_*`, from the same
header. **What SHIPS stays in `/usr/share`** -- the wallpapers, the
music, the documentation; a personal folder starts empty and is the
person's. The compositor makes the missing ones at start
(`udir_create_all()`), Screenshots excepted (the first capture makes it).


## A DISK FOUND AFTER BOOT REGISTERS WITH `blk_add_disk()`, NEVER `blk_register()`, AND ONE THAT GOES AWAY CALLS `blk_device_gone()` AND FREES NOTHING UNTIL `release()`

`blk_register()` makes the device the PROVISIONAL ROOT -- harmless at
boot, where `choose_root_disk()` decides afterwards, and a theft after
it: a stick plugged in would become what `blk_root()` answers.
`blk_add_disk()` registers and names a disk without touching the root,
and its added hook (mount.c) names the disk's partitions.

A disk that goes away (a USB stick pulled, `kernel/include/kernel/block.h`):

1. the driver makes its own transfers fail AT ONCE first (an
   `unplugged` flag), so nothing waits out a timeout on a dead device;
2. then `blk_device_gone(disk)`: the disk and every window on it are
   marked gone, the disk cache forgets them, and mount.c's hook turns
   their mounts read-only and `MNT_GONE`;
3. the entry stays -- NAMED -- while a mount holds it (`blk_get()` /
   `blk_put()`), so a name a mount still means cannot be handed out
   again; unmounting the last one drops it and calls the driver's
   `release()`. **`release()` is the EARLIEST the driver may free, and
   not for everything:** a raw caller (Disks, a partition-table read)
   looks a device up and calls into it with nothing held, so a struct the
   block layer passes as `self` must stay valid memory whose transfers
   fail at once. `usb_storage.c` keeps its device struct for good and
   frees only the DMA buffer, once no LUN is held and no call is inside
   (a `busy` count taken BEFORE the unplugged check).

**Nothing a lock-free reader can hold is freed.** The device table, the
partition windows and the mount table are read without a lock, so each
grows by publishing a new pointer array and KEEPING the old one, and an
entry or slot is recycled rather than freed: a reader racing a change
gets a stale answer, never freed memory. Their WRITERS serialize (a
recursive kmutex each; `mount_rescan_disk()` one rescan at a time). Docs: `docs/design/usb-storage-design.md`,
"The removal model".

## A REMOVABLE DISK GETS QUICK REMOVAL: A CALL BY PATH IS SETTLED BEFORE IT RETURNS, A FILE WRITTEN THROUGH AN OPEN FILE AT ITS CLOSE

A `block_device` with `removable` set (inherited by its partitions)
gets `vfs.c`'s `settle()` after every mutating call by PATH: the
backend's `sync` -- which commits a TFS3 transaction `storage.sync =
batched` would have deferred -- then a device flush, skipped when that
sync answers `FS_SYNC_FENCED` (its commit already ended in one). **A new
mutating `fs_*` wraps its `FS_OP` in `settle()`** like the others, or
it is the one call a pull can lose.

The fd layer's calls (create at open, truncate at open, `write(2)`) go
through `kernel/include/kernel/fs_defer.h` instead, which marks the mount OWED
(`settle_owed`) and settles at the last close of the file
(`file_fd_release()`, a process's exit included), or on the first
write a second after the change it owes -- Linux's vfat `flush` shape,
so a copy costs one settle per file. **A new fd-layer call that writes
uses the `_deferred` form and still ends at a close.** There is no
idle-time settle: `fs_idle()` cannot sleep, and a USB stick's command
lock is a kmutex another partition's caller may hold asleep -- so a
file held open and left idle lands at its close, and for the same
reason `tfs3_idle()` leaves a removable disk's deferral alone. FAT32's
own per-call flush is skipped on a removable disk for the same reason
it is safe: `settle()` owns it there -- and so is its last DIRECTORY
sector written, held in `fat32_state` until FAT32's `sync` (the
settle), an unmount or the next directory sector: a file's entry is
created and then patched with its size, one write instead of two. **A
FAT32 directory write goes through `dir_put()`**, or it bypasses the
held copy and a later write-out puts the stale one back over it; reads
see the held sector (`vol_read()`), and a data write covering it drops
it. **A TFS3 create under `batched` is left staged as well**, on any disk
(`create_entry_ex()`, a stopped handle): its directory block and inode
wait in the running transaction for the file's first write to join, and
on a stick the close commits both. That is sound only because every block read goes through
`t3_vol_read_sectors()`, which serves a staged block from its image --
a whole block or part of a run -- so **a new tfs3 read of a metadata
block never goes to the device past that funnel**.

The test is a PULL, not a flush count: `mount_gone_test.c` copies the
raw disk the moment a call returns and mounts the copy fresh -- before
a close (the file must be absent: the saving) and after it (present).
Its flush and write counts are the speed claim, separately.

## A MOUNT LIST NEVER WAITS ON A VOLUME: DURING A WHOLE-VOLUME PASS IT REPORTS THE LAST USAGE

`QUERY_FSINFO` -- what `df`, `lsblk` and the compositor's USB drive
tray read -- asks each mount's usage through `fs_mount_usage()`, which
takes that mount's lock. A check or repair holds the lock for the WHOLE
PASS, so a listing used to wait the pass out: on the ASUS a FAT32 stick's
check froze the desktop for 48 s and Disks' own progress dialog with it
(2026-10-23). So `fs_check_at()` raises the mount's `long_ops` BEFORE it
takes the lock, and `fs_mount_usage()` answers from the usage it last
computed while that is up. **A new whole-volume operation (a resize, a
defragment) goes through the same `long_op()`**, and anything polled by
the compositor must not call into a backend for a volume that may be
busy. The lock itself is still right for the backend; it is the LIST
that must not queue on it.

## A FORMAT OR RESIZE OF AN UNMOUNTED VOLUME HOLDS NO MOUNT'S LOCK: IT CLAIMS THE VOLUME

It runs on a scratch state of its own (`mount_scratch_own()`), which
touches nothing a mount uses since every backend's working state moved
into its state struct (`docs/design/fslock-design.md`, stage 2a). What it holds
is the VOLUME: vfs.c's `claim_volume()` checks under `fs_exclusive` that
nothing has it mounted and marks it busy, and `mount_add()` refuses a
busy volume under the same exclusion, so neither can slip between the
other's check and its record. It used to run under `fs_exclusive_begin()`
-- every mount's lock -- and a tfs3 shrink on a USB stick froze every
filesystem call on the machine, the desktop's frame included, for twelve
minutes (2026-10-30). `mount_scratch_begin()` and its exclusion remain
for a PROBE, which is short. **A new whole-volume job on an unmounted
volume claims it and takes `mount_scratch_own()`**; two such jobs are
one at a time behind `g_format_lock`, which also guards their progress
record.


## A RESIZE AN INTERRUPTION CAN CORRUPT SAYS SO IN ITS FLAGS, AND EVERY CALLER WARNS BEFORE IT ASKS

A backend whose resize is not atomic against a power cut -- FAT32, whose
data region SHIFTS when its FATs grow and which has no journal -- sets
`FS_RESIZE_UNSAFE` in the `fs_resize_info` it fills, and a caller of
`SYS_FS_RESIZE` that offers a grow says so before the person agrees:
`part resize` before `confirm` and again while it runs, Disks in the
Resize dialog's note. The flag is the fact and the wording the caller's,
so a new front end (the installer) cannot silently drop it. A backend
that CAN make a resize atomic does (tfs3 commits through its journal);
the flag is for one that cannot, never a shortcut for one that will not
yet. The why: `decisions/storage.md`, "A FAT32 grow shifts only the
clusters in use".

## **A BACKEND THAT READS A FILE DROPS ITS LOCK WITH `mount_drop_begin()`, NEVER A `mount_io` GAP -- AND USES NOTHING OF ITS STATE ACROSS IT**

`kernel/fs/iso9660.c` reads its volume from an image FILE, usually on
`/` -- the PARENT of `/media/<label>` where the disc is mounted. Holding
the disc's lock while `fs_read_range()` takes `/`'s is child-before-
parent, the inversion the lock order forbids. A `mount_io_begin()` gap
looks like the answer and deadlocks instead: `fs_exclusive_begin()`
drains every gap WHILE HOLDING EVERY LOCK, `/`'s included, and the gap
is waiting for `/`. `mount_drop_begin()`/`_end()` (`mount.h`) drop the
lock without counting as a gap -- the read just queues on `/` like any
caller -- and `_end()` answers 0 when the mount went meanwhile, so the
backend copies what the read needs (the image path) BEFORE the drop and
looks its cache up again AFTER it. Linux's loop driver gets the same
separation from a worker thread. A mounted image's file is PINNED
(`struct mount.backing`): no delete or rename (`EBUSY`), no unmount of
its volume, no mount over its folder -- which is also what makes a disc
read through itself impossible.

## A VOLUME ON A STICK IS HOSTILE INPUT: EVERY WALK IS BOUNDED BY THE FORMAT'S OWN LIMIT, AND A DAMAGED TREE STOPS ITS WALK

automountd mounts a stick the moment it is plugged in, so every byte a
backend, `fs_ident` or the partition parser reads is the stick's to
choose, parsed in ring 0 with the mount's lock held. A chain, a
directory or a pointer tree is not trusted to END, to be the length its
entry claims, or to name each block once:

- **A walk is bounded by a limit the FORMAT sets, not by reaching an end
  marker**: a FAT32 directory by its 65,536 entries (`FAT_DIR_MAX_BYTES`,
  Linux's `FAT_MAX_DIR_SIZE`), an exFAT directory by 256 MiB and any
  exFAT chain by the cluster count, a FAT32 shrink's directory walk by a
  visited bitmap. A chain that runs past it is a loop; say so once
  through `ratelimit.h`, never per entry.
- **Arithmetic on header fields is 64-bit before it is compared**: two
  FATs of 2^31 sectors wrapped FAT32's data start into the FAT, and an
  NTFS attribute length wrapped `fs_ident`'s walk back to its start.
- **A size the chain does not reach is corruption, not a gap to fill**:
  FAT32 refuses a write into a chain shorter than its file
  (`chain_short()`) rather than zero-fill up to a crafted 2 GiB.
- **A tfs3 block that is already free, or the volume's own, ends the
  walk freeing it** (`t3_free_block_bit()` answers -1) -- ext4's
  `ext4_error()` on a double free -- and **only a block that was really
  freed is discarded**: a TRIM of a refused one would zero the inode
  table it names.
- **A name from a disk is one path component**:
  `k_path_component_from_disk()` turns '/' into '_' and drops "", "." and
  ".." -- FAT32, exFAT and ISO 9660 all call it.

`tools/hostchecks/mediaparse_hostcheck.py` runs the real sources over a
crafted image per rule, and a USB device's replies have
`usbdesc_hostcheck.py`; a new walk over disk data gets a case there.

## AN `fs_ops.mpsafe` BACKEND'S READ, WRITE AND SIZE NEVER WAIT, AND A LOCK-FREE CALL NEVER DECLINES ONCE THE BACKEND HAS WRITTEN

A backend that sets `fs_ops.mpsafe` (ramfs) has its `read_range`,
`write_range` and `size` called from a lock-free `SYS_READ`/`SYS_WRITE`:
no kernel lock, interrupts off, the mount's lock TRYLOCKED
(`fs_read_range_lockless()`, `fs_write_range_lockless()`). So those ops
may take spinlocks (the heap's, the frame allocator's) but never sleep,
never wait for anything, never ask `FS_OP()` to re-run them
(`mount_wait()`), and touch nothing outside their mount's state. A
backend whose op can wait for a disk does not set it. **Its
`lockless_write_ok` vetoes, under the mount's lock, any write whose cost
with interrupts off is not bounded by its length** -- ramfs a missing
file (a create) and a chunk table grown past 128 KiB; NULL vetoes every
lock-free write.

**Every decline comes BEFORE the backend writes**: a failed write may be
partial, and the locked path running it again would append it twice --
so it is answered `-EIO` instead. A new reason for a lock-free write to
fall back to the locked path (a hook that needs the kernel lock) is
tested before the op, or, like the fswatch note, sent afterwards under
the kernel lock (`fs_note_watchers()`). `docs/decisions.md` has
why the locks are trylocked rather than slept on.

## A `read_range_nowait()` WRITES NOTHING OF ITS VOLUME, AND ITS SHARED TAKE OF THE MOUNT'S LOCK HOLDS INTERRUPTS OFF THROUGHOUT

A disk backend that sets `fs_ops.read_range_nowait` (tfs3) answers a read
from memory or returns -1 -- a disk-cache miss (`blkdev_read_cached()`
touches no device), an inode a writer holds, more work than its length --
and the locked path reads instead. It is called by every cached read of
64 KiB or less, the locked `fs_read_range()`'s too, **holding the mount's
lock SHARED with other cores' reads** (`mount_read_trylock()`), so:

- **it writes no volume state**: scratch comes from this core's
  `struct cpu`'s `fs_nowait`, never the mount's buffers; it fills no
  cache (path, name, inode, pointer table) and records no inode hold --
  it checks for a writer's and declines. A new helper on its path that
  writes `sbi` asks `t3_nw(sbi)` first and takes the scratch, or skips
  the write;
- **interrupts stay off from the shared take to its release**, and
  `mount_read_trylock()` refuses otherwise: a reader switched out while
  counted leaves an exclusive taker draining for it, perhaps holding the
  kernel lock the reader needs back -- the hard lockup the first build hit;
- **every exclusive take of a mount's lock goes through `mount.c`'s
  `lock_slot()`, `mount_trylock()` or `exclusive_take()`**, which drain the
  readers. A new way to take it must drain them too.

`docs/decisions.md` has why it is shared rather than trylocked.


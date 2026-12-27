# kernel/fs/ -- the filesystem's locking and read rules

Loaded when working under `kernel/fs/`. Moved from the root CLAUDE.md,
which keeps the rules that bite callers elsewhere.

## The filesystem

- **A listing's state goes in `fs_list()`'s `ctx`, never a global** -- the
  walk can wait with the mount lock dropped, and another listing runs in
  the gap (`docs/conventions/storage.md`).

- **THE FILESYSTEM IS NOT RE-ENTRANT, and each MOUNT has ONE SLEEPING
  LOCK because of it.** A backend walks through per-mount scratch, so
  `FS_OP()` takes that mount's `lock` (a recursive `kmutex` in `struct
  mount`) around every backend call -- and its holder may SLEEP in a
  disk wait. So **never take it, or any kmutex, with the preemption
  guard raised or with interrupts off and no scheduler slot**: behind a
  sleeping holder that spins forever. `kmutex_lock()` logs `taken from
  atomic context` on entry when it happens. **The lock order is PARENT
  MOUNT BEFORE CHILD** (an `fs_list()` callback on `/` may stat `/boot`,
  never the reverse); a mount's lock is taken through `mount.c`'s
  `lock_slot()`/`mount_trylock()`, which give lockdep its depth as the
  subclass -- a take around them reads as a recursion on `option lockdep`. A stretch longer than one fs call that must keep
  the disk quiet uses `fs_exclusive_begin()`/`_end()` (EVERY mount's
  lock, in that order), never the preemption guard -- and anything that
  reaches the DEVICE for a mount (a flush) does so under that mount's
  lock, or exclusion stops promising a quiet disk. The exceptions are
  a data read, an in-place OVERWRITE and a deleted file's pointer-table
  reads (`free_all_blocks()`; a batched delete's `collect_frees()`,
  before its commit), which DROP the lock through
  `mount_io_begin()` -- a block free or exclusion waits for them
  (`mount_io_drain()`), and an allocating write must never drop it. A backend that reads a FILE (iso9660's image,
  usually on its PARENT mount) drops it with `mount_drop_begin()` instead
  -- a gap would deadlock against exclusion, which drains gaps holding
  `/` (`docs/conventions/storage.md`). **One that keeps state across a
  read (FAT) cannot drop it, so it never reads a file at all**: a FAT
  image goes through `loop.c`, the image in memory and `loopd` writing
  it back -- never a synchronous child-to-parent wait.
  **Every block allocator must flush the TRIM queue before handing out
  a block**: a delete's queued discards cross its gaps on that promise.
  **A tfs3 directory's dirents change only through `dirent_insert()` and
  `dirent_remove()`** (or in place, a repoint): a big directory's index
  (`tfs3_dirhash.c`) answers a name it lacks with "no such file", so
  anything that writes a directory block another way calls
  `t3_dh_drop_all()`.
  **A tfs3 inode changes only through `t3_txn_stage_inode()`** -- the
  directory inode cache is coherent by that rule alone; anything that
  writes an inode table block directly must `t3_icache_drop()`.
  **A pointer table the file already has changes only through the
  journal** (`t3_txn_stage_table()`; a truncate and a directory grow
  stage theirs in their own handle): it may already sit staged, and
  that commit would undo an in-place write. Only a table THIS op
  allocated is written in place, and staging must `t3_rcache_drop()`.
  **A batched delete's frees ride its transaction** (`struct t3_pfree`):
  a new path that commits or empties the running transaction releases,
  moves or drops `pf` with it, and one that needs the blocks FREE calls
  `t3_pf_settle()` -- the commit thread TRIMs them first, still marked
  used (`docs/conventions/storage.md`).
  Inside tfs3, an op locks every inode it touches BEFORE changing
  anything (`t3_lock()`; a 0 means return now, FS_OP re-runs it) -- a
  create the inode it makes as well, and a folder changing parents
  `T3_LOCK_DIRMOVE` -- never unlocks by hand, and never waits holding a
  lock. It arms the rollback log (`t3_alog_begin()`) AFTER its last
  wait: the log is the mount's one, and an op let in uses it. A commit
  wait drops the VOLUME lock only for a caller holding an inode lock (an unmount waits those out); fsck, a sync or the idle path
  waits holding it (`commit_wait()`). It does NOT make an
  `fs_list()` callback safe to call `fs_*` on the same mount (that is
  recursion). Finer locking inside a volume: `docs/design/fslock-design.md`.
- **A BACKEND WITH `fs_ops.mpsafe` (ramfs) HAS ITS `read_range`,
  `write_range` AND `size` CALLED WITH NO KERNEL LOCK** and interrupts
  off, its mount's lock trylocked: they never sleep, never wait, never
  ask `FS_OP()` to re-run them, `lockless_write_ok` vetoes a write
  whose cost is not bounded by its length, and a lock-free write
  declines only BEFORE the backend writes (`docs/conventions/storage.md`). **What a
  lock-free resolve walks -- a slot's `used`, `point`, `point_len` and
  `gen` -- changes inside `mt_write_begin()`/`_end()`**, or it walks a
  half-written slot; it reads nothing else of a slot (`fs`, `flags`,
  `dev`) until it holds the slot's lock with the generation unchanged.
- **A `read_range_nowait()` (tfs3) RUNS UNDER THE MOUNT'S LOCK TAKEN
  SHARED -- several cores at once -- so its path WRITES NOTHING OF THE
  VOLUME'S**: scratch from `t3_nw(sbi)` (this core's), no cache filled,
  no inode hold recorded. A helper you add to tfs3's read path that
  writes `sbi` breaks it silently. Every cached `fs_read_range()` of 64
  KiB or less goes through it first. **The shared take holds interrupts
  off to its release, and every exclusive take drains it** (`lock_slot()`,
  `mount_trylock()`, `exclusive_take()`; a new way to take the lock must
  drain too) -- `docs/conventions/storage.md`.
- **A FOLDER'S MODE AND OWNER ARE CACHED BY PATH, WITH NO LOCK**
  (`kernel/include/kernel/dirattr.h`), for the permission walk: a new
  operation that changes a folder's mode, owner or path calls
  `dirattr_forget_all()` (or `dirattr_forget(path)` for that path alone)
  after it lands, or a 0700 folder keeps answering as it was
  (`docs/conventions/storage.md`).
- **THERE IS NO `fs_read()`. A whole-file read goes into memory the
  caller owns: `fs_read_into(path, buf, cap)`**, which REFUSES an
  oversized file rather than truncating; a file that may be large is
  `kmalloc`'d at `fs_size()` by its caller or streamed with
  `fs_read_range()`. The same shape exists for config files:
  `etc_config_load()` + `etc_config_buf_get()` read once and answer many
  keys, because `etc_config_get()` loads and parses the whole file PER
  KEY (a copy from memory while it is unchanged). The load allocates the
  document at the file's size: `etc_config_buf_free()` on every path.

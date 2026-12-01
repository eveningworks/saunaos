# The kernel: memory

Frames and zones, page tables and the ring-3 address map, the heaps, mmap, swap, shared libraries and W^X.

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

- **Kernel stacks are 16 KiB, have a GUARD PAGE, and carry a CANARY**
  (`kernel/proc/scheduler.c`). They are allocated 64 at a time as slots
  are first needed (`slot_grow()`), never inside `struct sched_process`,
  so the page below each one can be unmapped -- Linux's
  `CONFIG_VMAP_STACK` -- and a chunk is kept once used, so a guard page
  is never mapped back. Three things ride with it.
  **The `#DF` gate runs on an IST** (`gdt.c`'s `df_stack`, `tss.ist[0]`,
  set in `idt_init()`): without it an overflow triple-faults and the
  machine reboots with nothing printed, because the push that would
  report the #PF is itself on the broken stack. **A canary at each stack
  base is checked on every switch**, covering the frame big enough to
  step OVER the guard. And **`-Wframe-larger-than=1024` is in CFLAGS**
  (2048 for `kernel/shell/`, which runs on the kernel context's stack). **A
  frame is not the sum of what you can see** -- GCC overlaps disjoint
  locals and stops once an address escapes; `-fstack-usage` answers it
  in one command, where reasoning about which struct was biggest
  answered it wrongly twice. The bug that caused all this: an 8 KiB
  stack overflowed on `SYS_SETTING` -> `etc_config` -> VFS -> TFS3 ->
  ATA and zeroed the NEXT SLOT'S saved trapframe, so the window manager
  `iretq`'d into CS=0. **Do not grow a kernel stack dynamically** -- no
  mainstream kernel does; the reasoning is in `docs/decisions.md`.
  **There are TWO owners and they share `kernel/include/kernel/kstack.h`**: the
  scheduler's per-slot stacks and `process.c`'s LEGACY loader stack,
  which a KTEST's `elf_run_from_fs()` still uses (it was what `run` and
  `config set` at the physical shell used) -- fixing only the first left
  `config set` double-faulting the kernel. **`kstack` at the shell reports all of
  it**, including (`kstack track on`) which syscall pushed the water
  line down. Reach for it BEFORE a crash.

- **`meminfo audit` COMPARES PAGE TABLES AGAINST THE ALLOCATOR.**
  The invariant: every frame a live mapping points at must be one pmm
  considers HANDED OUT. A mapping of a free frame is memory the
  allocator may give to somebody else while the process is still using
  it -- and it costs nothing until that happens, which is exactly why
  nobody noticed. `api/mm_audit.h` (`mm_audit_report()`) walks every
  live address space; `vmm_audit_space()` does one. Three counters are
  descriptive and one is a bug: **`dangling`**. Two things to know.
  **`unmanaged` is NORMAL, not a finding** -- a framebuffer is MMIO, not
  RAM pmm ever accounted for, and the desktop legitimately shows ~900
  such pages. And **borrowed pages are audited too, on purpose**: a
  borrowed mapping whose real owner freed the frame is precisely the
  use-after-free worth catching. **It does NOT find ordinary leaks** (a
  used frame nothing references) -- page tables, the heap, the kernel
  image and DMA buffers all hold frames no page table points at, so that
  direction needs every owner to declare its frames; see
  `docs/roadmap/roadmap.md`.

- **A PROCESS'S MEMORY IS FREED WHEN IT DIES, NOT WHEN IT IS REAPED --
  and killing needs a DIFFERENT entry point from exiting.**
  `syscall_process_exit_cleanup()` is for a process ending itself and
  switches CR3 to the kernel's address space on the way;
  `syscall_process_kill_cleanup()` is for `scheduler_kill()` and leaves
  CR3 alone, because the caller there is a different, still-running
  process (the WM force-quitting a client) that would otherwise resume
  in the wrong address space. Neither used to run on the kill path at
  all, so every kill leaked ~18 frames permanently, reachable from the
  desktop via Force Quit. Two ordering rules: the teardown runs AFTER
  `win_server_client_gone()` (which reaches into address spaces and
  needs this one alive), and `pml4_phys` is zeroed straight after so
  nothing follows it again. `tools/tests/sweep/frame_balance.py` covers both paths.

- **A SWAPPED PAGE IS A NON-PRESENT PTE THAT STILL RECORDS THE PAGE, AND
  A WALKER THAT READS ONE AS A HOLE LEAKS ITS SLOT.** `PAGE_SWAPPED` is
  PTE bit 10 with `PAGE_PRESENT` clear and the swap slot where the
  frame's address used to be (`kernel/mm/vmm.c`, Linux's `swp_entry_t`).
  So "not present" no longer means "nothing was mapped here": unmap,
  release and address-space teardown each have to give the slot back,
  because the process cannot -- it does not know the number -- and
  **nothing audits slot usage the way `meminfo --audit` audits frames**,
  so a leak here has no detector at all. It would surface much later as
  a swap area that fills up with nothing swapped. Two more things.
  `vmm_set_swap_entry()` is the ONE place that decides what may be
  evicted (present, OWNED, and a frame pmm manages), so a reclaimer
  cannot get the rule wrong without editing that function. And leaving
  `PAGE_PRESENT` set -- the obvious way to write the entry, since the
  slot needs somewhere to live -- makes it a present mapping of a freed
  frame, which the existing audit correctly calls `dangling`. Nothing
  evicts yet; see `docs/design/swap-design.md` for the stage that will.

- **A HIDDEN (`PROT_NONE`) PAGE IS A NON-PRESENT PTE THAT STILL HOLDS
  ITS FRAME, AND A WALKER THAT READS ONE AS A HOLE LEAKS IT.**
  `mprotect(PROT_NONE)` on a touched page clears `PAGE_PRESENT` and sets
  `PAGE_PROTNONE` (bit 52), keeping the frame, its refcount and its bytes
  -- Linux's `_PAGE_PROTNONE`, and POSIX's promise that the data is still
  there when the page is made accessible again. So teardown, `munmap`,
  fork and the audit each test `held_frame()` (present OR hidden), never
  `PAGE_PRESENT` alone; fork shares a hidden frame and the later
  `mprotect()` gives it back COW. A hidden page stays CHARGED to the data
  limit (`sched_mm.hidden_pages`, kept by every path that hides, shows or
  releases one). A loop over a mapping's pages skips page
  tables that were never built (`vmm_user_skip_absent()`): a reservation
  is terabytes long, and page by page that is minutes.

- **A USER MAPPING SAYS WHETHER IT OWNS ITS FRAME, and getting that
  wrong is silent.** `vmm_destroy_address_space()` frees every frame it
  finds in a dying process's page tables, so anything mapped in that the
  process does NOT own must go through `vmm_map_user_borrowed()`
  (`PAGE_BORROWED`, a spare PTE bit). The question to ask at any new
  mapping site is **who calls `pmm_free_frame()` for this frame?** -- if
  the answer is not "this address space's teardown", it is borrowed.
  Five sites were wrong, including the font (pages of the KERNEL IMAGE,
  mapped read-only into every GUI client) and the compositor's poison
  page -- one frame mapped at every page of a slot, so an owning
  teardown freed a permanent singleton dozens of times. (That page is
  gone now: a compositor maps a client's buffer itself.)
  **The trap in MEASURING it: an over-free fires ONCE and then goes
  quiet**, because `pmm_free_frame()` only counts a frame that was
  marked used -- so `+4, +0, +0` reads as noise then health, and is not.
  Check on a fresh boot and believe only the first cycle;
  `tools/tests/sweep/frame_balance.py` does exactly that. This is NOT refcounting --
  it says "somebody else frees this", not "count me" -- and CoW and
  `MAP_SHARED` still need a real per-frame refcount. See
  `docs/decisions.md`.

- **Kernel code touches user memory ONLY through `vmm.h`'s copy
  helpers** (`vmm_copy_from_user`/`_to_user`/`_string_from_user`).
  CR4.SMEP and CR4.SMAP are on wherever the CPU has them
  (`paging_enable_smep_smap()`), so a raw `*(T *)user_ptr` in ring-0
  code is a page fault, not a subtle bug. The helpers walk to the frame
  and copy through the kernel's own identity map (U=0), which SMAP does
  not police -- **so this kernel sets EFLAGS.AC nowhere and there is no
  STAC/CLAC window in which the protection is off.** They also subsume
  `vmm_validate_user_range()` where it used to be paired with a manual
  copy loop, closing the gap between checking a mapping and using it.
  Two traps: `paging_make_user_page()` adds U=1 to the KERNEL's own
  identity mapping, so any page it touches becomes SMAP-protected
  against the kernel's normal access to it; and **both bits are absent
  on QEMU's default `qemu64`**, so `--cpu max` is the only way the
  hardware path runs (the KTESTs assert CR4 against CPUID rather than
  demanding the bits, so they are meaningful under both). See
  `docs/decisions.md`.

- **THE KERNEL NEVER WRITES A READ-ONLY USER PAGE, because a read-only
  frame may be every process's.** The identity-map copy never faults,
  so the W bit is checked by hand: anything the kernel writes through a
  user page's physical address -- the copy helpers, a wakeword, a ring-3
  driver's status page -- takes it from `vmm_user_phys_for_write()`,
  which un-shares a COW leaf and refuses one that is not writable. The
  image cache lends `/bin`, `/lib` and `/tests` text to every process,
  and before this a `read()` into a text address rewrote it for all of
  them (5de3f7d3).

- **`SYS_SBRK` RESERVES; THE PAGE ARRIVES ON TOUCH.** The break is a
  claim, not a mapping, which is what makes the ~2046 MiB per-process
  heap affordable. Four things to know. **sbrk can no longer report OUT
  OF MEMORY** -- it refuses only a request past `UADDR_HEAP_LIMIT`, and
  the machine running out kills the process at the page it cannot be
  given; that is overcommit, as on Linux. **The fault handler is NOT the
  only entry point**, which is the trap: ring 0 walks page tables rather
  than dereferencing user pointers, so a syscall handed an untouched
  buffer never faults -- it gets a walk that finds nothing. Hence a
  REGISTERED hook (`vmm_set_fault_handler`, `kernel/mm/vmm.c`) with
  three callers: the #PF handler, the copy helpers, and
  `vmm_validate_user_range()`. **Those last two are redundant with each
  other**, so a positive control that disables one reddens NOTHING --
  disable both, and `guard_test`'s two "untouched sbrk page" checks are
  the ones that fire. And **`mapped_end` is gone** from
  `struct sched_mm`: the page tables already record which pages exist,
  and a second record could only disagree with them silently.

- **THE RING-3 MAP IS SIZED FOR 4K, and a region's END is what the next
  thing must clear.** `WIN_BUFFER_STRIDE` is 64 MiB (a 3840x2160x4
  buffer is 31.6 MiB), `WIN_CLIENT_BASE` `0x8080000000`,
  `WIN_COMPOSITOR_BASE` `0x80A0000000` (16 GiB -- 64 pids x 4 windows),
  `WIN_FB_VADDR` `0x8500000000`, heap ~2038 MiB below the stack. The
  trap: the compositor region is DERIVED
  (`MAX_PIDS * CLIENT_MAX * STRIDE`), so its base looks isolated while
  it spans gigabytes. (Window buffers have since become shm objects with
  no fixed address or contiguity; the screen bounds their size --
  `docs/conventions/gui-compositor.md`.)

- **RING-3 MEMORY COMES FROM `pmm_alloc_user_frame()`, AND A DEMAND
  FAULT THAT GETS NONE CALLS `oom_note()`.** A frame that becomes a
  process's memory -- a heap, stack or mmap page, a COW copy, an ELF
  segment, a shm object, a ramfs chunk -- stops at the USER RESERVE
  (`api/pmm.h`, Linux's min watermark: sqrt(16 x RAM in KiB) KiB,
  clamped to [128 KiB, 64 MiB]), so the kernel can still allocate while
  memory is short. A plain `pmm_alloc_frame(PMM_ZONE_ANY)` for user
  memory is the bug: it drains the frames the OOM killer needs to run.
  A DEMAND fault site (heap, stack, mmap, a COW break) that finds no
  frame calls `oom_note()` before returning its failure, which is how
  the #PF handler and the copy helpers tell "out of memory" from a wild
  pointer -- the killer (`kernel/include/kernel/oom.h`) then ends the process with the
  most PRIVATE memory (what its end frees),
  never init, a kernel thread or the compositor, and retries the fault.
  A site that returns failure without the note reads as a crash.
  Eager sites (fork, exec, shm creation, ramfs) refuse with -ENOMEM
  instead; `kernel.oom_kill_allocating_task on` is the control, and
  `tools/tests/sweep/oom_test.py` the proof.

- **A FRAME IS ALLOCATED FROM A ZONE, EVERY CALLER NAMES ONE, AND
  `kmalloc` MEMORY MAY BE ABOVE 4 GiB.** `pmm_alloc_frame(zone)` and
  `pmm_alloc_contiguous(count, zone)` -- Linux's gfp mask at every site,
  in miniature -- with `DMA32` meaning below 4 GiB and `ANY` meaning
  anywhere managed, high zone first. The bitmaps are SIZED FROM THE
  MEMORY MAP at `pmm_init()` and carved out of low RAM; the identity map
  is EXTENDED over every usable region above 4 GiB in whole 2 MiB slots
  right after (`paging_extend_identity_map()`, PDPT entries in PML4[0],
  so every process sees it), and pmm manages the high zone at that
  granule so a managed high frame is always a mapped one. **Everything
  CPU-only is on `ANY`** -- the kernel heap, user stacks, the stack and
  heap fault-ins, mmap's pages, ELF images, page tables and the
  compositor's window buffers -- and `DMA32` is what a DEVICE reads.
  Five things to know. **A `kmalloc` buffer is NOT a DMA target
  for a 32-bit engine** -- the ATA PRD and AC97 BDL registers are 32-bit
  by specification, so anything they point at comes from `DMA32` frames,
  and a driver that hands a `kmalloc` pointer to such a register works
  on every QEMU boot and corrupts memory on the 8 GB laptop. **An MMIO
  window above 4 GiB is NOT identity-mapped**: QEMU's 64-bit PCI window
  is at 768 GiB, inside the ring-3 half, so `paging_map_device()` is
  `ioremap` -- it returns a pointer in the `UADDR_KDEV_BASE` arena and
  the driver keeps that pointer, never the BAR. **`pmm_total_frames()`/
  `pmm_free_frames()` count BOTH zones**, so a reader that means "what
  ring 3 can use today" asks `pmm_zone_*_frames(PMM_ZONE_DMA32)` --
  ramfs's budget does. About no longer subtracts anything: usable is
  every managed frame. **AND THE FALLBACK STOPS AT A FLOOR** -- `ANY`
  falls back into DMA32 when the high zone is empty, and without a floor
  user pages would drain the one zone a 32-bit engine can reach, so a
  driver is refused with gigabytes free. `pmm_dma32_reserve_frames()` is
  a sixteenth of DMA32 clamped to [16 MiB, 128 MiB], zero on a machine
  with no high zone, and a caller that NAMED `DMA32` ignores it
  (Linux's `lowmem_reserve_ratio`); `meminfo` prints it beside what is
  left below 4 GiB, and `kernel.dma32_reserve_kb` sets it at runtime
  (`auto` = the policy; the user reserve is `kernel.min_free_kb`). And **the checks that prove any of it SKIP on the
  ordinary boot**: the `mm` and `paging` above-4-GiB tests need
  `ktest_run.py --mem 8192`, which is what `tools/tests/sweep/highmem_test.py` runs
  and refuses to count as passed if they skipped -- with the DMA32
  floor's own check the INVERSE, since the fallback it guards only runs
  on a machine with no high zone. Under 8 GiB the whole suite is run,
  because that is where the virtio BAR moves;
  `tools/tests/sweep/highmem_consume.py` is the ring-3 half, six processes holding
  5 GiB of high frames at once.

- **`SYS_SBRK` is PER PROCESS.** The break lives in
  `struct sched_process` as a `struct sched_mm`, armed when the slot
  is created; the syscall reaches it through `scheduler_current_mm()`,
  which returns NULL for the kernel context -- meaning "not a scheduled
  process", never "no heap". `elf_run.c`'s legacy blocking loader keeps
  its own single slot (it has no scheduler slot to use) of the SAME type
  through the same handler, so the two owners cannot drift. See
  `docs/decisions.md`.

- **A RING-3 IMAGE HAS NO SIZE LIMIT, BECAUSE THE HEAP STARTS WHERE IT
  ENDS.** `elf_load()` reports the page-aligned end of the highest
  `PT_LOAD` (`out_image_end`) and both loaders arm the process's heap
  there -- `struct sched_mm.heap_base`, per process, which is Linux's
  `set_brk()` in `fs/binfmt_elf.c`. It used to be a fixed 1 MiB above
  the image base with a matching `ASSERT` in `userland/libs/rt/link.ld`, so a
  program that grew past a megabyte failed to LINK. Three traps. **The
  image end is the MAXIMUM over segments, not the last one's** --
  program headers need not be in address order, and taking the last
  starts the heap underneath a segment that was just mapped (no fault;
  corruption on the first `malloc`). **`elf.c`'s `ELF_IMAGE_END` moved
  rather than went away**: it is `UADDR_GUARD_BASE` now, because the
  stack is still mapped after the segments and a greedy one would be
  replaced by it. And **`UADDR_HEAP_MIN_BASE` is a FLOOR, not a base** --
  what the legacy loader uses when it has no image end to derive from.
  See `docs/decisions.md`.

- **THE USER STACK IS RESERVED AND GROWN ON FAULT -- ANY fault in its
  8 MiB.** 8 MiB of reservation (`UADDR_STACK_MAX_PAGES`,
  Linux's default `RLIMIT_STACK`), of which the loader maps four pages
  as a starting working set; the rest arrives through the SAME
  `uheap_fault()` hook the heap uses -- Linux's `expand_downwards()`.
  Raising the old page count instead would have been one line and a
  per-process tax, because the loader maps stack pages EAGERLY. **A
  fault however far below the mapped bottom is growth** (Linux since
  4.20; the old 64 KiB refusal killed a 256 KiB frame), so what still
  faults is the 1 MiB guard below the floor (`UADDR_GUARD_PAGES`,
  Linux's `stack_guard_gap`).
  **Anything bounding a signal frame or a stack address must test
  `UADDR_STACK_FLOOR`, never the current bottom** -- `signal.c`'s
  `frame_fits()` did the latter, which would refuse a legal frame on any
  process that had grown. And **no KTEST can see growth at all**: the
  map macros are correct whether or not the handler grows anything, so
  the proof is `userland/tests/stackgrow_test.c`.

- **The ring-3 address-space map is `kernel/include/kernel/uaddr.h`,
  stated once.** Heap floor, heap limit, guard region, the stack's
  floor/initial bottom/top and page counts, read by `sched_fork.c`'s
  spawn path, `elf_run.c`'s legacy loader, `SYS_SBRK` and `idt.c`'s
  fault report. **Two boundaries are NOT here and cannot be** --
  `heap_base` and `stack_bottom` are per process and live in
  `struct sched_mm`, because neither is knowable until a particular ELF
  has been loaded and a particular call chain has run; what this header
  fixes is the envelope they move inside. **The guard
  region below the stack is defined by being UNMAPPED** -- there is no
  PTE to set, so an overflow always faulted; what the header buys is
  that sbrk is bounded against it (it had NO ceiling, and a big enough
  request mapped pages over the live stack with nothing faulting or
  logged) and that a fault there is reported as `Stack overflow` rather
  than as an anonymous #PF. mmap landed BESIDE this map, in its own
  arena above the window regions, precisely so nothing here moved;
  ASLR is still the change that replaces the header rather than adding
  to it. See `docs/decisions.md`.

- **`SYS_MMAP` IS A REGION LIST, ITS ARENA IS ITS OWN RANGE, AND A
  FILE-BACKED FAULT-IN REFUSES INSIDE AN `FS_OP`.** `kernel/mm/mmap.c`;
  the metadata is `struct sched_mm`'s region list, grown on demand
  (`regions_grow()`) and freed with the address space, the mappings live in
  `UADDR_MMAP_BASE..LIMIT` above every window region (nothing in the
  existing map moved), and every mapping is a RESERVATION faulted in
  through `uheap_fault()`'s arena branch, exactly as the heap and stack
  are. Frames are ordinary OWNED user pages, so teardown frees them
  with the address space and `SYS_MUNMAP` (`vmm_release_user_page()`)
  is the only hand-freeing path. Six things to know. **A file-backed
  fault-in refuses while `scheduler_preempt_depth() > 0`** -- reading
  the backing file from inside an FS_OP would re-enter the backend's
  scratch state, the recursion the guard cannot see; no such path
  exists today (backends touch only kernel buffers, and syscalls fault
  user ranges in BEFORE FS_OP), and the refusal is what keeps that an
  invariant rather than an accident. **A file region is remembered by
  ABSOLUTE PATH, not by pinning the fd** (an fd is table state and the
  fault can arrive after close); the cost is that a deleted backing
  file makes the next untouched page's fault fatal, said in the log.
  **Pages are snapshots**: what the file held at first touch, never
  updated, and MAP_SHARED is refused. **MAP_FIXED refuses overlap with
  -EEXIST where POSIX replaces** -- replace is munmap-then-map, two
  calls a caller can say on purpose. **A munmap range must lie within
  ONE region**, and a middle split takes a free slot BEFORE unmapping
  so a full table refuses whole. **`/bin/pmap` prints it all** through
  `QUERY_PROCMAP` (image/heap/stack synthesized beside the regions),
  and the sizes it prints are reservations, not residency.

- **A DYNAMIC EXECUTABLE IS ENTERED THROUGH `/lib/ld-toy.so`, AND THE
  KERNEL NEVER LEARNS ET_DYN.** `spawn` sees `PT_INTERP`, loads the
  interpreter as a SECOND fixed-base image (`ELF_LDSO_BASE`,
  `kernel/include/kernel/elf.h` and `userland/libs/ldso/link.ld` must
  agree) and enters it with a minimal auxv (`abi/auxv.h`); the loader
  maps every `DT_NEEDED` library with mmap, applies relocations
  eagerly, and jumps to `AT_ENTRY`. Five things to know. **The legacy
  `run` loader REFUSES a dynamic binary by name** ("use spawn") -- it
  cannot load a second image. **A library must link `--hash-style=sysv
  -z max-page-size=4096 -fpic**, and a dynamic executable
  `--hash-style=sysv -z nocopyreloc --export-dynamic` with
  `link-dyn.ld` -- the Makefile's dynlink rules carry the reasons, and
  the loader refuses a non-congruent .so by name. **The loader is
  freestanding**: tolibc is what it loads and libsys's errno is
  `__thread`, so it carries private syscall stubs -- nothing in
  `userland/libs/ldso/` may include a header that drags either in. **A
  `DT_NEEDED` name resolves against `/lib` and nowhere else** -- no
  search path, no rpath. **Symbols resolve exe-first**, which is what
  lets a library call back into the program (`--export-dynamic`'s
  whole point, and the shape a shared libc's `__errno_location` call
  needs).

- **EVERY `/bin` AND GUI PROGRAM LINKS `/lib/libc.so` AND THE TOOLKIT
  LIBRARIES IT CALLS; init, reboot AND `/tests` ARE STATIC; AND THE `#`
  SHELL'S BARE NAME SPAWNS.** The toolkit is four libraries,
  `libbase`/`libnet`/`libmedia`/`libui` (`userland/libs/`, plus the
  compiled-twice `kernel/lib` sources in libbase), each built from its
  archive's sources a second time with `-fpic`, as `libc.so` is, and
  named on every link line under `--as-needed`; the archives stay for
  the static set. The
  static set is a rescue-and-harness contract: init boots a machine
  with `/lib` missing, `/bin/reboot` has to run in the window between
  `remote.py flash` replacing `/lib` and the reboot itself, and
  `usertest_run.py` drives `/tests` through `run`, whose exit banner is
  its assertion. **`toywm` is NOT in that set** -- this entry and two
  Makefile comments claimed it was, on the strength of the window
  manager's sources sitting outside the Makefile's old program-directory
  list, but its `main()` is
  `userland/apps/system/toywm/toywm.c` and it links dynamically like any other
  GUI program (`readelf -d build/userland/apps/system/toywm/toywm.elf` names
  two `NEEDED`); `docs/roadmap/roadmap.md` carries the papercut. A bare name at the `#` prompt is spawn-and-wait now
  (`shell_exec_name()`), which is what lets a dynamic `cat` work
  there. Four things to know. **A foreground job's terminal handoff
  rides ON the spawn** -- `SPAWN_FOREGROUND` (musl's
  POSIX_SPAWN_TCSETPGROUP); a tcsetpgrp after the spawn has a race the
  child can win, and it presented as the fullscreen editor stopped by
  its own SIGTTIN with its UI already drawn. **`fd_inherit()`'s parent
  is NAMED, never read off CR3** -- a kernel-context caller runs with
  whatever address space the scheduler last loaded, and its child once
  inherited a Terminal window's pty because of it. **`/bin`, `/lib` and
  `/tests` pages come from the system image cache**
  (`kernel/mm/imgcache.c`): a read-only page -- an mmap'd library's or
  a loaded program's -- is mapped BORROWED into every process (one
  frame of libc text, total), writable pages are copied from it, and a
  LENT frame is never freed, because no count says when its last
  mapping went. Its path policy (`imgcache_path_ok()`) is what makes
  that honest -- do not widen it to a directory a user writes; a vfs
  call that changes a file's bytes must end in `changed()`, which
  forgets it. **pthread is `libc_nonshared.a`**
  (glibc's shape): its `__thread g_self` is TLS a library may not
  carry here, where errno is libsys's and needs nothing.

- **The kernel heap has a debug mode, and it is a RUNTIME toggle**
  (`heap debug on|off`, `heap check`; `heap_set_debug()` from a test).
  Blocks allocated while it is on get a red-zone each side and are
  poisoned on free; a violation is logged and the block QUARANTINED
  (leaked on purpose -- its metadata is what proved untrustworthy), so
  detection stays assertable from a KTEST instead of needing a panic.
  The trap, if you touch the allocator (`kernel/lib/heap_core.c` --
  SHARED with ring 3's malloc, so a change there lands in both): blocks
  of both shapes coexist, and `kfree()` tells them apart by reading the
  eight bytes before the payload -- `HEAP_RZ_MAGIC` in a red-zoned
  block, the header's `prev` in a plain one. **That is only unambiguous
  because every heap pointer is canonical with bits 63:48 clear (the
  kernel map ends at 512 GiB, the ring-3 map sits just above) while the
  magic's top 16 bits are `0xC0DE`**, and because `prev` is the
  header's LAST field. Break either and the failure is silent, on the
  freeing path. See `docs/decisions.md`.

- **The kernel RELOCATES ITSELF at boot -- it is not running where it
  was linked.** `kernel_relocate_boot()` (`kernel/arch/x86_64/reloc.c`)
  runs from `long_mode_start`, picks a random 2 MiB-aligned base, copies
  the image there, patches its absolute references from the `.krelocs`
  table and repoints CR3 at the copied page tables. `dmesg` says where
  it landed; **`nokaslr` on the GRUB command line turns it off**, which
  is the first thing to try if something breaks in a way that smells
  address-dependent. Four things to know before touching any of it: it
  **cannot log** (serial isn't up -- decisions go into globals that
  `kernel_main()` prints), it **cannot call `krandom_init()`** (that
  spins on a PIT that hasn't started), every global it sets must be
  assigned **before the copy** or it lands only in the abandoned image,
  and `.krelocs` must stay after `.data` and before `.bss` in
  `kernel/arch/x86_64/linker.ld`. The one that cost a near-miss: `paging.c` reaches the
  page tables by LINKER SYMBOL, so a relocation that forgets CR3 leaves
  W^X silently not applied -- **and every W^X KTEST stays green**,
  because they read the same symbol the code wrote. Only the KTEST that
  asks the CPU for CR3 catches it. See `docs/decisions.md`.

## A PAGE-TABLE CHANGE FLUSHES THROUGH `tlb.h`, AND EVERY CR3 LOAD IS RECORDED

Since SMP stage 6 (`docs/design/smp-design.md`) another core may hold a
mapping in its TLB, and it is flushed only if the change says so.

- **A CHANGE TO A PRESENT USER LEAF ENDS IN `tlb_flush_user_page()`**
  (or `tlb_flush_user_space()` for a whole walk) -- never a bare
  `invlpg`, which flushes this core alone. A frame unmapped is freed
  only AFTER it: the call returns when every target has answered.
  Making a NOT-present entry present needs nothing, as before.
- **A KERNEL-MAP CHANGE ENDS IN `tlb_flush_kernel()`**, which reaches
  every online core. A local CR3 reload is right only inside a protocol
  each core runs for itself (`paging.c`'s `flush_tlb_here()`, the
  MTRR/PAT change).
- **A NEW CR3 LOAD GOES THROUGH `tlb_load_cr3()`** (what
  `vmm_switch_address_space()` is). A raw `mov cr3` leaves `struct
  cpu->cr3` naming the old space, so the new one's shootdowns miss this
  core.
- **A NEW SPIN THAT WAITS WITH INTERRUPTS OFF CALLS `tlb_service()`**,
  as `spinlock.c`'s `take()` does: the sender holds the kernel lock and
  waits for this core's answer, so a core that can neither take the IPI
  nor answer it deadlocks the machine.

## RING-3 `malloc` TAKES A LOCK; THE KERNEL'S DOES NOT.

`kernel/lib/heap_core.c` is compiled into both rings and holds one
block list and its size-class free lists, so a caller interrupted
between taking a block off its list and marking it `HEAP_IN_USE` can
hand two callers the same block. `kmalloc()`, `krealloc()`, `kfree()`,
`heap_check()` and `heap_validate()` take `heap_os_lock()`, which each
ring implements for itself (`api/heap_os.h`):

- **Ring 3: a real lock**, a `ulock` that parks on a futex (`rt/ulock.h`). A process has
  threads now and they are preempted at any instruction. **The slab in
  front of it (`userland/libs/libc/malloc.c`) has a second lock of the same
  shape, always taken FIRST** -- a span comes from `kmalloc()`.
- **Ring 0: preemption off** (`kernel/mm/heap_os.c`), not a lock: it
  was a no-op until the syscall gate became a trap gate, and it is
  correct under the big kernel lock; it **ends at SMP stage 7** --
  `docs/design/smp-design.md` names the kernel heap as split #1,
  and these two bodies are the slot it fills.

**THE RACE IS REAL BY INSPECTION AND WAS NOT REPRODUCIBLE.** The control
was run three times with the ring-3 lock emptied out -- 600 allocations,
then 8000 against a fragmented list, then 8000 against a list whose
holes were all too small to satisfy any request, so every allocation
walked its full length. None of them failed. The window is a few
instructions wide, preemption arrives on a 100 Hz timer and there is one
core, so the odds per call are somewhere around one in a million. The
lock is defence and an SMP prerequisite, not a fix for an observed
failure -- and `/tests/heaprace_test` is honest about which of those it
can show.

**`malloc` IS NOT ASYNC-SIGNAL-SAFE**, and now it can hang rather than
merely corrupt: the lock is not recursive, so a signal handler that
allocates while its own thread holds it deadlocks. That is true of every
libc's malloc, glibc's included.

## AN ADDRESS SPACE'S REGIONS, BREAK AND FAULT-INS ARE UNDER ITS LOCK, TAKEN AFTER ANY MOUNT'S

`struct sched_mm` carries a sleeping lock (`mm_lock()`, `kernel/include/kernel/mmap.h`;
Linux's `mmap_lock` without its readers' side). mmap, munmap, the break,
the DMA and BAR maps, a fork's copy and every fault-in in the mmap arena
hold it: without it a sibling's fault re-mapped a page munmap had just
released, and a regrow of the region list freed an array a preempted
sibling still pointed into. **The order is a mount's lock BEFORE it** --
a `read()` into an unmapped page faults with its volume held -- so a
holder touches no filesystem: a file fault-in copies its region, drops
the lock across the read and checks the region is still the same after.
**A fault with the preemption guard raised TRIES the lock** and fails the
access when it is held (a kmutex cannot be waited for there). The lock is
16 bytes of `lock_word` in an api/ header that may not name `struct
kmutex`; a fork's copy of the struct and a recycled slot reset it.

The shm tables' lock is the preemption guard (nothing under it sleeps):
**an object's index is never held across a gap without its reference** --
a lookup that will use it takes the reference in the same guarded step,
and a create allocates its frames first and publishes under the guard,
asking the name and the data limit again there.

## A PAGE TABLE OR A FAULTED-IN PAGE IS INSTALLED ONLY WHERE NOTHING IS YET

A fault-in from inside a syscall (the copy helpers' `fault_in_user()`)
allocates with interrupts on at the flag, and a second fault-in in the
same address space can run between "entry empty" and the store. Storing
regardless overwrote the first one's table, and with it a mapping
(`tests/pagerace_test`). **Allocate, then install only if still absent,
and free your own on losing**: `ensure_next_level()` does it for tables,
`vmm_map_user_fresh()` (`VMM_MAP_EXISTS`) for a demand-faulted page.
`vmm_map_user_page()` still overwrites, which a deliberate remap wants.
The frame allocator itself changes its bitmap, counts and references with
interrupts off -- Linux's zone lock is taken the same way.

## WRITE-COMBINING IS A 4 KiB DECISION: A 2 MiB PAGE A RANGE ONLY PARTLY COVERS IS SPLIT BEFORE IT IS TYPED

`paging_set_write_combining()` (PAT path) used to retype every 2 MiB
identity-map page a range touched, on the assumption -- true of a VESA
framebuffer far above RAM, false of anything the frame allocator hands
out -- that nothing else lived in those pages. The Intel driver's extra
scanouts are pmm frames, so nine 2 MiB pages of ordinary RAM became
write-combined with them: gfx's back buffer landed there and a console
scroll cost 37 ms a line (reads from WC memory run at bus speed), and
any process page in that range would have read as slowly. Now a huge
page the range covers whole is retyped as one; a partial one is split
into a 4 KiB table from a small pool (`MAX_WC_TABLES`, each leaf
keeping its W^X permissions and cache type) and only the covered leaves
are typed -- Linux's `set_memory_wc` shape. Three things to know. **The
pool is exhausted loudly**: a range whose split table cannot be had is
logged and left partly cached, never silently retyped whole. **A test
can give a frame back**: `paging_clear_write_combining()` exists for
the KTEST and nothing else. And **`gfxbench` writes its figures to the
kernel log**, so the laptop's console numbers are readable over the
network after a Start > Exit to shell run.

## W^X IS REFUSED, NOT ADVISED -- WRITE CODE RW, THEN `mprotect()` IT RX, UNDER `prot_exec`

`PROT_WRITE | PROT_EXEC` is -EACCES from `mmap()` and `mprotect()`, and an
ELF segment with both flags does not load. A JIT writes a block into an
RW anonymous mapping, then makes those pages RX (`mprotect()` changes
anonymous memory only, and `munmap()` spans the regions it split). A
sandboxed process needs the `prot_exec` promise for executable memory it
could have written -- anonymous, or a file outside `/bin`, `/lib` and
`/tests` -- and is killed with SIGSYS without it, as for any other group.
Why each rule: `docs/decisions/kernel-memory.md`, "W^X for every mapping, and
executable memory a program wrote needs `prot_exec`".

## A FREED FRAME MAY COME BACK ZERO-FILLED, AND A FREE IS NOT A RETURN TO THE HOST UNLESS IT REACHES THE FRAME ALLOCATOR

Under a hypervisor with free page reporting (`make run`'s default
`virtio-balloon`, `kernel/include/kernel/page_report.h`), a wholly free
2 MiB block is told to the host, which discards it; the next touch of
any frame in it reads zeros. So:

- **Nothing may rely on a freed frame keeping its contents** -- not a
  "free, then read it back" shortcut, not a debug pattern checked after
  reallocation. It was never promised; it is now false in practice.
  An allocator that hands out a frame must zero or fill it itself.
- **Memory reaches the host only through pmm.** A `kfree()` does when
  it leaves a whole heap region free (`give_back_region()`); a region
  holding one live block stays. **Test reporting by host RSS** --
  `memtest 400`, or a `/tmp` file deleted -- never by the guest's own
  free count alone.
- **The walk runs from `scheduler_idle()`**, never from a free path; a
  busy machine reports when it next idles, about 2 s after a block's
  worth of frames has been freed.
- **A reporter that stops answering loses the frames in flight
  forever** (`PAGE_REPORT_LOST`): the device may still discard them, so
  they must never be handed out again.

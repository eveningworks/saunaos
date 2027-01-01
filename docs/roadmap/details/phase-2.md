# Roadmap details: Phase 2 -- memory

The long form of the open items in [roadmap.md](../roadmap.md)'s **Phase 2 -- memory**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.

### Demand paging & shared memory

Today a process's pages are all mapped up front, and every process gets
its own private copy of everything. That's the simplest thing that works,
and it's why `fork()` (`fork()`/`exec()`-style process model) needs copy-on-write to not be
absurd -- but COW is one instance of a general mechanism this kernel
doesn't have: deciding what to map at fault time rather than at load
time.

Build the general version once: a page-fault handler that consults a
per-process mapping description, then allocate-on-first-touch, then
file-backed `mmap`, then `MAP_SHARED` between processes. Shared read-only
text pages between two instances of the same binary fall out of it almost
for free, and are a satisfying thing to demonstrate in Task Manager
(two Calculator windows, one copy of the code).

Ordering note: this and `fork()`/`exec()`-style process model's COW are the same machinery. Whoever
does either should look at the other first -- doing `fork()`/`exec()`-style process model's COW as
a `fork()`-specific special case would mean writing it twice.

### Ring-3 ASLR for `/lib/ld-toy.so`: the kernel applies its relocations, so the loader moves without relocating itself

The loader is a fixed-base `ET_EXEC` on purpose: one that relocates itself
runs with wrong globals until it is done. So link it `-pie` and let the
KERNEL add the bias to its `R_X86_64_RELATIVE` entries before entering it,
as `reloc.c` does for the kernel's own image. Two things it touches: the
image cache keys a shared page by (path, segment, ADDRESS), so the key
becomes the offset or every process gets a private copy of the loader's
text; and `tools/gdb/saunaos.py` adds its symbols at a fixed address.

### Position-independent programs (PIE), so a program's own code moves each run -- the build, `elf.c` and the SDK's compiler

What closes the last fixed code. `elf.c` takes `ET_EXEC` at
`ELF_IMAGE_BASE`; `link.ld`/`link-dyn.ld` fix it there, and
`cc-design.md`'s compiler emits the same. Objects are built `-fpie`
already. A program then carries relative relocations, applied by the
loader for a dynamic one and by the kernel or crt0 for a static one, and
the image cache has the question above.

### Swap / paging to disk

**Designed in full in `docs/design/swap-design.md`; stages 0 and 1 are BUILT
(2026-09-06).** Read that before anything here.

This entry used to say "today's virtual memory is identity-mapped
physical RAM with no reclaim path at all" and named TFS2 as the swap
file's host. Both were stale and are corrected here rather than left to
be re-derived: demand paging landed 2026-08-18 and file-backed `mmap`
fault-in on 2026-08-28, so the fault hook swap needs already exists, and
TFS2 has been gone for months.

The three findings that shaped the design, none of them obvious from
the item list:

- **The backing store cannot go through the filesystem.** A page fault
  can happen inside an `FS_OP` -- which is exactly why
  `mmap_fault_in()` refuses a file-backed fault-in there -- so swap is
  addressed as SECTORS on a `struct block_device`. A swap FILE is the
  same thing with its blocks resolved once at swapon, which is what
  Linux's swap extents are for.
- **No reverse map is needed, and building one would be wrong.** With
  no `fork()`, no COW and no shared anonymous memory, a swappable page
  has exactly one PTE, so victims are chosen by walking a process's
  page tables FORWARD. `PAGE_BORROWED` already names the non-candidates
  exactly -- every shared, DMA and cross-process mapping in the system
  is borrowed for the reason that disqualifies it.
- **It does NOT give `/tmp` a swappable tmpfs.** ramfs file data is
  `kmalloc`'d kernel heap, and kernel heap is not swappable by any of
  this. Linux's tmpfs is swappable because its pages are shmem pages
  rather than slab. That is stage 6, and everything before it leaves
  `/tmp` exactly as unswappable as it is today.


## Demand paging & shared memory

**Build STEP 1 first, and specifically its first two items: a per-process
region list, then `mmap(MAP_ANONYMOUS)`/`munmap` over it.** Everything
else in this milestone is written in terms of that structure, and
nothing else here can start without it.

*Listed in BUILD ORDER, not as a wish list -- reordered 2026-08-18 after
the first two items landed and made the dependencies visible. Two things
the old list hid: everything below the first heading needs per-process
address-space bookkeeping that does not exist yet, and everything under
"sharing" needs a per-frame refcount that also does not.*

**Done, and what they proved**

**STEP 1 -- address-space bookkeeping.** The keystone, and the only
item here with no prerequisite left. Today
`uheap_fault()` answers "is this address yours?" by testing ONE
hardcoded range, which is exactly enough for a single grow-only heap and
cannot express anything else. Everything after this section is written
in terms of the structure this adds.

**STEP 2 -- file backing.** Needs step 1: a region has to record what it
is backed BY before it can be backed by anything.

**STEP 3 -- sharing.** Needs step 1 for the regions and, before any of
its own items, a per-frame refcount.

**NOT PART OF THE SEQUENCE -- independent, small, and found while
measuring it.** Either can be done at any point, including first.

**Items, in full.**

- [x] ~~Page-fault-driven mapping (allocate on first touch, not up front)~~ DONE 2026-08-18, for the ring-3 HEAP. `SYS_SBRK` reserves and maps nothing; the frame arrives on touch

- [x] ~~A page-fault handler that can tell "this address is legitimately unmapped, map it now" from "this is a real fault"~~ DONE 2026-08-18 -- and the finding to carry into everything below is that the FAULT HANDLER IS NOT THE ONLY ENTRY POINT: ring 0 walks page tables rather than dereferencing user pointers, so a syscall handed an untouched buffer never faults at all. It is a registered hook with three callers; see `docs/decisions.md`

- [ ] A per-process list of mapped REGIONS with attributes (base, length, protection, backing) -- Linux's VMAs, a maple tree there since 6.1 and an rbtree before; a sorted array is plenty at this scale

- [ ] `mmap(MAP_ANONYMOUS)` and `munmap` over it. Anonymous first because it needs no filesystem and immediately gives `free()` somewhere to return memory to, which `sbrk` structurally cannot

- [ ] A `pmap`-style command showing one process's mappings. **Build it WITH this, not after** -- it is how the rest of the milestone gets debugged, and the current list had it last

- [ ] Accounting: resident vs. mapped, visible in Task Manager. Falls out of the same structure -- "mapped" is the region list, "resident" is the page tables, and having both is what makes the difference observable at all

- [ ] `calloc()` skips the memset on memory fresh from the kernel, so a page nobody touches takes no frame -- glibc's rule. **It replaces "one shared zero page mapped read-only until first write"** (2027-01-01), which the measurement of 2026-11-30 had made moot: ring-3 `calloc()` always `memset`s (`userland/libs/libc/malloc.c`), so every page a zeroed allocation covers is WRITTEN and takes a frame. Skipping the memset needs `heap_core.c` to know which blocks are fresh -- a region just mmapped, or the break just moved -- and no kernel change, since a fresh page arrives zeroed. A zero page would then only help a program that READS memory it never wrote. The upper bound, from a throwaway count of private frames that are entirely zero (KVM, 2 GiB, `meminfo --audit` walk, threads counted once): an idle desktop held ~820 of ~3,490 (23%, ~3.2 MiB); with Notepad, Files, Task Manager, Terminal, Settings, Paint and the Web Browser open, ~2,860 of ~9,430 (30%, ~11 MiB). **Two processes are 76% of it**: Task Manager (1,778 of its 1,975 pages, 6.9 MiB -- `g_proc`/`g_prev`/`g_info` and `tm_procs.c`'s rows were `calloc`'d to `sys_proc_max()`, which grows with RAM, and the memset touched all of it) and `remoted` with no session (395 of 433, not traced). Read-only zero mappings: 0. Task Manager's tables now grow to what is running (2026-11-30): its own memory 16,448 K -> 9,380 K

- [ ] **Note the hazard before starting:** a fault can happen inside a syscall, and this filesystem is NOT re-entrant (`vfs.c` holds a preemption guard, and `fs_read()` refuses a nested whole-file read). Reading a page from disk on the fault path is therefore a re-entrancy question, not just an I/O one

- [x] ~~Shared read-only text pages between instances of the same binary~~ DONE 2026-11-04. The loader (`kernel/proc/elf.c`) maps a read-only PT_LOAD page of a file under `/bin`, `/lib` or `/tests` from the system image cache (`kernel/mm/imgcache.c`), BORROWED; a writable segment stays private. The cached page is keyed by (path, segment, address) and built exactly as a private one, so it covers the static `-n` binaries whose file offsets are not page-congruent. Measured under KVM: a second or third Notepad costs 858 frames where it cost 882, and `spawn hello` went from about 0.21 to 0.17 ms. On the ASUS (bare metal, `sys_bench.py --host`, 3 runs): `spawn hello` 0.49 -> 0.27 ms and `spawn ls` 1.02 -> 0.78 ms, and after three Notepads the cache held 893 pages of 43 files with 0 not shared. A Notepad's memory there is dominated by its window buffers (~1,800 frames an instance), so the code saving does not show in free-frame counts on hardware. What it costs: the text of a program that has EXITED stays cached until reboot (the cache never evicts; that needs a per-frame map count) -- an idle desktop holds about 200 KiB more than before, mostly boot-time programs. `/tests/imgshare_test` is the check, in `usertest_run.py`.

- [x] ~~Shared text pages across processes using the same library, which is most of the point~~ DONE with the `/lib` image cache (2026-08-28; `docs/decisions.md`). Until 2026-11-04 it was a fixed 512 frames, which `/lib`'s read-only pages alone outgrew after the library split -- every later page silently went private per process, with no log and no counter; it now grows to fit, looks pages up by hash, and counts and logs a page that should have been shared and was not (`meminfo`'s `not shared`).

- [ ] **A per-frame reference count.** Nothing in this kernel has one. `PAGE_BORROWED` says "somebody else frees this", NOT "count me", so it cannot express two owners -- which is what every item below needs. Roughly what Linux's `struct page` array buys, and the same structure the one-directional `meminfo audit` would need to find ordinary leaks

- [x] ~~A frame-size bound for ring 3~~ DONE 2026-08-18 (`-Wframe-larger-than=2048`). It found four oversized frames the day it landed, the worst at 20,608 bytes against a 16 KiB stack -- past the guard page entirely. Still open underneath it: the guard is ONE page, where Linux uses 256

- [x] ~~A check on the ~1 MiB between a ring-3 image and its heap~~ DONE 2026-08-18 -- an `ASSERT` in `userland/libs/rt/link.ld`, the only place that knows how big an image actually got


## Swap / paging to disk

**Needs:** Demand paging & shared memory -- swap is demand paging with a backing store.

- [ ] **An out-of-memory killer.** SaunaOS overcommits, so the machine
  running out is found at a page fault, and `map_zeroed_user_page()`
  ends THE PROCESS THAT FAULTED -- measured 2026-10-16, a page's engine
  on a 1 GiB guest; on a busy desktop it could be `toywm`. Linux picks
  the process with the highest `oom_badness()` (its resident size,
  adjusted by `oom_score_adj`, -1000 exempting one) and kills it while
  the faulter waits; a service here would want an `OOMScoreAdjust=`.
  After direct reclaim (stage 4), which is what should be tried first.
  `RLIMIT_DATA` (`docs/decisions/kernel-memory.md`, "A process's memory is
  limited where it asks") keeps a program that sets one from getting
  here; nothing else does.

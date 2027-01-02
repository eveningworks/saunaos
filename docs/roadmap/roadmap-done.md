# Roadmap: done

What is BUILT, moved out of [roadmap.md](roadmap.md) so that file lists
only what is not. Same `##`/`###` headings as the roadmap, items in the
order they were ticked; the long form of a done item is in
[roadmap-details-done.md](roadmap-details-done.md).

**Generated -- do not edit by hand.** Tick an item in `roadmap.md`
(`- [x]`) and run `tools/gen/gen_roadmap.py --write`; it moves the item
here. Rename a section in both files together: `check_docs.py` pairs
them by title.


## Phase 1 -- the system runs itself

### Init & service supervision

- [x] ~~A real `init`: the first process, started by the kernel, parent of everything else~~ DONE 2026-08-18
- [x] ~~A parent link (`ppid`) and reparenting of orphans~~ DONE 2026-08-18
- [x] ~~`waitpid(-1)`, so init can reap any child rather than a named one~~ DONE 2026-08-18
- [x] ~~pid 1 refuses to be killed~~ DONE 2026-08-18
- [x] ~~A TARGET setting (`text` / `graphical`) deciding what init starts~~ DONE 2026-08-18
- [x] ~~A service description format in `/etc` (name, command, restart policy)~~ DONE 2026-08-18
- [x] ~~Start services at boot in a DECLARED ORDER~~ DONE 2026-08-19 -- `After=`/`Before=`, topologically sorted
- [x] ~~A readiness signal, so `After=` can mean "usable" rather than "spawned"~~ DONE 2026-08-24 -- `Ready=notify`
- [x] ~~Restart a service that exits unexpectedly, with a backoff so a crash loop doesn't spin the machine~~ DONE 2026-08-18
- [x] ~~`service start|stop|status|list` as a shell command~~ DONE 2026-08-27 -- a request file plus a `SIGHUP` doorbell
- [x] ~~Reap orphans -- init adopts them, which is half of why it exists~~ DONE 2026-08-18
- [x] ~~Shut services down in reverse order on `reboot`/`poweroff`~~ DONE 2026-10-10 -- init does it, `StopTimeout=`, then the rest
- [x] ~~A service's output routed somewhere readable~~ DONE 2026-09-12 -- `StandardOutput=`, `SPAWN_FD_LOG`, `/var/log`
- [x] ~~One real service to prove it, rather than a framework with no users~~ DONE 2026-08-18 -- the desktop

### Scheduler: blocking, priorities, classes

- [x] ~~Blocking + wait queues~~ DONE 2026-08-20 -- a wait channel is an ADDRESS, so a wake reaches one pipe/client, not a category
- [x] ~~Retire `uapp_desc.tick_ms` as a REQUIREMENT~~ DONE 2026-10-10 -- 0 is a 33 ms timer; polling is `UAPP_POLL`
- [x] ~~Two scheduling classes, Linux-shaped~~ DONE 2026-10-10 -- RT above fair, nice a weight, init grants it
- [x] ~~Realtime for a program started by hand~~ DONE 2026-10-16 -- init grants it to a LISTED program; `chrt`
- [x] ~~Measure desktop latency under heavy disk I/O, the yardstick for the three items below~~ DONE 2026-09-12
- [x] ~~A `schedule()` that suspends the KERNEL stack, so a caller can block mid-call~~ DONE 2026-09-18 -- one suspend shape
- [x] ~~Replace the preemption guard with a real sleeping lock~~ DONE 2026-09-18 -- `ata.c`'s disk waits sleep under it
- [x] ~~A delete reads its pointer tables with the volume lock dropped~~ DONE 2026-09-28 -- fslock stage 3c; `/` was held 28-41 ms
- [x] ~~A small-file create walks its path once, through cached directory inodes~~ DONE 2026-09-28 -- 29.6 -> 10.5 reads per create
- [x] ~~`stat()` in one filesystem call, not four lock acquisitions~~ DONE 2026-09-28
- [x] ~~A change counter per DIRECTORY, so a watcher is not woken by every write on the disk~~ DONE 2026-09-28 -- `SYS_FS_GENERATION_OF`
- [x] ~~Journal commits off the volume lock~~ DONE 2026-11-30 -- fslock stage 5; 5d's last run on the X99's NVMe
- [x] ~~Let a create join the deferred transaction under `batched`, as a write does~~ DONE 2026-10-31 -- handles, fslock stage 5b
- [x] ~~**Interruptible syscalls**~~ DONE 2026-11-14 -- the default; `syscall_irq=off` opts out
- [x] ~~Bound how long a frame can block on I/O~~ DONE 2026-11-29 -- enforced: the WM's frame makes no filesystem call
- [x] A path walk that takes no volume lock -- `stat` and `fs_generation_of` walk under `/`'s lock for the permission check
- [x] Turn the panel on at screen-on without holding a frame -- a nonblocking display commit
- [x] The first screen-on after boot renders ~100 ms with ~50 filesystem calls on the frame -- which calls is not established
- [x] fs_generation_of with no kernel lock -- an MPSAFE row, now that its walk takes no mount lock
- [x] w16's launch request starts its program off the WM's frame
- [x] The lock screen blurs the wallpaper on the frame at every lock -- ~50 ms on the ASUS

### Signals & process control

- [x] ~~Basic signal delivery (kill-equivalent)~~ DONE 2026-08-22 -- a pending mask, delivered on the way back to ring 3
- [x] ~~Default dispositions (terminate, ignore)~~ DONE 2026-08-22 -- `SYS_SIGACTION`, two dispositions and no handler
- [x] ~~A `kill`/`ps`-style shell command~~ DONE 2026-08-22 -- `kill [-SIGNAL] <pid|-pgid>`, and `ps` grew a PGID column
- [x] ~~Exit-status visible to a waiting parent~~ DONE 2026-08-22 -- 128 + the signal, the convention a shell prints
- [x] ~~`SIGSTOP`/`SIGTSTP`/`SIGCONT` and a stopped process~~ DONE 2026-08-22 -- a flag beside the state, outside the pending set
- [x] ~~Userspace signal handlers -- a trampoline that returns through the kernel~~ DONE 2026-08-23 -- the restorer is ring 3's
- [x] ~~`Ctrl-C` in the GUI Terminal~~ DONE 2026-08-22 -- it runs `/bin/tosh` on a pty now, so it is the same code as the console's
- [x] ~~**Ctrl-C interrupting a running program**, the way it works in a Linux shell~~ DONE 2026-08-22 -- a whole pipeline, as one group
- [x] ~~SIGSEGV/SIGILL delivered to the process, not an unconditional teardown~~ DONE 2026-08-23 -- and SIGFPE; no handler still panics
- [x] ~~SIGCHLD on child exit~~ DONE 2026-08-23 -- one helper for both deaths; `/bin/tosh` reports `[1]+ Done` with nobody typing

### TTY / virtual terminals

- [x] ~~A ring-3 process can read the console at all (`SYS_READ`'s fd 0, blocking)~~ DONE 2026-08-19
- [x] ~~A line discipline (line editing, echo control) separate from the shell's own input loop~~ DONE 2026-08-22 -- `kernel/tty/ldisc.c`
- [x] ~~`klineedit.c` compiled a second time for ring 3, so both ring-3 shells share the keymap~~ DONE 2026-08-19
- [x] ~~Tab completion in ring 3~~ DONE 2026-08-27 -- `kernel/lib/completion.c` compiled into both rings behind a `completion_env`
- [x] ~~Ctrl-R reverse search in ring 3~~ DONE 2026-09-07 -- `kernel/lib/histsearch.c`, one loop compiled into both rings
- [x] ~~`/bin/tosh` history that persists~~ DONE 2026-09-07 -- `/etc/tosh_history`, appended a line at a time so tabs keep each other's
- [x] ~~A line longer than the screen is wide repaints wrongly in `/bin/tosh`~~ DONE 2026-09-07 -- it counts screen ROWS now
- [x] ~~SIGWINCH, so a resize reaches the program in the window~~ DONE 2026-09-07 -- on the foreground group, only when the size MOVED
- [x] ~~`Ctrl+Z` as a terminal signal~~ DONE 2026-08-22 -- SUSP in the line discipline, beside INTR
- [x] ~~`Ctrl+D` as a terminal signal~~ DONE 2026-08-22 -- `VEOF`; no Unix sends a signal for it, a reader gets `read() == 0`
- [x] ~~The concept of a foreground process for a terminal~~ DONE 2026-08-22 -- a foreground GROUP, `kernel/include/kernel/tty.h`, physical console only
- [x] ~~Multiple virtual terminals on `Ctrl+Alt+F1..F4`~~ DONE 2026-11-13 -- the desktop on F1, a shell on F2-F4 from their first switch
- [x] ~~Scrollback per virtual terminal~~ DONE 2026-11-13 -- Shift+PageUp/PageDown, each VT its own ring
- [x] ~~The GUI Terminal app and the physical console as two clients of the same TTY layer~~ DONE 2026-08-22
- [x] ~~`termios`-style settings: raw vs cooked, echo on/off, and the per-terminal state to hold them~~ DONE 2026-08-22
- [x] ~~A per-TTY input queue, so two terminals don't share one keyboard buffer~~ DONE 2026-08-22
- [x] ~~Window size as a property a program can ask for (the `ioctl` every full-screen program expects)~~ DONE 2026-08-22
- [x] ~~Output processing: ANSI SGR (colour) parsed by the console~~ done -- `kernel/lib/ansi.c`, for the console and any sink
- [x] ~~ANSI cursor movement, erasing and `?25` visibility~~ done -- `tools/tests/sweep/ansi_cursor_test.py` checks the pixels
- [x] ~~Reverse video (SGR 7), which is what a status bar is made of~~ DONE 2026-08-22 -- resolved in the parser, so both terminals get it
- [x] ~~Scrolling regions (DECSTBM)~~ DONE 2026-11-11 -- GUI Terminal AND console, with IL/DL/SU/SD/RI; the rules in `kernel/lib/ansi.c`
- [x] ~~The GUI Terminal needs a cursor-addressable GRID, not a scrollback stream~~ DONE 2026-08-22 -- `/bin/edit` runs in a window
- [x] ~~The GUI Terminal has no ALTERNATE SCREEN~~ DONE 2026-08-24 -- `ESC[?1049h/l`, so `less` quits to the prompt it started from
- [x] ~~Output processing: newline translation, tab expansion~~ DONE 2026-11-11 -- `OPOST`/`ONLCR`/`TAB3` in the discipline
- [x] ~~`isatty()`, so a program can tell a terminal from a pipe -- what `ls --color=auto` needs~~ DONE 2026-08-22
- [x] ~~A controlling terminal per process, and what happens when it goes away~~ DONE 2026-11-11 -- hangup, `tcgetsid()`, `/dev/tty`

### Shell pipes & job control

- [x] ~~A standalone `/bin/tosh`, so the ring-3 shell is a program and not only a library~~ DONE 2026-08-19
- [x] ~~stdin redirection in `SYS_SPAWN`~~ DONE 2026-08-19 -- by INHERITANCE, so every fd carries over, not just 0
- [x] ~~init starting `/bin/tosh` on the `text` target, in place of the kernel shell~~ DONE 2026-08-19
- [x] ~~An `exit` builtin in `/bin/tosh`~~ DONE 2026-10-18 -- and `telnetd` closes the session when its shell ends
- [x] ~~**`dup`/`dup2`-style fd plumbing**, so the shell can wire an arbitrary fd to 0/1/2~~ DONE 2026-08-19
- [x] ~~A per-process cwd~~ DONE 2026-08-19 -- in the kernel, inherited across spawn; every path syscall resolves against it
- [x] ~~`/bin/tosh` still has `ls`/`echo` builtins beside the `/bin` programs~~ DONE 2026-08-22 -- three left, and each has to be one
- [x] ~~Ring 3 cannot ask which filesystem is mounted~~ DONE 2026-08-20 -- `QUERY_FSINFO`, a provider rather than a wider `SYS_SYSINFO`
- [x] ~~Tunables: the non-persisting `struct setting`~~ DONE 2026-08-20 -- `kernel.heap_debug`, `kernel.ata_nodma`, `kernel.kstack_track`
- [x] ~~`heap`, `ata` and `kstack` still builtins~~ DONE 2026-08-20 -- `/bin` programs over their query classes and tunables
- [x] ~~An environment passed to a child~~ DONE 2026-08-21 -- `SYS_SPAWN` carries it explicitly; `environ` and inheritance are libc's
- [x] ~~Ctrl-C~~ DONE 2026-08-22 -- each job in its own group, `tcsetpgrp` around it
- [x] ~~**`#!` handling**, which is the loader's job, not the shell's~~ DONE 2026-09-13 -- `build_image()`, for spawn and exec
- [x] ~~`|` pipes between two commands~~ DONE 2026-08-19 -- N stages, not two
- [x] ~~`&&`/`||`/`;`, globbing, aliases, and `$?`/`$1` EXPANSION~~ DONE 2026-11-29 -- `$1` stays empty: tosh runs no scripts
- [x] ~~Line editing~~ DONE -- `kernel/lib/klineedit.c`, compiled twice so both rings edit with the same code
- [x] ~~`>`/`<`/`>>` redirection~~ DONE 2026-08-19 -- in `/bin/tosh` and the GUI Terminal
- [x] ~~`Ctrl-Z`, `jobs` and `fg`~~ DONE 2026-08-22 -- a job table in the shell, over a STOPPED process in the kernel
- [x] ~~Background jobs (`&`) and `bg`~~ DONE 2026-08-22 -- with `SIGTTIN`, so a background reader stops instead of stealing keys
- [x] ~~Tab completion (commands, then paths)~~ done
- [x] ~~Globbing (`*`, `?`) expanded by the shell, not each command~~ DONE 2026-11-29 -- libc `glob()`/`fnmatch()`, no match kept as typed
- [x] ~~An `export` builtin~~ DONE 2026-11-29 -- with `unset`, `$NAME`/`${NAME}` and `NAME=value cmd`; one kind of variable
- [x] ~~`&&`, `||`, `;` command sequencing~~ DONE 2026-11-29 -- the line checked before any of it runs; Ctrl-C ends the line
- [x] ~~Quoting/escaping (`"..."`, `'...'`, `\`)~~ DONE 2026-09-10 -- one lexer, and `SPAWN_ARGV` carries the words whole
- [x] ~~`#!` handling in the LEGACY `run` loader~~ DONE 2026-11-09 -- `run` spawns, so it goes through `build_image()` like a bare name
- [x] ~~Aliases~~ DONE 2026-11-29 -- POSIX's rules, `~/.toshrc` read at an interactive start
- [x] ~~`a && b &` and a backgrounded builtin, in a forked subshell~~ DONE 2026-11-29 -- with `( list )`; job control stays the parent's
- [x] ~~Tab completion quotes what the shell would split~~ DONE 2026-11-30 -- `\`, or inside the quote already open
- [x] ~~`&` inside a subshell: SIGINT ignored, stdin on /dev/null~~ DONE 2026-11-30 -- a spawn keeps an ignored signal
- [x] ~~Tab completion expands `~` and `$NAME` in the word first, as bash does~~ DONE 2026-11-30 -- typed text stays; `$NA` completes
- [x] ~~`$!` after `a | b &` inside a subshell names the last stage (bash's)~~ DONE 2026-11-30 -- the subshell spawns the stages itself


## Phase 2 -- memory

### Demand paging & shared memory

- [x] ~~Page-fault-driven mapping (allocate on first touch, not up front)~~ DONE 2026-08-18
- [x] ~~A page-fault handler that tells a legitimately-unmapped address from a real fault~~ DONE 2026-08-18
- [x] ~~A per-process list of mapped REGIONS with attributes~~ DONE 2026-08-28 -- `struct sched_mm.regions`
- [x] ~~`mmap(MAP_ANONYMOUS)` and `munmap` over it~~ DONE 2026-08-28 -- SYS_MMAP/SYS_MUNMAP, `kernel/mm/mmap.c`
- [x] ~~The fault handler consults the region list instead of one range~~ DONE 2026-08-28 -- `uheap_fault()`'s arena branch
- [x] ~~A `pmap`-style command showing one process's mappings~~ DONE 2026-08-28 -- `/bin/pmap`, over QUERY_PROCMAP
- [x] ~~Task Manager memory that adds up: private per process, a Kernel row and a Shared row~~ DONE 2026-10-04
- [x] ~~File-backed `mmap`~~ DONE 2026-08-28 -- the fault-in REFUSES inside an FS_OP; see `docs/decisions.md`
- [x] ~~Shared read-only text pages between instances of the same binary~~ DONE 2026-11-04 -- `kernel/mm/imgcache.c`, `/tests/imgshare_test`
- [x] ~~A per-frame reference count~~ DONE 2026-09-11 -- `pmm_frame_ref()`, and `pmm_free_frame()` decrements
- [x] ~~`MAP_SHARED` memory between two processes~~ DONE 2026-09-06 -- `SYS_SHM_OPEN` names an object, `MAP_SHARED` maps it
- [x] ~~Copy-on-write, shared between this and `fork()`~~ DONE 2026-09-11 -- `PAGE_COW`, `vmm_fork_address_space()`/`vmm_cow_break()`
- [x] ~~Guard pages around THREAD stacks~~ DONE 2026-11-19 -- a mapping of its own, a `PROT_NONE` page below
- [x] ~~A frame-size bound for ring 3~~ DONE 2026-08-18
- [x] ~~A check on the ~1 MiB between a ring-3 image and its heap~~ DONE 2026-08-18
- [x] ~~Ring-3 ASLR, first step: the user stack, the heap and the mmap base (so every shared library) at random addresses each run~~ DONE 2027-01-01
- [x] ~~`calloc()` skips the memset on memory fresh from the kernel, so a page nobody touches takes no frame -- glibc's rule~~ DONE 2027-01-01, with `.bss` on first touch, where the frames were
- [x] Ring-3 ASLR for `/lib/ld-toy.so`: the kernel applies its relocations, so the loader moves without relocating itself

### More than 4 GiB of RAM

- [x] ~~Stage 1: a pmm bitmap sized from the memory map, and a ZONE on every allocation, every caller on DMA32~~ DONE 2026-09-02
- [x] ~~Stage 2: extend the identity map over every usable region above 4 GiB after `pmm_init()`~~ DONE 2026-09-02, 2 MiB slots only
- [x] ~~Stage 3: user pages, mmap fault-ins and window buffers take frames from ANY~~ DONE 2026-09-02 -- page tables too
- [x] ~~Stage 4: lift the "above 4 GiB" refusals in virtio-pci, xHCI and AHCI~~ DONE 2026-09-02 -- `paging_map_device()` is an ioremap
- [x] ~~Stage 5: a test that consumes past 4 GiB, and About reading usable == installed~~ DONE 2026-09-02 -- `highmem_consume.py`
- [x] ~~Expose the DMA32 reserve as a `kernel.` tunable~~ DONE 2026-11-30 -- `kernel.dma32_reserve_kb`, `kernel.min_free_kb` too

### Returning memory to a hypervisor

- [x] ~~Free page reporting via virtio-balloon: freed 2 MiB blocks go back to the host~~ DONE 2026-10-22, on in `make run`
- [x] ~~The kernel heap returns empty regions to pmm, so freed kmalloc memory reaches the host too~~ DONE 2026-10-22
- [x] ~~Memory reported to the host in `meminfo` and Task Manager~~ DONE 2026-11-30 -- `Returned to host`, `mem.host.held`
- [x] ~~Classic balloon inflate/deflate, so the host can ask for a size (QMP `balloon`)~~ DONE 2026-11-30 -- deflate-on-oom too
- [x] ~~The balloon's stats queue, so the host's `guest-stats` reads the guest's own numbers~~ DONE 2026-11-30 -- the `[vballoon]` thread

### Swap / paging to disk

- [x] ~~Stage 0: the page table can say "swapped", and every walker reads it~~ DONE 2026-09-06
- [x] ~~Stage 1: the swap area -- a formatted block device, slots, and a page in each direction~~ DONE 2026-09-06
- [x] ~~An out-of-memory killer -- running out ends the biggest process, not whoever faults next~~ DONE 2026-11-03 -- `kernel/include/kernel/oom.h`


## Phase 3 -- the process model

### `fork()`/`exec()`-style process model

- [x] ~~`fork()`-style address-space duplication (copy-on-write)~~ DONE 2026-09-11 -- `SYS_FORK`, `/tests/fork_test`
- [x] ~~`exec()`-style in-place process replacement~~ DONE 2026-09-11 -- `SYS_EXEC` takes `struct spawn_msg`; loads before it tears down
- [x] ~~`wait()`/exit-status reporting for a parent process~~ DONE -- `SYS_WAITPID` takes an out-parameter for the exit code
- [x] ~~Real PID allocation rather than a fixed table~~ DONE 2026-10-02 -- pids cycle; the table is sized from RAM
- [x] ~~Larger/growable user stack~~ DONE 2026-08-23 -- 8 MiB reserved, grown on fault; four pages is the starting working set
- [x] ~~Copy-on-write page-fault handler~~ DONE 2026-09-11 -- `vmm_fault_in()` carries the error code; `copy_user()` un-shares too
- [x] ~~`argv`/`envp` passed to a new process~~ DONE -- `SYS_SPAWN` takes both (an env BLOB), and crt0 lands on an argc/argv stack
- [x] ~~Zombie reaping + parent PID tracking~~ DONE -- `ppid`, reparenting to init, and `waitpid(-1)`
- [x] ~~A nested function's trampoline runs~~ DONE 2026-11-19 -- heap trampolines by default; `PT_GNU_STACK` PF_X honoured for executables
- [x] ~~`/dev/null`~~ DONE 2026-11-11 -- with `/dev/zero` and `/dev/[u]random`, found by name in `sys_open()`
- [x] ~~tolibc's mutex, rwlock and stdio locks park on a futex~~ DONE 2026-11-16 -- one `rt/ulock.h` for every ring-3 lock, malloc's too
- [x] ~~`execl`/`execlp` in tolibc~~ DONE 2026-11-17 -- with `execle`, for ScummVM; `fork_test`
- [x] ~~The environment sized to the call, as the arguments are~~ DONE 2026-11-18 -- shares `SPAWN_ARGS_MAX` with argv, as `ARG_MAX` does
- [x] ~~`brk`-style growable per-process heap~~ DONE -- `SYS_SBRK` reserves and `uheap_fault()` maps on touch; the heap is per process

### Multi-user & file permissions

- [x] ~~Stage A of `docs/design/users-design.md`: uids in the process, the desktop as `user`~~ DONE 2026-11-24 -- `SYS_GETCRED`, `User=`, `id`
- [x] ~~Stage B of `docs/design/users-design.md`: the euid gate, and `privd` asks consent~~ DONE 2026-11-24 -- `sudo`, the prompt
- [x] ~~Stage C of `docs/design/users-design.md`: files carry an owner, and the syscalls check it~~ DONE 2026-11-24 -- `chown`
- [x] ~~Enforce file permissions by default~~ DONE 2026-11-26 -- `fileperm=permissive` opts out
- [x] ~~Stage D1b of `docs/design/users-design.md`: a setting's `Scope=`, `~/.config` over `/etc`~~ DONE 2026-11-25 -- `config --machine`
- [x] ~~Stage D1c of `docs/design/users-design.md`: the apps' own files and state move to `~/.config` and the XDG folders~~ DONE 2026-11-25
- [x] ~~Stage D2a of `docs/design/users-design.md`: passwords, kept by privd in `/etc/shadow`~~ DONE 2026-11-25 -- `passwd`, yescrypt
- [x] ~~Stage D2b of `docs/design/users-design.md`: the login screen, a greeter session, Sign out~~ DONE 2026-11-25 -- Settings > Users
- [x] ~~Stage D2c of `docs/design/users-design.md`: the lock screen and /bin/login~~ DONE 2026-11-25 -- Super+L, lock on resume, VT + telnet login
- [x] ~~Stage D3a of `docs/design/users-design.md`: several people -- Other accounts in Settings, `user`, the login screen's list~~ DONE 2026-11-26
- [x] ~~Stage D3b1 of `docs/design/users-design.md`: the machine's settings root's, asked through privd~~ DONE 2026-11-26
- [x] ~~Stage D3b2a of `docs/design/users-design.md`: `/etc` and `/var/lib` root's, the desktop's writes routed~~ DONE 2026-11-27
- [x] ~~Stage D3b2b of `docs/design/users-design.md`: a Standard account's change signed by an administrator~~ DONE 2026-11-27
- [x] ~~Stage D3c of `docs/design/users-design.md`: the kernel's per-person settings at sign-in, `fontd` per session~~ DONE 2026-11-27
- [x] ~~`/home/user` private like the homes D3a makes (0700, not 4755)~~ DONE 2026-11-27 -- 04700, `owners.conf`
- [x] ~~Sign out ends the session's processes too~~ DONE 2026-11-27 -- a login session id in the cred (logind's KillUserProcesses)
- [x] ~~`ls -l` shows the mode and the owner~~ DONE 2026-11-27 -- GNU's columns less the link count
- [x] ~~File Manager's Properties shows the owner~~ DONE 2026-11-27 -- Owner and Group above the boxes, greyed when not yours
- [x] ~~A minimal user/group model~~ DONE 2026-11-24 -- root and `user` in `/etc/passwd`, `wheel` in `/etc/group`
- [x] ~~Per-file owner + permission bits~~ DONE 2026-11-24 -- TFS3's inode at 100/104, ramfs per node, a mount's for FAT
- [x] ~~Permission checks on file access~~ DONE 2026-11-24 -- at the syscall boundary (`kernel/include/kernel/fsperm.h`)
- [x] ~~A login prompt (even single-user-by-default)~~ DONE 2026-11-25 -- the greeter (D2b), opt-in with a password
- [x] ~~Lock on resume: waking from the screensaver asks for the password~~ DONE 2026-11-25 (users D2c)
- [x] ~~Password hashing + an `/etc/passwd`-shaped file~~ DONE 2026-11-25 -- `/etc/shadow`, yescrypt, privd (D2a)
- [x] ~~`umask`-equivalent default permissions~~ DONE 2026-11-24 -- `SYS_UMASK`, per process, 022
- [x] ~~A per-process sandbox~~ DONE 2026-10-16 -- `pledge`/`unveil`, `SPAWN_SANDBOX`; webcontent, fontd and thumb use it
- [x] ~~The syscall boundary and the sandbox audited~~ DONE 2026-11-12 -- 19 findings fixed, 12 of them proven red first
- [x] ~~The removable-media parsers audited~~ DONE 2026-11-12 -- 25 findings fixed, 13 of them proven red first
- [x] ~~tfs3's journal replay checks each target against the volume's layout~~ DONE 2026-11-13 -- every slot before any write
- [x] ~~tfs3 crash consistency and the flush path audited~~ DONE 2026-11-13 -- 10 fixed, 5 proven red first; `tfs3crash`
- [x] ~~A timed-out AHCI or virtio-blk command's buffer is not reused while the device may still read it~~ DONE 2026-11-14
- [x] ~~Storage waits, userfs, shared memory, the window server's kernel side and signal delivery audited~~ DONE 2026-11-14
- [x] ~~System Update keeps the running kernel when it is kernel.old~~ DONE 2026-11-14 -- GRUB's `kernel=previous` word
- [x] ~~System Update reads grub.cfg's timeout with ubootcfg, and refuses a kernel when no previous-kernel entry exists~~ DONE 2026-11-14
- [x] ~~grub.cfg falls back to the previous kernel by itself (`set fallback`)~~ DONE 2026-11-14 -- added on the first kernel update
- [x] ~~One updater at a time~~ DONE 2026-11-14 -- an fcntl lock, apt's shape
- [x] ~~System Update checks free space, and remounts /boot writable only around the kernel install~~ DONE 2026-11-14
- [x] ~~The installer re-checks the chosen disk (size, model, table) just before it erases~~ DONE 2026-11-14
- [x] ~~The installer refuses MBR on a disk past 2 TiB in the plan, and an ESP too small for the kernel~~ DONE 2026-11-14
- [x] ~~A per-process memory limit~~ DONE 2026-10-16 -- `RLIMIT_DATA`; the Web Browser's engine holds to it
- [x] ~~A service's sandbox from its descriptor -- `Sandbox=` in `services.d`, systemd's `SystemCallFilter=`; fontd pledges itself today~~ DONE 2026-12-11 -- with `User=` and `Rights=`, netd, ntpd, remoted and smbfsd off root (users stage E)
- [x] ~~Lock in the Start menu's power row -- Super+L and lock-on-resume are built (users D2c)~~ DONE 2026-12-15 -- Lock, Exit to shell, Restart, Shutdown
- [x] The login screen says when Caps Lock is on -- and every password field, by a mark inside it (2027-01-02)


## Phase 4 -- the userland runtime

### Error codes: a failed syscall says WHY

- [x] ~~Stage 0: the encoding -- `abi/errno.h`, and how it sits against `SYS_RETRY`~~ done, and SYS_RETRY moved to -4095
- [x] ~~Stage 1: libsys maps a negative return to -1 plus `sys_errno()`~~ done
- [x] ~~Stage 2: the fd and filesystem handlers~~ done
- [x] ~~Stage 3: the process, window and system handlers~~ done
- [x] ~~Stage 4: the callers that were guessing -- `find_program()` treats every failure as "not found"~~ done
- [x] ~~`strerror()` in ring 3, once the numbers exist~~ done -- `sys_strerror()`, with the C name forwarding to it
- [x] ~~The syscalls whose failure value is 0 still cannot say why~~ FLIPPED 2026-08-29, every caller in the same commit

### Runtime + interop

- [x] ~~Inter-process IPC (message passing)~~ DONE 2026-09-12 -- `userland/libs/base/uchan.c`, five callers
- [x] ~~Connect-by-name endpoints~~ DONE 2026-09-06 -- the shm namespace is the rendezvous, `QUERY_SHM` the enumeration
- [x] ~~Raise `PIPE_MAX` above its kernel-wide 8~~ DONE 2026-10-07 -- pipes, sockets and TCP blocks grow on demand (`kslots`)
- [x] ~~A `tmpfile()` that works -- it needs a read-write descriptor~~ DONE 2026-11-08 -- `SYS_O_RDWR`; its file goes at `fclose()`
- [x] ~~Setting a file's times (`utime()`, `utimensat()`)~~ DONE 2026-11-09 -- `SYS_UTIME`, `touch`; TFS3 and ramfs, ENOTSUP on FAT
- [x] ~~`utimensat()`/`futimens()`, and file times finer than a second~~ DONE 2026-11-09 -- TFS3 inode byte 96, ramfs, `st_mtim`
- [x] ~~File locks (`fcntl`'s `F_SETLK`/`F_SETLKW`)~~ DONE 2026-11-09 -- POSIX record locks, Linux's rules; `make -O` syncs
- [x] ~~A real C library -- staged in `docs/design/libc-design.md`~~ BUILT, all stages -- the proof ran twice (cJSON, then Doom)
- [x] ~~FAT16/FAT32 driver -- `/boot` readable from inside SaunaOS~~ done -- FAT32 only, read-write; see the FAT32 section
- [x] ~~Kernel threads (a scheduler entity without an address space of its own)~~ DONE 2026-10-31 -- `kthread_start()`, fslock stage 5a
- [x] ~~User threads (a second thread sharing one address space)~~ DONE 2026-08-26 -- a slot whose `tgid` names another
- [x] ~~Thread-local storage (FS.base)~~ DONE 2026-08-26 -- `__thread` in ring 3, a per-thread errno, reloaded on every switch
- [x] ~~A futex, so a mutex can BLOCK~~ DONE 2026-09-08 -- `SYS_FUTEX_WAIT`/`WAKE`, keyed on the FRAME so shm works
- [x] ~~Reclaim a detached thread's stack~~ DONE 2026-11-19 -- `SYS_SET_TID_ADDRESS`; the next `pthread_create()` frees it
- [x] ~~Image Viewer decodes on a worker thread~~ DONE 2026-09-16 -- one at a time, a later request supersedes it
- [x] ~~File Manager thumbnails decode on a worker thread, with no batch size~~ DONE 2026-09-17 -- measured 24/s against the old 4/s ceiling
- [x] ~~A thumbnail cache that survives a reboot~~ DONE 2026-09-17 -- `/var/cache/thumbnails`, one QOI named after its source
- [x] ~~Global keyboard shortcuts, and a way to rebind them~~ DONE 2026-09-17 -- registry settings; Super became a modifier
- [x] ~~Make Ctrl with a non-letter deliverable~~ DONE 2026-09-29 -- the key plus `KEY_MOD_CTRL`
- [x] ~~The GUI Terminal reads its pty on a thread, not a 30 ms poll~~ DONE 2026-08-26 -- one reader per tab, no cadence left
- [x] ~~More than eight Terminal tabs~~ DONE 2026-10-23 -- the tab table and the kernel's tty/pty tables grow
- [x] ~~A tab can be renamed by hand~~ DONE 2026-08-27 -- Terminal > Rename Tab; the name outranks the shell's OSC
- [x] ~~A thread stack with a guard page, which needs `PROT_NONE` in `mprotect()`~~ DONE 2026-11-19 -- `PROT_NONE` keeps the data
- [x] ~~GCC's default (`%fs:0x28`) stack-protector guard in ring 3~~ DONE 2026-11-19 -- random per exec from `AT_RANDOM`, copied per thread
- [x] ~~`mmap`-style anonymous memory for userspace~~ DONE 2026-08-28 -- see Phase 2's demand-paging items
- [x] ~~Time syscalls (a monotonic clock and wall-clock read)~~ DONE -- `sys_monotonic_ns()` for intervals, `sys_gettime()` for wall clock
- [x] ~~A consistent `errno`-style error convention~~ DONE -- it became its own milestone, "Error codes: a failed syscall says WHY"
- [x] A `/dev` that lists and `stat()`s -- the devices are names `sys_open()` knows, so `ls /dev` is empty and `stat("/dev/null")` ENOENT
- [x] Setting a file's time on FAT32 and exFAT

### Dynamic linking / shared libraries

- [x] ~~A shared-object (`.so`-style) file format~~ DONE 2026-08-28 -- ELF ET_DYN, sysv hash, 4 KiB max-page-size
- [x] ~~A userspace dynamic linker~~ DONE 2026-08-28 -- `/lib/ld-toy.so`, `userland/libs/ldso/`
- [x] ~~Shared libc~~ DONE 2026-08-28 -- `/lib/libc.so`; every /bin and GUI program links it
- [x] ~~Position-independent code in the userland build~~ DONE 2026-08-28 -- `-fpie -mcmodel=small`, same base; see `docs/design/dynlink-design.md`
- [x] ~~Relocation processing at load time~~ DONE 2026-08-28 -- eager; RELATIVE/GLOB_DAT/JUMP_SLOT/64
- [x] ~~A symbol table and resolution order across multiple objects~~ DONE 2026-08-28 -- exe first, then libraries in load order
- [x] ~~`dlopen`/`dlsym`-style runtime loading~~ DONE 2026-09-21 -- `/bin/snddrv`'s sound plugins are the caller
- [x] ~~Shared text pages across processes using the same library, which is most of the point~~ DONE -- uncapped 2026-11-04

### UTF-8 migration

- [x] ~~UTF-8 decode/encode helpers in `string.c`~~ DONE 2026-10-28 -- `api/kutf8.h`, header-only, both rings
- [x] ~~Console decoding multi-byte sequences~~ DONE 2026-10-28 -- `?` past its Latin-1 font
- [x] ~~A font atlas keyed by codepoint~~ DONE 2026-10-28 in ring 3 -- `ui/ugfx_glyph.c` past the atlas; the console is step 4
- [x] ~~Box-drawing for `ps --tree`~~ DONE 2026-10-30 -- the console draws U+2500's lines itself; `--ascii` keeps ASCII
- [x] ~~Keyboard layout files emitting codepoints, not Latin-1 bytes~~ DONE 2026-10-28 -- dead keys past U+10FFFF, the key path 32 bits
- [x] ~~Layouts waiting on codepoints: Estonian, Latvian, Polish, Romanian~~ DONE 2026-10-28 -- 25 layouts
- [x] ~~Filesystem path handling (both backends) audited for multi-byte names~~ DONE 2026-10-28 -- FAT32, exFAT, SMB via `kutf8.h`
- [x] ~~A migration story for existing Latin-1 content on disk~~ DONE 2026-10-28 -- `/bin/utf8migrate` (removed 2026-11-25)
- [x] ~~Decide the internal representation~~ DONE 2026-10-28 -- UTF-8 in every `char *`, decoded at the edges
- [x] ~~Column width vs byte length vs codepoint count~~ DONE 2026-10-28 -- `utext`, the terminal's cells, `uline_paint()`
- [x] ~~Cursor movement and backspace over multi-byte characters in `klineedit.c`~~ DONE 2026-10-28
- [x] ~~Combining marks, or an explicit decision to reject them~~ DONE 2026-11-18 -- a letter and its marks are one cluster, composed
- [x] ~~Invalid sequences as their Latin-1 letter~~ DONE 2026-10-28 -- ring 3, the terminal, the line editor, the console
- [x] ~~A conversion tool for existing Latin-1 files on disk~~ DONE 2026-10-28 -- `utf8migrate --root DIR` for a later disk
- [x] ~~`uglyph` (Character Map, the browser) onto the glyph cache's hash/LRU core~~ DONE 2026-11-02 -- `base/ulru.h`
- [x] ~~Kerning across a cached glyph: Greek and Cyrillic pairs sit at plain advances~~ DONE 2026-11-18 -- any pair of one face, by glyph id

### POSIX compatibility

- [x] ~~Pick the target: our own POSIX-shaped libc, or Linux syscall-ABI emulation~~ -- our own, see `docs/design/libc-design.md`
- [x] ~~Enable SSE (CR4.OSFXSR) and save FPU/SSE state per process~~ -- eager FXSAVE/FXRSTOR, `/tests/fpu_race` proves it
- [x] ~~An `errno`-style return convention~~ moved up to its own section (errno-design.md), and done there
- [x] ~~The three syscalls stdio needs: `lseek`, `fstat` on an fd, `O_APPEND`~~ DONE -- `/tests/seek_test`
- [x] ~~A per-process cwd~~ DONE 2026-08-19 -- `SYS_CHDIR`/`SYS_GETCWD`
- [x] ~~`crt0` + a real `_start`, replacing each binary's hand-written syscall stubs~~ done long since -- `userland/libs/rt/crt0.asm`
- [x] ~~Prove it: build and run a real ported program nobody here wrote~~ DONE twice -- cJSON, then Doom (libc-design.md)
- [x] ~~An out-of-line `sqrt()`, so code built with `-fmath-errno` links~~ DONE 2026-10-16 -- `libc-design.md` stage 12

### A ported POSIX shell

- [x] ~~An argv VECTOR across a spawn, so a quoted argument survives it~~ DONE 2026-09-10 -- `SPAWN_ARGV`
- [x] ~~A shell running a second copy of itself with its state~~ DONE 2026-09-11 -- `fork()` and `execv`/`execve`/`execvp`
- [x] ~~`sigprocmask`/`sigsuspend` -- the race-free wait in `jobs.c`'s `waitproc()`~~ DONE 2026-09-12
- [x] ~~Measure the gap instead of listing it~~ DONE 2026-09-13 -- `tools/tests/sweep/dash_gap.py` compiles the port and prints what is left
- [x] ~~Ten headers tolibc does not have~~ DONE 2026-09-13
- [x] ~~`struct stat` + `stat`/`lstat`/`fstat` and the nine `S_IS*`~~ DONE 2026-09-13 -- TFS3 stores a mode at inode offset 92
- [x] ~~`fcntl` (`F_DUPFD`, `F_GETFL`/`F_SETFL`, `F_SETFD`, `FD_CLOEXEC`)~~ DONE 2026-09-13 -- `SYS_DUPFD`, `SYS_FD_CLOEXEC`
- [x] ~~`SIGTTOU`, `SIGPIPE` and `NSIG`~~ DONE 2026-09-13 -- numbers only; SIGPIPE has no SENDER yet
- [x] ~~`uid_t`/`gid_t`, `geteuid`/`getegid`/`getgroups`~~ DONE 2026-09-13 -- all answer 0
- [x] ~~`EACCES`, `ELOOP`, `EWOULDBLOCK`, `O_EXCL`, `DT_LNK`, `stpncpy`, `htonl`, `umask`, `alloca`~~ DONE 2026-09-13
- [x] ~~Wide characters~~ DONE 2026-09-13 -- a C-LOCALE implementation, which is the complete answer for a single-byte locale
- [x] ~~`SIGPIPE` and `-EPIPE` on the pipe WRITE path~~ DONE 2026-09-13 -- a dead pipe raises and fails instead of spinning
- [x] ~~`chmod`, so a mode can change at all~~ DONE 2026-09-13 -- `SYS_CHMOD`, `/bin/chmod`; the default is 0755 now
- [x] ~~`#!` handling in the loader~~ DONE 2026-09-13 -- a script runs by name, `tools/tests/sweep/dash_test.py` 22/22
- [x] ~~Vendor the port~~ DONE 2026-09-13 -- `userland/third_party/dash/upstream/`, v0.5.13.5 verbatim, nothing builds it yet
- [x] ~~A Makefile rule, running dash's six generators on the HOST~~ DONE 2026-09-13 -- `/bin/dash` builds and runs
- [x] ~~Exercise it: pipelines, here-docs, functions, traps~~ DONE 2026-09-13 -- `dash_test.py` 22/22; job control unproven
- [x] ~~Our own `mksignames`~~ DONE 2026-09-13 -- `tools/gen/gen_signames.py`; no GPL reaches the binary
- [x] ~~Toykit's `klineedit` wired into dash's read-a-line seam~~ DONE 2026-09-13 -- a libedit shim; `set -o emacs`
- [x] ~~Sessions, so a nested shell can take job control of its terminal~~ DONE 2026-09-13 -- `setsid`/`getsid`, `SPAWN_SETSID`
- [x] ~~A `system.shell` setting~~ DONE 2026-09-13 -- Terminal and `system()` ask it; console and telnet run the passwd shell


## Tracks -- no dependency on the phases above

### Command-line tools

- [x] `top`: a live full-screen process view -- what `ps` and `pmon` show once, refreshed in place
- [x] The pipeline core: `sort`, `uniq`, `cut`, `tr`, `tee`, `xargs`, `find`, `basename`, `dirname`, `rmdir`, `seq`, `date`, `du`, `which`
- [x] `grep -r`, `-l`, `-o`, `-w`, `-E` -- the everyday flags it lacks; the regex engine is already POSIX ERE-capable
- [x] ~~Everyday gaps: `2>` and `$(cmd)` in tosh, `less` find, `cp`/`mv` `-i -n -v` and several sources, `tail -f`, `df PATH`~~ DONE 2026-12-24
- [x] The small commands: `killall`, `pkill`, `pgrep`, `watch`, `hexdump`, `uname`, `hostname`, `nohup`, `realpath`, `mktemp`, `file`, `cal`
- [x] Archives: `tar`, `gzip`/`gunzip`, `zip`/`unzip`, with modes and dates kept, pipes, and a deflate near gzip's size
- [x] ~~`tosh` runs whole `sh` scripts itself, with shell and exported variables kept apart~~ DONE 2026-12-28 -- POSIX's `sh` plus `local`
- [x] What other people's scripts call: `sed`, `expr`, `od`, `tput`, and `grep` reading basic patterns as every other does
- [x] Working on the box: `diff`, `cmp`, `patch`, checked against GNU's -- git's patches too

### SIMD & the FPU

- [x] ~~Hardware floating point / SSE for ring-3 processes~~ done
- [x] ~~`memcpy`/`memset`/`memmove` a byte at a time, in both rings~~ DONE 2026-10-18 -- `rep movsb`/`stosb`, `cld` on every entry


## Storage

### Storage hardening

- [x] ~~Full multi-GB stress run (`stress 4200` / `stress 8192`)~~ done
- [x] ~~Coalesce contiguous block writes into fewer ATA commands~~ done
- [x] ~~Journal-batched flush~~ done
- [x] ~~Detect the drive's real capacity instead of assuming 9 GiB~~ done
- [x] ~~Stop treating an unreadable superblock as a foreign disk~~ done
- [x] ~~An fsck-style pass to reclaim leaked blocks~~ done
- [x] ~~GPT/MBR partition table parsing~~ done
- [x] ~~Mounting a filesystem from a partition, and writing a table (`mkpart`)~~ done
- [x] ~~Disks past 2 TiB~~ DONE 2026-10-07 -- 64-bit block layer, AHCI/NVMe/virtio, GPT and TFS3; `bigdisk_test.py`
- [x] ~~TFS3 volumes past 512 GiB~~ DONE 2026-10-20 -- v3: a volume-sized descriptor table, lazy groups, cached bitmaps
- [x] ~~Name what an unmounted partition holds~~ DONE 2026-10-20 -- a signature probe, Disks and `lsblk -f`
- [x] ~~Mount exFAT~~ DONE 2026-10-22 -- read-write, `mkfs -t exfat`; `docs/design/usb-storage-design.md` stage 4
- [x] ~~Delete one partition, the rest of the table kept byte for byte~~ DONE 2026-10-23 -- `SYS_PARTEDIT`, `part delete`
- [x] ~~Grow a TFS3 volume~~ DONE 2026-10-29 -- Disks' Resize dialog (R1), `part resize`, `SYS_FS_RESIZE`, a shared `uui_resizebar`
- [x] ~~Grow a FAT32 volume~~ DONE 2026-10-29 -- in place when the FATs cover it, else the used clusters shift; `part resize`, Disks
- [x] ~~Shrink a FAT32 volume -- move the clusters past the new end, patch their chains and entries~~ DONE 2026-10-30
- [x] ~~Shrink a TFS3 volume -- move the tail groups' blocks and renumber their inodes, as `resize2fs` does~~ DONE 2026-10-30
- [x] ~~Disks queues its changes and applies them together~~ DONE 2026-10-29 -- `base/udiskops.h`, `uui_steplist`
- [x] ~~AHCI drives only the FIRST SATA drive it finds~~ DONE 2026-10-07 -- every drive, every HBA; `rootdisk_test.py`
- [x] ~~A blank disk on a higher-precedence controller takes the root~~ DONE 2026-10-07 -- `bootpart=`, else the first bootable disk
- [x] ~~Host-seeded images share PARTUUIDs~~ DONE 2026-10-07 -- random GUIDs per image; `regenerate_guids()` for a copy
- [x] ~~An installed machine cannot gain `bootpart=`~~ DONE 2026-10-07 -- `install --bootloader confirm` adds it
- [x] ~~System Update offers the boot-loader refresh~~ DONE 2026-11-23 -- an info bar, `base/ubootrefresh.h`
- [x] ~~A TFS3 test reaching double- and triple-indirect addressing~~ done -- sparse writes make it a KTEST
- [x] ~~`root=` names the device to mount as the root~~ DONE 2026-08-27 -- every driver enumerates into a device table (`lsblk`)
- [x] ~~A `ramfs` backend -- a real in-memory filesystem, the root wherever there is no usable drive~~ done
- [x] ~~Report nothing mounted as NOTHING MOUNTED, instead of as an active backend that fails every call~~ done
- [x] ~~Refuse a whole-disk volume: a drive's root must be a partition, and a flat image says so and boots to ramfs~~ done
- [x] ~~Run the kernel suite on AHCI too~~ DONE 2026-10-08 -- `ktest_run.py --ahci-disk`, a CI step; 977 pass
- [x] ~~A read cache on the AHCI, NVMe and virtio paths~~ DONE 2026-10-17 -- the block layer's disk cache serves every driver
- [x] ~~The cache's write-back sends one sector per command~~ DONE 2026-11-02 -- a flush writes each dirty run as one command
- [x] ~~`fs_rename()`~~ done
- [x] ~~`fs_truncate()`~~ done
- [x] ~~TRIM/discard on delete, so freed blocks are reported to the device~~ done
- [x] ~~Per-record checksums in the table itself~~ DONE 2026-09-12 -- FNV-1a per inode, verified on every read
- [x] Directory lookup is O(n) -- measured 2026-08-20 with `mkfiles`: creates stay flat to 5,000 entries, lookups grow with position

### The clock

- [x] ~~A settable wall clock, on the clocksource rather than the CMOS~~ DONE 2026-09-03 -- `api/ktime.h`, `SYS_SETTIME`, `QUERY_CLOCK`
- [x] ~~Network time~~ DONE 2026-09-03 -- `/bin/ntpd`, SNTP, three settings under Time & Locale
- [x] ~~Setting the clock by hand~~ DONE 2026-10-01 -- Settings' Change... and `time -s`, refused under network time

### TFS3 correctness: the five findings

- [x] ~~Journal failures: an aborted operation and a committed transaction awaiting recovery are not the same outcome~~ DONE 2026-09-12
- [x] ~~File-size and addressing limits, validated before anything is allocated~~ DONE 2026-09-12
- [x] ~~Zero-fill after a truncation, so a shrink and regrow cannot expose the old bytes~~ DONE 2026-09-12
- [x] ~~The stepped append, which erases a block's existing prefix~~ DONE 2026-09-12
- [x] ~~A failed indirect-table read, currently returned as zeros~~ DONE 2026-09-12

### Screen power, below the screensaver

- [x] ~~Turn the BACKLIGHT off after a longer timeout~~ DONE 2026-11-10 -- the panel powered down, "Turn off the screen after", `display`

### Timezones out of the kernel

- [x] ~~The kernel returns UTC, not local time~~ DONE 2026-09-11 -- `SYS_GETTIME` and every filesystem timestamp
- [x] ~~A ring-3 timezone library reading `/etc/timezones`~~ DONE 2026-09-11 -- `libs/libc/tz.c`; `kernel/lib/tz.c` went 663 lines to 58
- [x] ~~More DST rules than EU/US/none, which is what a bigger city list needs to stop being wrong about the southern hemisphere~~ DONE 2026-12-25 -- `libs/libc/tz_rules.c`, every city held to tzdata

### Regional formats

- [x] ~~A region plus per-format overrides, via libc's `setlocale()`~~ DONE 2026-10-01 -- ISO 8601, Finland, United States
- [x] ~~More regions~~ DONE 2026-10-05 -- 27, from glibc's locale data; three new format words

### Real mount points

- [x] ~~A mount table (path prefix -> backend), replacing vfs.c's single `g_fs`~~ done -- `kernel/fs/mount.c`
- [x] ~~Path resolution that picks a backend per-path~~ done -- longest prefix, at a component boundary
- [x] ~~`mount`/`umount` shell commands~~ done -- `/bin` programs, over `SYS_MOUNT`/`SYS_UMOUNT`
- [x] ~~Mount a second TFS3 image alongside the first~~ done -- per-mount state, handed to every `fs_ops` op
- [x] ~~Mount a FAT volume read-only (needs Runtime + interop's FAT driver)~~ done -- the ESP at `/boot`, read-only by default
- [x] ~~Decide the lookup rule up front, including what shadowing means~~ done -- five rules, `kernel/include/kernel/mount.h`
- [x] ~~Mounting over a non-empty directory -- allow and hide, or refuse~~ done -- allow and hide, Unix's rule
- [x] ~~Refuse to unmount a filesystem with open files, or handle it deliberately~~ done -- refuse, and no lazy/force
- [x] ~~Per-mount flags, read-only first~~ done -- `MNT_RDONLY`
- [x] ~~`df` reporting per-mount rather than one global figure~~ done -- `QUERY_FSINFO` is a vector, root first
- [x] ~~Path resolution that can't escape a mount via `..` at its root~~ done -- for free: paths are normalized before they arrive
- [x] ~~A tmpfs/RAM-disk backend as the cheapest possible second mount to test against~~ done -- `mount -t ramfs none /mnt`
- [x] ~~Raise `fs_ops.max_mounts` above 1~~ done -- all three backends declare `FS_MOUNTS_ANY`
- [x] ~~`mount` cannot name a device on a disk that is not the boot disk~~ DONE 2026-08-27 -- a source may be a device name (`lsblk`)
- [x] ~~`MOUNT_MAX` and `PART_SLOTS` are both compile-time~~ DONE 2026-10-22 -- the mount table, partition windows and device table grow
- [x] ~~`fs_check`/`fsck` only ever check the ROOT -- there is no way to fsck `/boot`~~ DONE 2026-10-07 -- `/bin/fsck PATH`
- [x] ~~`parttable` still reads the root's disk only (`blk_root_disk()`)~~ DONE 2026-10-09 -- `parttable DISK`
- [x] ~~ISO 9660, and an .iso mounted as a virtual CD drive~~ DONE 2026-11-01 -- Joliet; opened in Files, a CD drive

### Network shares (SMB)

- [x] ~~Read a Windows or Samba share~~ DONE 2026-10-11 -- `/bin/smb` over `/lib/libsmb.so`: SMB 2.0.2-3.1.1, NTLMv2, every message signed
- [x] ~~Mount a share so every program sees it~~ DONE 2026-10-11 -- the userfs bridge + `/bin/smbfsd`; `mount -t smb`
- [x] ~~Saved shares that come back after a reboot~~ DONE 2026-10-11 -- `/etc/mounts.d`, connected on first use, password kept as a hash
- [x] ~~Network shares in the File Manager~~ DONE 2026-10-11 -- a Network group, Add network share, Sign in, "not answering"
- [x] ~~Open a share by its address~~ DONE 2026-10-11 -- `smb://` in the address bar, the file chooser and `open`; Save to Network
- [x] ~~A share reads at a few MB/s~~ DONE 2026-10-11 -- 1 MiB READs (large MTU) and read-ahead in the bridge

### FAT32

- [x] ~~Read and write FAT32, with VFAT long names, mounted at `/boot`~~ done -- `kernel/fs/fat32.c`
- [x] ~~Long names outside ASCII~~ DONE 2026-10-28 -- UTF-16 both ways through `api/kutf8.h`, Windows' `_` alias; case folds ASCII only

### TFS3: an inode layer

- [x] ~~Split each record into a directory entry (name -> inode number) and an inode (metadata + block pointers)~~ done
- [x] ~~Link count, and `unlink` that frees blocks only at zero~~ done
- [x] ~~Hard links (`link()`), and the `.`/`..` entries that fall out of having them~~ done
- [x] ~~`rename()` as a directory operation, atomic through the journal~~ done
- [x] ~~Raise `FS_PATH_MAX` (64)~~ -- 4096 now, with paths off the kernel stack
- [x] ~~Report a name longer than 63 bytes from `readdir()`~~ DONE 2026-11-10 -- `SYS_GETDENTS` records, a 256-byte `ulist_entry`
- [x] ~~Let the GUI apps open a path longer than 63 bytes~~ DONE 2026-10-06 -- 256 across the GUI; the shell still holds 64
- [x] ~~Room in the inode for owner/mode (for Multi-user & file permissions) and `time_t` (POSIX compatibility)~~ done
- [x] ~~Symlink FORMAT support (fast symlinks inline in the pointer area)~~ done
- [x] ~~`fsck` taught to check link counts, not just block ownership~~ done
- [x] ~~A migration path (or an explicit "reformat, no migration" decision) from TFS2 v3 images~~ done
- [x] ~~Host tooling for the new format~~ done


## The GUI

### The GUI in ring 3

- [x] ~~The kernel context is a scheduler participant, so `wm_run()` keeps drawing while a ring-3 process runs~~ done
- [x] ~~A blocking wait, so a GUI client doesn't spin-poll its whole timeslice~~ done
- [x] ~~An event message format, and delivery to a ring-3 process~~ done
- [x] ~~Event SOURCES: route real keyboard and mouse input to the client that owns the focused window~~ done
- [x] ~~Client windows in the WM's own window list, with real chrome, focus, z-order and a taskbar button~~ done
- [x] ~~An app model for clients (`uapp`)~~ done
- [x] ~~A window's pixels need not be CONTIGUOUS~~ DONE 2026-09-08 -- a nameless shm object, not one contiguous run
- [x] ~~Growable client buffers: the rest of it~~ DONE 2026-09-08 -- a buffer is the client's own shm object; the stride is gone
- [x] ~~Multiple windows per process~~ DONE 2026-09-09 -- a popup is the second surface; `WIN_CLIENT_MAX` is 8
- [x] ~~Move the transport to a shared-memory ring the client maps once~~ DONE 2026-09-09 -- `base/uwmchan.h`, stage 6b
- [x] ~~Force-close an unresponsive client~~ done
- [x] ~~Client-side window resize~~ done
- [x] ~~Empty ring 0 of applications first~~ done
- [x] ~~`vm.py` can put a file INTO a guest~~ DONE 2026-09-16 -- TFTP through a per-slot hostfwd, reusing `remote.py`'s client
- [x] ~~A Live-CD boot: run from the ISO with no disk~~ done
- [x] ~~toywm's fixed tables of user data, grown on demand: desktop icons, program identities, Close all's batch~~ DONE 2026-10-23
- [x] ~~Fixed tables grown on demand: ttys/ptys, shm, modules, config files, tosh's jobs, seven apps' lists, three finds~~ DONE 2026-10-23
- [x] ~~The fixed tables still left: Notepad, soundd, the tray, init, ld.so and a dozen more~~ DONE 2026-10-28
- [x] ~~Paths sized to fit in Notepad, Paint, Image Viewer, Music Player and Video Player -- fixed tables round 4, A2~~ DONE 2026-11-27
- [x] ~~App lists that stop without saying so -- round 4, B~~ DONE 2026-11-26 -- and a menu taller than the screen scrolls
- [x] ~~Kernel and IPC caps: uchan peers, backlog, datagrams, unveil, mounts, completion, ramfs names -- round 4, C~~ DONE 2026-11-27
- [x] ~~The clipboard past one 64 KiB page, data handed over as Wayland does -- round 4, D~~ DONE 2026-11-28 -- large ones in objects
- [x] ~~The kernel's resource tables, grown to a ceiling sized from RAM~~ DONE 2026-10-28
- [x] ~~Config files read at their own size, past 4 KiB~~ DONE 2026-10-29
- [x] ~~Raw input to the compositor~~ DONE 2026-08-18
- [x] ~~A ring-3 allocator, and four smaller syscalls~~ DONE 2026-08-18
- [x] ~~An abstract transport behind that protocol~~ DONE 2026-08-18 -- `struct win_transport`, deleted 2026-09-09 unvalidated
- [x] ~~A bigger process table (4 slots)~~ DONE 2026-08-18 -- `SCHED_MAX_PROCS` is 64
- [x] ~~`tosh` improvements once the kernel supports them: pipelines, redirection, Ctrl-C~~ DONE 2026-08-19/22 -- all three
- [x] ~~A GROWABLE user stack~~ DONE 2026-08-23
- [x] ~~A userland drawing runtime, so a client can render more than flat colour~~ done
- [x] ~~Port the `apps/ui/` widgets Calculator needs to userland~~ done
- [x] ~~Migrate one real app (Calculator) to `userland/`~~ done
- [x] ~~Port `ui_scrollback` (the wrapped, editable text buffer)~~ done
- [x] ~~Migrate Notepad to `userland/`~~ done
- [x] ~~Port the remaining `apps/ui/` widgets~~ done
- [x] ~~Migrate Terminal to `userland/`~~ done
- [x] ~~Geometry primitives, so a client can draw more than rectangles and text~~ done
- [x] ~~A not-responding timeout and a way to force-quit a client that ignores `WIN_EV_CLOSE`~~ done
- [x] ~~`WIN_REQ_POPUP` -- a popup SURFACE, so a menu can leave its window~~ DONE 2026-09-09 -- placed by the compositor
- [x] ~~`uui_dropdown`'s list and `uui_toolbar`'s tooltip onto popup surfaces~~ DONE 2026-09-16 -- the tooltip made the grab opt-in
- [x] ~~Fill a POLYGON, not just an ellipse~~ DONE 2026-09-09 -- `geom_fill_polygon`, even-odd at pixel centres; Shapes' lit cube
- [x] ~~Clipping RECTANGLES as a first-class concept in `ugfx`~~ DONE 2026-08-18
- [x] ~~An animation/timer event, so a client does not have to poll~~ DONE 2026-08-18 -- `tick_ms` / `WIN_EV_TIMER`
- [x] ~~The toolkit as a real shared library rather than static per client~~ DONE 2026-09-04 -- `/lib/libuapp.so`
- [x] ~~Finish the app-deduplication pass: the smaller survey items~~ DONE 2026-09-11 -- one conversion, two withdrawals
- [x] ~~Make the ring-3 apps reachable from the desktop~~ done
- [x] ~~Remove the kernel-space Calculator once the ring-3 one is the default~~ DONE 2026-08-18 -- `apps/` holds no GUI at all
- [x] ~~ELF loader hardening~~ DONE 2026-08-18

### System Settings redesign

- [x] `Section=` on the ungrouped pages -- Mouse, Keyboard, Screensaver, Icons, Recovery, Web Browser, Storage's, Users
- [x] The pages drawn in code group their own cards: Remote Desktop, Adapters, Boot menu, System Information, Sound's Format and Test
- [x] `kvm_soak.py` drives the old Settings: Apply on a footer, every page a row

### The window server out of the kernel

- [x] ~~shm objects sized for a window buffer~~ DONE 2026-09-08 -- the frame array is allocated to the size asked for
- [x] ~~A window's pixels are an shm object, refcounted, and nameless so no process can map another's window~~ DONE 2026-09-08
- [x] ~~The compositor holds its own reference to a window's frames~~ DONE 2026-09-08 -- `WIN_REQ_UNMAP_WINDOW`, `wl_buffer.release`'s shape
- [x] ~~Retire the poison page~~ DONE 2026-09-08 -- it went with the derived address in stage 5b
- [x] ~~A futex under the channel, so a wait is not a poll~~ DONE 2026-09-08 -- `docs/design/winserver-ring3-design.md` stage 3
- [x] ~~The channel itself: a shm ring plus a reply slot~~ DONE 2026-09-08 -- `userland/libs/base/uchan.h`, no kernel support of its own
- [x] ~~Retire `/bin/service`'s `/run/init.ctl` + `SIGHUP` onto a channel~~ DONE 2026-09-08 -- the old path kept as the fallback
- [x] ~~One wait covering a channel AND the event queue~~ DONE 2026-09-08 -- `SYS_WAKEWORD`, eventfd's shape
- [x] ~~Put the compositor on the wakeword and a channel~~ DONE 2026-09-09 -- every client request rides it now, stage 6b
- [x] ~~A client's TITLE reaches the compositor directly, with its payload~~ DONE 2026-09-08 -- `base/uwmchan.h`
- [x] ~~Drop the kernel's title, hints and cursor, and shrink `WIN_REQ_WINDOW_INFO` to geometry~~ DONE 2026-09-08
- [x] ~~`app_id` stays for now, since ACTIVATE depends on it~~ DONE 2026-09-09 -- ACTIVATE matches on the spawn path now, stage 6a
- [x] ~~Named shared memory has an owner: private by default, `SHM_PUBLIC` for a beacon, `SYS_SHM_GRANT` for the rest~~ DONE 2026-09-08
- [x] ~~Stage 5a: the client owns its window memory and the kernel adopts it~~ DONE 2026-09-08
- [x] ~~Stage 5b: the compositor opens it directly~~ DONE 2026-09-08 -- the client grants; a generation says when to re-open
- [x] ~~The client allocates its own buffer~~ DONE 2026-09-08 -- both carved window regions are gone from the ring-3 map
- [x] ~~Delete the kernel's window table, leaving ring 0 the framebuffer grant and raw input~~ DONE 2026-09-09 -- stages 6a and 6b
- [x] ~~A client's events on its own ring, and the kernel queue the compositor's alone~~ DONE 2026-09-09 -- stage 8; `win_events.c` is gone

### A layout engine for the GUI

- [x] ~~A layout primitive: a box that stacks children in a direction with spacing and padding, sized from its content~~ DONE 2026-08-18
- [x] ~~Grow/shrink weights, so one child can absorb the leftover space~~ DONE 2026-08-18 -- `UUI_FILL_*`, and a shortfall too
- [x] ~~Minimum and preferred sizes propagated up from the leaves~~ DONE 2026-08-18
- [x] ~~Widgets report their own preferred size instead of being handed a rectangle~~ DONE 2026-08-18 -- in `userland/libs/ui/`
- [x] ~~Resizable windows: a drag handle, and a relayout on resize~~ DONE 2026-08-18
- [x] ~~Convert one real app as the proof -- Calculator's grid is the obvious first, being pure arithmetic today~~ DONE 2026-08-18
- [x] ~~`uui_slider`, so a setting with ordered levels can say `Widget=slider`~~ DONE 2026-08-19 -- discrete stops, one per choice
- [x] ~~`uui_label` wraps, so a long setting description is not simply clipped~~ done -- only if asked; the caller reserves the rows
- [x] ~~Type-ahead in `uui_table`~~ DONE 2026-08-27 -- a DECLARED seek column, and one search shared with `uui_listbox`
- [x] ~~A FOCUS INDICATOR for every widget that takes keys~~ DONE 2026-08-27 -- `uui_focus_ring()`, in the theme's accent; SEVEN, not six
- [x] ~~A toolbar that folds what does not fit into a menu~~ DONE 2026-09-30 -- `uui_toolbar.overflow`; Shapes' View menu first
- [x] ~~The File Manager's command bar turns on `overflow`~~ DONE 2026-10-23 -- with the command bar that follows the selection
- [x] ~~Decide explicitly whether layout is immediate-mode~~ DONE 2026-08-18 -- it is; rects at open and on resize, drawing immediate

### GUI tests that wait for state, not time

- [x] ~~Waits in the guest: `gui wait`, `gui sync <title>`~~ DONE 2026-11-05 -- every spawn(), ten tools edited
- [x] ~~Input timed by the guest~~ DONE 2026-11-05 -- `gui input`; switcher, pins and paint converted
- [x] ~~Stage 3's diagnosis~~ DONE 2026-11-05 -- host deadlines behind `sh`, not app state; `sh` gets 60 s
- [x] ~~An app-busy protocol~~ DONE 2026-11-18 -- a sync waits for the app to be idle; settle() lost its grace
- [x] ~~The animation checks onto the WM's own frame record~~ DONE 2026-12-01 -- `gui watch`, a rect of the composed frame; `dbg.pictures()`
- [x] Read the flakes still open in docs/roadmap/test-flakes.md, by rate (`test_history.py --flaky --clean`)

### A faster GUI suite

- [x] Skip a tool whose observed inputs are unchanged since it passed -- `fsdeps=1` + `tools/lib/fsdeps_cache.py`, Bazel's test cache with BuildXL's observed inputs

### GUI unit tests: the toolkit and apps in-process

- [x] ~~A widget harness on the host, driven by name through the real router~~ DONE 2026-11-17 -- `uitest_hostcheck.py`
- [x] ~~Whole apps headless: an offscreen `uapp` backend in place of the compositor~~ DONE 2026-11-17 -- `uitest_app.c`, on the host

### Window files: widgets declared in a .ui file

- [x] ~~Read a window's widgets from a `.ui` file at start~~ DONE 2026-11-05 -- `base/udecl.h`, `ui/uui_builder.h`, Crash Reports first
- [x] ~~More widget types in the builder, and a second program~~ DONE 2026-11-05 -- nine more and `uui_stack`; the Theme Editor
- [x] ~~Menus declared in a `.ui` file~~ DONE 2026-11-06 -- a top-level `menu #name`, Log Viewer's bar first
- [x] ~~A `menubar` in a declared window, and `segmented`~~ DONE 2026-11-06 -- with `statusbar`, `loglist`, `space`; Log Viewer's window
- [x] ~~Controls in a `.ui` toolbar, and Disk Mark's window~~ DONE 2026-11-07 -- `UUI_TB_CONTROL`, QToolBar::addWidget()
- [x] ~~Device Manager's and Disks' menus on `.ui` files~~ DONE 2026-11-07 -- static after all; neither rewrites a row
- [x] ~~Options dialogs declared in a `.ui` file, rows bound to settings via `uprefs`~~ DONE 2026-11-07 -- by `key=`, five programs
- [x] ~~Calculator and the Windows installer on `.ui` files~~ DONE 2026-11-05 -- `wizard`, `bold`, `accent`, `lh`/`ch` spacing
- [x] ~~Named spacing steps for `.ui` files (`gap=small|medium|large`)~~ DONE 2026-11-06 -- `utheme_step()`, the pad ladder

### Runtime font loading & text metrics

- [x] ~~Load a TTF from disk at runtime, not only the glyphs `tools/gen/genttf.py` bakes in~~ DONE 2026-08-20 -- `userland/libs/media/ttf.c`
- [x] ~~A real glyph cache, since rasterizing per frame is not viable~~ DONE 2026-08-20 -- an atlas per (face, size)
- [x] ~~Per-glyph advance widths, instead of one fixed cell per character~~ DONE 2026-08-20 -- `gfx_char_advance()`/`ugfx_char_advance()`
- [x] ~~A face's glyphs past the 191-slot atlas are unreachable~~ DONE 2026-10-28 in ring 3 -- `ui/ugfx_glyph.c` draws them
- [x] ~~No weights: one face, one weight~~ DONE 2026-08-21 -- a `-bold` file is a weight of its family, synthesized where there is none
- [x] ~~Hinting~~ DONE 2026-11-16 -- light vertical autohint, `media/ttf_hint.c`; 16 sub-scanlines; the line grows to hinted accents
- [x] ~~Kerning pairs from the font's own tables~~ DONE 2026-08-21 -- format-0 `kern`, baked into the atlas as a dense slot matrix
- [x] ~~Kerning from GPOS, which is where most modern faces keep it~~ DONE 2026-11-18 -- PairPos by script, then `kern`
- [x] ~~`gfx_text_width()` that measures rather than multiplies~~ DONE 2026-08-20
- [x] ~~Multiple faces live at once, selected per widget~~ DONE 2026-08-21 -- two tiers, and a widget takes a `struct ugfx_font *`
- [x] ~~A `/usr/share/fonts` convention and a command to list what loaded~~ DONE 2026-08-20 -- `fontface`
- [x] ~~Keep the baked font as the guaranteed fallback, so the console works with no disk font~~ DONE 2026-08-20
- [x] ~~Move the SESSION font's parsing out of ring 0~~ DONE 2026-09-09 -- `/bin/fontd`; the kernel image contains no TrueType parser
- [x] ~~OpenType CFF outlines and `.ttc` collections~~ DONE 2026-11-19 -- `media/ttf_cff.c`, name- and CID-keyed; `ttf_open_index()`
- [x] ~~Chinese, Japanese and Korean text draws boxes~~ DONE 2026-11-19 -- Noto Sans CJK, `noto-sans-cjk-regular:2`, an optional component
- [x] ~~A font fallback chain past DejaVu Sans Mono~~ DONE 2026-11-16 -- `/etc/fonts/fallback.conf`, four Noto faces
- [x] ~~Colour emoji~~ DONE 2026-11-16 -- COLR v0 over CPAL in `ttf.c`, Twemoji, in ugfx, `utext` and `uglyph`
- [x] ~~The terminal's cells (`uvterm`) do not tag a variation selector~~ DONE 2026-11-16 -- `uvterm_cell_cp()`
- [x] ~~An emoji picker~~ DONE 2026-11-16 -- Super+period at the caret (`WIN_REQ_CARET_RECT`), Character Map's Emoji page, `:name:`
- [x] ~~The emoji picker lists single code points only~~ DONE 2026-11-18 -- families, flags and keycaps listed; skin tones on a right-click
- [x] ~~Emoji sequences (ZWJ families, flags, skin tones) draw as their parts~~ DONE 2026-11-18 -- the face's `ccmp` ligatures
- [x] A numeric setting gets a spinbox but no SLIDER -- built 2026-12-15: an `int` on a range of at most 200 steps is a `uui_scale` with its value beside it

### Theme engine

- [x] Theme parts, stage 2: tabs, menus, lists and their selection, progress, sliders, group boxes, status bars, switches, tooltips
- [x] A selected row's TEXT has no role of its own -- Classic 95's navy selection needs white text, so its rows are pale for now
- [x] Theme parts, stage 3: the taskbar and the Start menu -- a 28 px bar, a labelled Start button, a cascading menu a theme asks for
- [x] Theme parts, stage 4: a Parts page in the Theme Editor -- a part, its states, its layers and a large preview

### Desktop visual polish

- [x] ~~A display scale for the whole desktop~~ DONE 2026-10-29 -- `display.scale`, 100-200%, fontd's beacon + `ugfx_px()`
- [x] ~~The pointer at 125-175%: an in-between size, not the nearest @2x set~~ DONE 2026-10-29 -- `scale125=` .. `scale175=` sets
- [x] ~~Basic image decoder (JPEG or similar)~~ DONE 2026-08-23 -- baseline JPEG in ring 3, checked against libjpeg
- [x] ~~Real wallpaper images~~ DONE 2026-08-23 -- `/usr/share/wallpapers`, a `Wallpaper` key, fit/fill
- [x] ~~Progressive JPEG~~ DONE 2026-09-16 -- SOF2 end to end, and non-interleaved baseline scans with it
- [x] ~~A second codec, to prove the codec table is one~~ DONE 2026-08-23 -- QOI, with alpha, for the app icons
- [x] ~~A JPEG encoder~~ DONE 2026-09-16 -- baseline 4:2:0, Annex K tables, checked against libjpeg's own loss
- [x] ~~EXIF orientation~~ DONE 2026-09-16 -- applied in the decoder, as every viewer does
- [x] ~~A wallpaper picker in System Settings~~ DONE 2026-10-08 -- Desktop > Wallpaper: Picture / Live / Plain colour
- [x] ~~Live wallpapers~~ DONE 2026-10-08 -- a background client (`wm_background.c`): six effects, and a GIF plays
- [x] ~~Video wallpapers~~ DONE 2026-10-09 -- `players/video`, silent and looping, over `media/uvid_play.h`; `dusk.mpg` ships
- [x] ~~A thin-at-rest scrollbar that costs no column~~ DONE 2026-10-10 -- the Terminal; lists keep their strip
- [x] ~~Settings previews: transparency glass over the real wallpaper~~ DONE 2026-10-18 -- one live sample, following the sliders
- [x] ~~Settings previews: wallpaper Fill vs Fit, drawn with the chosen wallpaper~~ DONE 2026-10-18
- [x] ~~Settings previews: icon size, sample icons at each size~~ DONE 2026-10-18 -- at their real pixel size
- [x] ~~Settings previews: menu spacing as a mini menu~~ DONE 2026-10-18 -- real row heights; Corners got cards too
- [x] ~~Desktop icon repositioning/dragging~~ done
- [x] ~~Desktop icons are a letter in a tile~~ DONE 2026-08-23 -- real artwork, composited, on the desktop, the Start menu and the taskbar
- [x] ~~Per-icon context menus (Rename/Properties)~~ DONE 2026-10-01 -- Rename in place (F2), Properties (Alt+Enter)
- [x] ~~The Start menu's app column does not scroll~~ it does, past `SM_MAX_ROWS` -- the entry was stale (2026-10-01)
- [x] ~~Modern menus and desktop~~ DONE 2026-10-01 -- Windows 11's card for every menu, glass selection and hover, Open > by category
- [x] ~~Transparency for the taskbar, Start, menus and windows~~ DONE 2026-10-03 -- clear/frosted/wallpaper glass, Appearance > Transparency
- [x] ~~Tray flyouts on one card~~ DONE 2026-10-03 -- network, volume, brightness (`wm_flyout.c`), glass with the menus
- [x] ~~Decide whether transparency ships ON~~ OFF for now (2026-10-18) -- ASUS glass 8.5 -> 2.3 ms a dragged frame after SIMD
- [x] ~~The desktop stage's overdraw under windows~~ DONE 2026-10-18 -- 40x overdraw; a dragged ASUS frame 3.3 -> 1.8 ms
- [x] ~~Frame-time percentiles in `gui compositor`~~ DONE 2026-10-18 -- p50/p90/p99 per bucket, frames past a 60 Hz refresh
- [x] ~~The desktop stage costs 3.9 ms of a full ASUS frame~~ DONE 2026-10-18 -- a fill under the wallpaper + a scalar copy: now 2.2
- [x] ~~Taskbar notification area (tray)~~ done
- [x] ~~A modern taskbar~~ DONE 2026-09-29 -- labelled or centred, floating or not, dark or light (`desktop.taskbar_*`)
- [x] ~~Taskbar window previews (peek)~~ DONE 2026-09-29 -- `desktop.taskbar.peek`, with a highlight mode
- [x] ~~Drag taskbar buttons to reorder~~ DONE 2026-09-29 -- live, gliding; a drag resting on a button raises its window
- [x] ~~Pinned taskbar apps~~ DONE 2026-10-29 -- an icon until the app runs, then its window in its place (`wm_taskbar.c`)
- [x] ~~A Quick Settings flyout -- network and volume as ONE tray target, Windows 11's grouping~~ DONE 2026-10-29 (`wm_quick.c`)
- [x] ~~Alt+Tab window switching~~ DONE 2026-10-29 -- a thumbnail grid, most recent first, Alt+` per app (`wm_switcher.c`)
- [x] ~~Window snapping (half/quarter screen)~~ DONE 2026-10-29 -- edges, corners, Super+arrows, Snap Assist, Snap layouts (`wm_snap.c`)
- [x] ~~Always on top, from a window's menu -- KWin's Keep Above: a layer over normal windows and under the taskbar~~ DONE 2026-10-21
- [x] ~~Window placement, the rest -- maximized/snapped state, a save when a drag ends, a Settings switch, Forget~~ DONE 2026-10-29
- [x] ~~Resize from any edge or corner~~ done -- every edge and corner (`wm_find_resize_zone()`); this line had gone stale
- [x] ~~Per-window back buffers, so a slow app's redraw can't tear~~ DONE 2026-08-24 -- two buffers, `WIN_REQ_PRESENT` flips
- [x] ~~Theme switching~~ DONE 2026-10-12 -- `.theme` files, `desktop.theme`, live; four ship (`docs/design/theme-design.md`)
- [x] ~~A notification service: one API for an app's notice, a history, Do Not Disturb~~ DONE 2026-10-29 -- `ui/unotify.h`, the bell
- [x] ~~A user accent colour~~ DONE 2026-10-12 -- every role, the accent too, in the Theme Editor
- [x] ~~A screenshot tool that writes a real image file to disk~~ DONE 2026-09-15 -- `WIN_REQ_SCREENSHOT`, `/bin/screenshot`, the app
- [x] ~~A PNG DECODER, which needs inflate~~ DONE 2026-09-15 -- `base/uinflate.h`, 8-bit every colour type
- [x] ~~A tween/easing helper, once a second real caller exists~~ DONE 2026-09-18 -- `base/utween.c`, for smooth scrolling
- [x] ~~A CRT screen effect for the Terminal~~ DONE 2026-10-02 -- `ui/ucrt.c`, Options > Screen effect, Ctrl+Shift+E
- [x] ~~The CRT effect in DOOM~~ DONE 2026-10-03 -- Alt+C cycles the presets, a scanline per DOOM row, `/etc/doom.conf`
- [x] ~~The CRT effect for Win16 programs~~ DONE 2026-11-02 -- client area only; Retro Launcher and the control menu
- [x] ~~A cheaper `ucrt`~~ DONE 2026-10-03 -- SSE2 lanes, ~3x: DOOM's window holds 57-70 fps on the ASUS with any preset
- [x] ~~Full dirty-rect compositor~~ DONE 2026-12-10 -- measured: `gui frames` over a 200-step `damage_sweep.py --random`, 0 full-screen frames in 1606; missed damage at the taskbar glide is still open (`bugs.md`)
- [x] Artwork visual styles -- a theme's `[parts]` draw the controls and the frame, from layers and nine-slice pictures
- [x] ~~Task Manager on one bar~~ DONE 2026-12-26 -- an icons-only rail, a ≡ for the menus, 28 px rows, a details toggle, Force Quit in a dialog
- [x] The standard scroll bar, a round handle in a pale round groove -- picked, B of three mockups
- [x] A USB keyboard's Caps Lock light -- SET_REPORT from the controller's deferred work (2027-01-02)

### Taskbar and desktop shell

- [x] Quick Settings as capsule toggles with their state in words, Screenshot/Settings/Lock/Power in a header -- GNOME 43's and Plasma 6's
- [x] The clock opens notifications beside the calendar; the bell leaves the tray, an unread dot by the clock -- GNOME's date menu
- [x] Edit Quick Settings: hide and reorder the toggles, kept per person -- Windows 11's pencil
- [x] ~~Start search finds settings and their pages, and answers a sum -- Windows 11's Start search, KRunner's settings and calculator runners~~ DONE 2026-12-15
- [x] ~~Super+D and a Show-desktop strip at the taskbar's far end; again brings the windows back -- Windows 11's sliver, KDE's Peek~~ DONE 2026-12-15
- [x] ~~Super+1..9 open or switch to the Nth taskbar item -- Windows' keys~~ DONE 2026-12-15 -- numbers while Super is held
- [x] Super+A and Super+N open Quick Settings and the notifications -- Windows' keys
- [x] Progress and a badge on an app's taskbar button, set by the app -- Windows' ITaskbarList3, KDE's job tracker
- [x] Middle-click or Shift+click on a taskbar button opens a new window of the app -- Windows and KDE both
- [x] Jump lists: a taskbar button's menu lists the app's recent files and its own actions -- Windows' Jump Lists, KDE's Recent Files
- [x] A grouped button's jump list: its Tasks and Recent Files beside the list of its windows -- Windows' combined button
- [x] Clipboard history: Super+V lists recent copies to paste from -- Windows' Win+V, KDE's Klipper
- [x] Pin a file to its app's jump list, and remove one with Delete -- Windows' Pinned section
- [x] Auto-hide the taskbar, and a taskbar on the top or a side edge -- KDE's panels go on any edge; Windows 11 kept auto-hide only
- [x] A wide side taskbar with labelled buttons -- Windows 10's and KDE's wide vertical panels
- [x] An auto-hidden taskbar shows itself when a window asks for attention -- Windows' flashing button
- [x] Attention settings: an Attention section on the Taskbar page, focus stealing's level, the Terminal's Bell
- [x] Desktop widgets: a clock, a note, a system monitor on the wallpaper -- KDE's plasmoids; Windows 11's Widgets board is the other shape
- [x] ~~An analog face for the Clock desklet -- a setting beside the digital one~~ DONE 2026-12-20 -- Minimal, Numerals and Station, the date placed by the card's shape
- [x] Desklets idle when nobody can see a change -- the host's work, not each plugin's
- [x] The desklet host runs only while there is a desklet
- [x] Task Manager lists the desklet host under Background processes, by a readable name
- [x] A dragged desklet reaches every screen edge -- its strip hides for the drag
- [x] Desklets snap into line with each other and the screen edges, with guide lines
- [x] Focus stealing prevention for a raise -- `WIN_REQ_ACTIVATE` and `_OWN` still bring a background app's window forward
- [x] A desklet redraws only the part that changed -- the clock's second hand, not its card
- [x] ~~A bell in a background Terminal tab marks the tab -- Konsole's bell icon; today only an unfocused window's button lights~~ DONE 2026-12-20
- [x] ~~The wheel scrolls the window under the pointer, focused or not -- Windows 10's and KDE's rule~~ DONE 2026-12-20
- [x] Apps survive a desktop restart: each opens its windows again on the next compositor -- KWin with Qt 6 (2026-12-20)
- [x] Start and its search in a process of their own, `deskshell` -- stage 1 of `docs/design/deskshell-design.md`, timed on the ASUS
- [x] The tray's cards into `deskshell` -- stage 3a of `docs/design/deskshell-design.md`, timed on the ASUS
- [x] The notification pop-ups into `deskshell`, on a passive surface -- stage 3b's second half, `deskshell-design.md`
- [x] The tray's icons, the clock and the show-desktop strip into `deskshell` (stage 4, step 5)
- [x] The desktop's icons into `deskshell` (stage 5) -- BUILT 2026-12-23
- [x] Time the desktop shell's icons on the ASUS against build 733fbe462, whose toywm drew them

### Accessibility

- [x] ~~A high-contrast theme~~ DONE 2026-10-12 -- `high-contrast.theme`: white on black, a yellow accent

### Screensavers

- [x] ~~Desktop cube takes damage~~ DONE 2026-10-08 -- cut corners and facets (`usolid_slice`), a debris pile (`ui/upile.h`), wear, refold

### GUI clipboard + drag-and-drop

- [x] ~~A clipboard buffer, FILES first~~ DONE 2026-08-30 -- in the kernel then; a ring-3 service now
- [x] ~~Ctrl+C/Ctrl+X/Ctrl+V in the File Manager over it; a cut stages and only moves on paste~~ DONE 2026-08-30
- [x] ~~Draw a pending cut as DIMMED rows~~ DONE 2026-08-30 -- a dim bitmap on `uui_fileview`, applied by NAME on every reload
- [x] ~~Ctrl+click and Shift+click multi-select~~ DONE 2026-08-30 -- the modifiers ride in the mouse event (`WIN_MOUSE_MODS_SHIFT`)
- [x] ~~System clipboard for TEXT, and paste into Notepad/Terminal~~ DONE 2026-09-07 -- a `kind` word, declared and never sniffed
- [x] ~~Move the clipboard out of the kernel~~ DONE 2026-09-07 -- `/bin/clipboardd` owns a shared page; a paste costs no syscall
- [x] ~~Mouse text selection in the Terminal, and copy from it~~ DONE 2026-09-07 -- drag/word/line, copy-on-select, Ctrl+Shift+C
- [x] ~~A scrollbar on the Terminal, so the scrollback is visible~~ DONE 2026-09-07 -- a reserved gutter, Konsole's shape
- [x] ~~Terminal preferences: schemes, its own font size, scrollback, cursor~~ DONE 2026-09-14 -- `/etc/terminal.conf` and a modal
- [x] ~~Terminal redesign: one bar, find, a Session panel, an Options window~~ DONE 2026-10-02 -- menu bar behind ☰
- [x] ~~A monospace font family separate from the interface's~~ DONE 2026-09-14 -- `system.font.mono`, `ugfx_font_mono()`
- [x] ~~A proportional interface face by default, once labels and hit-testing are checked against one~~ DONE 2026-09-14 -- `liberation-sans`
- [x] ~~Drag-and-drop within one window~~ DONE 2026-09-10 -- a router session; between the panes and onto the tree, Ctrl copies
- [x] ~~Copy and move files between the desktop and the File Manager~~ DONE 2026-09-10 -- the Desktop folder, over the clipboard both ways
- [x] ~~Drag-and-drop between windows~~ DONE 2026-09-10 -- the compositor brokers it; the payload rides a slot beside the clipboard
- [x] ~~One drag image, drawn by the compositor, saying where a release goes~~ DONE 2026-10-30 -- icon + "Move to Pictures"
- [x] ~~Clipboard keys and a right-click edit menu in every text field~~ DONE 2026-10-09 -- `edit_target`, one menu per process
- [x] ~~A clipboard per session, not per machine: clipboardd per login, as fontd~~ DONE 2026-11-28 -- `SHM_USER`, wiped at sign-out
- [x] A clipboard history ring

### File Manager redesign

- [x] Stage 2: the home folder drawn as a page (H2), Quick access removed -- built 2026-12-17
- [x] A tile as a drop target and with a folder's right-click menu on the home page -- a tile IS its folder's row: select, rename, cut, the menu, drag and drop, Ctrl+A, type-ahead
- [x] F1: the Open/Save dialog (`ui/uui_filedialog.c`) in the File Manager's language -- one bar, the places column

### One bar in every app

- [x] The one-bar widget in `userland/libs/ui/`, from the File Manager's bar; Ctrl+M shows the menu bar again
- [x] Log Viewer, Image Viewer and Hex Viewer on it
- [x] The rest: Disks, Device Manager, Boot Manager, Disk Mark, Config Editor, both players, Paint, Crash Reports, Theme Editor

### Simpler C GUI apps

- [x] `on_command` and `item_flags` in `uapp_desc`: buttons, menus, toolbars and ≡ routed by uapp
- [x] A menu row's `accel=` binds its key -- focused widget first, then the table, then `on_key`
- [x] Log Viewer on `on_command`, its hand-matched control codes gone
- [x] Standard commands, `std=` in a `.ui`: label, accel and icon; About, Exit and a generated shortcut sheet done by the toolkit
- [x] A `newapp.py` generator in `tools/dev/`: a new app's folder, `.ui`, `.c` and Start-menu entry; the tutorial's menu section
- [x] `newapp.py` writes the app's tests too: a GUI tool with its `RUNNER` header, and a host app test with `--menu`
- [x] `uui_document`: dirty title, Open/Save/Save As, ask on close; Notepad, then Paint (Theme Editor: title and close only)
- [x] `uui_document`'s Recent: a `std=recent` submenu the toolkit fills from `base/urecent.h`, Notepad's own Recent menu moved onto it
- [x] Context menus through `on_command`: a `uapp_popup_menu(a, items, x, y)` whose pick reaches `on_command`
- [x] Notepad and Paint onto `on_command` and `std=` rows, their key tables and menu routing gone; then the other apps
- [x] A right-click menu in the Terminal (Copy, Paste, Select all, Find) -- Konsole's and Windows Terminal's
- [x] The other menu apps onto `on_command` -- Files, Terminal, Retro Launcher, Task Manager and the rest of `grep -l uui_menubar_take_code`
- [x] Software's own About (a `uui_dialog` in its window) onto `std=about`
- [x] Safe defaults: a window with no size, no ground or a zeroed label is drawn right, a refused one says why, `uapp_text()`
- [x] Short forms: `UUI_ITEM()`, `uui_button_set()`, text in a font, centred or right-aligned, `uui_ask()` -- and every app on them
- [x] One-command app push: build one program, copy it into the running guest, restart it -- `tools/dev/ui_push.py` for C

### Updates in Software

- [x] Software's Updates page, with a count badge in its side list
- [x] The `sysupdate` callers open Software at Updates; the System Update app retires
- [x] `software --updates` with Software already open switches it to Updates -- `uapp_desc.ask`, which System Settings, Retro Launcher and Disks use too

### Desktop productivity apps

- [x] ~~Real RING-3 filesystem API surface (list/stat/create/delete/seek)~~ done -- every one of those is a syscall now
- [x] ~~File manager app~~ DONE 2026-08-23 -- two panes, marks, and file operations as spawned children
- [x] ~~File operations in-process, with a conflict dialog~~ DONE 2026-08-30 -- `base/ufileop.h` on a worker thread
- [x] ~~The folder tree follows the active pane~~ DONE 2026-09-10 -- on a NAVIGATION only, so a collapsed branch stays collapsed
- [x] ~~Move the WM's file picker onto `uui_fileview`~~ DONE 2026-09-14 -- deleted; see `ui/uui_filedialog.h`
- [x] ~~The file chooser has no "New folder" button~~ DONE 2026-10-14 -- plus Rename, Delete with Undo, Back/Forward
- [x] ~~Desktop calendar widget~~ DONE 2026-08-24 -- a panel popup on the tray clock, not an app
- [x] ~~Control panel with pluggable applets~~ done
- [x] ~~Word wrap as a toggle in Notepad~~ DONE 2026-09-07 -- View > Word wrap, and a horizontal scrollbar when it is off
- [x] ~~A Markdown preview in Notepad~~ DONE 2026-09-07 -- `uui_markdown`, over the same parser `/bin/doc` uses
- [x] ~~Find in Notepad~~ DONE 2026-10-04 -- `uui_findbar`, hits as utext marks; REPLACE is still to come
- [x] ~~Undo/redo for editable text, in `uui_edit`~~ DONE 2026-10-04 -- `uui_undo`, every field and Notepad; `/bin/edit` still lacks it
- [x] ~~Notepad tabs, line numbers, a live preview beside the source~~ DONE 2026-10-04 -- mockup N3
- [x] ~~An image viewer~~ DONE 2026-08-23 -- Image Viewer browses a directory rather than opening a file dialog
- [x] ~~Image Viewer redesigned~~ DONE 2026-10-01 -- filmstrip, ambient stage, zoom and pan, rotate, Properties, slideshow
- [x] ~~File Manager in colour~~ DONE 2026-10-01 -- action colours as theme roles, folders by kind, place tiles, breadcrumb chips
- [x] ~~File Manager to the design language~~ DONE 2026-10-01 -- soft selection, grey chrome, one navigation tree with volumes as roots
- [x] ~~A menu on every row of the File Manager's left pane~~ DONE 2026-10-11 -- per kind of row; rename, move, unpin, restore defaults
- [x] ~~Reorder Places, volumes and shares by drag; pin by dropping a folder~~ DONE 2026-10-11 -- `uui_tree` reorders
- [x] ~~File Manager redesign: a command bar that follows the selection, Quick access as its start page~~ DONE 2026-10-23
- [x] ~~File Manager: Group by, columns, Replace or skip compared, Rename many, search filters, Operations panel~~ DONE 2026-10-23
- [x] ~~An operation's item list sized to the selection~~ DONE 2026-10-28 -- the job's arrays and the undo journal's steps grow
- [x] ~~Properties of a volume or share~~ DONE 2026-10-11 -- a used/free ring and its facts (`uui_volinfo`), and in the details pane
- [x] ~~Personal folders under /home~~ DONE 2026-10-11 -- Documents, Music, Pictures, Videos, Downloads; `base/udirs.h`, moved once
- [x] ~~A Help browser over `docs/`~~ DONE 2026-09-14 -- `/bin/wm/apps/help`; contents, links, history and search since 2026-09-29
- [x] ~~A Log Viewer~~ DONE 2026-09-15 -- both rings merged on their shared stamp, a level filter and a search field
- [x] ~~Log Viewer redesign~~ DONE 2026-10-07 -- details pane, timeline, repeats, kept mutes, Save as, any /var/log file; `uui_loglist`
- [x] ~~Resizable columns in the File Manager's details view~~ DONE 2026-10-23 -- on `uui_table`, under `uui_fileview`
- [x] ~~CPU/memory over time as a TAB in Task Manager~~ DONE 2026-09-15 -- history is collected whether or not the tab is showing
- [x] ~~Device Manager: devices by bus with their bound driver, properties, and unbind/rebind~~ DONE 2026-09-28
- [x] ~~Device Manager round 2: resources, events, drivers, disks, monitors, a filter, a report~~ DONE 2026-10-06
- [x] ~~A Network tab in Task Manager~~ DONE 2026-09-29 -- an Ethernet device on the Performance page, as Windows has it
- [x] ~~A boot menu editor~~ DONE 2026-10-03 -- `bootcfg`, the Boot Manager and Settings > System > Boot menu, over one checked model
- [x] ~~A hex viewer, read-only first, for disk images, fonts and WADs on the machine itself~~ DONE 2026-10-31 -- Hex Viewer, H3
- [x] ~~An archive viewer that browses and extracts .zip and .tar~~ DONE 2026-10-14 -- in the File Manager, with Compress
- [x] ~~A Recycle Bin on the freedesktop Trash spec~~ DONE 2026-10-06 -- `lib/utrash`, `trash:/`, `/bin/trash`
- [x] ~~CPU/memory history graphs in Task Manager~~ DONE 2026-09-15 -- a Performance tab over `uui_chart`
- [x] ~~Per-app settings persisted via `/etc/<app>.conf`~~ DONE 2026-09-12 -- desktop, files and settings all use it
- [x] ~~The Terminal CROPS COLUMNS on a resize rather than rewrapping~~ DONE 2026-11-24 -- a width change reflows it (`uvterm.c`)
- [x] ~~A Configuration Editor: every setting and fact as a raw tree, editable~~ DONE 2026-11-25 -- `/bin/wm/system/confedit`
- [x] A dialog window cannot be RESIZED -- `uapp_window` sends no hints and routes no `WIN_EV_RESIZE`, so the chooser is one size
- [x] Calculator redesign, step 1: an expression engine on `uexpr` (with %), the sum above its answer, a History panel on the right
- [x] Calculator redesign, step 2: a Basic / Scientific switch, the scientific keys, powers that are not whole
- [x] An exponent in the Calculator's answers: 1 ÷ 10^11 shows 0, and 10^15 "Too large to show"
- [x] Calculator redesign, step 3: Programmer mode (hex, binary, bit operations)
- [x] Replace in Notepad's find bar
- [x] Notepad remembers its open tabs across a restart
- [x] Syntax highlighting in Notepad -- KSyntaxHighlighting's shape: definitions as DATA files, C and Markdown first
- [x] More languages for coloured text -- a `.syntax` file each: Python, shell, JSON, settings files
- [x] Ctrl+Tab, Ctrl+Backspace and Ctrl+Enter reach a program as Ctrl+I, Ctrl+H and Ctrl+M -- tell them apart, then Ctrl+Tab can switch tabs
- [x] Select and copy in the Markdown page (`uui_markdown`): Notepad's Read and the preview show text nobody can select
- [x] Ctrl+Left and Ctrl+Right move by a word in a text field and in Notepad, with Shift selecting -- only `/bin/tosh`'s line has them
- [x] Reorder tabs by dragging along the strip, the title bar's and the toolkit's
- [x] ~~A disk's and a share's Properties in cards~~ DONE 2026-12-27 -- one bar with the largest folders on it (`uui_fileinfo_set_volume()`), the details pane alike

### A web browser

- [x] ~~Browser stage 0: vendor NetSurf at pinned SHAs, fill the libc gaps~~ DONE 2026-10-12 -- `/tests/nsmonkey` links
- [x] ~~Browser stage 1: NetSurf's headless front end on `file:` pages, diffed against the host build~~ DONE 2026-10-12 -- 10/10 identical
- [x] ~~Browser stage 2: HTTP/1.1 in `libhttp` and a threaded NetSurf fetcher over it~~ DONE 2026-10-12 -- the web, over http and https
- [x] ~~Browser: a typed host goes to https with no fallback to http~~ DONE 2026-10-16 -- quietly, within 3 s
- [x] ~~Browser stage 3: the Web Browser window (W1), drawing local pages~~ DONE 2026-10-12 -- tabs, links, history, scrolling
- [x] ~~Browser: PNG and JPEG through `media/uimg.h`~~ DONE 2026-10-12 -- large ones decoded in a thread; PNG reads every depth and Adam7
- [x] ~~Browser: the address field holds 127 bytes (`UUI_TEXTBOX_MAX`), and real addresses run longer~~ DONE 2026-10-12 -- 8 KiB
- [x] ~~Browser stage 4: the lock's connection card, Downloads, find in page, zoom, bookmarks and history~~ DONE 2026-10-13
- [x] ~~Browser stage 5: `uui_webview`, the engine as a content process~~ DONE 2026-10-13 -- a process per tab, `/bin/webnet`, Help on it
- [x] ~~Browser: a tab's back/forward list survives its content process~~ DONE 2026-10-16 -- tabs restored at launch too
- [x] ~~Browser: HTTP authentication kept by `/bin/webnet`, not per content process~~ DONE 2026-10-16 -- `uui_signin`
- [x] ~~Browser: a sandboxed content process~~ DONE 2026-10-16 -- pledge/unveil; `file:` read by the app
- [x] ~~Browser stage 6: JavaScript through Duktape~~ DONE 2026-10-16 -- on by default; per-site Allow/Block, a Scripts blocked badge
- [x] ~~Browser: Duktape's heap per content process, measured against the tab cap's 160 MiB~~ DONE 2026-10-16 -- a few MiB
- [x] ~~Browser: SVG images~~ DONE 2026-10-16 -- libsvgtiny over expat; paths nonzero and anti-aliased
- [x] ~~Browser: `overflow` with two keywords~~ DONE 2026-10-16 -- a libcss patch; Wikipedia's hidden menus had stretched its page
- [x] ~~Liberation Serif and the italic faces, so a page's serif and `<em>` text are not drawn in upright sans~~ DONE 2026-10-13

### SDL: a platform layer for ported programs

- [x] ~~Stage 0: SDL3 and sdl2-compat vendored, built and proven headless~~ DONE 2026-11-17 -- `sdl3_test`, `sdl2_test`
- [x] ~~Stage 1: a `uapp` step API and SDL's video driver over it~~ DONE 2026-11-17 -- `sdl_window_test.py`, sharp bilinear
- [x] ~~Stage 2: SDL's audio driver over `usnd_push`~~ DONE 2026-11-17 -- `sdl_audio_test.py`, both SDLs, by the card's recording
- [x] ~~Stage 3: preferences folder, clipboard, open URL, message boxes, relative mouse~~ DONE 2026-11-17 -- `sdl_stage3_test.py`
- [x] ~~SDL in the SDK: SDL3's and SDL2's headers, `.pc` files and `sdl2-config`~~ DONE 2026-11-17 -- over dynamic linking by default
- [x] ~~Stage 4: ScummVM on its SDL backend, a GPL component, with the freeware games' downloader~~ DONE 2026-11-17 -- `make scummvm`
- [x] ~~Window titles past 32 bytes are cut with no ellipsis~~ DONE 2026-11-18 -- in pieces up to 1 KiB, ended in `..`

### Running 16-bit Windows programs (w16)

- [x] ~~Stage 0: NE test programs from NASM (`gen_ne.py`); `w16 --info` lists a program's imports~~ DONE 2026-10-18 (d2cb617e)
- [x] ~~Stage 1: the 16-bit CPU interpreter, checked against the real CPU~~ DONE 2026-10-18 -- `cpu16_hostcheck.py`
- [x] ~~Stage 2: toywm's undecorated windows and client-started move/resize~~ DONE 2026-10-18 -- `WIN_HINT_NO_DECOR`
- [x] ~~Stage 2: a first window -- start-up, classes, messages, GDI text, the 3.1 frame~~ DONE 2026-10-18
- [x] ~~w16: minimize, maximize and the control menu~~ DONE 2026-10-19 -- through WM_SYSCOMMAND; `WIN_REQ_WINDOW_STATE`
- [x] ~~w16: a fault or an unimplemented call as a crash report~~ DONE 2026-10-19 -- the Application Error box, then `set_abort_message()`
- [x] ~~Stage 3, first part: resources, both heaps, GDI objects and blits, timers, capture -- Minesweeper plays~~ DONE 2026-10-19
- [x] ~~w16: the menu bar from the MENU resource, accelerators, dialogs from DIALOG resources, MessageBox~~ DONE 2026-10-19
- [x] ~~w16: a dialog placed where its template says, not centred~~ DONE 2026-11-01 -- `WIN_REQ_DIALOG_PLACE`, follows its owner
- [x] ~~w16: the other standard controls -- check boxes, radio buttons, group boxes, LISTBOX, COMBOBOX~~ DONE 2026-10-19
- [x] ~~w16: the sound driver's voices played, not answered silently~~ DONE 2026-10-20 -- `sound16.c`, with sndPlaySound and MessageBeep
- [x] ~~w16: INI files on drive C:, and the Win16 Programs launcher with per-program settings~~ DONE 2026-10-19
- [x] ~~w16: the launcher's Run with trace -- open the trace beside the stop, in Log Viewer or Notepad~~ DONE 2026-11-01 -- Log Viewer
- [x] ~~w16: a program's missing calls in a window of their own, with names and kinds for every Win16 DLL~~ DONE 2026-10-19
- [x] ~~w16: what each missing call is, and why it is missing~~ DONE 2026-10-23 -- What?; the 431 that 3.11's own programs import written
- [x] ~~w16: KERNEL's constants (`__WINFLAGS`, `__AHSHIFT`...) answered from the spec's values~~ DONE 2026-10-19 -- selectors 2026-11-14
- [x] ~~Stage 3: the standard controls (BUTTON, EDIT, LISTBOX, STATIC) and file I/O~~ DONE 2026-10-19 -- Notepad is complete
- [x] ~~w16: ask for a program's missing runtime DLL (VBRUN300.DLL...)~~ DONE 2026-11-15 -- w16's dialog, the launcher's Add file...
- [x] ~~w16: a program's own DLLs loaded beside it (Hearts' CARDS.DLL)~~ DONE 2026-10-20 -- LoadLibrary, GetProcAddress, by-name imports
- [x] ~~w16: Control Panel opens with every applet's icon~~ DONE 2026-10-24 -- SPI, VerFindFile, RectVisible, a DLL's own resources
- [x] ~~w16: Control Panel's applets working for real~~ DONE 2026-10-28 -- Fonts' samples, Date/Time's own clock, Keyboard's repeat
- [x] ~~w16: Solitaire and Hearts from Windows 3.11~~ DONE 2026-10-20 -- Hearts plays the computer's hands; MFC's hook and creation order
- [x] ~~w16: Write from Windows 3.11~~ DONE 2026-10-20 -- .WRI files real 3.11 reads back, TrueType, ChooseFont, OLE pictures
- [x] ~~w16: arcs, pies, chords and rounded rectangles~~ DONE 2026-10-20 -- 3.11's midpoint ellipse, row for row
- [x] ~~w16: Calculator from Windows 3.11~~ DONE 2026-10-20 -- the x87 on the host's own, WIN87EM, a dialog as the main window
- [x] ~~w16: Clock from Windows 3.11~~ DONE 2026-10-21 -- analog, digital, No Title dragged by its face, its own Font dialog
- [x] ~~w16: Character Map from Windows 3.11~~ DONE 2026-10-21 -- owner-drawn font list, EnumFontFamilies, zoom, Copy
- [x] ~~w16: Clock's Always on Top~~ DONE 2026-10-21 -- a program's own system-menu items, HWND_TOPMOST as toywm's Always on Top
- [x] ~~w16: more than seven windows beside the main one~~ DONE 2026-11-26 -- uapp's slots grow (round 4 B)
- [x] ~~w16: a menu bar wider than its window wraps to a second line, as 3.1's did~~ DONE 2026-11-16 -- `menuwrap.exe`
- [x] ~~w16: full windows -- a second top-level window and a captioned child as 3.1's (Windows Basics)~~ DONE 2026-11-16 -- to page 47
- [x] ~~w16: a popup drawn with SaunaOS's shadow round it~~ DONE 2026-11-05 -- `WIN_HINT_NO_SHADOW` on every w16 window but the main one
- [x] ~~w16: screen-DC drawing over the program's own popups (the Tutorial's tips)~~ DONE 2026-11-08 -- an overlay per popup
- [x] ~~w16: Windows-1252's 0x80-0x9F drawn~~ DONE 2026-10-21 -- 3.1's ANSI table from each font, a ugfx font's own c1 cells
- [x] ~~w16: Paintbrush from Windows 3.11, drawing~~ DONE 2026-10-22 -- tools, fill, text, Pick/Copy/Paste, .BMP Save and Open, its dialogs
- [x] ~~w16: Paintbrush's View Picture~~ DONE 2026-10-22 -- a second top-level window; screen-sized, fullscreen centred on black
- [x] ~~w16: recording a metafile~~ DONE 2026-10-22 -- drawing, objects, text and blits (as DIBs) recorded; Paintbrush's Copy
- [x] ~~w16: a program's own cursors~~ DONE 2026-10-23 -- as drawn, inverting pixels inverted; rewritten in memory (Paintbrush's brush)
- [x] ~~w16: a program's own caret~~ DONE 2026-10-22 -- drawn over the window, inverted and blinking; Paintbrush's Text tool
- [x] ~~w16: 16-colour VGA dithering as a per-program setting~~ DONE 2026-10-22 -- `colors=16`; 3.11's driver's dither, measured
- [x] ~~w16: the 386's instructions -- 32-bit registers, 66/67, FS/GS, the 0F set~~ DONE 2026-11-01 -- in cpu16_hostcheck
- [x] ~~w16: WinG, waveOut with ADPCM, MSCDEX and CD drives, boxes before the main window~~ DONE 2026-11-01 -- DK's encyclopaedia starts
- [x] ~~w16: Watcom Win386 programs -- 32-bit segments, DPMI, one linear arena~~ DONE 2026-11-14 -- Lighthouse installs, its intro plays
- [x] ~~`mprotect()` and W^X for anonymous memory, with a `prot_exec` pledge promise~~ DONE 2026-11-15 -- `SYS_MPROTECT`, W|X refused
- [x] ~~w16: a JIT for 32-bit code~~ DONE 2026-11-15 -- stage 1, blocks with lazy flags; Lighthouse 19 -> 53 MIPS on the ASUS
- [x] ~~w16: MCI -- DK's videos (AVIVideo, Indeo 3.2 in lib/uvid)~~ DONE 2026-11-05 -- `mci16.c`'s AVIVideo device over `uvid_play`
- [x] ~~Retro Launcher: missing calls answered 0 by choice -- per program, Options' default, the run card's one-off~~ DONE 2026-11-01
- [x] ~~Retro Launcher: a drive's Type (Folder or CD-ROM) and Label, edited under the Drives table~~ DONE 2026-11-01
- [x] ~~Retro Launcher: Run with trace, and Open the trace beside a stop~~ DONE 2026-11-01
- [x] ~~Retro Launcher: a program's own INI file in its details, Open in Notepad or Make one~~ DONE 2026-11-01
- [x] ~~Retro Launcher: CD-ROM drives in the folder list, by their label~~ DONE 2026-11-01
- [x] ~~Retro Launcher: a disc image (.iso) as a drive -- with ISO 9660 support~~ DONE 2026-11-01 (6a26d1b7)
- [x] ~~Retro Launcher: a program's own CD -- `cd` and `cd_letter` per program, a folder or an .iso~~ DONE 2026-11-01
- [x] ~~w16: regions as more than their bounding rectangle~~ DONE 2026-10-24 -- lib/urgn rect lists; clips cut holes
- [x] ~~w16: Program Manager from Windows 3.11~~ DONE 2026-11-03 -- MDI, 3.1's icon blocks, Setup's groups, WinExec via toywm
- [x] ~~w16: huge blocks~~ DONE 2026-10-22 -- GlobalAlloc over 64 KB is a run of selectors `__AHINCR` apart; Paintbrush's picture strips
- [x] ~~w16: invalid regions as rectangles~~ DONE 2026-11-03 -- update regions; BeginPaint clipped to them
- [x] ~~w16: the Win16 folders and drives (Options > Folders and Drives, D: to Y:, drive C: per program)~~ DONE 2026-10-20
- [x] ~~w16: a Windows program opened from the File Manager -- the run card, its setting, the right-click menu and details~~ DONE 2026-10-20
- [x] ~~w16's fixed tables grown on demand: the message queue, GDI objects, timers~~ DONE 2026-10-28 -- and resources
- [x] ~~w16: fractional scales (1.25x to 3x) with a choice of Sharp, Pixels or Smooth~~ DONE 2026-10-19
- [x] w16: the JIT's blocks chained -- a direct jump patched to the next block, not a lookup between every two
- [x] Retro Launcher: drag a folder's row onto a category, or between rows to reorder -- Folder > Category and Move up/down only
- [x] w16: Move and Size on the control menu -- 3.1's keyboard move and size, which need toywm to run a drag with no button held
- [x] Retro Launcher: automatic pictures -- a game's own screen in place of its icon, and "Use this picture" to change it (step 2; picked)
- [x] Retro Launcher: game information from LaunchBox's database, downloaded only when asked (step 3; picked)
- [x] Retro Launcher: Favourites, and a category's own page (step 4; picked)

### Running DOS programs (the DOS layer)

- [x] DOS stage 0: MZ and .COM loading, real mode in cpu16, the PSP -- a NASM hello.com prints through INT 21h
- [x] A DOS program runs flat out with no speed budget (DOSBox's cycles), so one that loops waiting holds a core until its window closes
- [x] DOS stage 1: text programs -- INT 21h console and memory, INT 10h/16h, the PIC, port 60h, B800 drawn in CP437
- [x] DOS stage 1b: EXEC (21h 4Bh) and our own small shell
- [x] DIR's `/P`, `/S`, `/O` and `/A` are taken and change nothing; `DIR` always sorts by name
- [x] A program's own CD (3Bh) and drive change (0Eh) share one current folder: only the shell keeps one a drive
- [x] The prompt's line has BS and Esc only: no F1-F3 template keys, no DOSKEY history
- [x] INT 2Eh (a program handing COMMAND.COM a line) is missing
- [x] A DOS program types in the US layout whatever SaunaOS's keyboard layout is: the BIOS's INT 9 has no KEYB
- [x] Ctrl+Break raises nothing (INT 1Bh, the break flag at 40:71); only Ctrl+C reaches a program reading the console
- [x] ~~Alt with keypad digits (Alt+132 for a-umlaut) types nothing in a DOS program: the BIOS's INT 9 has no Alt-number entry~~ DONE 2026-12-03 -- INT 9 keeps the number in 40:19 and types it, mod 256, when Alt is let go
- [x] ~~MEM's MSDOS row reads about 1,028K: the list of lists lacks the system blocks MEM sizes DOS by~~ DONE 2026-12-03 -- not the system blocks: MEM sizes IO.SYS as 0070h up to 52h's segment, which sat at 0050h; DOS's data is at 0080h now
- [x] ~~`w16 --check` still calls a DOS program foreign, so the File Manager and Retro Launcher say "cannot run here"~~ DONE 2026-12-03 -- `--check` says `dos`, and the File Manager's Open runs a DOS .EXE, .COM or .BAT at once
- [x] DOS stage 2: CGA, EGA and VGA graphics -- planar modes, mode 13h and mode X, the DAC
- [x] ~~DOS's FCB calls (0Fh-17h, 21h-24h, 29h, 26h) are missing: TREE stops at 11h, QBasic's File Open at 29h, DEBUG at 26h~~ DONE 2026-12-03 -- `fcb16.c`; TREE, DEBUG and QBasic's File Open run, and 59h, 69h and capitals in a find came with them
- [x] ~~INT 21h 60h (TRUENAME, a path made canonical) is missing, so MS-DOS 6.22's EXPAND.EXE stops before expanding anything~~ DONE 2026-12-03 -- EXPAND makes CALC.EXE byte for byte
- [x] A DOS program has no mouse: INT 33h answers "no driver", so a game wanting one cannot be played
- [x] DOS stage 3: sound -- the speaker, a Sound Blaster with DMA, an OPL synthesizer
- [x] The DOS Sound Blaster lacks MIDI, ADPCM decoding and DMA identification; recording gives silence
- [x] A DOS program's BEL (INT 10h's teletype, 07h) makes no beep: the BIOS's speaker beep is not built
- [x] The DOS mouse lacks 0Ah's hardware text cursor (drawn the software way), 13h's double speed and the wheel (CuteMouse's WheelAPI)
- [x] A planar VGA mode's memory is trapped only for the interpreter: the JIT must trap A000 before stage 4 runs DOS/4GW code
- [x] DOS stage 4: protected-mode games -- DPMI 0.9 complete, XMS, the JIT on DOS/4GW code; DOOM's DOS executable
- [x] A DOS program's speed is chosen only by `w16 --cycles`: no setting of a program's own till stage 5's panel
- [x] DOS stage 5: DOS programs in Retro Launcher -- D2, the sidebar split by system, each program's own settings
- [x] DOS has no drive C: of its own: a DOS C: setting with stage 5's panel, and DOSBox's MOUNT at the prompt
- [x] DOS VESA: VBE 2.0's SVGA modes to 1280x1024 in up to 32 bits, the bank and the linear frame buffer (DPMI 0800h), the protected-mode interface, the window at the mode's own size
- [x] The JIT for 16-bit protected-mode code: Tyrian lags and its music crackles on the ASUS
- [x] Quake keeps real time on the ASUS but draws about 6 pictures a second (17.6 MIPS, a third of its instructions interpreted)
- [x] DOS port I/O ends a translated block and parks the x87 state: Quake's PIT reads, ~14 million a minute
- [x] w16's JIT calls out SHRD/SHLD, PUSHF, REP MOVS and BT one at a time -- ~25 million in Quake's timedemo
- [x] A DOS extender that switches the CPU itself rather than asking DPMI -- DOS/32A, raw XMS or VCPI -- stops at its LGDT
- [x] DOS stage 6: the JIT for 16-bit real-mode code
- [x] Unreal mode: a program's own switch to protected mode and back, keeping 4 GiB segment limits in real mode -- Ultima VII and Comanche
- [x] The JIT does not translate a DOS program's own protected mode: DOOM under DOS/32A's raw switch, ~0.65 of real time
- [x] w16's JIT leaves a block at every store into a code line, kept operand patches too: Duke 3D, 51 million a minute on the ASUS
- [x] Heretic's demo drops 5,300 translated blocks in 30 emulated s by stores rewriting no operand; what it writes is not established
- [x] DOS: floppy images as A: -- FAT12/16 in the kernel's FAT driver first, then .img/.ima and swap (picked 2026-12-08)
- [x] w16's JIT ends 16-bit protected-mode blocks at RETF, IRET, far CALL, INT and LAR: DOS/4GW's interrupt path in Duke 3D
- [x] DOS: Its CD and As drive in Retro Launcher's DOS panel, as Windows programs have them (picked 2026-12-07)
- [x] DOS: MSCDEX on the DOS side (INT 2Fh 15xxh and 1510h's device requests), as kernel16.c answers Windows programs
- [x] DOS: .cue/.img disc images -- a MODE1/2352 data track read as 2048-byte blocks (Warcraft II's two discs)
- [x] DOS: CD audio -- a .cue's audio tracks played through MSCDEX's requests, timed by emulated time (Warcraft II's music)
- [x] w16's JIT calls out 16-bit protected mode's segment loads, STI and POPF: Jazz Jackrabbit's intro, ~22 million each in 20 s
- [x] w16's JIT ends 32-bit blocks at INT n
- [x] A DPMI program's INT 21h leaves w16's translated code for the host's stub: Jazz Jackrabbit's intro, 22 million dispatcher runs in 20 s
- [x] DOS snapshots refuse while DPMI clients are nested (gcc running cc1) -- save the chain of clients
- [x] DOS: a find returns a folder's names sorted, not in a disk's order -- Turbo Pascal 5.5's INSTALL unpacks before it copies UNPACK.COM
- [x] DOS: the pacer cuts a game waiting on the 3D card (Descent II's level ~10 fps on the ASUS, host idle)
- [x] A DOS program's own protected mode is CPL 0 alone: a gate, a privilege change or paging stops it
- [x] Windows 3.11's own enhanced mode, stage 2: paging and CONFIG.SYS's DEVICE= -- the real EMM386.EXE running a DOS game
- [x] Windows 3.11's own enhanced mode, stage 3: WIN.COM through WIN386.EXE to Program Manager in a DOS window
- [x] Windows 3.11's own enhanced mode: the mouse -- a PS/2 mouse at the 8042 (D4h, IRQ 12), QEMU's shape, picked 2026-12-13
- [x] DOS window: "Run with HIMEM only" offered when WIN.COM stops under the EMM386 memory manager, a DOS prompt's drives kept
- [x] DOS window: Drives -> "Drive C: folder..." with a folder picker, MOUNT's job without typing
- [x] Windows 3.11's own enhanced mode, stage 4: the JIT under paging, in V86 mode and in the outer rings
- [x] w16's JIT leaves a block at every own-protected-mode segment load to another selector: any changed hidden descriptor bumps desc_gen
- [x] w16's JIT calls out PUSHA and POPA
- [x] Windows 3.11's own enhanced mode: a DOS prompt inside it, full screen -- a DOS virtual machine of its own
- [x] DOS: our EMM386 answers INT 2Fh 1605h as a real one does (a V86 exit, a Global EMM Import), so WIN starts under it
- [x] Windows 3.11's own enhanced mode: a DOS prompt in a window -- Alt+Enter opens it, and it paints black
- [x] WfW's far transfers are the interpreter's whole in a block, 289 host cycles each; their share of real work is unmeasured
- [x] WfW's segment loads: ~14% of the host's time in real work (WinTach), each entry read, checked and parsed
- [x] WfW's jump-cache lookups: ~8% of the host's time in real work (WinTach), one after every far transfer
- [x] WfW's far transfers read and check CS's entry in C at every one: ~20% of the host's time in real work (WinTach)
- [x] DOS: a 3dfx Voodoo 1 for Glide games (Tomb Raider's 3Dfx build) -- an emulated card that 3dfx's own glide2x.ovl drives
- [x] DOS: Redguard's map loads measured again on the ASUS, ~37 s before folders were listed once (2026-12-27)
- [x] DOS: a find's every 4Fh lists and sorts the whole folder again (`find_next()`), so walking a big one is quadratic
- [x] DOS: Screamer 2's low-resolution software build (START65L.EXE) draws in the top 40% of the picture -- cause not established
- [x] Windows 3.11's own enhanced mode: a DOS virtual machine's mouse -- INT 33h's state is the machine's one, not per VM

### w16, DOS and Retro Launcher on Linux

- [x] Linux stage 0: the shim -- SaunaOS's syscalls answered on Linux under the same objects; `w16` runs DOS and Win16 samples headless

### A retro games PC on a CRT

- [x] CRT: mode changes on the GTX 970 (GM204) through its core display channel, nouveau's way -- instead of the two above, or after them
- [x] CRT: the standard VGA and VESA timings at 70-75 Hz, offered only inside the limits the monitor reports
- [x] CRT: a full-screen DOS or Windows 3.x game shown in its own video mode, a new mode followed once it has settled


## Hardware

### A driver in ring 3

- [x] ~~A process can map a device's register file (`SYS_DEV_MAP_BAR`), UC and refused while a ring-0 driver holds it~~ DONE 2026-09-20
- [x] ~~A device CLAIM, so a ring-0 driver can let go and exactly one holder has a device~~ DONE 2026-09-20
- [x] ~~HDA's codec graph as a ring-3 program -- `/bin/lscodec`, one parser compiled into both rings~~ DONE 2026-09-21
- [x] ~~An interrupt as a wakeup: the stub masks and bumps the holder's wakeword, the driver acks to unmask~~ DONE 2026-09-21
- [x] ~~The STREAM's DMA, and the IOMMU decision -- trusted, and said so~~ DONE 2026-09-21
- [x] ~~A ring-3 driver as the system's sound device -- `/bin/snddrv` registers, `soundd` mixes on top of it unchanged~~ DONE 2026-09-21
- [x] ~~Start the ring-3 sound driver at boot instead of by hand~~ DONE 2026-10-07 -- the `snddrv` service, PCI cards only

### virtio, and a real GPU driver

- [x] ~~virtio transport: PCI capability parsing, virtqueue (descriptor table / avail / used rings)~~
- [x] ~~`virtio-gpu`: resource create/attach, set_scanout, transfer + flush, and the CURSOR queue~~
- [x] ~~The compositor should use the hardware cursor plane instead of a software sprite~~ DONE 2026-08-29 (WIN_REQ_FB_CURSOR)
- [x] ~~An Intel display driver: fastboot readout, cursor plane, backlight, power well~~ DONE 2026-09-02 -- gen8; modesets since 09-03
- [x] ~~A page flip on vblank: three scanouts and a buffer age over the framebuffer grant~~ DONE 2026-09-02 -- Intel and virtio-gpu
- [x] ~~Screen blanking: the backlight off on idle or lid, never persisted, and any key or motion brings it back~~ DONE 2026-11-10 for idle
- [x] ~~The screen off when the lid closes~~ DONE 2026-11-28 -- `desktop.lid`: lock and screen off by default (`acpi=uacpi`)
- [x] ~~Intel gen9 on the Kaby Lake desktop over HDMI: readout, adopt, GMBUS EDID, scaler modes, HDMI modeset~~ DONE 2026-10-04
- [x] ~~Compose at most one frame per refresh~~ DONE 2026-10-28 -- the first change after quiet at once; a fast drag 216 -> 74 frames/s
- [x] ~~Pace composing to the vblank~~ DONE 2026-10-31 -- ASUS drag: every refresh shown (116 -> 120 of 120), p99 lag 32 -> 19 ms
- [x] ~~A fullscreen state, and direct scanout for a fullscreen client~~ DONE 2026-09-11 -- a lease, `docs/design/scanout-design.md`
- [x] ~~Runtime mode switching: a display driver can set a mode after boot~~ DONE 2026-09-02 -- `config set resolution`, every QEMU adapter
- [x] ~~A screen size for GRUB's VESA framebuffer, chosen in Settings and tried once~~ DONE 2026-10-27 -- `bootcfg resolution`
- [x] ~~A screen-size trial tells "GRUB set no mode at all" from "this size was refused"~~ DONE 2026-11-24
- [x] ~~Initcall levels: drivers declare a boot slot instead of being called by name from `kernel_main()`~~ DONE 2026-09-12
- [x] ~~Loadable drivers: `modload`, one PCI driver, `/etc/modules` -- `docs/design/modules-design.md`~~ DONE 2026-09-10
- [x] ~~`virtio-net`: a NIC on the same transport~~ DONE 2026-09-12 -- `virtio_net.c` plus the `net_device` adapter
- [x] ~~Every interrupt-taking driver on a vector where its device offers one~~ DONE 2026-09-05
- [x] ~~`virtio-blk`: a block device that isn't ATA~~
- [x] ~~`virtio-rng`: entropy, registered as a krandom source~~
- [x] ~~`virtio-input`: keyboard/mouse/tablet that isn't PS/2, on an input core with a source registry~~
- [x] ~~A Local APIC, and MSI-X interrupts on top of it~~ DONE 2026-08-30 -- the xHCI is on a vector; `nomsi` falls back to the PIC
- [x] ~~An I/O APIC and the MADT interrupt source overrides, so the legacy lines stop going through the 8259~~ DONE 2026-09-10
- [x] ~~An ACPI PM-timer clocksource, a clock that runs with interrupts off without an invariant TSC~~ DONE 2026-09-24
- [x] ~~Re-key `/usr/share/kbs` layouts to evdev keycodes, removing the input core's translation table~~ DONE 2026-09-12
- [x] ~~Every XKB layout Latin-1 can type, with dead keys and Shift+AltGr~~ DONE 2026-10-04 -- `tools/gen/gen_kbs.py`'s `LAYOUTS`
- [x] ~~Settings shows a picture of the chosen keyboard layout~~ DONE 2026-10-05 -- `uui_keymap`, with a Try it field
- [x] ~~Several layouts at once, switched with a shortcut and shown in the tray~~ DONE 2026-10-05 -- Super+Space, `layout_popup.c`
- [x] ~~Dead keys on or off~~ DONE 2026-10-05 -- `system.keyboard.dead_keys`, for every layout at once
- [x] ~~The on-screen keyboard should draw the CONFIGURED layout, not its own copy of US QWERTY~~ DONE 2026-10-09 -- the shared translator
- [x] ~~The keyboard translator in ring 3 too, for the on-screen keyboard~~ DONE 2026-10-09 -- `docs/design/input-policy-design.md` stage 1

### other emulated hardware worth claiming

- [x] ~~e1000 ethernet~~ DONE 2026-09-12 -- `kernel/drivers/net/e1000.c`, a loadable module
- [x] ~~AC97 audio~~ DONE 2026-08-29
- [x] ~~Intel HDA~~ DONE 2026-09-02 -- `kernel/drivers/sound/hda.c`, on QEMU's `ich9-intel-hda` and the laptop's Conexant CX20751

### AHCI/SATA driver

- [x] ~~PCI discovery + ABAR mapping~~
- [x] ~~Port detection~~
- [x] ~~Bring up one port~~
- [x] ~~IDENTIFY DEVICE (polled)~~
- [x] ~~IRQ-driven read~~
- [x] ~~IRQ-driven write + `ata.c` parity~~
- [x] ~~Multi-sector transfers (PRDT scatter-gather)~~
- [x] ~~Backend selection + fallback~~
- [x] ~~Multi-sector transfers past 64 KiB~~ done -- 64 PRDT entries, 256 KiB per command, stepped fallback if the pool is fragmented
- [x] ~~AHCI's command wait sleeps, as `ata.c`'s does~~ DONE 2026-09-23 -- ~6x less CPU held under disk load on the ASUS
- [x] ~~NCQ (queued commands)~~ DONE 2026-09-23 -- a synchronous batch (`blkdev_submit_batch()`), 32 tags on the ASUS
- [x] ~~Batched journal barriers~~ done -- `storage.sync = batched` defers the COMMIT rather than generalising flush_begin/end
- [x] ~~`fsync()`/`fdatasync()`~~ done -- `SYS_FSYNC`, scoped to the volume rather than the file
- [x] ~~TFS3 stops re-reading pointer tables it already holds~~ done -- the write caches outlive a syscall
- [x] ~~`SYS_WRITE_MAX` at 256 KiB~~ done -- it sets the TRANSACTION count, and write amplification fell 1.33x -> 1.086x
- [x] ~~The File Manager reloads both panes on ANY filesystem change~~ DONE 2026-10-06 -- per folder now
- [x] ~~Batch TFS3's allocation bitmap into the deferred transaction~~ done -- 1138 -> 623 write commands per 64 MiB
- [x] ~~Reuse the read/write bounce buffer instead of a `kmalloc` per syscall~~ DONE 2026-11-01 -- 4x at 64 KiB in KVM, none on the ASUS
- [x] ~~A delete joins the batched transaction~~ DONE 2026-11-02 -- frees wait for the commit; ASUS 2.6 ms -> 38 us a file
- [x] `rename()` that replaces its destination on exFAT -- one sector write, as on FAT32 (2026-12-30)

### NVMe / modern storage

- [x] ~~PCIe NVMe controller discovery~~ DONE 2026-09-24 -- `kernel/drivers/nvme.c`, `make run DISK=nvme`
- [x] ~~Admin queue + identify command~~ DONE 2026-09-24
- [x] ~~I/O submission/completion queues~~ DONE 2026-09-24 -- one pair, 31 commands in flight through `submit_batch`
- [x] ~~Backend parity with `ata.c` and the AHCI/SATA driver~~ DONE 2026-09-24 -- flush, TRIM (Dataset Management)
- [x] ~~Doorbell registers and the queue-wrap arithmetic they need~~ DONE 2026-09-24
- [x] ~~MSI/MSI-X interrupts -- NVMe doesn't use legacy pin-based IRQs~~ DONE 2026-08-30 -- `pci_msi.c`, proven on the xHCI
- [x] ~~Namespace enumeration (an NVMe disk can present several)~~ DONE 2026-09-24 -- up to four, each its own disk
- [x] ~~The 4KB-sector question~~ DONE 2026-09-24 -- LBAs stay 512-byte units; a device carries its block size
- [x] ~~A PRP list for transfers past one page, the equivalent of the PRD table `ata.c` already builds~~ DONE 2026-09-24

### USB

- [x] ~~Host controller discovery~~
- [x] ~~Bring up xHCI~~
- [x] ~~Root port + device detection~~
- [x] ~~Control transfers + enumeration~~
- [x] ~~HID boot-protocol interrupt transfers~~
- [x] ~~Keyboard integration~~
- [x] ~~Mouse integration~~
- [x] ~~PS/2 coexistence -- there is no handoff to do; the input core is a multi-source registry and both paths run at once~~
- [x] ~~The xHCI USB Legacy Support handoff (xECP id 1)~~ DONE -- confirmed on the laptop 2026-08-28
- [x] ~~Confirm the xHCI BIOS handoff on the laptop it was written for~~ DONE 2026-08-28 -- a wireless mouse works on the machine
- [x] ~~`pci_bar_mem_size()`, so the xHCI capability walk is bounded by the real BAR~~ DONE 2026-09-02 -- sized at enumeration
- [x] ~~USB audio (isochronous OUT, UAC1)~~ DONE 2026-08-30 -- `kernel/drivers/sound/sound_usb.c`; SIA scheduling is QEMU-tested only
- [x] ~~UAC2 playback: a set rate, 24-bit samples, 125 us intervals~~ DONE 2026-08-31 -- proven on a Sound BlasterX G6
- [x] ~~An AML namespace walk, Method bodies skipped~~ DONE 2026-08-31 -- `docs/design/aml-design.md` stage 1; gone in 4d
- [x] ~~An RTL8153 vendor driver for USB Ethernet~~ DONE 2026-08-31 -- `rtl_usb.c` + `rtl8153.c` now; DHCP, ICMP, 730 KB of HTTP on a UE300
- [x] ~~An RTL8156 driver, the 2.5G USB part~~ DONE 2026-09-09 -- `rtl8156.c`, an ops table over the core; 2.5G link, DHCP, a fetch
- [x] ~~Receive aggregation on the RTL8156 (and RTL8153)~~ DONE 2026-10-15 -- 48 KiB batches, +25-27% measured; `rtl_agg=off` compares
- [x] ~~The ASUS needed two presses to start after a SaunaOS power-off~~ DONE 2026-10-09 -- the ACPI-mode switch
- [x] ~~The UAC2 feedback endpoint~~ DONE 2026-10-14 -- both USB audio drivers, UAC1 and UAC2, followed within 0.1%
- [x] ~~USB Ethernet (CDC-ECM), and the BULK transfer type it needed~~ DONE 2026-08-31 -- `net_usb_ecm.c`; RX shown on QEMU usb-net
- [x] ~~Remote access: a shell and file transfer over the network~~ DONE 2026-08-31 -- `telnetd`, `tftpd`, `tools/dev/remote.py`
- [x] ~~`/bin/update`: a machine updates itself from an HTTP manifest~~ DONE 2026-09-30 -- plus System Update and `update_server.py`
- [x] ~~Optional components and a Software app to add or remove them~~ DONE 2026-11-09 -- `component`, Software, the GPL switch
- [x] ~~Refresh the PCI/USB id databases from the internet~~ DONE 2026-09-07 -- `/bin/hwdata`; `lspci --update` hands off to it
- [x] ~~Per-volume state in filesystem backends~~ done -- `struct t3_state`/`fat32_state`/`ramfs_state`, switched at `FS_OP`
- [x] ~~A self-hosted installer: partition, format, copy the running system, write the bootloader~~ done -- `/bin/install`
- [x] ~~A graphical installer, offered by a live session~~ DONE 2026-10-12 -- Install SaunaOS over `base/uinstall.h`
- [x] ~~Device Manager and `devctl` list every device~~ DONE 2026-10-23 -- `udevice_list()` allocates the list
- [x] ~~As many USB devices as the controller has slots~~ DONE 2026-10-23 -- devices and claims keyed by slot id
- [x] ~~Every xHCI controller, each its own bus~~ DONE 2026-10-24 -- devices named by controller and slot (`usb_dev_t`)
- [x] ~~Hub support (devices behind a hub, not just root ports)~~ DONE 2026-08-28 -- USB2 only; the TT path is hardware-only
- [x] ~~Hot-plug: a device plugged in after boot enumerates, an unplugged one is torn down~~ DONE 2026-08-28
- [x] ~~Composite devices: every boot interface binds, not just the first~~ DONE 2026-08-28
- [x] ~~Bare-metal hardening: port power, enumeration retry, halt recovery, poll beside the IRQ~~ DONE 2026-08-28 -- all hardware-only paths
- [x] ~~Full HID report-descriptor parsing, for a device that is not boot-protocol~~ DONE 2026-09-20 -- boot protocol stays the fallback

### Networking

- [x] ~~NIC driver~~ DONE 2026-08-29 -- e1000 AND virtio-net together, behind a `net_device` registry
- [x] ~~Ring-3-readable millisecond-ish clock~~ done -- `SYS_MONOTONIC_NS`, nanoseconds since boot, monotonic; `/bin/uptime` reads it
- [x] ~~Sleep/delay primitive (timeouts, retransmission)~~ DONE 2026-08-18 -- `SYS_SLEEP`; `beep` still busy-waits and is a papercut
- [x] ~~Ethernet/ARP/IP stack~~ DONE 2026-08-29 -- `kernel/net/`; UDP is the next layer and is not built
- [x] ~~**UDP**, which DHCP and DNS both needed first~~ DONE 2026-08-29 -- ports, the pseudo-header checksum, ICMP port unreachable
- [x] ~~ICMP echo + a `ping` command -- the smallest end-to-end proof the stack works~~ DONE 2026-08-29
- [x] ~~DHCP client~~ DONE 2026-08-29 -- `/bin/dhcp`, a ring-3 program applying its lease through `SYS_NET_CONFIG`
- [x] ~~DNS resolver~~ DONE 2026-08-29 -- `userland/libs/net/uresolv.c`, `/bin/host`, and `ping` by name
- [x] ~~**A blocking receive**~~ DONE 2026-08-29 -- one wait channel, woken from the driver's ISR; the deadline lives on the socket
- [x] ~~**TCP**~~ DONE 2026-08-29 -- client side: active open, in-order stream, retransmission, orderly close
- [x] ~~Out-of-order reassembly -- hold a segment past `rcv_nxt`~~ DONE 2026-09-10 -- held in `rcv` at its own offset
- [x] ~~A USB class-driver table~~ DONE 2026-10-15 -- `USB_DRIVER()`, bound per interface; `lsusb -v` names each interface's driver
- [x] ~~**A passive open: listen and accept**, so something can connect TO SaunaOS~~ DONE 2026-08-29 -- `/bin/httpd` serves the filesystem
- [x] ~~**A connection per child process**~~ DONE 2026-08-29 -- `/bin/inetd`; the spawn NAMES fd 0/1, so `inetd -p 7 /bin/cat` echoes
- [x] ~~An RTL8111/8168 driver, for the Ethernet built into most laptops~~ DONE 2026-09-05 -- `r8169.c`; DHCP and 5.5 MB of TFTP
- [x] ~~An AQC113 (Aquantia 10G) driver, so the desktop's r8169 can be the `kdebug=net` card~~ DONE 2026-10-08 -- `aq.c`, A1 and A2
- [x] ~~Per-card Ethernet adapter settings (EEE, speed, flow control, moderation) in Device Manager and Settings~~ DONE 2026-10-08
- [x] ~~Remove a network device when it is unplugged~~ DONE 2026-09-05 -- `net_unregister()`; net was the last class registry without one
- [x] ~~`/bin/netd`: naming rules from `/etc/net.conf`, and a lease per card~~ DONE 2026-09-05 -- replaced the `dhcp` service
- [x] ~~Run `dhcp` at boot~~ DONE 2026-08-29 -- init's `dhcp` one-shot; the kernel invents no address at all now
- [x] ~~A link-local address when no server answers~~ DONE 2026-08-29 -- RFC 3927 / APIPA, probed over `SYS_NET_ARP_PROBE`
- [x] ~~Renew the lease before it expires~~ DONE 2026-09-01 -- resident, re-requests at T1; `dhcp -1` is the old one-shot
- [x] ~~Wait for carrier before the boot-time DISCOVER~~ DONE 2026-09-01 -- the boot attempt used to race a USB PHY's 4-6s link
- [x] ~~A log of what this machine connects to~~ DONE 2026-09-05 -- a kernel ring, `QUERY_CONNLOG`, `/bin/netlog`
- [x] ~~`/bin/netctl`: one tool for the network, subsuming `ifconfig`~~ DONE 2026-10-03 -- renew/down/up through netd
- [x] ~~An HTTP client (`wget`-shaped), the first thing that makes the stack useful rather than demonstrable~~ DONE 2026-08-29
- [x] ~~HTTPS: a TLS client~~ DONE 2026-09-07 -- mbedTLS 3.6 vendored; `/lib/libssl.so` and `/lib/libhttp.so`; TLS 1.3, chain verification
- [x] ~~Remote desktop, stage 1: a VNC server~~ DONE 2026-10-08 -- `/bin/remoted`, `SYS_INPUT_INJECT`; `docs/design/remote-desktop-design.md`
- [x] ~~Remote desktop, stage 2: the Settings page, the corner notice that asks, the tray indicator and a trusted list~~ DONE 2026-10-08
- [x] ~~Remote desktop, stage 3: TLS on the server side, and VeNCrypt for VNC~~ DONE 2026-10-08 -- `utls_accept()`
- [x] ~~Remote desktop: the clipboard both ways between a VNC viewer and the machine (cut text)~~ DONE 2026-10-08
- [x] ~~Remote desktop: VNC's UTF-8 Extended Clipboard~~ DONE 2026-10-30 -- viewers without it keep Latin-1
- [x] ~~Remote desktop: a resolution change keeps the VNC viewer (DesktopSize) instead of ending it~~ DONE 2026-10-08
- [x] ~~Remote desktop: the machine's own mouse shown to a VNC viewer that draws the pointer (PointerPos)~~ DONE 2026-10-09
- [x] ~~Remote desktop: Tight encoding with JPEG, for a VNC viewer on a slow link~~ DONE 2026-10-09
- [x] ~~`wget` following redirects, which most https URLs now answer with~~ DONE 2026-10-12 -- 20 by default, `--max-redirect`
- [x] ~~A second NIC driver, to prove the interface isn't shaped around the first~~ DONE 2026-08-29 -- both landed together
- [x] The loopback: 127.0.0.0/8, `localhost` and this machine's own addresses -- Linux's `lo`, listed nowhere
- [x] A restarted `netd` renews the lease its card holds -- DONE 2027-01-02
- [x] ARP entries that age out -- DONE 2027-01-02
- [x] ~~An ICMP error reaching the socket that caused it~~ DONE 2027-01-02 -- connected UDP, `ping` and TCP; and nobody answering ARP is `EHOSTUNREACH` in 3 s
- [x] ~~An `arp` command~~ DONE 2027-01-02 -- the list for anybody, `-d` for root

### Sound

- [x] ~~PC speaker beep (simplest possible output)~~ done
- [x] ~~AC97 or HDA PCI audio device driver~~ DONE 2026-08-29 -- `kernel/drivers/sound/ac97.c`
- [x] ~~A basic mixer/volume syscall surface~~ DONE as the `volume` SETTING (no syscall needed; System Settings row for free)
- [x] ~~A sound-producing test app~~ DONE -- `/tests/tone`, judged by `tools/tests/sweep/audio_test.py`'s host-side recording
- [x] ~~A PCM playback path (buffer submission + completion IRQ)~~ DONE -- the shared ring (`abi/sound_abi.h`)
- [x] ~~A WAV player app~~ DONE 2026-08-29 -- `/bin/wm/apps/player` and `/bin/aplay`, over `userland/libs/media/usnd.h`
- [x] ~~A second sound device, to prove the class is not shaped around the first~~ DONE 2026-08-30 -- USB audio
- [x] ~~Choosing between sound devices, and surviving one being unplugged~~ DONE 2026-08-30 -- `audio_device`, and `device_gone`
- [x] ~~A system-wide sound daemon, so two programs can be audible at once~~ DONE 2026-09-06 -- `/bin/soundd`, `usnd_sink.h`'s second row
- [x] ~~A second codec (MP3 or Vorbis) -- a file and a row in `usnd.c`'s table~~ DONE 2026-08-31 -- MPEG-1 Layer III, written here
- [x] ~~Doom sound and music~~ DONE 2026-08-29 -- effects on `usnd` voices, music on Chocolate Doom's own OPL emulation
- [x] ~~Volume mixer UI, persisted to `/etc`~~ DONE 2026-08-30 -- the tray flyout: slider, mute, device list, wheel
- [x] ~~A per-application volume: a slider per stream in the tray flyout, keyed by application name~~ DONE 2026-09-21
- [x] ~~Release the card when no client plays, PipeWire's suspend-on-idle~~ DONE 2026-09-21
- [x] ~~One volume taper for every card~~ DONE 2026-09-23 -- `ac97.c` joined the 40 dB convention on its master attenuator (2340e1ef)
- [x] ~~Layer II~~ DONE 2026-10-09 -- `usnd_mp2.c`, for `.mp2` and the sound in an MPEG-1 video
- [x] ~~MIDI playback~~ DONE 2026-09-28 -- a SoundFont synth as `usnd`'s third codec row, a generated GM bank, a real one via `EXTRAS=1`
- [x] ~~The Audio Player redesigned~~ DONE 2026-10-01 -- a stage with the cover, tags, a playlist panel, shuffle/repeat, a spectrum

### Video

- [x] ~~Decoding video: a container table and a codec table~~ DONE 2026-10-09 -- `media/uvid.h`: Motion JPEG in AVI, MPEG-1 in .mpg
- [x] ~~A Video Player app~~ DONE 2026-10-09 -- `/bin/wm/apps/video`: playlist, full screen, seek preview, Save frame; `/bin/vplay`
- [x] ~~Indeo Video 3 in AVI~~ DONE 2026-11-05 -- `uvid_indeo3.c`, bit-exact with FFmpeg on DK's CD; 4:1:0 frames (`UVID_YUV410`)
- [x] ~~44.1 kHz through the ring-3 USB driver~~ DONE 2026-10-14 -- `SYS_USB_ISOCH_POST` takes a length per packet

### ACPI + real power/timer

- [x] ~~ACPI table parsing (RSDP/MADT/FADT)~~ DONE 2026-08-30 -- `kernel/acpi/`, read by `/bin/acpi`
- [x] ~~Real ACPI-based poweroff~~ DONE 2026-08-30 -- the sleep type comes from the DSDT's `_S5_`, the port from the FADT
- [x] ~~ACPI reboot~~ DONE 2026-08-30 -- the FADT's reset register, with the 8042 pulse still the fallback
- [x] ~~The power button: an SCI handler, so a press shuts down through init~~ DONE 2026-11-10 -- SIGPWR to init
- [x] ~~APIC + a `clock_event_device` split~~ DONE 2026-09-12 -- `clockevent.c`, the LAPIC timer outranks the PIT
- [x] ~~One-shot timer deadlines, a tickless idle, and `option hz`~~ DONE 2026-09-24 -- `nohz=off`, `highres=off`
- [x] ~~Calibrate the TSC and LAPIC timer against the PM timer directly~~ DONE 2026-11-01 -- 0.26 -> 0.06 s, TSC in Hz
- [x] ~~Battery + AC adapter status~~ DONE 2026-11-28 -- `QUERY_POWER`, a tray item and Battery page, shutdown at 3% (`acpi=uacpi`)
- [x] ~~Thermal zone reporting~~ DONE 2026-11-28 -- zones + coretemp, passive cooling, critical shutdown, Task Manager
- [x] ~~The `_PRW` wake set and the runtime GPEs~~ DONE 2026-11-28 -- `acpi --wake`, S5 buttons/lid armed, `_Lxx` run
- [x] ~~An AML interpreter, so SaunaOS can run the firmware's own methods (`_PTS`, battery, thermal, lid) -- uACPI~~ DONE 2026-11-28
- [x] ~~`acpi=uacpi` the default, after a few clean days on the ASUS~~ DONE 2026-11-29 -- `acpi=noaml` turns it off
- [x] ~~Stage 4d: retire the paths uACPI replaces -- `_PRT` routing first, then the `_S5_` byte scan~~ DONE 2026-11-29

### UEFI boot

- [x] ~~A UEFI loader alongside the BIOS one~~ DONE 2026-10-29: GRUB's EFI build, `EFI/BOOT/BOOTX64.EFI`
- [x] ~~Boot the same kernel binary both ways, proven in QEMU with OVMF~~ DONE 2026-10-29: `uefi_boot_test.py`
- [x] ~~A build that produces both a BIOS ISO and a UEFI-bootable image~~ DONE 2026-10-29: every medium boots both

### SMP

- [x] ~~Discover other cores via MADT~~ DONE 2026-08-30 -- `kernel/acpi/`, `/bin/acpi`
- [x] ~~The tick on the LAPIC timer, not the PIT~~ DONE 2026-09-06 -- `kernel/include/kernel/clockevent.h`, rating `pit` against `lapic-timer`
- [x] ~~Bring up application processors (INIT-SIPI-SIPI)~~ DONE 2026-11-19 -- stage 3, started and parked; `nosmp`, `maxcpus=`
- [x] ~~Per-core GDT/IDT/stack~~ DONE 2026-11-19 -- `struct cpu` through GS.base, `swapgs` on every entry
- [x] ~~A later memory-type change reaches every core, not only the BSP~~ DONE 2026-11-19 -- stage 4, replayed through the call IPI
- [x] ~~Scheduler aware of multiple cores~~ DONE 2026-11-19 -- stage 5, behind `smp=run`; one run queue, an idle loop and tick per AP
- [x] ~~Processes on every core by default~~ DONE 2026-11-20 -- `smp=run` the default after a KVM and ASUS soak; `smp=park` opts out
- [x] ~~Fix the SMP review's five correctness findings~~ DONE 2026-11-20 -- a waiting sender answers IPIs, a late call is taken back
- [x] ~~SMP review minor findings~~ DONE 2026-11-20 -- the fault line rate-limited with its own reason, acpi's wording, `this_cpu_read()`
- [x] ~~A kernel fault on an AP is reported like one on the boot core~~ DONE 2026-11-20 -- a panic, the other cores stopped by NMI first
- [x] ~~A `cpus` debug command~~ DONE 2026-11-20 -- `/bin/cpus` and the debug console's `cpus`, over QUERY_CPUSTATE
- [x] ~~A preemption-safety check on per-core reads (CONFIG_DEBUG_PREEMPT)~~ DONE 2026-11-20 -- `make DEBUG_PREEMPT=1`
- [x] ~~Per-core load in Task Manager and `lscpu`~~ DONE 2026-11-20 -- QUERY_CORELOAD; a line per CPU on the CPU page
- [x] ~~The kdebug stub stops every core, not only core 0~~ DONE 2026-11-22 -- an NMI roundup; GDB reads each core's frame
- [x] ~~A ready list instead of a whole-table scan per pick~~ DONE 2026-11-23 -- measured no change; the scan was never the cost
- [x] ~~Wait channels on locks of their own~~ DONE 2026-11-23 -- hashed chains; scheduler-lock takes 7.35 M -> ~1.8 M
- [x] ~~Per-core run queues instead of one global table~~ DONE 2026-11-23 -- a queue per core, idle steal, a balancer
- [x] ~~Inter-processor interrupts (IPIs)~~ DONE 2026-11-19 -- stage 4, `smp_call()` on vector 0xFB
- [x] ~~TLB shootdown on address-space changes~~ DONE 2026-11-19 -- stage 6, ahead of stage 5; vector 0xFD, a whole-space CR3 reload
- [x] ~~A real spinlock primitive~~ DONE 2026-11-19 -- stage 4, a ticket lock with a lockup report
- [x] ~~One kernel lock on every entry~~ DONE 2026-11-19 -- stage 4, the BKL; its depth travels with the context
- [x] ~~Measure the kernel lock before splitting it~~ DONE 2026-11-21 -- `lockstat`; held 86% under syscall loops, 19% under `diskbench`
- [x] ~~A per-core preemption guard, and the heap and frame allocator on their own locks~~ DONE 2026-11-21 -- stage 7's prerequisites
- [x] ~~Lock-order checking (Linux's lockdep)~~ DONE 2026-11-21 -- `option lockdep`, `lockstat order`, docs/design/lockdep-design.md
- [x] ~~Syscalls that need no kernel lock skip it~~ DONE 2026-11-21 -- `SYSCALL_ROW_MPSAFE`: `getpid`, `gettid`, the clocks
- [x] ~~A clock ring 3 reads without a syscall~~ DONE 2026-11-21 -- the clock page, vDSO-shaped
- [x] ~~The scheduler's tick and rotation without the kernel lock~~ DONE 2026-11-21 -- a run-queue lock; AP events lock-free
- [x] ~~Descriptor tables on their own locks; `lseek` without the kernel lock~~ DONE 2026-11-22 -- an MPSAFE row may decline
- [x] ~~A lock-free park, and a pipe's `read`/`write` without the kernel lock~~ DONE 2026-11-22 -- the park takes it first when needed
- [x] ~~`read`/`write` of ramfs without the kernel lock~~ DONE 2026-11-22 -- every sleeping lock trylocked, a busy one declines
- [x] ~~Per-core allocation caches, so a lock-free call's bounce buffer does not queue on the heap lock~~ DONE 2026-11-22 -- one per core
- [x] ~~A disk file's cached `read` without the kernel lock~~ DONE 2026-11-30 -- the mount's lock shared, `read_range_nowait()`


## Tooling and docs

### Introspecting a running machine

- [x] ~~`kbd` -- print each keypress as scancode, keycode, character and modifiers~~ DONE 2026-08-24
- [x] ~~`tty` -- the console's owner, its foreground group, and whether a compositor holds the keyboard~~ DONE 2026-08-22
- [x] ~~`ps` says what a blocked process WAITS ON (`block(key)`, `block(pipe)`)~~ DONE 2026-08-22
- [x] ~~`font glyph <char>` -- a glyph's coverage map, its line box, and whether it has ink inside~~ DONE 2026-08-24

### Kernel test harness

- [x] ~~A registration mechanism for in-kernel tests~~ done
- [x] ~~A `make test` target that boots, runs every registered test, and exits non-zero on failure~~ done
- [x] ~~Wire it into CI alongside `boot_smoke_test.py`~~ done
- [x] ~~Fault injection as a first-class facility~~ done
- [x] ~~Move the existing boot self-tests behind it, so a normal boot stops paying for them~~ done
- [x] ~~`gui icons [--json]` reports a CACHE COUNT, not desktop icon GEOMETRY~~ DONE 2026-09-10 -- per-icon rects and label lines
- [x] ~~`klineedit_test.c`'s 12 oversized-frame warnings bury the frame budget's signal in that file~~ GONE 2026-09-12 -- 0 today
- [x] ~~`gfxdemo_test`'s two scene-restore checks fail under heavy parallel load~~ DONE 2026-08-19 -- it polls for the log line now
- [x] ~~The ATA fault-injection KTESTs leak a failed write into the NEXT test~~ DONE 2026-11-21 -- no leak; a flush gets 15 s
- [x] ~~The debug console as its own tty on COM2, so no tool's reply shares a wire with the kernel log~~ DONE 2026-09-27
- [x] ~~Restore trust in the GUI suite: harness faults first, then the deterministic reds, intermittents kept with a rate~~ DONE 2026-10-14
- [x] Per-test timing, so a test that quietly becomes slow is visible
- [x] The `[thread]` KTESTs spawn `/tests/thread_test` three times for three questions about one run
- [x] tfs3's crash-state and cut-at-every-write tests rebuild a whole 4 MiB image for every state
- [x] exFAT walks a looping cluster chain a whole volume's worth of steps before giving up

### Convention drift: rules that live only in prose

- [x] ~~A checker for `vmm_copy_*_user()` results~~ DONE 2026-09-03 -- `check_copy_user.py`, and the twelve sites fixed
- [x] ~~Move the kernel-context `fs_read()` callers to `fs_read_into()`~~ DONE 2026-09-03 -- and `fs_read()` deleted
- [x] ~~Retire `fs_ops.read` and each backend's staging buffer~~ DONE 2026-09-03
- [x] ~~Move the kernel's `etc_config_get()` callers to load-once~~ DONE 2026-09-03 -- the three multi-key readers; the rest ask one key
- [x] ~~Image Viewer and Player hand-route a menu bar beside routed widgets~~ DONE 2026-09-03 -- `check_key_routing.py` refuses the pair
- [x] ~~`uapp_log_layout()` only walks `.widgets`, so 7 apps hand-roll ~60 layout lines~~ DONE 2026-09-03 -- widgets describe themselves
- [x] ~~Files, Task Manager, Settings and UI Demo onto the layout log's vocabulary~~ DONE 2026-09-03 -- and eight widgets gained `bounds`
- [x] ~~Two unclipped string draws in fixed boxes, and the tray's `strlen * char_w` hit box~~ DONE 2026-09-03
- [x] ~~`k_strcpy` vs `k_strlcpy` with no rule written anywhere~~ DONE 2026-09-03 -- `k_strcpy` deleted (it was 30 vs 206)
- [x] ~~`write_dec`/`write_hex` chains beside `*_printf`~~ DONE 2026-09-03 -- frozen per file by `check_chains.py`
- [x] ~~26 copy-to/from-user calls discard their result under a "validated above" comment~~ DONE 2026-09-03 -- the checker refuses it
- [x] ~~`docs/decisions/` still says `Milestone N` in prose~~ DONE 2026-09-03 -- frozen per file by `check_docs.py`
- [x] ~~~24 GUI tools byte-compare raw screendumps; 8 use `stable_pixels()`~~ DONE 2026-09-03 -- `screenshot()` settles by default
- [x] ~~51 tools take only `--qmp-port` (default 4445) and never launch, so `port_guard` cannot see them~~ DONE 2026-09-03 -- `--instance N`
- [x] ~~Three tools hand-roll `send_text("gui")` plus a sleep instead of `enter_gui()`~~ DONE 2026-09-03
- [x] ~~`fat32_test.py` and `kvm_soak.py` test readiness with `"ready" in out`~~ DONE 2026-09-03 -- `vm.started_ok()`
- [x] ~~Seven tools build their own QEMU argv and bypass both `iso_guard` and `port_guard`~~ DONE 2026-09-03 -- `guarded_boot_args()`
- [x] ~~`qemu_matrix.py` copies `disk.img` with `shutil.copyfile` and `fs_switch_test.py` without `--sparse`~~ DONE 2026-09-03

### Benchmark suite

- [x] ~~Syscall round-trip cost, the number that matters most once real programs run~~ DONE 2026-10-16 -- `/tests/syscall_bench`
- [x] ~~Context-switch cost between two scheduled processes~~ DONE 2026-11-01 -- `tools/bench/sys_bench.py`, a pipe ping-pong

### Fuzzing & property-based testing

- [x] ~~Filesystem torture against a model, and power cuts~~ DONE 2026-11-03 -- `fstorture_test.py`; found a FAT32 hole bug
- [x] ~~UBSAN in both rings: `-fsanitize=undefined` with our own handlers~~ DONE 2026-09-28 -- `make UBSAN=1`, `sanitize_run.py`
- [x] ~~KASAN: shadow memory over the kernel's heap, frames, stacks and globals~~ DONE 2026-09-28 -- `make KASAN=1`
- [x] `fstorture` on exFAT -- 2000 operations in `exfat_hostcheck.py`; a share is read-only (2026-12-30)

### Observability

- [x] ~~Panic backtraces with function names, using the DWARF symbols the build already emits~~ DONE 2026-09-12
- [x] ~~Kernel state queryable without a filesystem -- one syscall, an information class, a provider registry~~ stage 0 DONE 2026-08-19
- [x] ~~Move the introspection commands onto it~~ DONE 2026-08-24 -- `dmesg` was the last one
- [x] ~~Log levels, and filtering by them~~ DONE 2026-09-15 -- in-band `KLOG_ERR` markers, `dmesg -l err`, `loglevel=`
- [x] ~~Per-process CPU time accounting, which the scheduler doesn't track today~~ DONE 2026-09-12 -- `cpu_ns`, `ps`'s CPU column
- [x] ~~A kernel event trace of every core~~ DONE 2026-11-21 -- `trace`, `kernel.trace`, `trace_view.py`, a panic tail
- [x] ~~`strace` as a `/bin` program, not a kernel builtin~~ DONE 2026-08-23 -- `SPAWN_TRACE`, and the trace reaches the tracer's terminal
- [x] ~~`strace` extended to follow a process's children once `fork()` exists~~ DONE 2026-10-09 -- `strace -f`
- [x] ~~`strace` decoding in ring 3, over a record stream~~ DONE 2026-10-09 -- `docs/design/trace-design.md` stages 1-2; `-c`, `-e`, `-o`

### Crash reporting & postmortem debugging

- [x] ~~A real kernel backtrace on panic -- walk the frame pointers, not just print RIP~~ DONE 2026-09-12 -- a stack SCAN instead
- [x] ~~Resolve those addresses to function names: the build already emits DWARF (`-g`)~~ DONE 2026-09-12 -- `tools/lib/panic_resolve.py`
- [x] ~~A panic screen worth reading: registers, backtrace, the faulting address, what the kernel was doing~~ DONE 2026-09-12
- [x] ~~A panic RAM store, and a warm reset after a countdown~~ DONE 2026-09-25 -- logd files it in the dead boot's log
- [x] ~~The panic store on real hardware: the ASUS keeps nothing even after a WARM reset~~ it does, 2 panics in 2 at 32 MiB (2026-11-21)
- [x] ~~`crashlog --panics` -- a panic is in the dead boot's log (`log -p N`); crashlog lists ring-3 reports only~~ DONE 2026-11-21
- [x] ~~Core dumps for a faulting ring-3 process~~ DONE 2026-09-02 -- a text report plus the raw stack in `/var/crash`
- [x] ~~Say a crash on the desktop: a notice, a dialog, a Crash Reports list~~ DONE 2026-10-02 -- `QUERY_CRASH`
- [x] ~~Read a report on the machine: a viewer, and a backtrace named from the binaries' symbols~~ DONE 2026-10-02 -- `base/ucrash.h`
- [x] ~~A compositor crash holds its last frame instead of flashing the console~~ DONE 2026-10-02 -- `win_surface_hold_frame()`
- [x] ~~A host-side script to inspect a core dump against the ELF's DWARF~~ DONE 2026-09-02 -- `panic_resolve.py --crash`
- [x] ~~Distinguish "the kernel faulted" from "a process faulted and the kernel tore it down correctly"~~ DONE 2026-09-12
- [x] ~~Stack-overflow detection via a guard page, reported as such rather than as a mystery fault~~ done
- [x] ~~A kernel debugger GDB can attach to on bare metal~~ DONE 2026-09-27 -- `kdebug=ttySN`, stage 2 of `docs/design/kdebug-design.md`
- [x] ~~The kernel debugger over the network, on a NIC it owns, with keyed UDP~~ DONE 2026-09-27 -- `kdebug=net`, stage 3a
- [x] ~~The network debugger on real hardware: an r8169 backend (the Lenovo)~~ DONE 2026-09-27 -- stage 3b
- [x] ~~A lockup detector: a CPU that stops scheduling, and a task stuck in an uninterruptible wait~~ DONE 2026-11-15 -- `lockup=`
- [x] ~~A hardware watchdog that RESETS a hung machine~~ DONE 2026-11-15 -- Intel's TCO (`itco.c`), fed by init through `/dev/watchdog`
- [x] ~~The kernel debugger's processes as GDB threads, and `ps`/`dmesg`~~ DONE 2026-09-27 -- threads, and `tools/gdb/saunaos.py`
- [x] ~~Symbols for kernel modules and user programs in the debugger, and memory per thread~~ DONE 2026-09-27 -- `toy-symbols`
- [x] ~~Send a file to the machine through the debugger~~ DONE 2026-09-28 -- `remote put`, written by `/bin/kdfiled`
- [x] Process Monitor stage 1: the monitor ring -- every process's calls with path, result and duration (`procmon-design.md`)
- [x] Process Monitor stage 2: `uui_filterbar`, removable "Field is value" pills
- [x] Process Monitor stage 3: the app -- class chips, the filter bar, the event table, a Properties pane

### Programming on the machine

- [x] ~~Pick the compiler~~ DONE 2026-11-04 -- GCC with binutils, for C++; TCC is the path not taken
- [x] ~~Stage the SDK to `/usr/include` and `/usr/lib`~~ DONE 2026-11-08 -- `make sdk`, mirrored exactly
- [x] ~~An `x86_64-saunaos` GCC + binutils cross toolchain on the host~~ DONE 2026-11-08 -- `make toolchain EXTRAS=1`, C, static
- [x] ~~Static constructors and unwinding in ring 3, and `dl_iterate_phdr()`~~ DONE 2026-11-08 -- glibc's order
- [x] ~~libstdc++ for SaunaOS, and the POSIX it finds missing in tolibc~~ DONE 2026-11-08 -- `x86_64-saunaos-g++`, static
- [x] ~~C99's `<math.h>` whole, so `<cmath>` has `std::round` and `import std` builds~~ DONE 2026-11-08 -- `<fenv.h>` too, in ULPs
- [x] ~~`%Lf`/`%Le`/`%Lg` in tolibc's printf~~ DONE 2026-11-10 -- with `%a`, `%n`, exact digits, rounded strtod
- [x] ~~The toolkit's headers (`base/`, `net/`, `media/`, `ui/`) usable from C++~~ DONE 2026-11-18 -- `cxx_headers_hostcheck.py`
- [x] ~~A C++ layer over the toolkit, gtkmm's shape~~ DONE 2026-11-18 -- `uixx/` stage 1, `docs/design/uixx-design.md`
- [x] ~~The C++ layer's value widgets, each with an `on_change` slot~~ DONE 2026-11-18 -- `uixx/values.hpp`, user input only
- [x] ~~The C++ layer's menus and dialogs~~ DONE 2026-11-18 -- `ui::MenuBar` with bound shortcuts, `ui::message_box`
- [x] ~~The C++ layer's `ui::Tabs` with pages and `ui::Timer`~~ DONE 2026-11-18 -- and `ui::Progress`'s busy mode
- [x] ~~The cross compiler links dynamically by default; `-static` opts out~~ DONE 2026-11-17 -- tables via `dl_iterate_phdr()`
- [x] ~~A shared library built by the cross toolchain, with C++ in it~~ DONE 2026-11-19 -- `/lib/libstdc++.so.6`, by default
- [x] ~~GCC and binutils running ON SaunaOS, emitting `ET_EXEC` at `0x8000000000`~~ DONE 2026-11-08 -- `make native-toolchain`, opt-in
- [x] ~~`cc` and `c++` on the machine, with `docs/commands/` pages~~ DONE 2026-11-08 -- `native_cc_test.py` compares with the host
- [x] ~~`cc` and `c++` as hard links of `gcc` and `g++` on the image~~ DONE 2026-11-09 -- `tfs3_writer.py` seeds a link as one
- [x] ~~GNU make on the machine~~ DONE 2026-11-09 -- `make native-toolchain`, `native_make_test.py` compares with the host's make
- [x] ~~A C and C++ corpus compiled on the machine, compared with the host gcc~~ DONE 2026-11-11 -- objects byte-identical; 21 cases named
- [x] ~~mmap regions merged where they touch, as Linux's VMAs are~~ DONE 2026-11-11 -- anonymous ones of one prot
- [x] ~~The stack grows for any access inside its 8 MiB, as Linux since 4.20~~ DONE 2026-11-11 -- over a 1 MiB guard
- [x] ~~cc1 and cc1plus crash (SIGSEGV) on three corpus sources~~ DONE 2026-11-11 -- tolibc's `fputc()` overran a full buffer
- [x] ~~`std::filesystem`'s operations: hard links, and the tests that abort~~ DONE 2026-11-11 -- bar `create_directories` (`..` by name)
- [x] ~~`/dev/urandom`, and `long double` in `from_chars`/`std::stold`~~ DONE 2026-11-11 -- exact `strtold`, `uselocale()`
- [x] GCC on the machine rebuilt with the 2026-11-19 specs (heap trampolines, the `%fs:0x28` guard) -- `make native-toolchain`

### The source tree by role, with manifests and named libraries

- [x] ~~Stage 1: a directory per port, `userland/third_party/<port>/{upstream,patches,glue}`~~ DONE 2026-11-04 -- `tree_move.py`
- [x] ~~Stage 2: `apps/` to `kernel/shell/`, PCI to `drivers/pci/`, `linker.ld` and the GRUB configs out of the root~~ DONE 2026-11-04
- [x] ~~Stage 3: one directory per app under `userland/apps/`, with `component.mk` manifests and `check_components.py`~~ DONE 2026-11-04
- [x] ~~Stage 4: `services/`, `utils/`, `drivers/`, `common/` out of `bin/` and the loose directories; `wm/` into toywm~~ DONE 2026-11-04
- [x] ~~Stage 5: `libuapp` split into libbase, libnet, libmedia, libui, in that dependency order~~ DONE 2026-11-04 -- enforced at link

### In-OS documentation

- [x] ~~A `man <topic>` command reading from `/usr/share/man`~~ DONE 2026-09-07 -- it is `doc`, over `/usr/share/doc/cmd/`
- [x] ~~A simple page format -- an in-OS renderer needs one~~ DONE 2026-09-07 -- Markdown IS the format, rendered by `libs/base/umd.c`
- [x] ~~Pages for every shell builtin~~ DONE 2026-08-20 -- one hand-written page per command in `docs/commands/`
- [x] ~~Pages for each `/bin` binary~~ DONE 2026-08-20 -- the same folder covers programs and builtins alike
- [x] ~~`apropos`/`man -k` keyword search across page titles~~ DONE 2026-09-07 -- `doc -k`, plus `doc -K` over full text
- [x] ~~Paging through the existing `console_page()` helper~~ DONE 2026-09-07 -- `userland/libs/base/upager.c`, shared with `/bin/less`
- [x] ~~Seed the pages at build time via `tools/build/seed_disk.py`~~ DONE 2026-09-07 -- `docs/commands/` staged into `/usr/share/doc/cmd/`
- [x] ~~A check that every builtin actually has a page, run in CI~~ DONE 2026-08-20 -- `tools/checks/check_docs.py`


## Not built yet, and deliberately so

- [x] ~~**A ring-3 file manager**, the second caller the rubber-band module was shaped for~~ DONE 2026-08-28 (the icons view's sweep)


## Known limitations and papercuts (unscheduled)

- [x] ~~A process has one channel per service (`base/uchan.h`)~~ DONE 2026-11-27 -- a ring per connection
- [x] ~~About shows a processor COUNT, not a model~~ DONE (540dd6e5) -- `SYS_CPU_INFO` hands ring 3 the brand string and topology
- [x] ~~Run the full gate over the About rewrite and the logo~~ DONE 2026-09-02 -- preflight and `gui_regress.py` green
- [x] ~~A key event carries the translated code only, not the physical keycode~~ DONE 2026-09-29 -- `on_phys_key`
- [x] ~~Four overlays still opt out of damage tracking~~ DONE 2026-10-04 -- each damages its own rects bar the Leave page
- [x] ~~`SYS_LISTDIR` truncates at 256 entries and TFS3 has no such cap~~ done -- `SYS_LISTDIR_AT` pages
- [x] ~~File Manager virtual folders (Trash, Recent, search, ZIP, folder sizes) still hold 256 entries each (`PANE_FILES`)~~ DONE 2026-11-04
- [x] ~~Nothing checks that a driver declares itself to the `lsdrv` registry~~ DONE 2026-09-01 -- `tools/checks/check_drivers.py`
- [x] ~~`/bin/wget` builds with an unwaived 3056-byte frame against the 2048 budget~~ DONE 2026-09-01 -- its 2 KiB read buffer is static
- [x] ~~The ESP puts the kernel at `/boot/boot/kernel.bin`~~ DONE 2026-10-11 -- flat volume; old machines were moved up
- [x] ~~The shell's command dispatch is a long `if/else` chain, and the fix is not the obvious one~~ DONE 2026-10-07 -- `SHELL_BUILTINS`
- [x] ~~Setting names as a tree, kernel facts in it too~~ DONE 2026-10-18 -- dotted paths, `config get <branch>`, old names aliased
- [x] ~~The ring-3 WM busy-waits instead of sleeping~~ DONE 2026-08-29 -- `SYS_WAIT_READY`, a wait with a deadline that consumes nothing
- [x] ~~There is no `uui_grid` widget until a second grid-shaped app wants one~~ DONE 2026-10-09 -- the Character Map
- [x] ~~The kernel ships ~62 KB of `.eh_frame` unwind tables nothing can ever read~~ DONE 2026-09-12
- [x] ~~Get blocking disk I/O out of the WM's event loop~~ DONE 2026-11-29 -- "Bound how long a frame can block on I/O"
- [x] ~~The WM's context menu has no keyboard~~ DONE 2026-10-01 -- `context_menu_key()` on the overlay registry's key op
- [x] ~~System Settings' focus ring is the PAGE's controls -- Tab reaches neither the sidebar nor the buttons~~ DONE 2026-09-28
- [x] ~~Full repaints where a small rect would do~~ DONE 2026-10-28 -- `gui frames`; four sites cut, 16 -> 1 in ~500
- [x] ~~Kernel-side `fsformat tfs3` writes ~73 MB of zeroed inode tables~~ DONE 2026-10-20 -- tfs3 v3 formats lazily
- [x] ~~`block.h` still has ONE ACTIVE DEVICE~~ DONE 2026-10-07 -- `blk_root()` names it; the active-device I/O calls are gone
- [x] Idle polling `pmon_watch.py` found: fontd reads settings ~28 times a second (a fifth fail), toywm opens privd's object ~10 a second
- [x] The desktop decodes a new wallpaper on the COMPOSITOR's thread -- a 640 ms frame on the laptop; a mode change no longer decodes -- moved to a worker by a4e90d9ad


## Backlog

- [x] ~~A RAM disk backend, once Real mount points makes a second backend addressable~~ done -- `mount -t ramfs none /mnt`
- [x] ~~`ls` colour/format options beyond `-l`/`-a`~~ done -- `-1CFhlRrSt`, `--color`, sorted by name, and colour as ANSI
- [x] ~~Stretch: port a small classic game (e.g. Doom, `doomgeneric`-style)~~ DONE 2026-08-23 -- `/bin/wm/apps/doom`, ~34 fps under TCG


## Completed milestones

### ~~Async I/O to the desktop~~ (gui, v0.1.0, released 2026-08-12)

- [x] Non-blocking DMA start/poll primitive
- [x] Steppable write API
- [x] Wire it up: `wm_run()` polls a pending write (Notepad Save first)
- [x] Generalize to reads (Notepad Open) and the plain shell prompt (`cat`)
- [x] Async process spawning for the GUI Terminal (`ls` and an allowlist of verified-safe `/bin` binaries via `run`)

### ~~Memory protection hardening~~ (memory, v0.2.0, completed 2026-08-16)

- [x] ~~NX bit enforcement (non-executable data pages)~~ done
- [x] ~~Stack canaries (`-fstack-protector`)~~ done
- [x] ~~Page-align `.text` away from `.rodata`/`.data`/`.bss` in `kernel/arch/x86_64/linker.ld`~~ done
- [x] ~~W^X on kernel + userspace mappings~~ done
- [x] ~~A real entropy source (RDRAND, TSC jitter fallback)~~ done
- [x] ~~Kernel ASLR (randomize load base)~~ DONE 2026-08-16
- [x] ~~Enable SMEP/SMAP (CR4)~~ done
- [x] ~~Guard page below each user stack~~ done
- [x] ~~Heap red-zones + use-after-free poisoning in the allocator, behind a `debug` flag~~ done

# Decisions: Kernel: system calls, files and IPC

The syscall ABI, file descriptors, pipes and channels, settings and queries, the kernel log.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## CPU info: one syscall, because "supported" and "enabled" sit on opposite sides of a privilege boundary

`lscpu` could have needed no kernel help at all -- `CPUID` is an
unprivileged instruction, so a ring-3 program can read the vendor,
brand string, family/model/stepping, feature bits and cache topology
entirely by itself. That's the opposite of `lspci`, which needs
`SYS_PCI_COUNT`/`SYS_PCI_INFO` because PCI config space is port I/O.

What ring 3 *cannot* do is read `CR0`/`CR4`/`EFER`. So the question
"does this CPU support SSE2" and the question "did the OS turn SSE2 on"
have different answers, from different places, with different privilege
requirements. The second one is the interesting half here -- SSE2 is
supported by every x86-64 CPU ever built, and this kernel didn't enable
it until `CR4.OSFXSR` was set (see the FP entry below). A `cpuinfo`
that collapsed the two would be strictly less informative than one that
keeps them apart.

Given the `enabled` half needs a syscall regardless, `SYS_CPU_INFO`
returns the whole `struct cpu_info` rather than only the privileged
part. The alternative -- ring 3 doing its own `CPUID` and asking the
kernel only for the control-register bits -- is architecturally tidier
but means two mechanisms and, worse, a second copy of the decoding
(the extended family/model combining rules, leaf 4's `(value - 1)`
encodings). This codebase already has that mistake on display:
`userland/utils/lspci.c` carries "its own class/subclass -> name table"
because `pci_class_name()` is kernel code, and that copy can drift.
The feature *name* table is shared instead, via `api/cpu_features.h` --
a header both sides include, deliberately kept out of `kapi.h` so the
~40 files that don't print CPU flags don't each carry a 90-entry array.

Two implementation notes worth having written down. **Cache topology
needs both vendors' leaves**: leaf 4 is the modern path, but the
default `qemu64` model reports as AuthenticAMD and populates neither
leaf 4 nor AMD's `8000001DH`, so AMD's older `80000005H`/`80000006H`
are a real fallback rather than legacy completeness -- without them the
default VM shows no caches at all. And **the clock calibration has to
happen at boot, not on first use**: it spins waiting for `coarse_ticks()`
to advance, and every interrupt gate here (including `int 0x80`) clears
IF, so a lazy calibration reached through the syscall waits forever for
a tick that cannot arrive. That was found as `/bin/lscpu` hanging with
no output and no fault. `tools/lib/vm.py --cpu MODEL` exists so the
model-dependent paths can actually be tested.

## A syscall's path-pointer validation checks a full `FS_PATH_MAX` range, not just up to the string's NUL

`elf_run_from_fs()`'s argv-on-stack layout (see `ls`'s migration to a
real `/bin` binary, the commit that added it) originally
packed argument strings as tightly as possible against the one stack
page's literal top address. That broke `SYS_LISTDIR` the moment an
argv string landed close enough to the page boundary: its handler
(`kernel/proc/syscall.c`) calls `vmm_validate_user_range(pml4, rdi,
FS_PATH_MAX)` on the incoming path pointer -- a fixed 64-byte range
from wherever the pointer starts, regardless of the real string's
length -- so a short string near the page's end still failed
validation because the *range* ran past the mapped page, even though
the string itself (with its NUL) fit fine. Every path-taking syscall
in this kernel follows the same fixed-range-not-string-length
convention (bounding the read once up front rather than trusting a
NUL inside untrusted ring-3 memory), so this isn't `SYS_LISTDIR`-
specific -- any future caller building a buffer a userland path
pointer will point into needs to leave `FS_PATH_MAX` bytes of margin
after it, not just after its longest real string. Fixed by reserving
`FS_PATH_MAX` bytes of never-written padding at the stack page's true
top before laying out any argv strings, guaranteeing every token's
start address has a full `FS_PATH_MAX` mapped bytes after it. Found
live via QMP testing (`ls /` failed with "cannot access '/'"), not by
review.

**THE PREMISE STOPPED BEING TRUE, AND THE MARGIN OUTLIVED IT.** No
path-taking syscall validates a fixed range any more: `resolve_user_path()`
(`kernel/fs/fs_syscalls.c`) copies with `vmm_copy_string_from_user()`,
which walks to the NUL and "fails only on an unreadable page", and
`SYS_LISTDIR` now range-validates its OUTPUT array rather than its path
pointer. The margin was still spelled `FS_PATH_MAX` -- so when a path
became 4096 the reservation ate the whole 4096-byte page, every spawn
failed the size test, and the machine could not start `/bin/init`. It is
`ARGV_TAIL_MARGIN` (64) now, a number of its own, because a margin has to
be small relative to the page it is carved from and had only ever been
64 by coincidence. The general lesson is the one this project keeps
relearning about pointers to numbers: a constant borrowed to mean
something it does not name will be wrong the first time the thing it
names moves.

## init serves a channel AND keeps the file and the doorbell

`/bin/service`'s request was a line appended to `/run/init.ctl` plus a
`SIGHUP`, because neither half could do the job alone: a signal carries
no payload, and a file could not be noticed because init BLOCKS waiting
for children. A channel is both halves at once and can answer, so
`start` and `stop` travel over one now.

**The old path is kept, not replaced**, and used whenever no beacon is
published. This repo's rule is that an unreachable path is a guess
(`ata nodma`, `nopat`, TFS3 v1), so it stays producible: stopping init's
channel and re-running the same commands exercises it, which is how it
was tested.

**What made this possible is the wakeword's SECOND source.** init could
not serve requests and reap children at once: it parked in
`waitpid(-1)`, and a channel wakes nobody parked there. A child's death
bumps the wakeword now, from `notify_parent()` -- the one function both
kinds of death funnel through -- so a single wait covers both. That is
the generality the wakeword was built for, and building it is what
turned the claim into something exercised rather than asserted.

**The SIGHUP handler bumps the wakeword too**, and the reason is not
obvious: a signal wakes a parked process by REWINDING RIP over the
syscall, so the wait is RESTARTED rather than failed. A restarted futex
wait finds its word unchanged and parks again with the doorbell
unanswered. Moving the word is what makes the restarted wait return.
`waitpid` needed no such thing because it has an interruptible variant;
a futex wait does not.

## A channel API that copies a whole SLOT is a stack smash waiting

`uchan_server_recv()` copied `UCHAN_SLOT_BYTES` into whatever pointer it
was handed. Every caller passes a message STRUCT, and a protocol's
message is usually smaller than a slot -- `struct wmchan_msg` is 40
bytes against a 64-byte slot -- so every receive wrote 24 bytes past the
caller's buffer.

It surfaced as the compositor exiting with code 2 the instant a client
connected, which is `userland/libs/rt/stack_chk.c`'s deliberate "caught by
the canary" code rather than any fault, so there was no crash report to
read. The two callers that shipped before it (`chan_test`, init's
control loop) had been overwriting other locals and getting away with
it.

Every entry point takes a LENGTH now, and a send zero-fills the rest of
the slot so a reader asking for more sees zeros rather than the previous
message. The general rule: an API that moves a fixed-size unit into a
caller's buffer must be told how big that buffer is, and "the slot size"
is not an answer the caller can check.

## The message channel is a LIBRARY, not a kernel object

`userland/libs/base/uchan.h` is a channel between two ring-3 processes and the
kernel knows nothing about it. It is named shared memory (`SYS_SHM_OPEN`)
for the pages, a futex to park on and a wakeword to be woken through --
three primitives that each exist for their own reasons, none of which
was added for this.

That is deliberate and it is Wayland's split: the transport is general
and the protocol on top is not. A kernel channel object was the
alternative -- Mach ports, Binder -- and it buys ordering and atomicity
for free at the price of the kernel copying every message and having an
opinion about what a message is. With a per-frame path in prospect, the
copy is the thing to avoid.

**A RING PER CLIENT, not one ring per service**, which is what makes it
lock-free: each ring has exactly one writer and one reader, so `head`
and `tail` are each written by a single process and neither side needs a
compare-and-swap. There is no CAS in this codebase to build the shared
ring on, and adding one to serve a second writer would be a worse trade
than a few pages per client. `/bin/soundd` reached the same arrangement
first, for the same reason.

The counters are FREE-RUNNING rather than indices, so `head - tail` is
the depth and full is never mistaken for empty -- an index pair only
manages that by wasting a slot.

**The bump before the wake is the ordering that matters.** A sender
increments the beacon word and then wakes it; a server that sampled the
word before the message and parks after it finds the value already moved
and does not park. A wake alone lands in that window and is lost. The
same rule appears three times now -- here, in `futex_note_ready()` and
in `SYS_FUTEX_WAIT`'s own -EAGAIN -- because it is the one thing a
wait/wake pair always gets wrong.

## One wakeword per process, because there is no poll()

A futex waits on ONE word. A compositor has two sources -- its event
queue and, once the channel exists, its clients' messages -- and no way
to wait on both: there is no `poll()` here, and neither the event queue
nor a channel is a file descriptor to build one over.

So instead of one wait over many objects, there is one WORD that many
sources bump. `SYS_WAKEWORD` names it; the kernel bumps it and wakes it
whenever it queues an event, and anything sharing the page does the
same. The waiter parks on that word and, on waking, looks at all of its
sources. That is the self-pipe trick, or eventfd -- what an event loop
without a unified poll turns into, and the reason both of those exist.

**The bump is what closes the race, not the wake.** A waiter that
sampled the word before an event and parks after it finds the value
already moved and does not park at all. A wake alone would be lost in
that window.

`poll()` over file descriptors is the conventional answer -- Linux's,
and what every Wayland compositor and the X server call. It is
deliberately not what this is, and the reason is cost rather than taste:
the event queue and the channel would both have to become file
descriptors first, which is a larger change than the thing it enables.
Worth revisiting if a third and fourth source appear, because that is
the point where scanning every source on every wake stops being free.

**It has no production caller yet**, which by this repo's own rule
leaves it unvalidated -- the same admission the TWP transport seam made
about itself, above. A KTEST proves the event path bumps it, and
reddens when that call is removed; the caller it exists for is the
compositor, which gains nothing until there is a channel to wait on
beside its queue.

## A setting the kernel does not apply is DECLARED BY A FILE, not registered in C

The settings registry (the entry below) was built when every setting was
the kernel's: the timezone, the font size, the keyboard layout. Then the
desktop moved to ring 3 and kept registering its settings in ring 0
anyway, because that was where the registry was. By 2026-09-20 twelve
kernel source files -- ~1070 lines -- existed to describe the wallpaper,
the taskbar height, the tray items, the screensaver, the window effects,
the cursor theme and the four keyboard shortcuts. Every one of them was
`apply = 0`: the kernel validated a string and wrote it to `/etc`, and
a ring-3 process noticed on its generation poll and did the actual work.

Those files are gone. A setting the kernel does not apply is now
DECLARED by a file in `/etc/settings.d` -- `Type=`, `File=`, `Label=`,
`Category=`, its choices or its bounds -- and `userland/libs/base/usetting.h`
merges those declarations with the kernel's registry so a client sees
one list. The kernel keeps the settings it can actually turn.

**The test is "does ring 0 do anything with the value?"** -- not "is it
a system setting". `system.font.size` stays registered because the
kernel rasterises glyphs with it. `desktop.wallpaper` does not, and
never did.

**Why a schema file and not a registration syscall.** Letting the
compositor publish its settings over `SYS_SETTING` was the obvious
alternative and is what Wayland does with globals. It fails on
LIFETIME: a setting would exist only while its owner ran, so `config
list` at a `text` target would show half a machine, `config set
desktop.wallpaper` would answer "no such setting", and a supervised
restart would re-register 25 rows into a registry that might still hold
the dead ones. A Wayland global is meaningless without its server; a
setting is not -- it is a value on a disk, and the question "what can be
configured on this machine?" has an answer whether or not the desktop is
up.

**Why not a settings daemon.** dconf has one, macOS has `cfprefsd`,
Android has SettingsProvider -- and all three exist because their store
is a private database. This store is `/etc`, which every process can
already read and write (`base/uconf.h` compiles the kernel's own parser
into ring 3), so a daemon would arbitrate nothing and add a process that
must be running for `config get` to work. GSettings is the closer
parallel and the one followed: a schema is an installed FILE, schema
lookup happens IN THE CLIENT, and no code is written per key.

**What the kernel kept, and why it had to.** The generation counter.
Everything watching for a settings change polls `setting_generation()`,
and a library writing `/etc` directly bumps nothing -- so a wallpaper
would reach the disk and never reach the screen. `SETTING_OP_TOUCH`
announces a change the registry did not make. One counter for the
machine was the point: a second, ring-3 one would have to be polled
beside the first, and a consumer reading only one would silently stop
noticing half the settings.

**What it cost, stated rather than hidden.** The kernel can no longer
answer for a desktop setting -- a KTEST cannot reach one, and neither
can kernel code. Nothing did either before; if something ever needs to,
the answer is that it has become a kernel setting and should be
registered.

**What it bought beyond the deletion:** a setting is a file now, so
adding one is dropping a file in `/etc/settings.d` rather than editing
two kernel files and rebuilding, and `SETTING_MAX` stopped being a
ceiling the desktop competed for -- it had been raised four times, and
the last raise found the old value exactly full.

**The one exception is `system.shell`**, registered in ring 0 though
ring 0 never applies it. libc's `system()` reads it, and the C library
reaches settings only through `SYS_SETTING` -- `base/usetting.h`'s merge
belongs to the toolkit, not to libc's "any C program" audience -- and
its `apply` refuses a path that does not exist, which no declaration key
can express. Declaring it would mean libc parsing `/etc` itself or
`system()` ignoring the setting (glibc's choice: always `/bin/sh`). The
network-time and `netheal` settings were the other stragglers; they
became declarations on 2026-10-09.

## A declared setting can require another declared setting, and nothing else

`Requires=<name>=<value>` in an `/etc/settings.d` declaration makes the
setting UNAVAILABLE while that other setting has another value: System
Settings greys it with `RequiresReason=` in place of its description, a
write is refused, and `Otherwise=` is what it reads as meanwhile.
Asked for so that "Button position: Left" could not be chosen under a
centred Start -- a combination Windows 11 cannot express either.

**Why the rule "a declaration cannot make a setting unavailable" did not
simply go.** It exists so a text file under `/etc` cannot disable a
control the KERNEL is willing to change. A requirement is only resolved
against another DECLARED setting (`uschema_unmet()` asks the schema, not
the registry, so a kernel name is never found): it links two knobs
`/etc` already owns, and reaches nothing of the kernel's.

**Why `Otherwise` rather than leaving the stored value in force.** Real
systems draw a dependent control greyed AT the value in effect; a greyed
"Left" beside centred buttons is a control telling a lie. And because
GET answers the effective value, the window manager needed no special
case -- it reads `center` like any other.

**Why the stored value survives.** Moving Start back to the left brings
back the alignment the person chose, as a dependent control does on
every desktop.

## Settings are a REGISTRY, not a pile of syscalls -- and the files stay plain text

Milestone 41 stage 4's last prerequisite was written down as "syscalls
for `etc_config_*`", i.e. let ring 3 read and write `/etc`. What shipped
instead is a registry (`kernel/include/api/setting.h`), because the
literal request would have left the actual problem in place.

**The problem is not access, it is DESCRIPTION.** Five settings existed
(`timezone`, `font_size`, `cursor_style`, `keyboard_layout`, plus
`PATH`), each with its own `*_init()`/`*_save()` pair, its own
validation, and its own in-memory copy in a kernel subsystem. Nothing
anywhere held the sentence *"a setting called `font_size` exists, it is
one of these values, and this is how to apply one."* So a Control Panel
had to carry that list itself -- a second source of truth that drifts
the moment a subsystem adds a key. Raw `etc_config` syscalls would have
handed ring 3 a text file and changed none of that.

A subsystem registers a `struct setting` the way it would register a
`display_driver` or a `block_device`: name, label, type, file, a choice
ENUMERATOR, a getter, and one `apply` that validates, applies and
persists. `SYS_SETTING` (`abi/setting_abi.h`) hands ring 3 the whole
list, so the ring-3 Control Panel is GENERATED from it and contains no
list at all -- a setting registered anywhere in the kernel gains a row
with no edit to Control Panel. That is the same move the Start menu made
when it started reading `.desktop` files instead of a C table.

**The files did not change, and that is deliberate.** Settings are still
plain `name=value` text under `/etc`, editable with `edit` and readable
with `cat`. The registry is an INDEX over those files, not a replacement
-- which is precisely the half Unix's `/etc` cannot provide about
itself: every descriptor carries its own `file`, so the system can
finally answer "which file is this setting in?". `config where
<name>` prints it.

Two consequences of keeping the files hand-editable, both paid for
rather than avoided:

- A hand edit and the subsystem's live copy disagree until something
  re-reads. `settings_reload()` re-applies every setting from its file
  and REPORTS how many values the owner refused -- silently ignoring a
  typo in a file someone just edited is how a setting appears not to
  work. `config reload` is the handle; `config diff` shows what an edit
  has not applied yet, using a `stored` field the kernel fills alongside
  the live value so no client needs a second `name=value` parser.
- A `generation` counter rides every reply, so a client learns "someone
  changed something" from a call it was making anyway. Same trick as
  `fs_generation()`; not a callback list, because the interested parties
  are in other address spaces.

**A setting is LOOKED UP by its name, never found by walking the
registry (2026-10-19).** INFO is addressed by index, and `config` and
`usetting_find()` resolved a name by enumerating every index -- each one
reading its declaration -- twice per command: 2,968 syscalls for one
`config set`, seconds on a busy machine, and a GUI test timing out on
it at a rate that moved with unrelated binaries' sizes. A kernel
setting is now probed with GET and only the kernel's own few walked; a
declared one is read from its one file (`usetting_info()`), its index
taken from the cached listing only when a caller needs it for CHOICE.
`tests/settingcost_test` counts the syscalls, because a count does not
wobble with load the way a time does.

`enum setting_result` moved from `api/etc_config.h` to
`abi/setting_abi.h` in the same change: once ring 3 could change a
setting, "applied but NOT saved" became part of the kernel<->userland
contract rather than an internal detail. A client reporting UNSAVED as
success is the exact lie that enum was introduced to stop.

## A config file declares itself with a file, over a built-in floor

`api/config_file.h` indexes the `/etc` DOCUMENTS -- including the ones
holding no registered setting at all (`/etc/timezones`, `/usr/share/kbs`,
`/etc/desktop.conf`). Those are the hardest to find precisely because
nothing describes them.

It has two sources, and the split is the decision. Kernel subsystems
register theirs in code; anything else registers by dropping a
descriptor (`Name`/`Path`/`Description`) in `/etc/config.d`, which is
the same shape and the same reasoning as the `.desktop` entries that
build the Start menu. That is what lets a RING-3 program declare its
config file with no kernel edit -- which matters because the window
manager becomes a ring-3 program in stage 4, and it owns
`/etc/desktop.conf`.

**Why not files only.** A registry living purely in `/etc/config.d`
cannot bootstrap: a blank disk has no such directory, and a deleted
descriptor would leave `/etc/saunaos.conf` nameless -- the system unable
to describe its own primary config file. So the built-ins are a FLOOR,
and a descriptor with the same `Name` OVERRIDES one. That is the
vendor-default/`/etc`-override pattern real systems use, and it means
`/etc/config.d` is authoritative for everything except the ability to
come up at all. Two descriptors colliding, or a built-in colliding with
a built-in, are refused: there the winner would depend on directory or
boot order.

A descriptor is a CLAIM, not a guarantee -- it may name a file nothing
has written yet, and `config files` reports that as "(not created yet)"
rather than hiding the row. Filtering it would leave "where will my
settings go?" unanswerable until after the first save.

## `append` zeroed the block it appended into, and `write`/`append` now write LINES

Two bugs found by trying to create a `.desktop` file from the shell, one
of them serious.

**TFS3 destroyed data on every append.** `do_write_inner()`'s
partial-block path decides whether to read a block before modifying it,
and asked whether the WRITE OFFSET was at or past end-of-file. An append
starts exactly at `node->size` by definition, so that test was true every
single time and the whole block was zeroed -- wiping the bytes already in
it. `write f AAAA` then `append f BBBB` left four NULs followed by BBBB
on disk. The right question is whether the BLOCK begins past EOF, not
where this particular write starts; a partial block is a read-modify-
write, and the read is skippable only when the block is freshly allocated
or lies wholly beyond the file.

The regression tests have to use a fixture SMALLER than a block. An
append that happens to land on a block boundary takes the fresh-block
path and is correct either way, so a test written with block-aligned data
passes against the bug -- this repo's recurring "the data never crossed
the branch" trap, and the reason all three new KTESTs go red against the
old line while a size-only assertion would not (the file was the right
length; it was full of NULs).

**And neither `write` nor `append` terminated its line**, so `write f a`
followed by `append f b` produced `ab`. That made a multi-line file
impossible to author from the shell at all -- which meant every
line-based format this system has (`/etc/saunaos.conf`, `.desktop` entries)
could be READ by the shell and never WRITTEN by it. Both commands write
one terminated line now, and refuse rather than truncate a line that does
not fit, matching kfmt's rule that a value which does not fit is written
not at all rather than wrongly.

## Ring 3 gets the C names; the kernel keeps `k_`

`userland/libs/libc/include/string.h` and `userland/libs/libc/include/stdio.h` declare `strlen`,
`memcpy`, `snprintf` and friends — but there is no second
implementation. Every one of them is the toolkit's `k_*` function, and
`kernel/lib/string.c`/`knum.c`/`kfmt.c` are compiled a second time into
`build/userland/shared/` for `libuapp.a`, the same shared-source rule
[Calculator's engine](gui-desktop.md#calculators-engine-is-shared-source-compiled-twice-not-copied)
uses.

Why two vocabularies for one set of functions. The kernel's reason for
avoiding the C names is in `api/string.h`: GCC knows what `strlen` means
and recognising a hand-written one can produce surprising code in a
freestanding build. Ring 3 has the opposite need — GCC may EMIT calls to
`memcpy`/`memset`/`memmove`/`memcmp` on its own, for a large struct
assignment or an array initialiser, and those calls need real symbols
under exactly those names. Nothing in the tree provided them, which was
a latent link failure rather than a bug anyone had hit. So those four
are real functions (`userland/libs/libc/cmem.c`) and everything else is a
`static inline` wrapper — that split is the rule, not a per-function
judgment.

Three things that bit while building it, each now recorded where it
bites rather than only here. `userland/libs/libc/include/string.h` cannot include
`"string.h"`, because a quoted include searches the including file's own
directory first and that resolves to itself; the guard makes it a silent
no-op and every `k_*` is then undeclared. It used `<string.h>` to skip
the current directory — which stopped working the day
`userland/libs/libc/include/` went on the path AHEAD of `kernel/include/api/`, so
that BOTH spellings came back to itself. It says `<kstring.h>` now; see
the include-root entry below. The implementation file cannot be called
`string.c`, because `ar` stores members by BASENAME and `libuapp.a`
already contains `shared/string.o` — two same-named members in one
archive, which linked silently only because they happened to define
disjoint symbols. And `USERLAND_CFLAGS` carries
`-fno-tree-loop-distribute-patterns`: without it GCC may rewrite
`k_memcpy`'s own copy loop into a `memcpy` call, making `memcpy()` call
`k_memcpy()` call `memcpy()` forever. That LINKS, and fails at runtime
as a stack overflow with no obvious cause. Before a `memcpy` symbol
existed the same rewrite was a loud undefined reference, which is why
the kernel needs no such flag — the asymmetry is deliberate.

Getting `snprintf` there also forced `kfmt.c` apart:
`vga_printf()`/`klog_printf()` needed `vga.h`/`klog.h` and so
disqualified the whole file from the shared path. They live in
`kernel/lib/kfmt_print.c` now. One header still declares all four; the
split is about what each half may INCLUDE. A new conversion goes in
`kfmt.c`, a new sink in `kfmt_print.c`, and a single kernel include in
the former takes `snprintf` away from userland with no other symptom.

What this deliberately is not: a libc. No `malloc`, no `FILE`, no
`printf`, no `errno`, no TLS — those are Milestone 24 and each has real
design in it. See the commit that added it, including the
honest size cost (`lscpu` +610 bytes of text, `lspci` +1042, because the
shared converters are more general than the hand-rolled loops they
replaced) and why a full libc turned out NOT to be a prerequisite for
moving the display server to ring 3.

## The retry sentinel is -2 because 0 is a real answer

Every blocking syscall here shares one contract: the kernel cannot hand
over a result at wake time (the wake runs in an interrupt, under an
address space where the caller's buffer may not be mapped), so it wakes
the caller with "ask again" and the real work happens back inside the
caller's own syscall. See `SYS_WAIT_EVENT` in `abi/syscall_abi.h`.

That sentinel is `SYS_RETRY`, defined as **-2**. It started as 0, which
was fine while the only blocking call was `SYS_WAIT_EVENT` -- but 0 is
a LEGITIMATE result for `SYS_READ`: end of file. The moment pipes made
`read` blocking, a reader woken by a write treated the wake as EOF and
reported that the program had finished producing output at the exact
instant it produced some.

The general rule, which is worth more than the specific fix: a sentinel
must be a value the call can never otherwise return. "0 means nothing
happened" is only safe when nothing can legitimately be zero.

## stderr is the terminal's, and the kernel log only without one

A process's fd 2 is wherever its terminal is -- the same place as fd 0
and 1 -- when it has one, and the kernel log when it does not. That is
Linux with systemd: a shell on a tty hands the tty to its children as
0/1/2, and a service's stderr goes to the journal because it has no
terminal. Windows splits the same way (a console process inherits the
console's handles; a service has none and logs to the event log).

Concretely:

- **A fresh descriptor table puts the console on all three**
  (`fd_space_open()`), and so does the kernel shell's FOREGROUND start
  (`scheduler_spawn_attached()`, what a bare command name at the
  physical or debug console runs). Errors reach whoever typed the
  command.
- **A DETACHED kernel-side spawn gets the kernel log on fd 2**
  (`scheduler_spawn()` and friends): init, the shell's `spawn`, gui3's
  compositor, the ktests' children. Nobody waits on the terminal for
  them, so an error there would land on whatever the console shows by
  then -- `systemd-run` sends a transient unit to the journal for the
  same reason.
- **init gives every service the kernel log on fd 2**, and the
  compositor passes it on to every desktop app it launches. A
  descriptor chooses with systemd's `StandardError=`: `kmsg` (the
  default, named explicitly as `SPAWN_FD_KMSG` rather than inherited
  from init) or `inherit`, meaning *the same as stdout* -- which is how
  the console shell's errors reach the console it runs on.
- **SYS_SPAWN can name the child's fd 2** (`SPAWN_STDERR` and
  `stderr_fd`), for the reason `stdout_fd` exists: a spawn ABI has no
  child-side window to dup2 in. Two sentinels: `SPAWN_FD_LOG` (the
  application log) and `SPAWN_FD_KMSG` (the kernel log).
- **`/bin/spawn` is the detached start from ring 3**, and names
  `SPAWN_FD_KMSG` -- `nohup` taking a background job's output off the
  terminal. The prompt is back before the child has said anything. It
  is also what every harness tool's `sh spawn` goes through, and a
  background test's verdict has to be readable afterwards.

**THE DIFFERENCE FROM systemd IS THE DEFAULT.** systemd's
`StandardError=` defaults to `inherit` (the journal, alongside stdout);
here it is `kmsg`. A windowed app has no terminal and inherits the
compositor's fd 2, and ~40 GUI test tools read those apps' lines
(`uidemo: press`) out of the kernel log -- the channel that exists
regardless of who spawned the process. Moving that is a change to the
harness's oracle, not to stderr.

**WHAT CAME BEFORE, AND WHY IT WAS WRONG.** fd 2 was the kernel log for
EVERY process, set once in `fd_space_open()`. It solved a real problem
-- a GUI client had nowhere to say anything a test could read, which is
how `tools/tests/gui/gfxdemo_test.py` found it -- but solved it for everyone: a
program run from a shell printed its errors into `dmesg`, invisible to
the person who ran it, and the `/bin` commands answered by writing
their errors to STDOUT instead (`userland/libs/base/cmd.h`). The debug console
then made it visible: after COM1 and COM2 were split, `kfmt_test`,
`memtest` and `malloc_test` reported their verdicts on the log port
while the harness read the console port.

**NOT DONE, deliberately: `cmd.h` still writes to stdout.** Its
precondition -- a terminal that can see fd 2 -- now holds for a
Terminal window, telnet, the console shell and the kernel shell's
foreground. But ~70 programs include it, services among them, and a
service's failure would move from `log -u <name>` (its stdout) to the
kernel log (its stderr). That wants its own change, with services
choosing `StandardError=inherit` where the application log is the right
home.

The rule for app code is unchanged: `sys_print()` for output,
`sys_eprint()` for anything diagnostic.

## The syscall table is hand-written, and one row carries the handler AND the trace description

**Where the rows live now (2026-10-09):** `kernel/include/abi/syscall_rows.h`,
an X-macro list `syscall_table.c` expands with each handler and
`/bin/strace`'s decoder (`userland/libs/base/utrace.c`) expands without it --
still ONE row per syscall, now readable by both rings, because decoding
moved to ring 3 (`docs/design/trace-design.md`). Everything below about one
merged row still holds.

`kernel/proc/syscall_table.c` holds one row per syscall number --
`{ name, handler, argument kinds, return kind }` -- and
`syscall_dispatch()` is a bounds-checked call through it. Before this,
dispatch was one `if/else` chain of 37 branches over 40 syscalls in a
1,492-line `syscall.c`, and `strace` carried a SECOND table keyed by the
same numbers.

**Why a table at all.** The chain grew with every capability, and the
handlers had nowhere to live but the one file. Linux and Windows NT
agree on the alternative: Linux defines each call with
`SYSCALL_DEFINEn()` in the subsystem that owns it (`read`/`write` in
`fs/read_write.c`, `fork` in `kernel/fork.c`) and dispatches through
`sys_call_table[]`; NT's SSDT is an array of service pointers with the
implementations in Io/Ob/Ps/Mm. Neither has a dispatch chain, and
neither keeps the implementations together -- the table is the only
central thing. The handlers here now live in `kernel/proc/syscall_fd.c`,
`kernel/net/net_syscalls.c`, `kernel/fs/fs_syscalls.c`, `kernel/proc/proc_syscalls.c`,
`kernel/proc/win_syscalls.c` and `kernel/core/sys_syscalls.c`.

**Why the trace description shares the row.** This is where SaunaOS
deliberately DIFFERS from both, and the comparison is worth stating
accurately because it is easy to assume otherwise. Linux's
`sys_call_table[]` holds function pointers and nothing else; the names
live in `arch/x86/entry/syscalls/syscall_64.tbl`, consumed at build
time, and the kernel's own per-syscall metadata (`struct
syscall_metadata` -- name, argument count and types, emitted by the same
`SYSCALL_DEFINEn` macro) is a SECOND structure, used by ftrace's
`sys_enter`/`sys_exit` tracepoints. `strace(1)` reads neither: it is a
userspace `ptrace(2)` program with its own generated per-architecture
tables. NT is the closest precedent -- the SSDT is paired with
`KiArgumentTable`, indexed by the same number -- but that is still two
arrays.

One merged row is a small-system simplification, and it was chosen
because the drift it prevents had already happened: `strace`'s private
table stopped at `SYS_GETRANDOM`, so fourteen syscalls -- process
control, the whole window protocol, the settings registry -- traced as a
bare `syscall_<n>`, some for months. Nothing tied the two lists
together, so nothing could notice. At 40 syscalls on one architecture,
the cost of merging is that a row is wider; the cost of not merging was
paid already.

**Why it is hand-written and not generated.** The plan for this work
(`docs/roadmap/roadmap.md`, before it was struck through) called for generating
the table from `abi/syscall_abi.h`, following `gen_syms.py` and
`genrelocs.py`, reasoning that generation preserves the compile-time
guarantee that a number is defined exactly once. It does not buy that:
designated initializers (`[SYS_WRITE] = { ... }`) already give it. An
undefined `SYS_*` is a compile error, and `-Wextra`'s `-Woverride-init`
turns a duplicated index into an error rather than a silent last-wins.
What generation would add is a parser over a header that is mostly prose
comments, and a build step whose correctness depends on those comments'
formatting. Linux generates because it has six architectures and 400
calls; that is the size, not the shape, and copying it here would be
copying the size.

**Why a handler reports "I parked" separately from its return value.**
The uniform signature is `int handler(struct syscall_ctx *c)`: the
handler writes its own return value into `c->regs[14]` and returns 1
only if it blocked the caller. The obvious alternative -- return the
value, with a sentinel for "blocked" -- has no safe sentinel here.
`SYS_SBRK` returns a pointer, so every 64-bit value is a legitimate
result, and a handler that parked must not write `regs[14]` at all
(the wake writes it; see `SYS_WAIT_EVENT`'s comment). Keeping the
return value where the branches already put it also made the conversion
a move rather than a rewrite of 37 bodies.

**The structural bonus, and it is measurable.** Each handler now has its
own stack frame, so no syscall can put its locals on every other
syscall's frame. `syscall_dispatch()` went from 864 bytes to **96**
(`-fstack-usage`); the largest handler frame, `sys_win_debug` at 576, is
now paid only by `SYS_WIN_DEBUG`. That is the same class of bug that
made the dispatcher 4832 bytes and cost a kernel-stack overflow to find
-- structural now rather than a rule someone has to remember.

Adding a syscall is three edits with no registry to forget: the number
in `abi/syscall_abi.h`, the handler in the subsystem that owns it with
its prototype in `kernel/include/kernel/syscalls.h`, and a row in
`syscall_table.c`. `kernel/proc/syscall_test.c` asserts no row is
half-filled in, and that `strace_syscall_name()` returns the table's own
string POINTER -- a private copy in `strace.c` holding identical text
would fail that.

## fd 0 is the console, it BLOCKS, and the first ring-3 reader takes the keyboard

`sys_read(0, ...)` reads the physical console keyboard and parks the
caller when nothing is typed (`kernel/tty/tty_fd.c`'s
`console_read()`). It exists because a ring-3 shell had nowhere
to read a line from: `SYS_READ_KEY` is non-blocking by hard requirement,
so `/bin/tosh` would have had to spin-poll the keyboard for its whole
idle life. That is why this file used to say there was no `/bin/tosh`
yet -- not that nobody had written the `main()`.

**Blocking is safe now, and the old autopsy is still correct about the
thing it describes.** The version that was tried and abandoned turned
interrupts on inside the syscall handler and sat in a `hlt` loop, so a
keyboard IRQ landed with the handler still on the stack and clobbered
`g_next_kernel_rsp` -- one keystroke, then a hang. Nothing here reopens
that: the handler does not WAIT, it PARKS and returns, through
`scheduler_block_current()`, exactly as the pipe, `waitpid` and `sleep`
paths already do. The wake site is the terminal's `tty_enqueue()` (then `keyboard.c`'s `ring_push()`), in the
IRQ, where all it may do is flip scheduler state and write an
already-saved trapframe -- which is all `scheduler_wake()` does.

The wake value is `SYS_RETRY`, not the key. Three consumers drain that
one ring (the ring-0 reader, `win_input.c`, and now this), so a woken
reader may find the key already gone; `SYS_RETRY` makes that "park
again" instead of a spurious answer, and libsys's `sys_read()` already
loops on it.

**Why fd 0 rather than a `SYS_READ_KEY_BLOCK`.** It is the Unix shape,
it costs no new syscall number, libsys needed no change at all, and it
is the same fd a later `dup2` and `SYS_SPAWN` stdin redirection have to
plumb anyway. A second key-reading syscall would have had to be
deprecated the moment either landed.

**It never returns 0.** A console has no end of file, and 0 is EOF for
every other reader of `SYS_READ` -- returning it would tell a shell its
input had closed, which is the same class of mistake as the `SYS_RETRY`
sentinel itself.

**One byte per key, exactly the driver's code.** Every value
`keyboard_try_getchar()` produces fits in a byte, `KEY_ARROW_*` and the
Nordic characters included, so no encoding decision had to be made and
none was. There is no echo, no editing and no escape-sequence
translation: all three are a line discipline, which belongs above a real
TTY where it can be turned off, and a program with its own editor wants
them off. The reader echoes what it reads.

**The first fd-0 read CLAIMS the console** (`keyboard_claim_console()`),
and the kernel shell stands down until that process dies. There is one
keyboard and no TTY layer, so the alternative is two readers splitting a
typed line between them -- which is not a thought experiment: removing
the claim as a positive control left `claimpobe.txt` AND
`claimprobe.txt` on disk from one typed `touch /claimprobe.txt`, the two
shells having taken alternate characters.

The claim is a SECOND flag beside the compositor's, not the same one.
Both can hold at once, and with one boolean whichever released second
would hand the keyboard back while the other still owned it -- which is
the exact bug `keyboard_suspend_blocking()` was added to fix. So:
two setters, one predicate (`keyboard_blocking_suspended()`), and the
ring-3 reader tests `keyboard_compositor_owns()` instead, because
testing the combined predicate would deadlock it against its own claim.

**A desktop owning the screen owns the keyboard with it.** A console
read while a compositor is registered parks without popping anything and
without claiming, because `win_input.c` drains the same ring to feed the
compositor -- taking a key there would make keystrokes vanish from the
desktop at random.

**The claim is released from `fd_release_all()`**, the per-address-space
teardown hook, which both exit and kill reach. A shell that crashes
therefore gives the console back on its own; tracking the release in the
reader would have made a crash a machine you cannot type at.

Whoever waits for a key also FLUSHES the screen: the console draws into
a back buffer and the ring-0 reader's idle loop is what normally
presents it. That loop is suspended on this reader's behalf, so
`console_read()` presents once before parking -- the same
"output is finished, we are waiting for a human" moment.

None of this is console ownership done properly. A per-TTY input queue
with a foreground process is the TTY milestone's job; what this buys is
that exactly one thing reads the keyboard at a time, which is the same
thing the compositor flag buys and for the same reason.

## File descriptors are two levels, and fds 0/1/2 are ordinary entries

A descriptor table used to be a single global array of eight entries,
each tagged with its owner's CR3, with fds numbered from 3. fds 0, 1 and
2 were not in it at all: they were numbers matched in an `if` inside
`sys_read`/`sys_write`, and "this process's stdout is redirected" was a
single `stdout_pipe` field on `struct sched_process`, set once at spawn.

That shape cannot express redirection. `dup2(pipe, 1)` had nowhere to
record itself, so `>` and `<` were impossible and a pipeline could only
ever be the one hardcoded case the spawn argument covered.

**The split, which is POSIX's.** A DESCRIPTION is what a stream is -- a
file, a pipe end, the console, the kernel log -- and is refcounted. A
DESCRIPTOR is a number one address space uses to name a description.
`dup2` copies the NAME; the description dies with the last descriptor
naming it. Routing then switches on the description's KIND rather than
on the fd number, which is what makes 0/1/2 unremarkable: they merely
start out pointing at the console -- or, for a detached process, fd 2
at the kernel log.

**Keyed by CR3, not by pid.** The legacy blocking loader (`run` at the
physical shell) has its own address space and NO scheduler slot, so a
pid-keyed table would leave it with no descriptors at all -- the trap
`SYS_SBRK` already documents. This was not theoretical: the first
version of the spawn path read the parent from
`procs[current_index].pml4_phys`, and children of a `run` silently
inherited nothing. `vmm_current_pml4()` is the identifier every path
has.

**CONSOLE and KLOG are separate kinds** because a process with no
terminal still needs somewhere for its diagnostics that a test can read
-- "stderr is the terminal's, and the kernel log only without one" has
who gets which. Being a description rather than a test on the number is
what lets a process redirect stdout without dragging its diagnostics
along.

**Inheritance is what removes the need for `fork()`.** A spawned child
copies its parent's whole descriptor table, sharing every description.
So a shell redirects ITSELF around the spawn --

    saved = dup(1); dup2(f, 1); spawn(...); dup2(saved, 1); close(saved);

-- and the child needs no cooperation and runs no code of its own. That
is precisely why `posix_spawn()` exists: fork's real purpose is to give
the child a moment to call `dup2` before `exec`, and a system without
cheap copy-on-write should not pay for a whole address-space
duplication to get it. Windows does the same thing with
`STARTUPINFO`'s handle inheritance. `SYS_SPAWN`'s existing stdout
argument survives as the one-call shortcut, applied after inheriting.

This also DELETED the `stdout_pipe` field and its two teardown sites: a
dying process's descriptors are unref'd by `fd_release_all()`, and the
last reference to a pipe write end is what turns a blocked reader's wait
into EOF -- one path instead of three.

**The counting trap it exposed.** `SYS_SPAWN` used to call
`pipe_add_writer()` for the child. With inheritance the child taking a
reference to the DESCRIPTION already makes it a second writer, so doing
both counted it twice and the pipe never reached EOF -- the reader hung
forever on a child that had exited. When a refcount moves down a layer,
delete the old one rather than keeping both.

## A full pipe blocks its writer, and a spawned child inherits only 0/1/2

Two decisions from building `|`, and both were forced by bugs the
pipeline made unavoidable rather than merely likely.

**`pipe_write()` is all-or-nothing and parks the writer.** It used to
take what fitted and report a short count -- a correct-looking answer
that nothing in ring 3 acts on, because no program here loops on a short
write. A producer faster than its reader therefore lost the remainder
SILENTLY. That was latent while the only reader was a shell draining
continuously; `|` makes the reader another process that may not have
been scheduled yet, so the pipe fills every time.

Atomicity is affordable rather than aspirational: `pipe_fd_write()`
CLAMPS a pipe write to `PIPE_BUF_SIZE`, so one write always fits once
the pipe drains and a parked writer can never be waiting on a request
too large to satisfy. POSIX guarantees the same for writes up to
`PIPE_BUF`, for the same reason. **The clamp was free when this was
written and is not any more** -- `SYS_WRITE_MAX` was then 1024 against a
4096-byte buffer, so the property held with nothing enforcing it;
raising the cap would have parked writers on requests the pipe could
never satisfy. `api/pipe.h` carries the note.
The retry lives in libsys, which already loops on `SYS_RETRY` for reads;
re-sending the whole buffer is only correct BECAUSE the write was
all-or-nothing, since a partial write would duplicate those bytes.

**Check-and-park had to become atomic.** The kernel is preemptible, so
"the pipe is empty -> park" can be split by the other end, whose wake
then fires with nobody parked and is lost. That was survivable while
only readers parked -- the next write or the EOF woke them. With both
ends able to sleep it is a deadlock, and it was observed as one. Both
pipe paths hold `scheduler_preempt_disable()` across the check and the
park now.

**A child inherits ONLY fds 0, 1 and 2.** The first version copied the
parent's whole descriptor table, which is what Unix does -- and Unix
gets away with it because the shell runs code IN the child, between
fork and exec, to close the pipe ends it must not keep, or marks them
close-on-exec. There is no fork here and no `CLOEXEC`, so inheriting
everything hands each child every pipe end the shell happens to hold.
A pipeline then never sees EOF, because the reading stage is itself a
writer of the pipe it is reading: two processes blocked forever, one
waiting for data and holding the write end that would have ended it.

0/1/2 is also exactly what `posix_spawn()`'s default and Windows'
`STARTUPINFO` pass, and for the same reason -- they are the streams a
child is meant to be given; everything else is the parent's private
business. If a future `fork()` arrives it will copy the whole table, as
it should, because there the child can close what it does not want.

**The shell-side ordering that follows**, recorded because each is a
deadlock rather than a preference. Builtins run LAST, after every
external stage is spawned and draining: a builtin runs inside the shell
synchronously, and one producing more than 4 KiB before its reader
existed would block the shell against a stage it had not spawned yet.
The last stage is drained AFTER the builtins (draining first blocks on
output from a pipeline whose first stage has not run) and BEFORE the
waits (waiting first blocks on a stage that is itself blocked writing
into a capture pipe nobody is emptying).

## A failed syscall returns -ERRNO, and the global lives in ring 3

Every syscall reported failure as `-1` and wrote the reason to the
kernel log -- 58 such sites, 23 distinct reasons already spelled out as
English sentences that only a person reading `dmesg` could act on. The
concrete cost: `/bin/tosh` probes each PATH candidate with `open()` and
read any `-1` as "not there", so a machine out of descriptors reported
"command not found" for a program that was sitting right where it
looked.

**Why a returned code and not a global `errno`.** A global needs
thread-local storage the moment a process can have two threads inside a
syscall at once, and SaunaOS has no TLS. A returned code needs nothing.
This is Linux's split exactly: the kernel returns `-errno` and the C
library -- not the kernel -- turns that into `-1` plus a per-thread
variable. NT does the same thing one layer differently, returning an
`NTSTATUS` whose severity is encoded in the value and letting Win32 put
`GetLastError()` on top. Both keep the reason IN the return value and
push the global up into userland, which is where it can be made
per-thread later without the kernel knowing.

So `libsys` holds the global (`userland/libs/rt/sys.c`). It is a plain `int`
today and it is the one thing here with a known expiry -- when TLS lands
(`docs/roadmap/roadmap.md`) that declaration moves and nothing else does.

**Why Linux's actual numbers.** `EPERM` 1, `ENOENT` 2, `EBADF` 9. A
private numbering would have to be learned by anyone reading this
kernel, and buys nothing. What is deliberately NOT copied is the size:
`abi/errno.h` defines fourteen codes, not Linux's ~130, and the bar for
a fifteenth is a handler that genuinely tells that case apart -- the
same bar `kernel/lib/` holds for a new helper. Copy the shape, not the
size.

**Why `SYS_RETRY` moved rather than becoming `-EAGAIN`.** It was -2,
which is now `-ENOENT`, so it had to move regardless; it went to -4095,
one past the top of the error range. Making it `-EAGAIN` looks tidier
and is wrong: EAGAIN is an error a caller reports, while SYS_RETRY means
the call did NOT fail -- the process was woken and must ask again, which
libsys absorbs in a loop no caller ever sees. Folding them together
would make every blocking call's spurious wakeup look like a failure one
layer up. That is the same mistake as the original "0 means try again",
which made a pipe read report EOF the instant its writer produced
something, and is why SYS_RETRY exists at all.

**Why the range is small, and what depends on it.** Errors are
`[-4094, -1]`; anything else is a result. That test has to stay
unambiguous against every syscall's legitimate return, which is why the
codes are dense at the bottom rather than spread out. The call that
makes it non-obvious is `SYS_SBRK`, which returns a POINTER -- a ring-3
heap address is nowhere near that window, so it cannot be mistaken for
an error.

**Why sbrk keeps a bare -1.** `(void *)-1` is its contract, and what
`heap_os.c`, `ugfx.c` and the WM already test against; a small negative
code there would be a plausible and wrong ADDRESS. It refuses with -1
and libsys records ENOMEM beside it, exactly as POSIX `sbrk()` does.
The consequence for `strace`: it does not decode a pointer-returning
syscall's -1, because -1 is EPERM's value and naming it would print a
reason sbrk never gave.

**Why the boolean syscalls were left alone -- and then flipped in one
commit.** `unlink`, `kill`, `gettime`, `proc_info`, `win_create` and
friends reported failure as **0**, not -1. A negative code is TRUTHY,
so converting them piecemeal would have made `if (!sys_unlink(p))`
callers read failures as SUCCESS -- silently, everywhere, at once. So
they were skipped by the original conversion and flipped later as one
atomic change: kernel handlers, the libsys wrappers, and every ring-3
caller together (docs/design/errno-design.md's leftover section records what
the flip found, including tolibc wrappers that had been quietly
POSIX-inverted). This is the same rule the plan set for itself: alter
only what a syscall REPORTS, never what it does.

## Six filesystem syscalls, and what each refusal is allowed to say

`SYS_MKDIR`, `SYS_RENAME`, `SYS_TRUNCATE`, `SYS_STAT`, `SYS_LINK` and
`SYS_SYNC` (2026-08-19). Every one is a single `fs.h` call that already
existed -- the kernel could do all of this and ring 3 simply had no way
to ask, which is why the kernel shell's filesystem commands could not
become programs.

**The handlers check what they CAN distinguish before falling back.**
`fs_mkdir()` returns one 0 for "already exists", "no parent" and "the
disk refused", so the handler tests existence itself and reports
`-EEXIST` rather than collapsing three reasons into `-EIO`. That is the
whole point of `abi/errno.h`: `/bin/mkdir` printing "file exists" and
"no such file or directory" as different sentences is the difference
between a usable command and one that says `-1`.

Four codes were added to serve them, each genuinely distinguished by a
handler rather than because POSIX has a name for it: `ENOTDIR` (`chdir`
onto a file, which is not the same as `chdir` onto nothing), `EISDIR`
(truncate or hardlink a directory), `ERANGE` (`getcwd` into too small a
buffer) and `ENAMETOOLONG` (the one path failure that says nothing
about the filesystem -- the file may well exist, this kernel just
cannot name it).

**`getcwd` refuses rather than truncating.** A shortened path names a
different directory; it is not a shorter answer to the same question.
Same reasoning as `kernel/lib/`'s rule that a formatter which does not
fit its buffer writes nothing.

**`SYS_SYNC` returns a COUNT, not a status.** With a write-back cache in
front of the disk, a write that returned success can be refused later,
at the flush -- and "the flush failed and your data is still only in
RAM" is the one disk answer a caller must not read as success. Zero is a
real answer (nothing was pending), which is exactly why a bare ok/failed
would not do.

**`SYS_STAT` is deliberately not POSIX's `struct stat`.** There are no
modes, owners, devices or link counts to put in one, and a struct full
of zeroed fields invites a caller to believe them. Its timestamps are
`struct rtc_time` for the same reason `struct dirent`'s are: the epoch
shape is kernel-internal (`fs.h`'s `fs_stat_info`) and is converted back
to civil time at the boundary.

## Three words for system state: fact, setting, tunable

Fixed as project vocabulary on 2026-08-19, while designing the query
registry. Defined once in `docs/reference/settings-and-queries.md`'s "The
vocabulary"; this entry is why those three and not others.

**The problem a name solves here is telling apart things that look
alike at the call site.** `mem_free` and `font_size` are both "a named
value the system knows", both addressed as `namespace.name`, and both
readable with one call -- and they behave completely differently.
One is computed on every read and has no stored form; the other has a
file behind it, survives a reboot, and can be reset to a default. A
single word for both invites exactly the API that has to explain, per
value, which one you are holding.

**Why "fact" rather than "property" or "metric".** *Property* implies
something the object HAS and could in principle set; the whole point is
that nothing can. *Metric* implies a measurement over time -- fine for
`mem_free`, wrong for the process list or a PCI device, which are half
of them. *Fact* carries neither implication and reads correctly for a
scalar and for a list.

**Why "tunable" is a kind of setting rather than a third thing.** It
differs from an ordinary setting only in what its `apply` touches: a
live kernel variable as well as a file. Giving it its own registry
would mean three mechanisms and three places to keep the `(namespace,
name)` addressing consistent, to express one extra behaviour that
`struct setting` already has a slot for. The word still earns its keep,
because "setting" alone does not tell a reader whether changing it does
anything before the next boot -- which is the first question anybody
asks about a kernel knob. Same split sysctl makes: `/etc/sysctl.conf`
persists, `sysctl -w` writes live, and both are the same names.

**Why a fact is not a setting with the write refused.** This was the
tempting simplification -- one registry, a read-only flag, `config
list` showing everything. Two things break. The setting registry's
value is answering "what can I change?", which is what GENERATES
Control Panel; two hundred read-only counters in that list bury the ten
real settings, and Control Panel would have to start filtering a list
it currently trusts wholesale. And a fact has no stored form at all, so
`config unset` and `config diff` -- both of which compare live against
file -- have nothing to operate on. A flag would have to disable half
the command's verbs per row, which is a registry wearing two shapes.

## Kernel state is a QUERY SYSCALL, not a `/proc`

Built 2026-08-19 as stage 0 of `docs/design/query-design.md`, which has the
full staging. This entry is the decision.

`/proc` is the obvious answer and is wrong here for three reasons that
get worse in order. It needs a MOUNT TABLE that does not exist --
`vfs.c` holds one global `struct fs_ops *`, chosen by probing the disk,
so a second filesystem mounted at a path is the "Real mount points"
milestone, taken on in order to print `mem_free`. It INVERTS A
DEPENDENCY: diagnostics would sit on top of storage, so a machine whose
disk failed to mount loses its introspection at exactly the moment
somebody needs it, and `dmesg` explaining why the mount failed must not
itself be a file. And its ABI would be TEXT, which every consumer
re-parses -- the rule `uui_table` already states (it cannot sort the
text it draws), and it costs real features: a Task Manager that graphs
memory needs a number.

Linux is the only mainstream system that made this a filesystem.
Windows uses `NtQuerySystemInformation(class, buf, len, &returned)`;
macOS and the BSDs use `sysctl(mib[], ...)`. Both are syscalls. The
filesystem is the outlier, and it is the one shape this kernel cannot
cheaply afford.

**What was already here** is most of the NT shape without the name:
`SYS_SYSINFO`, `SYS_PROC_INFO`, `SYS_PCI_INFO` and `SYS_CPU_INFO` are
four syscalls that are each ONE information class, each with its own
number, struct and handler. The number grows by one per fact -- the
growth `tools/checks/check_dispatch.py` exists to notice -- and not one of them
can answer "what facts exist?", which is what `config` needs in order to
read a fact at all.

**Why a registry rather than a switch.** A provider registers from the
subsystem that owns the numbers, the way a `display_driver`, a
`block_device`, a `clocksource` and a `struct setting` already do.
Adding a fact is a struct in `abi/`, a provider, and a registration; no
central table, no init call to forget. A duplicate class is REFUSED
rather than resolved first- or last-wins, because either would make the
answer depend on link order.

**Class 0 is the registry describing itself**, and that is not
decoration. It means a program needs to know exactly one number to
discover every other class -- and it gives the LIST path (`count`,
`index`, the walk) a real caller from the first commit, rather than
leaving it an unvalidated half. This project's standing rule is that a
seam with one implementation has not been tested; a registry whose only
provider is a scalar would have shipped exactly that.

**`len` is the version tolerance, and it is why the message carries a
length at all.** The kernel writes `min(len, record)` and reports how
much in `returned`, so a record that GAINS a field does not break a
binary built against the shorter one. The rule that makes it work:
existing fields never move and never change meaning -- growth is
append-only. Same contract as `NtQuerySystemInformation`'s returned
length.

## `config get` reads facts, and named fields are how

A record has several fields, so `config get mem.frame.free` needs a way
to name one -- without it a fact has no flat name at all and nothing
could read a single value or list facts beside settings.

`struct query_field` (name, type, offset) declares them, and
`QUERY_FIELD()` derives the offset from the struct member so nobody
maintains a number. **The offsets never cross the syscall boundary**:
ring 3 sends a name and gets back a value and a type, which is what
keeps a record free to grow append-only and stops a bad offset arriving
from userland. Every field is 64 bits, so the reader copies eight bytes
and has no per-type switch that could disagree with a declared width.

**A LIST class deliberately has no field table.** `config get
providers.anything` answers `-ENOTSUP`, which is a DIFFERENT answer from
`-ENOENT`: the class exists and is a table, so the message sends the
reader to a tool that can show one instead of leaving them hunting for a
typo they did not make. The alternative -- `proc.3.name` -- is sysctl's
worst corner: an index baked into a name shifts as the list changes, so
the same string means a different process a second later. Linux keeps
processes out of sysctl entirely and reaches them through `/proc/<pid>/`.

**A setting wins over a fact of the same name.** None can collide today
(the registries are separate and nothing checks across them), but
resolving settings first means `config get` and `config set` can never
be talking about different objects.

**And the answer is LABELLED.** A fact prints as read-only kernel state
rather than in the shape a setting prints in, because the two have
different lifetimes: a setting survives a reboot and a fact does not
EXIST between them. A reader who cannot tell which they just read has
been told something misleading, however correct the number is.

## `lseek` made an fd's position mean something writes had been ignoring

`SYS_LSEEK`, `SYS_FSTAT` and `SYS_O_APPEND` landed together as Stage 0
of `docs/design/libc-design.md`, and adding the first one forced a change to
the second-oldest assumption in the fd table.

**A write to a file fd used to append unconditionally.** `struct
open_file` carried an `offset` maintained by the READ path only, and
`sys_do_write_file()` deliberately ignored it -- its comment said so,
and the reasoning was sound at the time: making writes honour it would
have changed what every existing caller did, which was a separate
change from the truncation fix being made that day.

`lseek` is that separate change arriving. A position that one half of
the interface ignores is not a position, and "seek, then write" is not a
thing that can be bolted onto an fd whose writes always go to the end.
So the position is now shared by reads and writes, as POSIX has it, and
`SYS_O_APPEND` is how a caller asks for the old behaviour.

**What made this safe to do rather than a flag day**: almost everything
that opens for writing here passes `SYS_O_TRUNC`, and position 0 of an
emptied file IS its end -- so those callers changed behaviour by exactly
nothing. Auditing the rest found ONE real caller relying on the old
silence: the shell's `>>`, which had been getting appending by not
asking for it. It asks now, and that is what finally makes `>` and `>>`
different operations rather than the same operation with a truncate in
front of one of them.

**`isatty` is a FLAG, not a syscall.** `SYS_FSTAT` fills the same
`struct sys_stat` the path-keyed `SYS_STAT` does -- one struct, as in
POSIX, rather than a second one meaning almost the same thing -- and
what an fd adds is `SYS_STAT_TTY` and `SYS_STAT_SEEKABLE` in the
existing `flags` word. Flags rather than new struct fields because a
bare `is_tty` member would mean nothing for a path stat, which is
exactly the "a struct full of zeroed fields invites a caller to believe
them" hazard that struct's own comment warns about; a flag that is
simply not set reads correctly for both callers. And a dedicated
`SYS_ISATTY` would have been a syscall returning a single bit that the
very next thing stdio wants (a size, to pick a buffer) makes redundant.

Linux and NT both have the fd-keyed and path-keyed stat share a
structure for the same reason, and both spell "this stream has no
position" as `ESPIPE` -- a name that mentions pipes only because a pipe
was the first unseekable thing, and which a libc's `fseek()` turns
straight into the errno a program expects.

**A bug fell out of the audit.** `SYS_OPEN` tested existence by
`fs_read()`-ing the whole file, which cost a full read on every open
and, worse, reported `-ENOENT` for any file too large for the staging
buffer -- `fs_read()` returns NULL for "cannot load this whole" exactly
as it does for "not there". Nothing had noticed because nothing opened a
large file; a libc does immediately. It asks `fs_exists()` now.

## The kernel log leaves ring 0 as byte slices with absolute offsets, not as lines or a device

`dmesg` was a ring-0 shell builtin long after `ps`, `meminfo`, `kstack`,
`heap`, `ata` and `parttable` had become `/bin` programs, and not
because nobody got to it: the log had no way out of the kernel.
`klog_dump()` streams into a callback, which is the right shape for a
console pager and the wrong shape for a syscall, which must fill a
caller's buffer and return. So the command stayed in ring 0, and at a
`$` prompt — a Terminal window, the one place a person actually reads a
log — it resolved to a `/bin` lookup, found nothing, and failed.

**Why a query class and not a device.** Linux exposes the log as
`/dev/kmsg`: a character device, one record per `read()`, each carrying
a sequence number so a reader can tell that records aged out. FreeBSD
exposes the same ring through the `kern.msgbuf` **sysctl** — its general
introspection registry — instead. The second shape is the one that ports
here. There is no mount table, and `docs/design/query-design.md` is explicit
that `SYS_QUERY` is deliberately not `/proc`; a device node would need
infrastructure that does not exist in order to buy nothing the registry
does not already give. `api/query.h`'s opening argument applies directly:
a syscall per information class grows the syscall number by one per fact
and leaves nothing able to answer "what facts exist?".

**Why bytes and not lines.** A record per line is tidier to describe and
is what `/dev/kmsg` does. It would also cost a scan of the ring per
record — `klog.c` stores bytes and a line has no index, so filling record
N means finding the Nth newline: O(n) each, O(n²) to walk. And a line
longer than a record would still have to be split, so the tidiness would
not even be complete. A reader writing bytes to stdout does not care
where the boundaries fall.

**The absolute offset is the whole design.** Every slice reports where
its first byte came from, counted from the first byte ever logged rather
than from a position in the ring. The ring overwrites its oldest bytes
while a reader walks it, so a reader indexing by ring position would
silently re-read or skip whatever moved — and the result would look like
a valid log. With absolute offsets, a gap between one slice's end and
the next one's start is detectable, and `/bin/dmesg` prints it where it
happened. That is what `/dev/kmsg`'s sequence numbers are for, and Linux
prints a `-` for the same event. A log that silently splices two eras
together is worse than one with a hole in it, because only the second
kind can be noticed.

**The ring-0 copy became `rescue dmesg`,** which stretches that set's
stated rule. `rescue` is nominally "the commands you would need to put
`/bin` BACK", which is why `strace` went to `/bin` and not there. The
argument for the exception is that `shell_rescue.c`'s own opening says
its job is DIAGNOSIS, and a machine whose `/bin` will not load is exactly
a machine that cannot run `/bin/dmesg` to find out why. It costs one
table row and no second implementation — the ring-0 pager already
existed. It ignores its arguments rather than refusing them, because the
flags belong to the `/bin` program and this is the copy reached for when
`/bin` is what is broken.

**Pagination did not come along.** The builtin drew `-- more --` and
blocked on a keystroke, which meant it could not run inside a GUI
callback and carried a branch to detect that. `dmesg | less` pages it
with code that already works, which is what the rule against a builtin
shadowing a `/bin` program that does more is for. `--follow` polls at
200 ms rather than blocking, because a fact in this registry is computed
on every read and has no stored form to wait on.

## A service's stdout goes to a second log ring, addressed by sequence, and a spawn names it with a sentinel

The kernel ring holds a few hundred lines, and on 2026-09-06 a driver
polling a device that had gone away logged a line a second and flushed a
laptop's whole boot log — the boot that mattered could not be diagnosed
at all. `logd` and `/var/log/saunaos.log` were the answer to keeping it.
This is the second half: attributing what a **program** said, so
`log -u netd` means what it says.

**Why a second ring rather than more klog.** The obvious move is to have
a service's stdout call `klog_write()` with its name prefixed, and it is
wrong for the reason the file exists: a chatty program could then evict
kernel evidence, which is exactly the failure being fixed. systemd's
journal merges kernel and userspace into one store and gets away with it
because the store is on disk and large; SaunaOS's is 64 records of `.bss`
in front of a one-second poll. Two rings mean a program flooding its own
ring costs only its own lines. Linux draws the same line the other way —
`/dev/kmsg` accepts writes from userspace — and SaunaOS deliberately
differs, because a kernel ring nothing can flood is worth more here than
one stream.

**Why records and not bytes.** `QUERY_KLOG` hands out byte slices because
a kernel line is already prefixed with its subsystem and nothing needs to
attribute it afterwards (see the entry above). Application output is the
opposite: the text is whatever the program printed and the useful fact is
*who*. A tag per byte slice would be a lie the moment two processes wrote
in the same slice, so the ring stores one record per write, each carrying
its writer.

**One write is one record, and the reader joins them.** The first cut of
this assumed `stdio` line-buffering made a record a line in practice.
That was wrong, and real hardware showed it within a boot: `cmd_fail_err()`
in `base/cmd.h` sends five separate `sys_print()` calls, so `netd`'s one
DHCP failure arrived in `/var/log` as five lines. Thirty-five files here
write through `sys_print` chains that bypass `stdio` entirely —
`service.c` has 21 calls, `meminfo.c` 19 — so fragments are the common
case, not the corner.

The fix is one bit, not a buffer. Stripping the trailing newline destroys
the only evidence that a write finished a line, so each record now
RECORDS it (`eol`), and `logd` joins fragments per tag until one carries
it. The buffer lives in ring 3, where `logd` already reassembles the
kernel's byte stream; the kernel would need one per open descriptor to
hold the same state, which is what makes ring 3 the right side of the
boundary for it.

**Per TAG, not by arrival**: two processes interleave freely in one ring,
so joining whatever arrived next would splice one program's line into
another's. For the same reason a write of nothing but a newline closes
only the SAME writer's pending fragment — handing one program's
terminator to another's half-line is the exact bug the tag exists to make
impossible.

**The tag is the KERNEL's, not the caller's.** `sys_write()` reads the
writing process's name out of its scheduler slot. A tag passed in would
be a tag a program could forge, and the entire value of `log -u toywm` is
that it cannot be. It costs the truncation from `PROC_NAME_MAX` (24) to
`APPLOG_TAG_MAX` (16), which is a real limit and is cheap next to a
forgeable one.

**The sequence is the interface**, the same call `QUERY_KLOG`'s absolute
offset makes: a reader compares the sequence it wants against the
`oldest` every record reports, so records lost to the ring moving are
*visible* rather than silent, and `logd` writes a line saying how many.
`applog_get()` re-checks the sequence against the record after the bound
check, because the kernel is preemptible and the slot can be overwritten
between the two — handing back a newer record wearing an older sequence
would be worse than reporting the gap, since nothing downstream could
ever notice.

**`SPAWN_FD_LOG` is a sentinel, not an fd**, and that is what makes
per-service logging cost nothing. The alternative is a pipe per service
with `logd` reading them, which is what a Unix-shaped answer looks like
and is unaffordable here: `PIPE_MAX` is 8 **kernel-wide** against six
services, so it would leave the shell unable to run `ls | grep`. A
sentinel needs no resource, cannot fill, and cannot block its writer —
which a pipe to a stalled reader does, and a service blocked on its own
log output is a worse failure than losing the line. systemd solves the
same problem with a socket per unit; that needs a socket type and a
per-unit connection this system has no reason to build yet.

**The trap the sentinel introduced**, and it cost a red test to find:
`sys_spawn()` guarded its stdout handling with `if (stdout_fd >= 0)`, so
`SPAWN_FD_LOG` (-2) fell through to "the console" with nothing refused
and nothing logged. The test is `!= -1` now — `-1` is the only value
meaning the console, and every other negative is a sentinel or a mistake,
so an unknown one is refused rather than silently reinterpreted.

**`StandardOutput=` and its one exception.** A service's output goes to
the log by default, which is systemd's default (`StandardOutput=journal`)
and for the same reason: once a compositor owns the screen there is no
console anybody is reading. `StandardOutput=inherit` is the opt-out, and
`tosh` is the only descriptor carrying it — an interactive shell whose
prompt went to a log file would answer nothing.

## Log levels arrive in-band, and are stored as text in the timestamp

Adding a severity to the kernel log ran into a number before it ran into
a design: there are ~940 `klog_printf`/`klog_write` call sites across 117
files. Any shape needing a per-site edit — a level parameter, a
`klog_err()` family replacing the calls — meant touching all of them to
supply a value that only a few dozen actually have. So the question was
never "what is the tidiest signature", it was "what can arrive without a
sweep".

**Linux answers that with an in-band prefix**, and it answers it for the
same reason: `KERN_ERR` expands to `"\001" "3"` on the front of the
format string, `vprintk` strips it, and a call with no prefix is
`KERN_DEFAULT`. That is the only construction where an unmarked call
keeps working unchanged, which is the whole requirement. SaunaOS copies
it, including the numbers, so `<3>` means here what it means in anyone's
`dmesg`.

**Where it goes afterwards is the part that differs.** Linux's log has
been a record ring since the structured-printk rewrite in 3.5, with the
level as a 3-bit field; SaunaOS's `klog` stores BYTES, and making it
records would change `QUERY_KLOG`'s ABI, `dmesg`, `logd` and
`crash_report.c` together — a session's work before a single level was
useful. The cheaper option that is not merely cheaper: put it in the
ring's own **timestamp**. That text (`[7.03] `) is already written by
`klog_write_timestamp()` into the buffer only and has never reached
COM1, so a level living beside it costs no ABI, leaves `serial.log`
byte-identical for every harness that parses it, and makes the level
visible to every reader that can already read the log — `grep '<3>'
/var/log/saunaos.log` works, and `cat` remains a working reader, which is
the property `logd`'s own design note protects. The cost is ~4 bytes per
line of a 16 KB ring and a marker readers must hide; `dmesg` and `log`
hide it by default, as util-linux does, and show it for `--raw`.

**The threshold gates the console and never the ring**, which is also
Linux's split (`console_loglevel` versus what `/dev/kmsg` still holds).
It matters more here than it does there: this project has already lost a
laptop's entire boot log to a driver logging once a second, and the fix
for that class is a level on the chatter plus a quiet console — a
threshold that dropped bytes from the ring would be deleting the
evidence the ring exists to keep.

**A stray marker is stripped rather than stored.** A line here is often
built from several writes — `ata.c`'s DMA failure line is six — so a
level put on the second fragment is an easy mistake, and one that would
otherwise write a raw `\001` into the log. `klog_write()` takes a marker
off wherever a write begins and only lets it change the level at a line
start: the worst case is a level that quietly does not apply, instead of
a corrupted line. Seven such fragments existed in the first sweep and
were moved onto their line's opening write; the rule is what makes the
eighth harmless.

## The settings generation starts at 1, so 0 can mean "never asked"

Every cache holder that watches the settings registry keeps its own
seen-generation in a `static uint32_t`, which zero-initialises, and
early-outs when the registry's counter matches it. The counter also
started at 0, so on a fresh boot the first poll compared EQUAL and the
holder never adopted anything -- it sat on its compiled-in defaults
until some unrelated setting happened to move the counter.

That is not a theoretical gap. `desktop.shadows=off` and
`desktop.animations=off` were being ignored on every boot: the file on
disk said off, the desktop drew shadows, and changing any setting in
Control Panel made them correct until the next reboot. `wm_idle`,
`wm_tray` and the tray popups share the shape and had the same latent
bug.

`cursor_theme.c` was the one that worked, because it has an
`cursor_theme_init()` that adopts unconditionally at startup. That is
the other possible fix, and it was rejected as the PRIMARY one: it
cures the instances, and the next poller written to the obvious shape
breaks again in a way that is invisible until someone reboots with a
non-default setting.

So the invariant moved into the counter instead: a real generation is
never 0, and 0 is reserved for "never asked". One line, and every
present and future poller of this shape adopts on its first poll.
`wm_setting_generation()` also returns 0 when the syscall fails, which
now means a failure re-reads rather than silently keeping stale values
-- the safe direction for a config cache.

Linux's sysctl and GSettings both avoid the question by pushing change
notifications rather than having readers poll a counter; a poll was
kept here because the compositor already runs a loop and a push would
need a subscription mechanism the registry does not have.

## The fd tables grow, and "address spaces that may hold fds" is not a number

Three fixed arrays bounded the whole system: 32 open-file DESCRIPTIONS,
16 descriptors per address space, and 24 ADDRESS SPACES that could hold
fds at all. On a 1080p desktop that last one bound first. Every app is
an address space, so about a dozen services plus ten windows filled it,
and the desktop then could not open anything -- not a file, not a
window, not a shell. It presented as the machine being "slow" with the
CPU idle, RAM free and 22 of 64 process slots used, which is why it was
read as a performance problem for some time.

The tell was that closing windows did not always help and the count
that mattered was PIDs, not windows.

**What Linux and NT do.** Linux hangs a `struct fdtable` off the
process and doubles it on demand from 64; `struct file` comes from a
slab with no table at all. The ceilings are `RLIMIT_NOFILE` per process
and `fs.file-max` globally, the latter computed from RAM at boot. NT
grows a three-level sparse handle table per process, bounded by pool
quota. Both grow on demand and keep a high ceiling. Neither has
anything resembling FD_SPACE_MAX, because the table lives WITH the
process and the question never arises.

So here: descriptions are allocated one at a time behind a pointer
table that doubles, a descriptor table is allocated per live address
space, and the ceilings are what remain, for the reason `fs.file-max`
exists, so one runaway process cannot spend the kernel heap -- 1024
descriptions and 256 descriptors when written, sized from RAM since
2026-10-28 ("Kernel limits are sized from RAM, not settings or
rlimits"), with the descriptor table growing too. The fd-space table grows to the
process limit plus a few rather than a picked number: an address space
that holds fds belongs to a process, plus the legacy `run` loader.

**Why still keyed by CR3, and not moved into the process slot.** That
was the tempting version and it breaks the legacy loader, which has no
scheduler slot and therefore no pid -- the trap `SYS_SBRK` documents.
CR3 is the identifier every path has. What went away is the fixed
COUNT, which is what actually bound.

**Why descriptions are individually allocated rather than one grown
array.** A grown array moves, and `fd_get()` hands callers a
`struct open_file *` that some of them hold across an allocation --
`sys_accept()` does. Growing a table of POINTERS leaves the
descriptions where they are. The mmap region list learned the other
way round in the same session: there the array moved under a held
pointer and corrupted the kernel heap.

## A description carries an ops pointer, not a kind

`struct open_file` has `const struct fd_ops *ops` where it had
`enum fd_kind kind`, and `sys_read()`/`sys_write()`/`lseek`/`fstat`/
close dispatch through it. Each kind's table lives with the subsystem
that owns the stream: `file_fd_ops` in `kernel/fs/fs_syscalls.c`, the
pipe ends' in `pipe.c`, `socket_fd_ops` in `kernel/net/net_syscalls.c`,
the terminals' in `kernel/tty/tty_fd.c`, the logs' in
`kernel/core/log_fd.c`, `shm_fd_ops` in `shm.c`.

**The obvious way was the one the code had**: an enum, and a `switch
(f->kind)` in each of read, write, close, fstat, lseek and `fd_tty()`,
with every kind's I/O in `syscall_fd.c`. It held while there were three
kinds and stopped holding at eleven. A new kind had to find five or more
switches, and missing one did not fail to compile -- it fell through a
`default:` into EBADF. That is how the app log once shipped logging
nothing.

**Why a pointer and not a table indexed by the enum.** Indexing
`fd_ops_of[f->kind]` would have been the smaller diff and kept every
`kind ==` test elsewhere valid. It was declined because the enum is the
part that does not scale: every kind still has to be named in one
central header, so a driver cannot define a stream in its own file.
Linux's `f_op` and NT's `DriverObject->MajorFunction` both put the
dispatch table's ADDRESS on the object for exactly this reason -- a
`/dev` node or a driver-as-a-process (`docs/design/umdf-design.md`) supplies its
ops without touching the descriptor layer. "Which kind is this" is then
asked by identity, `f->ops == &pipe_write_fd_ops`, which is what Linux's
`get_pipe_info()` does with `f_op == &pipefifo_fops`.

**What the table deliberately does not have.** No `poll` op, because
nothing would call it: there is no `poll()`/`select()`, and the slot
arrives with the syscall that needs it. And the ops do not change how
anything blocks. `read`/`write` return 1 when they PARKED the caller --
NT's STATUS_PENDING, the wake writes RAX -- which is the contract the
`sys_do_*` helpers already had, so each op keeps its own check-and-park
under the preemption guard rather than having one imposed.

## A file a release stops shipping is removed -- by dpkg's rule, not by mirroring

System Update keeps the manifest it last applied and, on the next run,
removes what that listed and the new one does not -- **only if the file
still has the crc it was shipped with**, and only in the managed trees.
That is dpkg's and rpm's shape (a package's recorded file list; an
edited conffile kept, rpm's `.rpmsave`), and the reason is what it
cannot do: delete a file nobody shipped, or one the owner edited.

The obvious alternative, MIRRORING the shipped directories (delete
whatever in `/bin` or `/etc/settings.d` the manifest lacks), was
declined because it deletes the owner's own additions -- a screensaver
dropped in, a settings declaration written by hand. An explicit
"obsolete" list per release was declined because it needs somebody to
remember to write it, which is exactly the step that was missed when
`desktop.week_start` was retired and lingered on the laptop.

The old objection -- deleting on the strength of an unauthenticated list
promises more than updating -- does not survive the rule: a hostile
manifest can only remove files an earlier manifest delivered and nobody
touched, which it could already have replaced with anything. A stale
LIBRARY waits for the boot like a changed one (`-<path>` in
`/var/lib/update/pending`), because a process may still map it.

## A shipped change to /etc replaces an unedited file -- dpkg's conffile rule

`/etc` and `/home` were NEW-ONLY: installed when absent, never touched
after. That kept the owner's edits safe and made every later change to
a shipped `/etc` file unreachable: the scheduling-class work gave
`/etc/services.d/toywm` two new lines (2026-10-10), and every machine
that already had the file updated to a kernel with realtime classes and
a compositor that never asked for one.

**What real systems do.** dpkg replaces an unedited conffile silently
and, for an edited one, asks -- or keeps the owner's and writes the
package's as `.dpkg-dist`. rpm's `%config(noreplace)` keeps the owner's
and writes `.rpmnew`. systemd avoids the question for units with a
split: vendor units in `/usr/lib/systemd/system`, always replaced, and
the owner's overrides in `/etc`.

**What SaunaOS does: dpkg's rule, with the record it already keeps.**
The manifest last applied (`/var/lib/update/installed`, the stale-file
rule's file list) says what crc each `/etc` file was SHIPPED with. A
changed file still carrying that crc is replaced; one that does not is
kept and said so, and the shipped version goes to
`/var/lib/update/new<path>`. Not beside it: init loads every file in
`/etc/services.d` and settings every one in `/etc/settings.d`, so an
rpm-style `.rpmnew` there would load twice. No record means no way to
tell an edit, so the safe answer -- keep -- is taken. The systemd split
was declined: it fixes services only, and changes init, the layout
check and every descriptor's home to do it, where this fixes every
shipped `/etc` file with a change to the one client.

## An update that touches a library or the kernel is applied BY THE KERNEL, at the next boot

**The problem.** `/bin/update` (and the System Update window) replace
files on a running machine. An EXECUTABLE is safe to replace live:
`elf_load()` copies its segments, so a running process holds no reference
to its file. A LIBRARY is not: `ld-toy.so` maps `/lib/*.so` through
file-backed mmap regions, and a region names a PATH
(`struct mmap_region.path`), faulting pages in on first touch. Replace
`/lib/libc.so` -- by any method, atomic or not -- and every running
process reads its untouched pages from the new build. Nothing reports
it; a process simply runs two builds of libc at once.

**What real systems do.** Linux avoids it by construction: a mapping
pins the INODE, and a rename over the file leaves the old inode alive
until the last mapping goes. dnf and apt then replace live and rely on
that. Windows cannot replace an in-use DLL at all, so Windows Update
records the rename in `PendingFileRenameOperations` and `smss` performs
it at the next boot, before anything maps the file; systemd's offline
updates (GNOME Software, PackageKit) reboot into `system-update.target`
for the same reason.

**What SaunaOS does.** Windows' shape, because it needs nothing new from
the VM layer: a set with no `/lib` file and no kernel is installed live;
any other set is downloaded and verified to `<path>.upd`, its targets are
listed in `/var/lib/update/pending`, and `fs_apply_pending_replacements()`
renames them into place in `kernel_main()` after `INIT_FS` and before
`INIT_CONFIG` and init. The KERNEL does it, not init, because after the
reboot the kernel is the one component certain to be the new build --
init is itself a file the list may be replacing, and an old static init
running on a new kernel is exactly the mismatch the reboot exists to
avoid. The kernel is in the rule for the same reason: a new kernel may
change an ABI the new userland already assumes, so kernel and userland
switch at the same reboot.

**The list names targets only** (the source is always the target plus
`.upd`), so it cannot be used to move an arbitrary file; and it is
idempotent (a target with no `.upd` left was done by a boot that lost
power), so a power cut during the apply is finished by the next boot.

**Revisit when** mmap regions pin an inode rather than naming a path --
the Linux answer, which would let a library update apply live. That is a
change to rename, delete and the fault path together, and this feature
did not need it.

## Pipes, sockets and TCP blocks grow on demand, and a freed one is kept

Each was a fixed array of eight, machine-wide: eight pipes shared by
every shell pipeline and daemon, eight sockets, eight TCP connections.
Since 2026-10-07 all three live in `kslots` (`kernel/lib/kslots.c`), a
table of separately allocated objects addressed by a small stable
index, which an fd stores. The maintainer chose one shared helper over
three hand-grown arrays, and no machine-wide ceiling: the heap and each
process's fd table are the limits.

**A freed slot's memory is kept and reused, never returned.** The fixed
tables had a property nobody had written down: a closed socket's memory
stayed valid, so `net_poll()` preempted while delivering to it read a
dead socket rather than freed memory. Freeing on close would have turned
that into a use-after-free with no test able to see it. So the table
sits at its high-water mark, as a slab cache that never shrinks does --
twenty pipes once open are 80 KiB the heap does not get back.

**An object never moves**, because each is its own allocation: a pipe's
address is its wait channel, and `net_sock_accept()` holds a listener
across the allocation of the new socket. **The index arrays grow by
publishing the new array before the new capacity, and the old arrays
are not freed** (under twice the final size together), so a reader
preempted between loading the array and indexing it never touches freed
memory. Linux's equivalent is `idr`/`xarray` with RCU; this is the same
shape with "never free" standing in for the grace period.

## System calls enter through SYSCALL; `int 0x80` is retired

**`int 0x80` RETIRED 2026-10-17.** It was kept as a fallback for
binaries built before this entry, and a day later nothing in the tree
executed it but a benchmark and one register test -- System Update
replaces `/bin`, `/lib` and `/tests` together, so no installed program
needs it. Its DPL-3 gate was one more door ring 3 could open into the
kernel (Linux's `ia32_emulation=0` closes the same one), so the gate
and its `isr128` stub are gone. A stray `int $0x80` now faults on the
empty IDT slot, error code 0x402, and the crash report names it rather
than leaving a bare "Segment not present" (`idt.c`'s
`INT80_FAULT_CODE`, `/tests/int80_test` under `faulttest_run.py`).
Vector 128 lives on as `isr_dispatch()`'s number for a syscall, pushed
by `syscall_entry.asm`. What follows is the entry as it was decided
the day before, with both instructions accepted.

Until 2026-10-16 every system call was `int $0x80`: an interrupt gate,
the CPU's full interrupt delivery on the way in and an `iretq` out.
Ring 3 now uses the `syscall` instruction, and the kernel still accepts
`int $0x80`.

**What real systems do.** Linux on x86-64 enters through `syscall`
(`entry_SYSCALL_64`) and keeps `int 0x80` only for 32-bit binaries;
Windows x64 uses `syscall` too. `sysenter` is no option for 64-bit code
on AMD CPUs. Linux builds the same `pt_regs` an interrupt would, so
signals and ptrace never ask how a call came in, and it leaves through
`sysret` only when that frame is still what `syscall` made -- RCX ==
RIP, R11 == RFLAGS, a canonical RIP, user selectors, no TF/RF --
falling back to `iret` otherwise. NMI, #DB and #MC run on IST stacks,
because for a few instructions at each end the kernel is on the user's
stack.

**What SaunaOS does: Linux's shape, one CPU's worth of it.**
- **One frame for both entries** (`kernel/arch/x86_64/syscall_entry.asm`):
  ss, rsp, rflags, cs, rip, error 0, vector 128 and the fifteen registers
  in `isr_common`'s order, then the same `isr_dispatch()`. Signal
  delivery, restarts (both instructions are two bytes:
  `SYSCALL_INSN_LEN`), exec, strace and the crash report are unchanged,
  and a context switched away inside a call returns through whichever
  entry's tail it came in by.
- **SYSRET under Linux's conditions, iretq otherwise.** A frame something
  rewrote -- a signal, sigreturn, exec, a restart's rewind -- fails
  RCX == RIP and goes out through `isr_resume_frame`. The canonical check
  is the user half (RIP below 2^47), which also closes Intel's SYSRET
  #GP-in-ring-0 (CVE-2012-0217).
- **The kernel stack comes from this core's TSS.RSP0**, which the
  scheduler already sets per process; the user RSP waits in a scratch
  word for two instructions. Both live in the core's `struct cpu`,
  reached through `swapgs` and GS.base since SMP stage 3 (2026-11-19,
  `docs/design/smp-design.md`) -- Linux's shape.
- **FMASK clears IF, TF, DF, AC and NT.** IF keeps the `0xEE` gate's
  rule -- IF clear for the whole call -- so the two entries cannot
  differ in what may preempt a call. **Only NMI moves to an IST stack**:
  with TF masked nothing single-steps the window, and #MC is not enabled.
- **No run-time choice and no boot word.** Every x86-64 CPU has SYSCALL,
  so an indirect call per syscall would buy a fallback nothing needs;
  `int $0x80` staying accepted is the fallback for old binaries.

**Measured 2026-10-16**, KVM, `/tests/syscall_bench` (a million
`getpid`s through each instruction in one process, two runs): `int 0x80`
710-851 ns, 2555-3065 cycles; `syscall` 267-355 ns, 961-1277 cycles --
2.4-2.7x. About a thousand cycles is still several times Linux's; what
is left is `isr_dispatch()`'s own work on every trap, not the entry.

## Per-process I/O is counted twice: what reached a disk, and what a program asked for

`QUERY_PROCIO` is Linux's `/proc/<pid>/io`, always on, and it keeps the
same two kinds Linux does rather than one number, because they answer
different questions. **DISK** (`read_bytes`/`write_bytes`) is charged in
the block layer to whichever process is on the CPU when a transfer
completes, metadata included -- so `/tmp` (ramfs) and a network share cost
nothing, and a `stat()` poller that never `read()`s still shows. **FILE**
(`rchar`/`wchar`) is charged in the file `read()`/`write()` syscalls --
what the program asked for, whatever it cost. Task Manager's Read and
Write columns are the disk kind (iotop's, Resource Monitor's); its details
pane shows both.

**Charged to the LEADER**, so a process's threads add up and a thread
exiting loses nothing; a slot's counters are cleared in `slot_free()`.
With no process on the CPU the charge goes to a kernel bucket, reported as
pid 0. **A deferred journal commit is charged to whoever is running when
it is written** -- under `storage.sync = batched` that is often not the
program that dirtied the data. Linux charges writes at page dirtying for
exactly this reason, which needs a page cache this kernel does not have;
the misattribution is stated in the ABI rather than hidden.

Why not `cachesim -t`'s tables, which already attributed reads by process:
those are bounded heavy-hitter tables that drop light readers and exist
only with the `cachesim` boot word. A column in Task Manager has to be
exact for every process on every boot, which a per-slot counter is.

## The devices under /dev are one table, opened by name and listed by a devfs

Linux serves `/dev/null` and friends from character drivers
(`drivers/char/mem.c`, `random.c`) behind device nodes in a devtmpfs,
which udev then chmods and links. FreeBSD's devfs has no nodes at all: a
synthetic filesystem lists the kernel's devices, and there is no `mknod`.
SaunaOS takes FreeBSD's shape, smaller: **one table**
(`kernel/core/devnodes.c`, `kernel/include/kernel/devnodes.h`) with a row
per device -- its name, its mode, how it opens, whether it is there now --
and two readers of it. `sys_open()` asks it before the filesystem, so a
device opens whatever is mounted; `devfs` (`kernel/fs/devfs.c`), a
read-only nodev mount at `/dev` made at boot, lists and `stat()`s it. A
name that opens is therefore always a name `ls /dev` shows, and a new
device is a row, not a node. No major/minor numbers: nothing here
compares them.

What it held at first (2026-10) was only the name table, and the gaps
that left are why it grew: `stat("/dev/null")` was ENOENT, `ls /dev`
listed nothing, and an open `/dev/null` reported S_IFREG because it is
seekable -- `[ -c /dev/null ]` was false.

**The type is a flag, `SYS_STAT_CHR`**, beside `SYS_STAT_TTY`: set by a
descriptor whose kind has `FD_OPS_CHARDEV` or a `.tty`, and by `stat()`
on a mount whose backend declares `FS_CAP_DEVICES` (devfs alone);
`getdents` says `SYS_DT_CHR` there. libc folds it into `S_IFCHR`. A flag
rather than a type field because `struct sys_stat` keeps its size.

**Permissions are the row's mode, asked as a file's are**
(`fsperm_may_node()`): every device is root's, so `/dev/console`,
`/dev/watchdog` and `/dev/tty1..4` (0600) are root's to open and the rest
(0666) anyone's -- the same answer `stat()` and `ls -l` give. The VTs keep
their own rule on top: opening one is INIT'S ALONE (below).

**Three skip the unveil list** (`DEVNODE_UNVEILED`): `/dev/null`, as
OpenBSD's `pledge_namei()` lets it past unveil -- a sandboxed program's
"discard this" should not need a grant; `/dev/tty`, which OpenBSD lets
past too and which never asked the sandbox before; and `/dev/stdin`/`stdout`/`stderr`, which reach only what the
process already holds. The rest are checked like any path.

**libc still opens `/dev/tty` through `SYS_OPEN_CTTY`**, though the
kernel answers the name now: that call's row asks pledge's `tty` promise,
`open`'s asks `rpath`, and a password prompt pledged to `stdio tty` would
otherwise die on the open (OpenBSD's pledge lets `tty` open it).

**`/dev/stdin`, `stdout` and `stderr` are the SAME description as fd 0,
1 and 2** -- FreeBSD's fdescfs, a dup: a shared offset, and the mode
asked must be one the descriptor has (a pipe's read end will not open for
writing, EACCES), ENXIO when the fd is closed. `stat()` of the name says
a 0666 character device whatever fd 0 is -- `fstat()` of what it opens
tells the truth -- so `[ -f /dev/stdin ]` is false here where Linux's
link would follow to the file. Linux's are symlinks
through `/proc/self/fd`, which REOPEN a file -- a new offset, and
`O_TRUNC` truncating it. A dup was chosen because it needs no path for
the descriptor (a pipe or a socket has none) and does the same for every
kind.

**`/dev/full`** reads zeros and fails every write with ENOSPC, Linux's
device for testing a full disk. **`/dev/console`** is the machine console
(`console_fd_ops`), what tty1 also opens.

**`/dev/tty1`..`/dev/tty4` are the virtual terminals** (2026-11-13), and
opening one is INIT'S ALONE: a VT's keys belong to whoever sits at it,
and only the service manager starts a session there (on Linux, root and
the logged-in user's). A VT that has never been shown answers `ENXIO`,
which is how init asks where a shell is wanted -- `kernel/include/kernel/vt.h`. An open
of a VT no session holds hangs it up and clears it, as getty's
`vhangup()` does: the last session's descriptors then fail as Linux's do.
All four are listed whether or not they have been shown, as Linux lists
tty1..tty63.

**`/dev/watchdog`** (2026-11-15) is listed only while a hardware watchdog
registered, and takes one opener at a time -- Linux's contract, init its
feeder (`kernel/include/kernel/watchdog.h`).

**What it still is not**: a place for disks (`ata0p3` is a name in the
block layer, `docs/decisions/storage.md`), per-pty nodes (`/dev/pts`), or
anything a program can create.

## "Has anything changed?" is a counter in the clock page, and "wake me when it does" a watch on the wakeword

**2026-12-01**, after `pmon_watch.py` counted the idle desktop: ~89 calls
a second on QEMU and ~210 on the ASUS, nearly all of them a loop asking
the same question by name -- fontd reading four settings every 250 ms,
toywm opening privd's beacon on every frame to compare its pid, every
uchan server opening each client's ring by name to see whether it had
died, soundd checking `sound.conf` 50 times a second with nothing
playing.

**Two mechanisms, because they answer different questions.** The
COUNTER is the state: the clock page (`abi/clock_abi.h`), already mapped
read-only into every process for the time, carries `shm_gen` (every
change to the shm namespace -- a named object made, unlinked, granted or
freed, a dead creator's names included) and `setting_gen` (the settings
registry's generation). A loop that wakes anyway -- a compositor frame, a
server's scan, a client's wait timeout, logd's one-second drain -- reads
it with a load (`base/uchange.h`) and does its by-name work only when it
moved. The WATCH is the event: `SETTING_OP_WATCH` bumps the caller's
wakeword on a settings change, as `SYS_DEV_WATCH` does for devices, so a
service with nothing else to do (fontd) sleeps until a setting moves or
a diag request arrives, and reads the counter to tell which.

**Why not only the watch** (Linux's eventfd/pidfd, Windows' process
handle and `RegNotifyChangeKeyValue`): a wake says "something happened",
never what -- a process with one wakeword and several sources needs a
cheap way to tell them apart, which is the counter. And the uchan
liveness checks all run in loops that already wake for other reasons,
so a per-peer exit watch would add a registry and buy nothing; it is on
the roadmap for the first process that must SLEEP until a peer dies.

**Why not only the counter**: a service with nothing else to do would
still wake a few times a second to read it -- free of calls, not of
wakeups, which a laptop pays for.

**Why the clock page and not a page of its own**: NT's
`KUSER_SHARED_DATA` carries its tick count and its system-wide state
side by side; one page every process already maps costs nothing new,
where a second page costs a mapping in every address space. Linux's
vvar holds only time data, and Linux answers the same question with
inotify and netlink instead. The counters are APPENDED and announced by
a bit in `features` rather than a new `version`: a program built
against the old page checks the version exactly, and a bump would have
sent every such program back to the syscall clock.

**The invariant the uchan shortcut rests on**: every answer a scan or a
liveness check computes is read from the namespace, so an unmoved
counter means an unchanged answer -- PROVIDED the kernel moves it on
every change. A grant is one (a ring found before it could not be
mapped), and a dead creator's names are another; missing the second
calls a dead server alive for ever, which `chan_test` checks. A scan
that leaves something for later (a ring not ready, out of memory, a
death `gone` could not hold) forces the next walk itself.

# Roadmap details: Known limitations and papercuts (unscheduled)

The long form of the open items in [roadmap.md](../roadmap.md)'s **Known limitations and papercuts (unscheduled)**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.


## The folder tree's double-click toggle has no automated check

Double-clicking a row in the File Manager's folder tree expands or
collapses it (`files.c`'s `ID_TREE` handler), which is Explorer's and
Dolphin's behaviour and a far bigger target than the expander triangle.
The BEHAVIOUR is built; the check is not, and here is what the attempt
found so the next session does not re-derive it.

**The window is the desktop's double-click time plus 60 ticks of
slack, and the slack is measured.** The first click of the pair
navigates a pane -- which lists a directory and relayouts the window --
and the second click is not looked at until that frame is done.
Instrumented gaps between the two `on_widget` calls were 61-90 ticks in
the emulator against the fileview's cheap two, and `g_tree_click_tick`
is taken AFTER the navigation for the same reason. (It was a fixed 90
ticks until `system.double_click` became the one time, 2026-10-11.)

**The toggle reads the state the FIRST click saw**
(`g_tree_click_collapsed`), not the state at the second. Measured: a
node that was collapsed reads as EXPANDED by the time the second click
lands, so a blind toggle closes the folder the user just asked to open.

**What could not be settled** is the assertion. `l.view[4]`, the tree's
node count, never moved the way either direction predicted inside
`filemanager_test.py`: the first click's navigation changes the node set
on its own, so expanded and collapsed are not distinguishable by count
alone from the state the earlier checks leave behind. A check wants a
report of the CLICKED NODE's own collapsed state rather than a count --
`uui_tree` knows it and nothing logs it. Two checks were written, failed
for this reason, and were removed rather than shipped red or weakened
until green.

### The in-kernel test suite is ~30% of `.text` and ships in release images

Measured: `.text` is 365.9 KiB, of which **108.9 KiB (29.8%) comes from
`*_test.o`** -- re-measure with `size -A build/kernel.bin` and
`find build/kernel -name '*_test.o' -exec size -A {} \;`, since both
figures are a snapshot of one build. Every ISO ever cut -- including the v0.2.0 release people
downloaded -- contains all 285 tests, their fixtures and their assertion
strings.

**This is a deliberate trade, not an oversight**, and the trade is good:
`ktest` runs inside the LIVE booted kernel, which is what makes the tests
meaningful. They run against a real heap and a real mounted filesystem,
and that is precisely how three `heap-debug` tests were caught assuming a
quiescent heap once a desktop was always running. A suite that could only
run in a stripped-down test build would not have found that.

The registry costs almost nothing on top: `.ktests` is 9,120 bytes for 285
tests, **exactly 32.0 bytes each** -- one `struct ktest_case` per test,
dropped in by `__attribute__((used, section(".ktests")))` and bracketed by
`__ktests_start`/`__ktests_end`. There is no registry file and no init
call to forget, because the linker IS the registry.

So the item is not "remove it". It is: **decide whether a release build
should differ from a dev build at all, and write the decision down.**
Today they are byte-identical, which has a real virtue -- the thing users
run is the thing that was tested, and a user can run `ktest` on their own
hardware and send you the output, which has already been useful for
CPU-dependent paths this environment cannot reach (SMEP/SMAP, the
invariant TSC).

If it is ever taken: a `-DNO_KTEST` that compiles the `KTEST()` macro to
nothing is the cheap version, and the thing to verify is that
`__ktests_start == __ktests_end` leaves `ktest_run_all()` reporting "0
tests" rather than walking a null range. The 100 KiB is the cheapest
saving available in the image, and it is still probably not worth losing
the ability to test a shipped one.

### Two win-server KTESTs only run on a `target=text` boot, since a live desktop removes what they test

`win_server`'s "requests are refused when no server is registered" and
`winshare`'s "claiming needs no registered presentation layer" both
assert what happens with NO window server present. Since init started
the desktop at boot (2026-08-18) the default boot always has one, so
both skip -- `make test` and CI report 3 skipped where they used to
report 1.

They are not dead, and that was checked rather than assumed:

    make iso KCMDLINE="target=text" && python3 tools/tests/gate/ktest_run.py

reports 284 passed / 1 skipped, i.e. both run and both pass. Rebuild the
plain ISO afterwards.

The reason this is recorded rather than fixed: the honest alternatives
are all worse. Evicting the live compositor inside a KTEST would tear
down the user's desktop to test a refusal path. Faking "no server" needs
a way to lie to `win_server_request()` about global state, which is a
test hook in production code. Leaving the guard off -- which is how they
were until this was found -- meant they silently asserted the opposite
of what they were written for.

The right fix is probably that these two belong to a boot-mode-specific
suite that `ktest_run.py` runs in a second, `target=text` VM. That is a
harness change, not a kernel one, and it is worth doing once a third
test wants the same regime.


## Nothing automated covers stdio's flush-before-a-blocking-read

`flush_stdout_for_read()` in `userland/libs/libc/stdio.c` is what makes
`printf("Enter a number: "); scanf("%d", ...)` show its prompt before
the program blocks -- C11 7.21.3p3, and what glibc and MSVC both do.
`docs/decisions/build.md` has why it exists.

The only demonstrator was `/bin/sum` when that was a two-number scanf
demo; it is a checksum calculator now. `userland/tests/stdio_test.c`
covers buffering, `ftell` across a buffer boundary and the exit-time
flush, and cannot cover this: observing it needs a stream whose reader
BLOCKS and a `stdout` the test can read back afterwards, and the console
is neither -- reading it back would mean OCR on a framebuffer.

**The manual reproduction**, at a `$` prompt, is a four-line program:

    #include <stdio.h>
    int main(void) { int n = 0; printf("Enter a number: ");
                     scanf("%d", &n); printf("got %d\n", n); return 0; }

Correct: the prompt appears, then the program waits. Broken: a blank
screen while it waits, and both lines together at exit.

What would close it: a pty. `SYS_OPENPTY` exists, so a test could put a
child on one, read the master, and require the prompt to arrive before
the child's read returns -- which is the real shape of the property and
is a test worth having for more than this one flush.


## `SYS_PROC_INFO` takes the caller's size -- an older binary's buffer is overrun by an appended field

Found in review, 2026-11-27, when the login session's `session` grew the
struct to 136 bytes. The call takes no length, so the kernel copies
`sizeof` of ITS struct into the caller's buffer; each append since `ready`
has done the same. A program built against the SDK before an append --
nothing in the tree, which is rebuilt whole -- gets the bytes after its
struct overwritten on every call. `spawn_msg` has the mirror problem the
other way and was gated with a flag (`SPAWN_SESSION`). The shape that
removes it is Linux's `statx`-style: the caller passes its size and the
kernel copies the smaller (a new call number, since an old binary's RDX
is not a size).


## A release's upstream GPL source kept once, in one shared source Release, not re-uploaded per release

Maintainer's pick, 2026-11-26. v0.6.0 carries its GPL-3 binaries' upstream
tarballs -- GCC, binutils, GMP/MPFR/MPC, GNU make, ScummVM and its libraries,
about 357 MB, ScummVM 213 MB and GCC 103 MB of it -- as a dozen assets beside
its images (`tools/build/release_sources.py`), and every release would upload
the same files again. Picked: Debian's pool -- ONE long-lived GitHub Release
(a tag such as `third-party-source`) holds each tarball once per upstream
version; each SaunaOS release's notes list the files its images need and link
there, and `release_assets.sh` uploads only the ones missing. The tag's own
Source code archive keeps carrying the patches and build scripts. v0.6.0 is
left as it is. Declined: one bundle per release (one row, but the full size
again every time) and a sources git repository (GitHub refuses files over
100 MB in plain git, and ScummVM's and GCC's are both). Creating the Release
is outward-facing: confirm its tag name with the maintainer first.

### A comment-only edit of a kernel header still changes kernel.bin (its DWARF), so that update needs a full restart

The kernel's id is a hash of its objects, and `kernel.bin` carries no commit
id or build time (`docs/decisions/build.md`, "The kernel names its own
code"), so a commit that changes no kernel object ships the same kernel. But
the objects are compiled with `-g`: a comment that moves lines in a widely
included kernel header moves `.debug_line` in every includer, which changes
the id, `kernel.debug`, and the `--add-gnu-debuglink` checksum inside the
stripped `kernel.bin` -- a new kernel by bytes with the same code, and a
full restart. The shape that would remove it: hash only the loaded sections
for the id, and take the debuglink checksum out of what an update compares
(or drop the link and find `kernel.debug` by the id, as a build-id note
does on Linux).

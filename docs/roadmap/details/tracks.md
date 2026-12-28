# Roadmap details: Tracks -- no dependency on the phases above

The long form of the open items in [roadmap.md](../roadmap.md)'s **Tracks -- no dependency on the phases above**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.


## Command-line tools

**Found 2026-12-17** by listing `/bin` against what a dash script
reaches for: dash, gcc and make run on the box, but none of `sort`,
`uniq`, `cut`, `tr`, `tee`, `xargs`, `find`, `sed`, `diff`, `tar`,
`date` or `du` exists, so most scripts written elsewhere stop at their
first pipe. What they would sit on is already in the toolkit: tolibc's
`<regex.h>` (a Pike VM, `userland/libs/libc/regex.c`), `glob.c`, and
`base/uarchive.h` with its tar, zip and deflate underneath.

**The shape, picked 2026-12-17: SaunaOS's own C, one program per tool.**
Linux splits these across GNU coreutils, findutils and diffutils;
embedded Linux ships one multicall binary (BusyBox, toybox); suckless
sbase keeps one small file per tool. A port of toybox (0BSD) or sbase
(MIT) would cover the most names fastest, but each brings its own help
text and option parser, and every command here owes a `base/uargs.h`
table (which is what gives it `-h`/`--help`) and a `docs/commands/` page
that `check_docs.py` checks against that table. Written here, each tool
is small and follows the conventions from its first line.

**Items, in full.**

- [x] **`top`.** A full-screen view refreshed in place: the process
  table `ps` prints, with CPU and memory, sorted and updated every
  second or so. Mockup before code -- it is a screen people look at.
  Built 2026-12-17 in the mockup's "C" look, over `base/uscreen.h` (the
  pager's terminal handling, moved out) and `SYS_TCSETATTR2`'s MIN/TIME.
- [x] **The pipeline core.** `sort`, `uniq`, `cut`, `tr`, `tee`,
  `xargs`, `find`, `basename`, `dirname`, `rmdir`, `seq`, `date`, `du`,
  `which` -- the GNU flags people actually type, not the long tail.
  `uname` waits on POSIX compatibility's `uname()`. Built 2026-12-18,
  picked: all fourteen at once, `find`'s everyday GNU subset (tests,
  operators, `-exec ... ;`/`+`, `-delete`, `-prune`), `date` read-only.
  Each was compared against GNU's on the host while written;
  `/tests/pipecore_test` runs them on the machine. Underneath:
  `uargs`' per-occurrence `each` callback (sort's repeated `-k`), and
  `uwalk`'s `post` visit and `snapshot` mode -- a folder read whole
  before its entries are acted on, because the paged walk resumes at an
  entry-counting d_off that a deletion shifts. Left out on purpose:
  `sort -V/-M/-R`, external sorting, `find -regex/-perm/-user`, setting
  the clock.
- [x] **Working on the box.** DONE 2026-12-28: `diff` (plain and unified,
  folders, what to ignore), `cmp` and `patch` (offsets, fuzz, rejects, git's
  renames and modes), so a change can be made, kept and sent on without
  leaving SaunaOS. The comparing is libbase's `udiff.h`, for an app that shows
  two versions. Left out: the context and ed forms, `diff3`, `sdiff`.
- [x] **Archives.** DONE 2026-12-24: `tar`, `gzip`, `gunzip`, `zip` and
  `unzip`. The library under them (`utar.h`, `uzip.h`, `uinflate.h`) dropped
  modes and dates, took no pipe and passed over long names unsaid; it keeps
  them now, for the File Manager too. The compressor writes dynamic codes
  with lazy matching: this repository's sources pack to 1.54 MB where one
  fixed code gave 1.91 and gzip gives 1.51. Left out: `tar -r`/`-u`, `zip -d`,
  xz and bzip2, restoring owners, symbolic links (there are none to make).


## SIMD & the FPU

**Needs:** nothing. These items sat under the `fork()`/`exec()` milestone until
2026-12-01, because ring-3 floating point was first planned as part of it.

**Items, in full.**

- [x] ~~Hardware floating point / SSE for ring-3 processes~~ -- done (unplanned, asked for directly mid-session), see the commit that added it: `CR4.OSFXSR` enabled at boot, a 512-byte FXSAVE area per process saved/restored eagerly across a scheduler switch, `userland/` built without `-mno-sse`. Kernel and `apps/` stay FP-free, matching what Linux and Windows both actually do -- see `docs/decisions.md`. `fputest` proves it, including a concurrent two-process XMM race.

- [ ] A `kernel_fpu_begin()`/`kernel_fpu_end()` bracket, if kernel-side or `apps/`-side SIMD is ever genuinely wanted (that's how both Linux and Windows allow it). Deliberately not built yet -- no caller, and the standing rule is a mechanism arrives with its first real one.

- [ ] SIMD pixel loops: SSE2 first, SSE3-SSE4.2 behind a runtime CPUID check -- SSE2 is part of x86-64 itself and already enabled for ring 3, and the scheduler's FXSAVE already saves the XMM registers; GCC uses SSE2 for every float but the pixel loops are written a pixel at a time, so hand-written SSE2 does four. SSE3, SSSE3, SSE4.1 and SSE4.2 use the same registers, so the kernel needs no changes; they are not guaranteed on every x86-64 CPU, so the code checks at runtime and falls back (`api/cpu_features.h` already reads the CPU's feature flags). All three test machines have them, and so does QEMU. pixman's shape: an SSE2 path any x86-64 takes, SSSE3/AVX2 paths chosen at runtime. Candidates, MEASURED on the ASUS first (TCG emulates SIMD slowly, so a VM says nothing): `upix_over` (the layer composite), the canvas's scaled draw, gradient fills, brush coverage, the compositor's alpha blits, JPEG's IDCT. Each new path checked against the C one on the host, to the byte. **Glass and the blends DONE 2026-10-18**: `userland/libs/ui/ugfx_pix.h` is the table (C reference, SSE2), chosen once per process -- `UGFX_SIMD=off`, the `simd=off` boot word and `gui simd` select C -- and covers the blur's box passes and 2x resample, the glass tint, the see-through window fade, the glass client blit and `ugfx_blend_hspan()`. Host (Ryzen 3700X): the blur 14.6 -> 2.2 ns/px, mix 1.95 -> 0.36, blend 1.16 -> 0.36; `tools/hostchecks/ugfx_pix_hostcheck.py` holds it byte-identical. SSSE3 bought nothing these loops need, so no CPUID tier yet. Left: the candidates above outside the glass, and the box_h pass, which is still a pixel at a time (two rows a step would halve it). **The same day, two non-SIMD causes were measured and fixed**: `memcpy` was a byte loop in both rings (now `rep movsb`; glass 4.05 -> 2.32 ms on the ASUS), and the desktop stage filled the screen under an opaque wallpaper before copying it, a pixel at a time (desktop 3.9 -> 2.2 ms full, present 1.9 -> 1.2 ms with `to_screen`'s streaming stores); a dragged frame went 13.6 -> 5.9 ms damage-limited over the day. **And the chrome stage** (transparency off, Notepad dragged over File Manager) was mostly `draw_window_chrome()` filling each window's whole body under a client buffer that an opaque copy overwrites straight after: 1.03 -> 0.48 ms full, 0.61 -> 0.24 damage-limited, the dragged frame 3.6 -> 3.26 ms. What is left of an opaque frame is desktop, client and present -- `memcpy` and streamed stores now, so SIMD has little to take from them; whether they run at the ASUS's memory bandwidth is NOT measured. **Later that evening** the desktop stage turned out to be overdraw too, 40x (see "The desktop stage's overdraw under windows"): a dragged frame is 1.83 ms now, its largest parts the client copy (0.67) and the present (0.65). **And measured the same night** (`/tests/membw` against `gui compositor`'s copy counts): the ASUS copies 8 MB at 2.6 GB/s with `memcpy` (the destination's read-for-ownership costs a third pass), 4.6 GB/s streamed, and reads 9.3 / writes 8.7 GB/s; the client copy runs at 5.8 GB/s (part of a dragged window's buffer stays in the 4 MB L3) and the present at 7.1 GB/s. Both are at the memory system's limit, so no loop -- SIMD included -- has much left there: what is left is copying fewer bytes, which is the sprite plane's case ("The Broadwell sprite plane" under the GPU milestone).
- [ ] **SIMD: the blur's `box_h` pass two rows a step.** The glass blur's vertical pass and resample are SSE2 lanes; the horizontal box pass (`ugfx_pix.h`'s `box_h`) still walks one row a pixel at a time, because a running sum along a row is serial. Two rows a step puts both rows' sums in one register's lanes and halves the pass. Byte-identical to the C reference under `tools/hostchecks/ugfx_pix_hostcheck.py`; only glass pays for it, and transparency is off by default.
- [ ] **SIMD: `upix_over`.** Paint's layer composite, paste preview and text layers go through `userland/libs/media/upixel.c`'s `upix_over`, a pixel at a time with an exact divide by 255. A candidate for the `ugfx_pix` table's shape (C reference, an SSE2 row, chosen once). MEASURE it on the ASUS during a paste drag first.
- [ ] **SIMD: the scaled image draw.** `ugfx_blit_scaled_alpha()` and `uimg_scale()` serve Image Viewer, the thumbnailer and a scaled wallpaper. Measure which callers are hot before vectorising; a wallpaper scales once, a zoomed image every frame. Measured 2026-10-22: the hot caller is Image Viewer's resize, and `uimg_scale`'s opaque SHRINK is compute-bound -- reordering its loops to follow memory only won back what the per-position tap table cost, and sharing one multiply between red and blue changed nothing (the enlarge path's per-pixel divide was the one cheap win). The vertical pass, one set of weights across a whole row, is the natural vector loop; byte-identical against the scalar version on the host, as `ugfx_pix` is checked. Measured 2026-11-02, a thumbnail (1280x720 to 256x144): 17-18 ms on the ASUS, 2.8 ms on the host with the tree's flags, 75% of it `uimg_reduce_row()`'s block averaging. Two pixels a step in lanes, folded into the existing r,g,b,a,count accumulator, was exact but SLOWER for 2-wide blocks (2.77 -> 3.06 ms) and 9% faster for a 4000x2250 photo -- the per-block fold costs what the lanes save. The win needs the accumulator in lanes (BGRA u32 per output pixel, the count per column computed), which the alpha path and `emit()` share.
- [ ] **SIMD: the JPEG and MPEG-1 IDCTs.** `uimg_jpeg.c`'s `j_idct_block()` and `uvid_mpeg1.c`'s `idct()` are scalar integer IDCTs; libjpeg-turbo's SSE2 IDCT is the shape. Measured 2026-11-02: MPEG-1 640x360 decodes at 192 fps on the ASUS and MJPEG 480x270 at 214, so video does not need it. A JPEG's colour conversion and 4:2:0 upsampling were the larger cost and are SSE2 since then (d9307136; ASUS 1280x720 37 -> 16 ms); of what is left on the ASUS about 14 ms is the entropy decode and IDCT together, not yet split. Byte-identical against the scalar version on the host, as `ugfx_pix` is checked. Matters for video playback and thumbnail batches, not for the compositor.
- [ ] AVX/XSAVE support -- AVX and AVX2 (8 pixels an instruction) would fault today: the kernel saves a process's registers with FXSAVE, which covers x87 and the XMM registers but not AVX's wider YMM ones, and CR4.OSXSAVE is off, so a VEX-encoded instruction raises #UD. All three test machines (the ASUS's Broadwell, the Lenovo's, the Kaby Lake desktop) have AVX2. Enabling it is kernel work: switch the scheduler's save to XSAVE/XRSTOR, set CR4.OSXSAVE and XCR0 for the AVX state, and size each process's save area from CPUID leaf 0xD. Then the SIMD pixel loops above can grow an AVX2 path. (This entry used to say an AVX process would silently lose its upper YMM halves across a switch. The code says otherwise: with OSXSAVE off it faults first. The silent loss is what turning OSXSAVE on WITHOUT XSAVE would cause.)


## Count what every `/bin` command and daemon start costs (`strace -c`), and fix what reads far more than its job needs

Found by accident on 2026-10-19: one `config set` made 2,968 syscalls --
it enumerated the whole settings registry, reading every declaration,
twice -- and a GUI test timed out on it at a rate that moved with
unrelated binaries' sizes. The fix brought it to 51. The method that
found it is cheap and repeatable: `strace -c PROGRAM` gives an exact
count per syscall, so a command's cost can be compared with what its
job plausibly needs (one setting: a handful of files, not 150). Walk
`/bin` and the services init starts, record each count, and look hard at
anything that opens or lists far more than it names. Candidates already
seen: System Settings' first page lists every declaration; netd re-reads
`/etc/net.conf` on every pass; `config get` of a branch builds the whole
tree. A compiled settings index (its own item, under Runtime + interop)
is the structural fix for the first.


## Count what the idle desktop does per second -- disk reads, file opens, syscalls, wakes -- and make every poll earn its place

toywm wakes for the clock, the tray polls, the pings and its clients'
timers; each per-second poll is cheap alone and they add up, and some
read FILES (the tray's visibility re-reads `/etc/desktop.conf` on a
settings change). Measure an idle desktop -- syscalls and file opens per
second by source, `idle_cpu.py` for the CPU -- and turn a poll into a
generation compare or an event wherever the state can say it changed.
`docs/conventions` already prefers a generation compare to a poll; this
checks the code against it.


## A ceiling test for each hot path found, as `tests/settingcost_test` does for one setting -- counted, never timed

A time wobbles with whatever else the machine is doing, so a time-based
ceiling either flakes or is set so loose it catches nothing. A syscall
count of one command is exact. Each path the audit fixes gets a ceiling
several times its new count and far below its old one, in a `/tests`
program preflight already runs.

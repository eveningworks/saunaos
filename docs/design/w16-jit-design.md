# A JIT for w16's 32-bit code, and the executable memory it needs

**Status: Partly built**

A staged plan, in the shape `docs/design/trace-design.md` used. It answers "what
would it take to run a Win386 program's 32-bit code translated rather
than interpreted, and what must the kernel give a sandboxed process
first?" Picked 2026-11-15, after the quick wins below, as "quick wins,
then a JIT design to review". **STAGES 0 AND 1 ARE BUILT (2026-11-15):
Lighthouse runs 53 MIPS on the ASUS against 19 interpreted. STAGE 3's
16-BIT CODE IS BUILT (2026-12-04): Win16 programs' and Borland RTM
programs' code (Tyrian) is translated too. STAGE 2 -- CHAINED
BLOCKS, direct exits patched and indirect ones through a jump cache --
IS BUILT (2026-12-06): Quake's timedemo 14.3 s -> 9.5 s on the dev host.
STAGE 6 -- DOS's REAL-MODE CODE, and a run that ends on exactly the
instruction the interpreter's would -- IS BUILT (2026-12-06): Keen 4 at
the Pentium setting 11.5 times the interpreter's speed, and every game of
the sweep the interpreter's picture and sound, instruction for
instruction.** A translated WAIT LOOP's time passes idle (2026-12-12).

## The findings that shape the plan

**Lighthouse is CPU-bound in w16's interpreter, and the gap is a few
times, not a few percent.** Measured on the ASUS (`<asus-ip>`, an i5 of
2015) with a timing build of w16, 2026-11-15: ~90% of the task thread's
time is the program's own instructions at ~12 MIPS; Windows calls,
drawing, DPMI and DOS together are under 10%. Sierra asked for a
486DX2/66 and recommended a Pentium -- roughly 40-50 MIPS of the kind
of code SCI runs -- so the laptop is 3-4x short.

**Two causes outside the interpreter were found and fixed first**, and
the numbers above predate both:

- the scheduler gave a lone busy process HALF the CPU (the idle kernel
  handed the CPU back to itself; `docs/decisions.md`, "An idle
  kernel's hand-over is a yield") -- a lone process's work doubled under
  KVM;
- `PeekMessage` slept a millisecond on every empty answer, ~7% of
  Lighthouse's time in play and a quarter at its menus;
- and the interpreter's small copies were calls (`-ffreestanding`), ~6%.

**Re-measure before building any of this**: if Lighthouse is playable on
the ASUS after the scheduler fix, the JIT is a "later", not a "next".

**The interpreter has little left to give.** `tools/bench/cpu16_bench.py`
runs 89 MIPS on the dev host; its perf profile is `step()` itself
(~52%), `alu`, `decode_modrm` and `rm_get` -- decode and dispatch, which
an interpreter pays on every instruction by definition. Bochs, an
interpreter tuned for two decades, is the reference for how far that
road goes; DOSBox ships a dynamic recompiler beside its "normal" core
for exactly the 32-bit games this is about, and QEMU translates
everything (TCG).

**SaunaOS could map executable memory -- too easily -- until stage 0.**
`SYS_MMAP` took `PROT_WRITE | PROT_EXEC` on an anonymous mapping, the
weakest shape there is, and w16 is the worst process to give it to: a
Win16 program is untrusted CODE and w16 pledges. Stage 0 closed it the
way OpenBSD does (`docs/decisions/kernel-memory.md`, "W^X for every mapping, and
executable memory a program wrote needs `prot_exec`").

## What real systems do for a JIT's memory

- **Flip with `mprotect()` / `VirtualProtect()`** -- write the code RW,
  then make it RX; Linux and Windows, V8's write-protected code space.
  One syscall per batch of new code, and a TLB flush.
- **Map one object twice** -- an RW view to write and an RX view to run,
  at different addresses; .NET's W^X mode and libffi's closures do this
  with a memfd. No flips, but the RW alias is a standing target if its
  address leaks.
- **A per-thread switch** -- Apple's `MAP_JIT` with
  `pthread_jit_write_protect_np()`, which flips the whole region's
  permission for the calling thread only.
- **Refuse W|X entirely, and gate exec on a promise** -- OpenBSD.

**Recommended for SaunaOS: `mprotect()`, W^X enforced for everyone, and
a `prot_exec`-shaped pledge promise.** It is the smallest kernel change
(the region list already carries `prot`, and the fault path already maps
NX from it), it is the guard-page item's prerequisite too, and enforcing
W^X closes the hole above for every sandboxed process, not just w16.
The dual mapping needs nothing new from the kernel beyond shm, but keeps
a writable alias of the code alive.

## The plan

### Stage 0 -- executable memory, W^X (kernel) -- BUILT 2026-11-15

- `SYS_MPROTECT(addr, len, prot)` on anonymous memory: regions split at
  both ends and folded back with same-prot neighbours, present leaves'
  W and NX rewritten and flushed (`mmap_protect()`, `vmm_protect_user_page()`);
  `munmap` spans the regions it leaves.
- W|X is -EACCES from `SYS_MMAP`, `SYS_MPROTECT` and the ELF loader; none
  of the 3,786 ELFs the build staged had a W+X segment.
- The `prot_exec` promise (`PROMISE_PROT_EXEC`): anonymous `PROT_EXEC`, or
  a file's outside `/bin`, `/lib`, `/tests`, kills a process that gave it
  up with SIGSYS.
- KTESTs (`kernel/mm/mprotect_test.c`, each seen red under a mutation):
  the flips, a page faulted in after the call, holes and files refused
  with nothing changed, a fork's shared frame never made writable and an
  RX page never left COW, the ceiling. Ring 3: `mmap_test.c` runs code
  written RW then made RX, a store into it and a call into RW memory
  fault; `sandbox_test.c` the promise both ways.

### Stage 1 -- translate a basic block (w16) -- BUILT 2026-11-15

`userland/utils/w16/jit16.c` (the arena, the block table, the
dispatcher, invalidation, the call-out) and `jit16_x86.c` (decoding and
emitting). What it became, where the plan below left room:

- **Blocks of 32-bit flat code, each instruction re-emitted as itself**
  -- a guest register is its 32-bit slot in `struct cpu16` (the
  registers were re-laid as one slot each first), a memory operand
  `[base+rax]` once checked -- with lazy flags as planned.
- **The CALL-OUT, which the plan did not have**: an instruction the
  translator lacks is run by the interpreter from inside the block, and
  the block goes on unless that loaded a segment register, dropped
  translated code or faulted -- QEMU's helper call, with the interpreter
  as the helper. Transfers of control, far calls and interrupts still
  end a block (they can run the program again, and a nested run could
  flush the arena under the waiting block); the x87 is called out or
  translated since 2026-12-06 ("The x87 in translated code"), and a far
  transfer between the program's own code segments goes on in
  translated code since 2026-12-09 ("Far transfers in 16-bit protected
  mode").
- Self-modifying code by 64-byte LINES rather than whole pages: a page
  holds code and the data next to it; a block start whose block keeps
  being dropped is left to the interpreter (DOSBox's answer; a whole page
  until 2026-12-06, "Self-modifying operands").
- **The dispatcher returns to the run loop at every tick** (64K
  instructions), however many blocks are left: the tick plays a wave
  buffer to its end and marks it done, and Lighthouse polls for that in
  a loop that calls nothing (New Game clicked early, Esc in the intro) --
  without the return it spun in translated code with a black screen.
- `--stats FILE`: time by module (exclusive), MIPS, and where runs fell
  out of translated code -- the measurement below.

**Measured.** The bench (`tools/bench/cpu16_bench.py --jit`, the dev
host): 88 -> 829 MIPS, every instruction translated. Lighthouse, its
title screen then New Game's intro, MIPS over its own time:

| | interpreted | JIT |
|---|---|---|
| dev host, KVM | 61 | 159 |
| the ASUS, bare metal | 19.3 | 53.3 |

On the ASUS, 85% of its instructions ran in blocks and 1.9% of those were
called out; a run left translated code mostly at a far call into Windows
(`FF /3`); the rest is its 16-bit thunk glue, which stage 1 leaves to the
interpreter. Blocks average ~5.3 instructions, and the ASUS ran 680
million of them in 75 s: the dispatcher's lookup between every two is
now the largest cost, which is stage 2.

**Picked 2026-11-15:** a JIT rather than native execution (below);
`mprotect` flips; 32-bit FLAT code only -- CS a 32-bit segment and DS, ES
and SS one flat selector, anything else (FS/GS included) exits; cpu16's
registers re-laid as 32-bit FIRST, a mechanical change guarded by
`cpu16_bench.py`'s checksum (`EAX` is `rh[0] << 16 | r[0]` today, which
translated code would pay a shift-or for); ONE code arena, bump-allocated
and flushed whole when full (QEMU's `tb_flush`), with flushes and
invalidations counted in the timing build so per-page reclaim (DOSBox's
free cache blocks) is added only if a program churns; a block translated
after ~50 entries (LuaJIT's hot-loop count is 56; `--jit-threshold N` to
measure); a `jit` key in w16prefs' table, ON by default with `jit=off`
per program and `--no-jit` -- no Retro Launcher control this stage.

- Hot-path discovery: the interpreter counts entries per block start
  (a small hash on linear address); past a threshold the block is
  translated.
- A block of 32-bit flat code becomes x86-64: guest registers in
  `struct cpu16` addressed off a fixed host register, guest memory
  through the segment's cached linear base and limit (the descriptor
  cache is already the interpreter's), a bounds check per access that
  exits to the interpreter rather than faulting.
- **Flags lazily**: most x86 instructions set flags nobody reads. The
  translator keeps the last result and its operation, and computes a
  flag only where a `jcc`, `adc`, `pushf` reads it -- the largest single
  win DOSBox's and QEMU's translators get.
- Anything the translator does not handle ends the block with an exit
  to the interpreter: correctness first, coverage grows by profile.
- **Self-modifying code**: Win386 code and data alias the same linear
  memory, so a store may hit translated code. A per-page "has
  translations" byte map over the arena; the interpreter's stores and
  translated stores test it and invalidate the page's blocks -- and so
  does `cpu16_ptr32(..., write)`, which every one of the C side's writes
  into program memory goes through (a file read over old code). QEMU's
  user-mode answer, write-protecting the page and catching SIGSEGV, needs
  the fault address, which SaunaOS's `struct sigframe` does not carry.

### Stage 2 -- chain blocks -- BUILT 2026-12-06

- A direct jump or call patched to the next translated block; an
  indirect one through a small hash. Return-address prediction is a
  later refinement.
- **BUILT 2026-12-04, its smallest case: a block whose branch goes back
  to its own start loops inside itself** (`jit16_x86.c`'s `branch()`) --
  a wait loop polling a variable, an inner loop -- until `c->steps` with
  what the call has done reaches `c->jit_stop`, which the dispatcher sets
  to the tick or the slice's end, so both come exactly as they did. r15
  carries the count of the passes before; the epilogue adds it. Tyrian's
  demo had run 23 million two-instruction blocks a second through the
  dispatcher. A block that left before an instruction says so in
  `c->jit_early` now, since a looping block's count no longer tells.

**The rest, BUILT 2026-12-06 in QEMU's shape** (picked over a jump cache
for every exit, and over DOSBox dynrec's direct links with indirect
exits back to its dispatcher). Measured first, Quake's timedemo on the
dev host (`dos16_check run QUAKE.EXE --cycles max --ms 60000`, 6.0
billion instructions in 14.3 s): 600 million block exits, 85% to a
target known when the block was made, 15% indirect (RET, JMP and CALL
r/m), every one back through the epilogue, `jit16_run()`'s loop,
`tab_find` and the guard.

- **A direct exit** (a Jcc's two arms, JMP, CALL rel, the end of a
  block that ran out of room) is `budget; JAE stub; JMP stub`. The stub
  sets c->ip and names the block and the exit in `c->jit_from` and
  `c->jit_exit`. The dispatcher, about to run the next block, PATCHES the
  JMP to go straight into that block's body, past its prologue (QEMU's
  `tb_add_jump`). A link joins blocks made for the same CS -- and DS and
  SS for a 32-bit block, whose bases are compiled in -- with the same
  descriptors, so the guard that let the first block run holds for the
  second.
- **An indirect exit** calls `jit16_lookup()`, which answers from a
  direct-mapped JUMP CACHE (`JIT_JC_BITS`; QEMU's `tb_jmp_cache`, its
  `lookup_and_goto_ptr`): a block run lately at that EIP and CS, live,
  made for these selectors, its descriptors checked at this `desc_gen`.
  A hit is jumped into; a miss leaves to the dispatcher, which fills the
  cache. It looks up and never translates, since a translation could
  flush the arena under the calling block. The dispatcher uses the same
  cache before `tab_find`.
- **The budget is checked at every exit**: `r15 + c->steps` against
  `c->jit_stop`, as the self-loop did, so the tick and the slice's end
  come exactly where the dispatcher's own check put them. r15 is now a
  signed 64-bit count of what the run has done and not yet returned.
- **Unlinking**: each block keeps the list of exits linked INTO it
  (QEMU's `jmp_list`). A dropped block's own exits leave their targets'
  lists at once. The jumps INTO it are pointed back at their stubs by
  the dispatcher, before any translated code runs again, and never from
  inside a call-out. Patching makes a code page writable and not
  executable for a moment, and the block that called out runs on that
  page when the call-out returns. A store into code reaches a drop only
  through the interpreter or a call-out, and either way the block leaves
  first.
- **Port I/O is called out** rather than ending the block. A call-out
  first adds the run's count so far to `c->steps` (r15 + the
  instruction's index, passed to `jit16_callout()`), so a PIT read sees
  the time the instruction runs at, then counts from -index. The x87 is
  still parked around the port's C. A port write that switches the VGA
  into or out of planar mode flushes the JIT from inside the call-out
  (`cpu16_set_mmio()`), and the block then leaves by its "dropped" test
  before anything touches the freed block.
- **Measured** (the same 6.0 billion instructions): 14.3 s -> 9.5 s on
  the dev host. On the ASUS `timedemo demo1` gives 47.4 frames a second
  (969 in 20.4 s), 36.3 before. The dispatcher started 7.1 million runs instead of ~600
  million, 98.7% of indirect exits jumped straight into a block, and no
  run ended at IN or OUT (14.4 million had). Duke Nukem 3D's first 25
  emulated seconds: 20.5 s -> 17.9 s. DOOM's, Heretic's and Duke's
  pictures are unchanged, DOOM's and Tyrian's still the interpreter's
  byte for byte.
- **Tested** by `cpu16_check.c`'s `jit_chain_test()`, in `16 jit` and
  `32 jit` and again under ASan in the translated fuzz: a loop chained
  through CALL, JMP, RET and a Jcc, with IN and OUT inside blocks and the
  IN's value made from `c->steps`, a store rewriting a chained-to
  block's immediate on some passes (a BTS's, which a block compiles in:
  a MOV's has been read as the block runs since 2026-12-06, below), and the JIT flushed from inside some
  OUTs. Run in odd-sized slices against the interpreter,
  the port trace must match. Its controls: unlinking skipped, and a
  call-out committing the count the block started at.

### Stage 3 -- 16-bit code -- BUILT 2026-12-04

Tyrian 2.1 (Borland Pascal under Borland's RTM, 16-bit protected mode)
lagged on the ASUS with its music dragging, and every Win16 program ran
interpreted: `cpu16_run()` entered the JIT only for `c->cs32`. Now every
protected-mode code segment is translated, and real mode since stage 6.

- **The same translator at 16-bit default sizes**: a word operand and a
  16-bit address unless 66 or 67 say otherwise, the 8086's ModRM pairs,
  the sum wrapped at 64 KiB (`movzx eax, ax`, no flags touched), IP
  wrapping too -- a block stops at 64 KiB, and a next IP or target past
  it wraps -- and a stack that is SP with ESP's high word kept. A stack
  segment with its B bit (ESP) was left to the interpreter until
  2026-12-08; a block is now made for one kind of stack ("Rewritten
  opcodes, stores beside code, 16-bit code on a 32-bit stack").
- **ITS SEGMENTS ARE NOT COMPILED IN**, the one difference of shape. A
  32-bit flat block is made for its DS and SS (their bases constants,
  keyed on them), which suits code that keeps them for long stretches.
  16-bit code loads ES -- and DS -- every few instructions (a far pointer
  is LES), so a 16-bit block reads each access's arena offset and reach
  from `c->jseg` (cpu16.h) as it runs, is keyed on CS alone, and runs on
  through a segment load the interpreter does for it from inside the
  block: `jit16.c`'s `jseg_sync()` refreshes `c->jseg` before a block
  runs and after every call-out. QEMU's shape (env's segment bases read
  by translated code), rather than DOSBox's dynamic core, which assumes
  flat segments. A segment outside the arena, a null selector, a write
  to code: its reach is 0 and the access is the interpreter's. Any
  segment register may be an operand's, CS's for reads.
- MOV r/m, sreg is translated; the DPMI host's own stubs (`c->bop_cs`)
  never are -- their BOP calls the host.
- **Measured** (Tyrian's demo on the ASUS, `w16 --stats` over 90 s, the
  same batch file each time -- `DATE 11-20-2026`, then `TYRIAN`, since
  December's question waits for a key): before, the emulated clock ran
  at 55% of real time and the picture changed 12.9 times a second;
  after, 88% and 20.7, and from 30 s to 90 s (the demo, past its intro
  and loading) exactly real time, 23 changes a second. Most of that is
  DOS's own pacing (`docs/design/dos-design.md`, "Running as fast as the
  machine goes"); what the JIT adds is headroom: ~340,000 instructions an
  emulated millisecond in the demo against the interpreter's ~30,000
  (a REP's repetitions are counted, as DOSBox counts them). The
  interpreter keeps Borland's far calls and returns and the interrupts
  (58 million of them in 16 emulated seconds on the dev host): they end
  a block, as the plan's call-out rule says.
- The x87 stayed the interpreter's until "The x87 in translated code".

### The x87 in translated code -- BUILT 2026-12-06

Quake (DJGPP, 32-bit) kept real time on the ASUS but drew about 6
pictures a second. Profiled on the dev host (`dos16_check run QUAKE.EXE
--cycles max --jit-stats "+timedemo demo1"`, gprof): two thirds of the
time was `cpu16_x87_op()`, nearly all of it the FRSTOR and FNSAVE around
every x87 instruction (~72 ns each), and only 55% of instructions ran
translated -- an x87 instruction was neither translated nor called out,
so a block starting with one was refused and the interpreter ran on to
the next branch.

- **The program's x87 state LIVES ON THE HOST'S FPU while the CPU runs**
  (`cpu16_x87.c`): FRSTORed at the first x87 instruction after a park,
  FNSAVEd into the image only when C reads or writes it or the CPU calls
  host code -- an INT, port I/O, a BOP, a thunk, the tick, a device
  window but the 3D card's -- and when `cpu16_run()` or `cpu16_step()` returns. libc's long
  double functions run on the x87, so the boundary is every call out of
  the CPU, not a list of host code that happens to use it. One CPU's
  state at a time (a second one entering parks the first).
- **Called out**: an x87 instruction the translator does not run itself
  (FLDENV, FNSTENV, FRSTOR, FNSAVE, FNINIT and the other control register
  forms) is the interpreter's from inside the block; `jit16_callout()`
  leaves the block BEFORE one while an exception is pending, so INT 75h
  is raised from outside it.
- **Translated as itself**: every other form a 387 has, register and
  memory, re-emitted on the live state (`jit16_x86.c`'s `x87()`) -- a
  memory operand through the same checks as any access, `[base+rax]`;
  FNSTSW AX into AX's slot; FWAIT as a pending check alone. A waiting
  instruction is preceded by FNSTSW and a test of ES that leaves the
  block, so the host never traps (since 2026-12-26 only while an exception
  is unmasked). FIP, FCS, FOP, FDP and FDS are stored
  after the checks, so an instruction left to the interpreter does not
  move them. `cpu16_x87_enter()` is called before the first x87
  instruction of a block and after every call-out.
- DOSBox's dynamic core also runs the x87 as host instructions; QEMU and
  Bochs use softfloat. FEX and Box64 translate it inside the JIT but
  onto other hardware; this host is an x86, so the results stay a real
  x87's to the bit, held to the interpreter by `cpu16_hostcheck.py`'s
  JIT modes, which now compare the whole x87 image (pointers included)
  and mix x87 instructions into the sequences.
- **Measured**: the same 6.0 billion instructions of Quake's timedemo on
  the dev host took 78.8 s before, 14.2 s after; 73% now run translated.
  On the ASUS `timedemo demo1` gives 36.3 frames a second at 125 MIPS,
  the emulated clock at real time.
- **What was left for Quake**, the dispatcher's block lookup (`tab_find`,
  over a third of the dev host's samples) and the PIT reads ending a
  block, went with stage 2's chaining (2026-12-06). The instructions it
  then still called out one at a time went the same day: SHLD and SHRD
  (14.5 million in the timedemo), PUSHF (4.7 million) and BT, BTS, BTR
  and BTC (1.4 million) run as themselves -- a register's bit offset
  moves the address first, as the host's own BT would reach past the
  register's slot, and a word shifted past 16 by CL leaves the block,
  being undefined on a 386 -- and MOVS (4 million REP'd) is a call-out
  to `jit16_movs()`, which copies the whole run in one `memcpy` through
  `cpu16_movs()` when both ranges are plain memory that does not overlap
  or wrap, and hands it to the interpreter otherwise. The interpreter's
  own MOVS takes the same copy, so real mode gains too (QEMU's and
  DOSBox's shape: a helper call, not `rep movs` emitted in the block).
  The timedemo's same instructions take 7.9 s instead of 9.6 on the dev
  host, and on the ASUS `timedemo demo1` gives 54.0 frames a second
  (969 frames in 18.0 s; 47.4 with chaining alone); Duke Nukem 3D's first 25 seconds did not move (17.7 -> 17.6 s),
  its time being elsewhere. What is left called out is port I/O, the
  PIT's reads above all (IN 9.5 million, OUT 5 million), each parking
  the x87 state.

### Self-modifying operands -- BUILT 2026-12-06

Duke Nukem 3D ran at 95% of real time on the ASUS. Profiled on the dev
host (`dos16_check run DUKE3D.EXE --ms 30000 --jit-stats`, its demo,
gprof): 30 emulated seconds took 21.1 s, three quarters of it in the
interpreter, and 1.1 of the 3.0 billion instructions were interpreted
code in three pages -- the Build engine's texture loops. They PATCH
THEIR OWN IMMEDIATES AND DISPLACEMENTS before every call (a texture's
address into a load's disp32, its step into an ADD's imm32, its shift
counts into SHR, ROL and SHLD; about 16,000 rewrites an emulated
second), so each call dropped the loop's block, and after 32 drops the
page was given up to the interpreter for good.

- **QEMU's answer is to translate again**; measured here first, never
  giving a page up and translating a dropped start again at its next
  arrival: 21.1 s -> 13.4 s, with 866,000 translations and 4.4 s of
  `mprotect` and flushes. **DOSBox's dynamic core reads such an operand
  from memory** (`decoder_basic.h`'s `decode_fetchd_imm()`: a position
  its invalidation map says was modified is loaded through a pointer
  "to avoid code invalidation", and left out of the block's write map).
  The maintainer picked DOSBox's shape.
- **A rewrite is recorded per byte** (`c->jit_smc`, a bit per arena
  byte): any store of up to 4 bytes into a code line -- a bigger C-side
  copy (a file read, an overlay) is new code and records nothing. A block
  dropped by a store leaves its lines marked (`jit_lines` bit 1) until a
  block is made there again, a flush or the memory's release, so the
  routine's other patches are recorded too, not one field learnt per
  drop.
- **A block made again loads a rewritten field as it runs**
  (`jit16_x86.c`'s `fields_of()`, `field_load()`): an immediate of ADD
  and the other ALU forms, 80/81/83, TEST, MOV r and r/m, PUSH, IMUL,
  a shift's count and SHLD/SHRD's (both then run as the by-CL code);
  and any displacement and moffs (`ea()`). A branch's displacement, an
  opcode or a ModRM stays compiled in, and a store there still drops.
- **A store inside a block's fields alone keeps the block**
  (`jblock.fields`), and `j->wmap` counts per arena byte the live blocks
  that compiled it in -- fields left out, DOSBox's write map -- so a
  store where it is 0 returns without walking the page's blocks (Duke's
  patches walked 90 a store: a third of the run).
- **A block start, not a page, is given up** after 32 drops (until the
  next flush): Build's
  translucent spans patch a ModRM (a real drop each call), and the
  per-page rule gave up the whole page, its hot loop included.
- **Measured** on the dev host, the same instructions: Duke 21.1 s ->
  5.9 s for 30 emulated seconds (93% translated, 201 drops, 851 fields);
  DOOM 8.75 -> 4.51 s (30 s of its demo); Quake's timedemo 7.84 ->
  5.39 s; Heretic 4.52 -> 3.96 s. On the ASUS Duke's demo changes 60.5
  pictures a second (`w16 --stats`, its first 60 s), 18.6 before.
- **Tested** by `cpu16_check.c`'s `jit_smc_test()` in `16 jit` and
  `32 jit` and under ASan: a loop patching every kind of field into a
  routine on a line of its own, 300 calls, against the interpreter; the
  routine must be dropped once and then run translated. Its controls: an
  immediate or a displacement compiled in while its stores keep the
  block, a based displacement losing its base, an 83's imm8
  zero-extended, and a dropped block's lines left unmarked.
- **What was left for Duke**: 23 million dispatcher runs in its 30
  seconds, and each patch store from translated code leaving its block
  for the C side to find it kept nothing -- "Rewritten opcodes, stores
  beside code, 16-bit code on a 32-bit stack" below.

### Stage 6 -- real-mode code -- BUILT 2026-12-06

DOS's real-mode programs ran interpreted: Auto runs real mode at 3000
instructions an emulated millisecond, which the interpreter keeps up with,
but it tops out near 30,000 on the dev host, so the speed list's "Like a
486DX2" and "Like a Pentium" (26,800 and 60,000) and "As fast as it goes"
were out of reach for a real-mode program. Picked (2026-12-06): the
translator takes real mode itself, segment loads AND far transfers inline,
whenever the JIT is on -- QEMU's shape, which translates real mode like any
other. DOSBox's `core=auto` runs real mode on its normal core and only
protected mode dynamically; rejected, so one path serves every speed.

- **Real mode is 16-bit code whose segments are paragraphs.** A real-mode
  CS is its hidden descriptor (`cpu16.c`'s `rm_fill()`: data, base
  `seg << 4`, its limit kept -- 64 KiB but after unreal mode), so stage 3's translator runs it as it is, every access
  through `c->jseg`; CS is writable, and a store into its own code is the
  code-line test's, as any store is. Blocks are keyed and guarded on
  `real` too (`jkey`, `jblock`): a paragraph is never the selector of the
  same value.
- **What a protected-mode block calls out or ends at is translated in real
  mode** (`supported16()`, `real_only()` keeps it out of protected mode):
  MOV, POP, LES, LDS, LSS, LFS and LGS to a segment register are
  `real_sreg()` -- the register, and `c->jseg` as `jseg_fill()` makes it,
  written with no flags changed (an arena past 1 MiB + 64 KiB gives every
  paragraph 64 KiB of reach: `x->rseg`, else these are called out). Since
  2026-12-07 the reach is the LIMIT THE REGISTER KEEPS across real-mode
  loads (unreal mode, `docs/design/dos-design.md`), compiled in: 64 KiB,
  the arena's rest (`not` and `lea`, still no flags), or -- a limit some
  paragraph's arena would cut -- no load translated (`x->rmixed`);
  `jit16_real_limits()` drops the blocks when leaving the program's own
  protected mode changed a limit, which the JIT never translates;
  far CALL, JMP and RETF, direct and through memory, INT n and INT3
  through the vector table, and IRET, load CS that way and leave through
  `exit_r9()`, the jump cache finding the block for the new CS:IP;
  PUSHF, POPF, CLI and STI keep real mode's FLAGS (`cpu16_real_flags()`'s
  IOPL 3 while real mode looks like V86, read as the block runs).
- **A BOP (C4 C4) ends a block**; a vector with 0000:0000 leaves INT n to
  the interpreter, which names it; **a POPF or IRET that sets TF leaves the
  block**, and none runs while it is set, so the single-step trap comes
  after each instruction as the interpreter takes it.
- **The JIT starts with the program** (`pc16.c`'s `dos16_run_ms()`), not
  at a DPMI client's switch, and **a program's image loaded over
  translated code drops it** (`dos16.c`: EXEC and overlays) -- the next
  program's PSP is often the same paragraph.

**A RUN ENDS ON THE INTERPRETER'S INSTRUCTION** (built with stage 6, every
mode). A chained run stopped at the first branch past `c->jit_stop`, up to
a block's length late; DOS slices end where the PIT or a card is due, so
a translated game took its interrupts a few instructions from where the
interpreter did -- Monkey Island's sound parted from the interpreter's at
25.7 s, Wolfenstein's pictures soon after. Now, QEMU's icount shape:

- **The whole block fits, or none of it runs**: at the block's head,
  `c->steps` with the run's count and the block's length against
  `c->jit_stop`, before every pass and every chained or cached jump in;
  otherwise `JIT_EARLY_FULL`, and the interpreter runs the last few
  instructions to the end.
- **An instruction that counts more than one** -- a REP, each repetition
  -- breaks the sum: after one, the block leaves unless a whole block still
  fits (`jit16.c`'s `past_fit()`). A REP STOSW clearing 64 KiB carried
  Monkey Island's block 4 instructions past the slice's end.
- What it bought: **a translated run is the interpreter's, instruction for
  instruction** -- the same count, pictures and sound over a whole game
  (`dos16_check run ... --ppm --every --wav`, with and without
  `--no-jit`), an oracle stage 6 was tested against. It cost nothing
  measurable: DOOM's and Quake's timedemos, Duke's and Heretic's demos run
  in the HEAD build's time.
- It also surfaced two older faults the overrun had hidden or the new
  random cases hit: **a hardware interrupt reflected down to real mode
  returned with real mode's arithmetic flags** (`dosdpmi16.c`'s
  `rm_return()`, a software INT's answer) -- `dpmitest`'s IRQ 1 step had
  passed only because translated code never stopped between its CMP and
  JAE; and **a fault on an instruction's first byte reported the previous
  instruction's CS:IP** (`cpu16.c`'s `step()`).

- **Measured** on the dev host, the same instructions translated and
  interpreted at `--cycles 60000` (the Pentium setting): Keen 4's title
  and demos 25 s, 23.2 -> 2.0 s; Monkey Island 30 s, 24.7 -> 2.8 s;
  Wolfenstein 3-D's demo 40 s, 29.8 -> 5.0 s; Second Reality 60 s, 56.6
  -> 8.4 s. A REP's repetitions count as instructions, not as translated
  ones, so Wolfenstein's "60% translated" undersells it. On the ASUS
  (`w16 --cycles 60000 --stats`, Monkey Island's RUN.BAT, 70 s): 33% of
  real time interpreted, 1.2 pictures a second; 100% translated, its
  milliseconds taking 16.3 s of the 70, 98.3% of instructions translated.
- **Tested** by `cpu16_check`'s `16 jit real` and `16 jit seq real` (the
  random 16-bit cases with paragraphs for segments, data at a random
  paragraph, the stack at 3000h, code at 4000h) and `jit_real_test()` (a
  program of segment loads, far calls and returns, INT n and IRET, POPF of
  a word without IOPL under V86, CLI and STI, a BOP stub, a store into CS
  and TF set every 16th pass, the INT 1 handler summing where it traps),
  with ten positive controls; a generator kind of DS and FLAGS loaded
  through the stack in every JIT mode, whose control is real mode's forms
  translated in 32-bit code (DOOM's general protection fault); and
  `dpmitest`'s "irq flags" step.

### The program's own protected mode -- BUILT 2026-12-07

A DOS program that sets CR0.PE itself under HIMEM alone (`cpu16.c`'s
`gpm`: DOS/32A's and PMODE/W's raw switch, Ultima VII's Voodoo) is
translated as w16's own protected mode is, at CPL 0; `jit16_run()` refused it
until then. V86 mode, the outer rings and paging were refused too from 2026-12-12 until they were
translated the next day (below, "Paging, V86 mode and the outer rings"). Why this shape: `docs/decisions/gui-w16.md`, "The JIT trusts
the program's own selectors until one is loaded with another descriptor".

- **Keyed and guarded on selectors and `desc_gen`**, which a gpm load
  bumps when its selector names another descriptor than registers held
  under it in this generation (`gpm_hidden()`, `jit16_seg_loaded()`):
  the program rewrites its GDT with plain stores, and its next load of
  the same selector is the only moment the segment changes. Until
  2026-12-13 any change of the register's own hidden descriptor bumped,
  so a load switching between two selectors ended the block that called
  it out and emptied the jump cache.
- **A block's mode** is its key's (`jit_mode()`), and PUSHF keeps
  real mode's IOPL and NT bits in gpm; a single-step trap keeps the
  interpreter, as in real mode.
- **Called out or ended at**, as in w16's protected mode: segment loads,
  far transfers, INT n, IRET, POPF, LGDT and MOV CR0 (CLI and STI are
  translated since 2026-12-12, above).
- **Measured** on the dev host: DOOM bound to DOS/32A under HIMEM alone,
  30 emulated s of its demo, 42.1 s interpreted (HEAD 43.0 s, 0.008%
  translated) -> 4.7 s, 95% of instructions translated; Ultima VII from
  its intro into Trinsic, 70 emulated s, 23.7 -> 7.8 s. The last picture
  of each identical translated and interpreted.
- **Tested** by `tools/w16/dos/gpmjit.asm` in `dos16_hostcheck.py`,
  translated and interpreted: a 32-bit and a 16-bit loop through DS
  reloaded with the same selector after the program moved its entry, a
  far CALL to a moved code entry, PUSHFD's IOPL 3, single-step traps, and
  a trap after POPF set TF behind a MOV SS a block called out (which
  held the trap back: `cpu16_jit_step()` now clears `trap_skip`); five
  positive controls, each red at its own step.

### Rewritten opcodes, stores beside code, 16-bit code on a 32-bit stack -- BUILT 2026-12-08

Profiled on the dev host (an -O2 `dos16_check`, `perf -e cpu-clock:u`,
30 emulated seconds of each demo): Heretic spent 28% of its time in the
interpreter, Duke Nukem 3D 18% there and 9% in the dispatcher (23
million runs).

- **Heretic's column drawer rewrites an OPCODE**: an unrolled loop of
  23-byte pieces, a RET written over the opcode of the piece a column
  ends at before the call and the `8A` put back after -- two drops a
  column, and after 32 a block start was the interpreter's for good
  (5,344 drops in 30 s). **A rewritten byte outside an operand is now
  GUARDED** (`jit16_x86.c`'s `fields_of()`, `guard_cmp()`): compared
  with what it held when the block was made, as the block reaches the
  instruction, which is left to the interpreter when it differs; the
  bytes are named in the block's fields, so a store there keeps the
  block. Opcodes, ModRM bytes and branch displacements alike.
- **A store into a code line ran the interpreter** (an early exit, the
  store, the dispatcher) even when it kept every block: Duke's operand
  patches, 6.5 million in 30 s. **It now runs on in its block when the
  write map (`j->wmap`) says no live block compiled the bytes in and no
  line is marked rewritten** (`check_tail()`) -- QEMU's notdirty write,
  which invalidates only what is there. A store that does touch a
  block's bytes, or lands where a dropped block is still being learnt,
  takes the old way. Such a store records no rewrite, so code there not
  yet translated is compiled with the value and dropped once later.
- **DOS/4GW's 16-bit interrupt code runs on the program's flat stack**
  (SS's B bit set, ESP past 64 KiB), and a 16-bit block left the
  interpreter every PUSH and POP there: 5.1 million early exits in
  Duke's 30 s, about 13,000 interrupts an emulated second. **A 16-bit
  block is now made for one kind of stack** (`x->ssbig`, its key's:
  `jit16.c`'s `ss_big()`), pushing on ESP for a big SS, and leaves when
  SS turned into the other kind under it (`ss_kind()`).
- **Measured**, the same instructions on the dev host: Heretic 4.08 ->
  3.56 s (306 drops), Duke 5.61 -> 5.16 s (12.2 million dispatcher runs),
  Quake unchanged; the last picture of each the same, and the memory of
  Keen 4, Second Reality, Monkey Island, Tyrian, DOOM and Ultima VII
  after 30 s the same as before (`--digest`, the host's `time()` pinned:
  the CMOS clock reads it).
- **A 32-bit block's segment loads were not Duke's cost**, as had been
  supposed: of 7.7 million MOV-to-segment call-outs, 2,289 changed DS or
  SS (the rest are ES, or the same selector again). Leaving through the
  jump cache after them (QEMU's `lookup_and_goto_ptr`) was built and
  measured as noise, and taken out. What is left of Duke's dispatcher
  runs is DOS/4GW's interrupt path in 16-bit protected mode: blocks
  ending at RETF (3.6 million), LAR (2.0 million), IRET (1.2 million),
  far CALL and INT, none of which this mode then translated (since
  2026-12-09 it does: "Far transfers in 16-bit protected mode").
- **Tested** by `cpu16_check.c`'s `jit_patch_test()` (Heretic's shape: a
  RET moved through eight pieces 300 times, few drops, mostly
  translated, the stores beside the loop not exits) and
  `jit_bigss_test()` (PUSH, PUSHF, CALL, RET, POP and POPF in 16-bit
  code at ESP 1F000h), both against the interpreter; six positive
  controls in `cpu16_hostcheck.py`.

### Far transfers in 16-bit protected mode, a block across a page -- BUILT 2026-12-09

Jazz Jackrabbit (Turbo Pascal under Borland's RTM) polls DOS from its
intro with far calls, a far CALL, RETF n or INT every few instructions:
128 million dispatcher runs in 20 emulated seconds, 82% of the host's
time outside translated code (leaving the block, the interpreter's
`step()`, the jump cache, `jseg_sync()`), and 2% in the DOS calls
themselves. Duke's 12.2 million were DOS/4GW's interrupt path (RETF,
LAR, IRET, far CALL, INT) and 3.2 million at one 32-bit MOV EAX,imm32
whose immediate is on the next page, which a one-page block could not
hold.

- **QEMU's shape: a helper does the transfer, then
  `lookup_and_goto_ptr`** into the target's block (`jit16_x86.c`'s
  `pm_far()`, then `exit_r9()`), where a block used to end.
- **ONLY BETWEEN THE PROGRAM'S OWN CODE SEGMENTS.** A thunk or a
  sentinel runs host code that may run the program again, and a nested
  run may flush the arena under the waiting block, the reason transfers
  ended blocks before. With `c->jit_far` set, the interpreter's
  `far_jump()` declines any target but a present code segment reaching
  the offset, before it touches CS:IP; what the instruction already did
  (SP, FLAGS) is put back and the block leaves before it, for the
  interpreter to run as it always did. A direct far CALL into a thunk
  (a Win16 import) is not translated at all.
- **RETF, RETF n, and far CALL and JMP, direct and through memory**,
  with a 16-bit operand, do their stack work in translated code, on
  either kind of stack, and only CS's load in C (`jit16_far_to()`:
  the descriptor, the limit, the same size, `c->jseg`). **IRET, INT n
  and the 66 forms** are the interpreter's from inside the block
  (`jit16_far()`), a call-out that may change CS:IP. **INT n only where
  `intr` merely delivers** (`c->intr_delivers`: the DPMI host's
  `dosdpmi16_int()` pushes a frame and points CS:IP at a handler); a
  Win16 program's INT 21h is answered in C that may call back, and
  stays the interpreter's. **A block goes on only into one of its own
  size**, told by the new CS's descriptor: the delivery leaves
  `c->cs32` to the next fetch, and a 32-bit block entered from a 16-bit
  one would find the arena's base where it keeps DS's. The DPMI host's stubs (`bop_cs`) a transfer
  reaches stop the dispatcher, which never translates them.
- **A block left early clears `c->jit_probe`**: the interpreter's far
  transfers set it from inside call-outs, and it sent the run loop
  straight back into the block that began with the declined CALL, which
  declined it a second time before the interpreter took it.
- **LAR and LSL are called out**: `insn_len()` had no length for them,
  so a block ended there.
- **A BLOCK'S LAST INSTRUCTION MAY REACH 14 BYTES INTO THE NEXT PAGE.**
  Instructions start on the block's own page, whose list it stays on; a
  store into a page's first 14 bytes also walks the list of the page
  before (`drop_by_store()`), and a page's code lines are made again
  from the blocks reaching into it too (`lines_rebuild()`). QEMU lists
  such a block on both pages; one list and a look back suffice when the
  reach is at most an instruction.
- **Measured** on the dev host (`dos16_check run ... --jit-stats`, the
  same instructions before and after):

  | | before | after |
  |---|---|---|
  | Jazz's intro, 20 emulated s | 17.8 s, 128 M dispatcher runs | 12.5 s, 22 M |
  | Duke's demo, 30 emulated s | 5.29 s, 12.2 M | 4.95 s, 2.2 M |

  On the ASUS (`w16 --stats`, Jazz's intro's first 15 s, old `w16`
  against new): 99% of real time either way, the pacer's count 23,705
  -> 30,729 instructions an emulated millisecond, dispatcher runs
  19.6 M -> 4.5 M.

  The memory and last picture of DOOM, Jazz, Keen 4, Second Reality and
  Monkey Island after 30 s the same as before (`--digest`, `time()`
  pinned). What is left of Jazz's dispatcher runs is INT 21h reaching the
  host's stub (22 M); of both games' time, the segment loads called out
  (Jazz: MOV sreg, POP DS, STI and POPF 22 million each, LES 17 million),
  and Duke's 32-bit code's INT n.
- **Tested** by `cpu16_check.c`'s `jit_pmfar_test()` (far CALL direct
  and through memory, JMP, RETF, RETF n, IRET, INT n delivered and
  answered, INT n into a 32-bit segment, LAR, LSL, a thunk reached
  through memory and by IRET,
  declined, exactly once each, on a 16-bit and a big SS),
  `jit_int32_test()` (INT n into a 32-bit segment, DS outside the
  arena) and `jit_cross_test()` (a MOV whose immediate, on the next
  page, a loop rewrites), against the interpreter; their positive
  controls are in `cpu16_hostcheck.py`'s list.

### Segment loads, flags, ENTER and POP r/m in protected mode -- BUILT 2026-12-10

After the far transfers, Jazz's intro spent 74% of the host's time
outside translated code (dev host, `perf -e cpu-clock:u`): the call-outs
for MOV sreg, POP DS, STI and POPF (22 million each in 20 s), LES (17
million) and ENTER (11 million) -- each the interpreter's whole `step()`
and then `jseg_sync()` over all six registers -- and the descriptor
lookups under them. Duke's were the same instructions in smaller
numbers, POP r/m (5.2 million), and INT n ending its 32-bit blocks.

- **A segment load is a small helper, QEMU's `helper_load_seg()` and
  DOSBox's `CPU_SetSegGeneral()`** (`jit16.c`'s `jit16_sreg()`): the
  selector checked by `cpu16_pm_sreg_to()`, which `cpu16_load_sreg()`
  now shares, the register and its one `c->jseg` entry loaded, and what
  else the instruction writes -- SP for a POP, the offset register for
  an LES -- written with it. The translated code (`pm_sreg()`) reads the
  operand and pops the stack; a selector that would fault is refused
  before anything changed, and the block leaves before the instruction
  for the interpreter to fault there.
- **The same selector again stays inline in a 16-bit block**: LES
  reloads one 99.9% of the time, where MOV DS and POP DS switch between
  two almost every time (Turbo Pascal's PUSH DS / MOV DS / POP DS). The
  shortcut also asks that the register's `c->jseg` reach is not 0,
  since a descriptor freed under a loaded register bumps `desc_gen`
  and leaves the selector in the register: the interpreter then loads 0
  (`freed_null`) or faults, and the helper does the same.
- **A 32-bit block's DS and SS are compiled in**, so a load that
  changes either leaves the block after it; ES, FS and GS run on.
- **CLI, STI and a word's POPF are translated in w16's own protected
  mode**: the interpreter only sets FLAGS there (masked by `fmask()`, no
  IOPL check), and an interrupt comes between runs, never after a
  particular STI. CLI and STI are translated in the program's own
  protected mode too (2026-12-12), where the interpreter does them no
  differently; its POPF keeps IOPL and NT and stays called out. Descent
  II's PIT delay loop (OUT 43h, IN 42h twice between a CLI and an STI)
  had left its block at both, 31 million times on the ASUS.
- **An access that touches a device's window is called out from inside
  its block** (2026-12-12, `window_callout()`), as QEMU's `io_writex()`
  is from a TB and 86Box's and DOSBox's page handlers from their
  dynarecs: `check_tail()`'s window jump goes to the whole instruction
  handed to `jit16_callout()`, and the block runs on after it. It left
  the block before, and Descent II's movies -- each 16-bit pixel stored
  into the 3D card's LFB -- ended a block 58 million times in 50 s.
  Exact for the reason leaving was: every check comes before the
  instruction changes anything. An instruction that ends its block, or
  leaves flags in the host's, still leaves (its exit as before).
- **A store into the 3D card's window is not the interpreter's at all**
  (2026-12-26, `jit16_card_store()`): the window jump leaves the checked
  arena offset in eax, so `window_callout()` hands it and the value -- a
  register's, or a constant -- to one call of the card's `wr`, as
  `jit16_port()` does a port's -- counted and left as a call-out is, the
  x87 not parked, since that `wr` is integer code (`cpu16.h`'s `mmio[]`).
  Any other window takes the call-out. Screamer 2 streams 39 million such
  stores through Glide in 15 s of a race. `--jit-stats` counts them.
- **FST and FSTP of a float go the same way** (`jit16_card_fst()`): Glide
  stores a triangle's vertices into the card's registers so, 11 million
  times in 30 s of Shortcut. The helper does the store itself on the live
  x87 and keeps its pointers. With an exception unmasked the store might
  not happen, and it is the interpreter's. The two together: 10% less
  work on the CPU's thread in Shortcut and in Trip, on the dev host.
- **A MOVSD is done in the block** (2026-12-26, `movsd()`): 32-bit code,
  forwards, ES the segment DS is, as in a DOS extender's flat program --
  a load and a store under DS's compiled checks. TRAP: in the program's
  own tables one selector may have been loaded twice with its entry
  rewritten between, so ES's hidden descriptor is compared, not only its
  selector. Anything else, and any under paging, is `jit16_movs()`'s as
  before. 3% of Shortcut's CPU thread.
- **The x87's pointers stored once a run of x87 code** measured nothing in
  Shortcut or Trip and was dropped then; it is in since Redguard ("Less
  code for the same instructions", below).
- **SAHF is the host's own** (2026-12-26): a 387 compare is FCOMP, FNSTSW
  AX, SAHF and a Jcc, and the call-out for the SAHF was Shortcut's
  commonest, 14 million in 28 s. Its five flags are pending as an ALU's
  are; OF, which it leaves alone, stays the host's or `c->flags`'. A host
  whose 64-bit mode lacks SAHF (the first x86-64s) still calls out.
- **ENTER with level 0 and POP r/m are translated in every mode**; a POP
  r/m whose address uses ESP (a 386 works it out after the pop) or which
  pops into SP is still called out.
- **INT n from 32-bit code goes through `jit16_far()`** as 16-bit
  code's does, where `intr` only delivers; it goes on only into a
  32-bit handler's block.
- **A faulting load is now counted as the interpreter counts it.** The
  old call-out ran the instruction inside the block and left without
  counting it, where the interpreter's run loop counts a faulting
  instruction; Jazz's run-time library probes 38 selectors this way
  in its first seconds, so its instruction count moved by 38.
- **Not done: INT 21h still leaves translated code** for the DPMI
  host's stub (22 million dispatcher runs in Jazz's 20 s), as QEMU's
  user-mode syscalls and DOSBox's callbacks leave theirs. Its seek's
  `fstat()` is 1.1% of the time; a cached size was not worth one a
  duplicated handle could make stale.
- **Measured** on the dev host (an -O2 `dos16_check`, the same
  instructions before and after): Jazz's intro 12.6 -> 9.7 s for 20
  emulated seconds, 26% -> 35% of the time in translated code; Duke's
  demo 4.95 -> 4.20 s for 30. On the ASUS (`w16 --stats`, Jazz's
  intro's first 20 s, old `w16` against new): 99-100% of real time
  either way, the pacer's count 29,731 -> 36,034 instructions an
  emulated millisecond, the instructions called out 34.6 M -> 2.7 M. The memory of DOOM, Keen 4, Monkey
  Island, Second Reality, Heretic and Jazz after 30 s the same as before
  (`--digest`, `time()` pinned); Tyrian's and Duke's differ from run to
  run on the old build too.
- **Tested** by `cpu16_check.c`'s `jit_pmsreg_test()` (MOV, POP, LES
  and LDS, DS toggling, a freed selector reloaded, a dword POP ES still
  called out, a not-present one refused, CLI, STI, POPF, ENTER, POP r/m,
  on a 16-bit and a big SS) and `jit_pm32_test()` (INT n into a 32-bit
  handler, ES loads, a DS change, ENTER, POP r/m, POPFD), against the
  interpreter; six positive controls in `cpu16_hostcheck.py`.

### The DPMI host's stubs inside a block, segments by memo -- BUILT 2026-12-10

After the segment loads, Jazz's intro still went back to the dispatcher
22.4 million times in 20 emulated seconds. Every one was the same call:
INT 21h 4201h, Borland's FilePos, 1.1 million a second, reaching the
host's stub through RTM's INT 21h hook, which chains on by a far JMP --
so `jit16_far()` alone never saw it arrive. Each call is six far
transfers (a far CALL, a CALL FAR [m], the INT, RTM's JMP FAR [m], two
RETFs): all 133 million of Jazz's.

- **The stub's BOP runs in the block's jump-cache lookup**
  (`jit16.c`'s `host_stub()`, called from `jit16_lookup()`): every way
  there -- INT n, a far JMP or CALL, a RETF -- ends in that lookup of
  the new CS:IP, so the BOP is stepped there, as the interpreter would
  step it next, and the block goes on into the program's code it
  returned to. QEMU's user-mode syscalls and DOSBox's callbacks leave
  their loop instead; leaving here cost a dispatcher run, a full
  `jseg_sync()` and the interpreter's turn, theirs a hash lookup. The
  BOP sees the time it runs at: the block passes its count not yet in
  `c->steps` (r15), which is added for the step and taken off again.
  Only from a 16-bit block, only when both instructions fit in the run,
  and the block goes on only into w16's own 16-bit protected mode; a
  fault, a wait, a reflection to real mode, a cut or a descriptor
  change leaves for the dispatcher with the interpreter's state.
- **A selector's reach is remembered by (selector, `desc_gen`)**
  (`memo_of()`, 64 entries): `jseg_fill()` and `jit16_far_to()` looked
  its descriptor up and worked its reach out again at every far
  transfer. Only in w16's own protected mode -- `gpm_desc()` answers in
  a temporary, and a paragraph is no selector -- and cleared by a
  flush, which a test driver pairs with a reset `desc_gen`. A far
  transfer refills only CS's entry.
- **Not done: a direct far CALL or JMP is not chained** -- 22 million
  of the 133 million, an estimated 3% of Jazz's time; the RETFs and the
  far transfers through memory are indirect and already take the jump
  cache (roadmap).
- **Measured** on the dev host (an -O2 `dos16_check`, `time()` pinned,
  the same instructions and the same memory digest before and after):
  Jazz's intro 9.7 -> 8.5 s for 20 emulated seconds, dispatcher runs
  22.4 M -> 160 k; Duke, Quake's timedemo, DOOM and Heretic unchanged
  within noise. Of the 8.5 s, 60% is still C: the jump cache's lookups
  (~11%) and the INT's own delivery, BOP and IRET through the
  interpreter (~15%).
- **The x87 parking at port call-outs is no longer a cost**: Quake's
  timedemo makes 111 thousand port call-outs now (14.5 million when
  the item was written), spends 93% of the host's time in translated
  code, and `cpu16_x87_park()` is not in its profile; the roadmap item
  went.
- **Tested** by `dos16_hostcheck.py`'s `pmloop` (`tools/w16/dos/pmloop.asm`):
  INT 21h through a hook chaining on by a far JMP, four thousand times,
  the PIT latched after each, then a selector's base moved and read in
  a hot loop -- translated and interpreted alike, the stubs' BOPs run
  in blocks; three controls (the BOP not counted, the BOP left to the
  dispatcher, the memo kept across a descriptor change).

### Wait loops passed idle -- BUILT 2026-12-12

A DOS game waiting for its timer spins: Tomb Raider's frame limiter
(`0160:1c65b5`) reads a tick count an interrupt bumps, swaps it with the
last, subtracts, and goes round while nothing came -- on the ASUS a whole
host core, beside the 3D card's threads that wanted it. DOSBox spins
there too; PCSX2's wait-loop detection and Dolphin's idle skipping do
not, and this is their shape.

- **Found as it translates** (`jit16_x86.c`'s `spin_note()`): a block
  that branches to its own start, every instruction a move, a load or
  store, or arithmetic other than ADC and SBB -- no I/O, no call, no
  stack, no string, no x87, no segment -- each Jcc testing flags the
  block set, and NO REGISTER CARRIED ROUND: every register byte it
  writes, it writes before it reads (a bit per byte, so `mov al, [x]`
  leaves AH alone), and none it writes making an address. One pass then
  depends only on the memory its operands name -- at most `JIT_SPIN_OPS`,
  none a rewritten displacement.
- **Checked at its head** (`jit16.c`'s `jit16_spin()`, called from the
  loop's back edge): the values at its operands now against a pass ago
  (`c->steps` a pass's length apart). The same, and every pass after is
  that pass until an interrupt changes the memory: `c->waiting` and
  `c->cut`, the block leaves, and `pc16.c`'s run loop moves the clock to
  the next event idle, as a HLT's is. A device window's address (`mmio`)
  is never the same, its answer may move with time alone.
- **Only a DOS machine's** (`c->wait_skip`, set by `dos16_init()`): a
  Windows program's runner has no such clock. `dos16_check
  --no-wait-skip` runs every pass, the comparison.
- **Measured**: the same digest, picture and frames skipping or not in
  Tomb Raider, DOOM, Heretic, Quake, Duke Nukem 3D and Keen 4 (30
  emulated seconds each). Tomb Raider's machine 0% to 50% idle
  headless; on the ASUS 29% halted, the 3D card's drawing 30.1 to 27.5
  ms a frame, the frame rate within noise (27.1 to 27.3): the frames
  that miss 30 are the ones whose drawing alone takes over 33 ms. DOOM's
  tic wait goes through a CALL, more than one block, and is not one.
- **Tested** by `dos16_hostcheck.py`'s `waitloop`
  (`tools/w16/dos/waitloop.asm`): Tomb Raider's shape waiting 2 s,
  most of it idle (`TIMING`'s entry) in the same emulated time as
  interpreted; loops changing memory, carrying a register, and moving an
  address register run every pass; four controls (never skipped, memory
  not compared, the register rule off, the address rule off).

### Paging, V86 mode and the outer rings -- BUILT 2026-12-13

Windows 3.11's enhanced mode runs everything under paging: WIN386's
32-bit ring 0, the 16-bit ring 3 of KRNL386 and the programs, and V86
mode for DOS (`docs/design/dos-design.md`, "Stage 4 as built: the JIT
under paging" -- what it measured and why each choice).

- **Every access through the soft TLB** (`pg_probe()`), QEMU's softmmu
  shape: inline, the linear address's entry in `c->tlb` compared (page
  and permission, D for a store), its frame put in; a miss calls
  `cpu16_tlb_fill()` with the registers a check may carry saved, a fault
  leaves before the instruction, a page crossing is the interpreter's.
  The checks on the physical address after it are the ones every access
  had: the arena's bounds, a device's window, the code lines.
- **The key names the CPL and paging** (`jit_mode()`, `JIT_MODE_PG`): the
  probe's user bit and an outer ring's CLI and STI are compiled in.
- **Chained only within a linear page under paging** (`link()`), QEMU's
  goto_tb rule; a TLB flush bumps `desc_gen`, which the jump cache
  already checks. Under paging the jump cache is indexed by the linear
  address, a page's starts in one run of slots (`JIT_JC_PAGE_BITS`;
  QEMU's tb_jmp_cache hash), so INVLPG empties that page's run and the
  one before (`jit16_invlpg()`) and the fetch window, not the whole cache
  (2026-12-13). Runs of 64 slots evicted each other inside WIN386's hot
  ring-0 pages -- 38 million of 60 million misses were two starts of one
  page in one slot; runs of 256 left 5.6 million (2026-12-14). Entering and leaving V86 mode bumps nothing: blocks, the
  jump cache and `c->jseg` are kept per mode (`jit_mode()`), and one
  value may be a paragraph and a selector in turn.
- **V86 mode is real mode** but for CLI, STI, PUSHF, POPF, IRET, INT n
  and INT3, which are the interpreter's; an outer ring's CLI and STI too.
- **A faulting call-out counts its instruction** (status 1), as `run()`
  does: a trapped OUT in V86 mode counted as not run left translated
  runs a step behind the interpreter per trap.
- **Tested** by `tools/w16/dos/pgjit.asm`, every step after 200 passes of
  its code, each mechanism with a positive control.

### WIN386's segment loads, far transfers, POPF and ports in a block -- BUILT 2026-12-14

A profile of WfW's first 23 emulated seconds after the round above put
20% of the host's time in translated code: 60 million call-outs, 20
million blocks ending at a far transfer, and a REP MOVS the copy in one
piece refused 3.7 million times (`docs/design/dos-design/win311.md`,
"Windows 3.11's speed, round 2"). What QEMU does for each is a helper
with no decoding, and `lookup_and_goto_ptr` after anything that ends
the TB; this follows it.

- **Segment loads in the program's own protected mode** (`pm_sreg()`,
  `jit16_sreg()`): MOV, POP, LES and its kin load through
  `cpu16_gpm_sreg()`, `gpm_load()` asked QUIETLY -- a load that would
  fault changes nothing and raises nothing, the block leaves before it
  (status 2) and the interpreter raises the #GP, #NP or #SS. The
  program's tables are read at every load, even for the selector the
  register holds: the inline skip w16's own mode takes is not taken.
- **A 32-bit block whose DS or SS becomes another segment goes on
  through the jump cache** (status 3, `exit_r9()`) to the block made for
  it, instead of the dispatcher -- WIN386's ring 0 switches DS between
  null, its flat selector and a VM's segment millions of times a minute.
- **A lookup enters past the bases' loads** (`b->reseg`, the prologue's
  `mov r12`/`r14`): a body entered through the cache keeps the r12 of
  the last block the dispatcher entered, and one made under a null DS
  loads none. The trap: `gpmjit.asm` saw no difference until an SMSW
  ended a block under the null DS, so that the dispatcher entered the
  next one -- a lookup's r12 is otherwise always the arena's.
- **Far transfers there** (`pm_far_op()`, `jit16_far()`): IRET, RETF, far
  CALL and JMP, INT n, each the interpreter's from inside the block,
  which then goes on through the jump cache into any ring, size or V86
  mode -- the lookup keys on all of it. No nested run can happen there:
  `gpm_int()` goes through the program's IDT.
- **POPF** pops inline and masks through `cpu16_popf()` (IOPL and IF kept
  above CPL 0), leaving if TF came on. **IN and OUT** are
  `jit16_port()`: the access itself, the time first added as a call-out
  adds it; where the TSS's I/O bitmap decides -- V86 mode, an outer ring
  above IOPL -- it is `jit16_callout()`'s.
- **Not done**: the far transfers' own cost, 289 host cycles each in the
  interpreter, 16.7 million in 23 seconds; FS and GS operands in a
  32-bit block (4.6 million call-outs); WIN386's ARPL breakpoints, which
  fault by design.
- **Tested** by `tools/w16/dos/gpmjit.asm`, seven positive controls, all
  red: DS switched through null in a hot loop, one selector reloaded
  while its entry moves, #NP at a translated load, OUT then IN of CMOS,
  POPF setting TF, and REP MOVSB over overlapping bytes both ways.

### Windows' own far transfers in a block -- BUILT 2026-12-15

Real work under WfW (WinTach through WIN386, `tools/bench/wfw_bench.py`)
makes a far transfer about every 16 instructions: 84 million in its run,
98% of them 16-bit far CALL and JMP to an immediate and RETF (n) at the
same ring -- Win16 code calling across its segments. Each was the
interpreter's whole (`jit16_far()`): the decode, a fetch window made
again for the new CS, the stack through `mem()`, the descriptor through
`pg_span()`. With the segment loads they were over half the host's time.

- **QEMU's shape**: a far CALL or RETF is a helper call with the operands
  decoded at translation (`helper_lcall_protected()`,
  `helper_lret_protected()`), then `lookup_and_goto_ptr`. SaunaOS goes a
  step further for the common case, as it does in w16's own protected
  mode: the block does the stack work.
- **Built** (`jit16_x86.c`'s `pm_far()`): in a 16-bit block of the
  program's own protected mode those four do their pops and pushes
  inline, then `jit16_gpm_far_to()` loads CS through
  `cpu16_gpm_cs_to()` -- the entry read from the table at every transfer,
  as a 386 reads it, and only a present 16-bit code segment at the same
  ring accepted, by `gpm_ret_target()`'s and `gpm_code_ok()`'s rules.
  Anything else -- a call gate, another ring, a fault to raise -- is
  refused with nothing changed (a CALL's pushes went only below SP), and
  the block goes on through `jit16_gpm_far()`: `cpu16_gpm_far16()`, the
  interpreter's `gpm_call()`, `gpm_far()` or `gpm_ret()` with the
  operands the translator decoded, a fault raised at the instruction.
  Its target comes in a fifth argument (`callout_emit()`, r8d). Far
  transfers from 32-bit blocks, through memory, IRET and INT n stay
  `jit16_far()`'s.
- **Two smaller costs found on the way**: `jseg_of()` returned its
  12-byte struct assembled through the stack, and the reload stalled on
  store forwarding -- 74% of its samples on one instruction; it writes
  through a pointer now. `gpm_entry()` reads an entry that lies in one
  page through the TLB, not `pg_span()`'s walk.
- **Measured** on the dev host (`wfw_bench.py`, best of 2, against
  e01d0945a): 12.26 s to 8.52 s (-30%) -- not decoding 11%, the stall
  and the entry read 6%, the inline stack work 13%. The memory digest
  is the old build's in every run.
- **Left** (roadmap): the segment loads (61 million of 66 million name
  another selector, so there is no reload to skip; by memo since, the
  next section), the jump cache's
  lookup after every transfer, and LODS and STOS in 16-bit code called
  out.
- **Tested** by `gpmjit.asm`'s new step (a far CALL with RETF 2, the same
  through a 286 call gate, a JMP FAR, the routine's entry moved halfway),
  two positive controls, both red: SP not written back by the inline
  path, and a CALL done as a JMP by the called-out one.

### The program's own tables' loads by memo -- BUILT 2026-12-15

After Windows' own far transfers went into the block, WfW's real work
(`wfw_bench.py`) spent about a quarter of the host's time loading
selectors from the program's own GDT and LDT: 66 million data-register
loads and 84 million CS loads in its run, almost all of a selector other
than the register held. Each read the entry, ran the 386's checks,
parsed it (`gpm_parse()`), kept the selectors seen (`seen_same()`, a
cache miss into a 16K-entry table) and found its reach (`jseg_of()`).

- **What a 386, QEMU and Bochs do**: read the descriptor at every load and
  keep no cache by selector (`helper_load_seg()`, Bochs's
  `parse_descriptor()`). QEMU's load is cheap because its hidden state is
  the raw fields; SaunaOS's carries the reach its blocks compile in and the
  selectors seen that guard them, which QEMU's blocks do not need.
- **Built** (`jit16.c`, "THE GPM MEMO"; `cpu16.c`'s `gpm_take()`): the
  entry is still read at every load, as a 386 reads it, and the checks
  still run on its access byte; then a direct-mapped memo of 256
  selectors, keyed by index and TI, answers for the entry's eight bytes in
  this descriptor generation -- the parsed descriptor and the reach copied
  in, the selectors seen skipped. Data loads through `jit16_sreg()` and CS
  through the inline far transfers (`gpm_set_cs()`) share it, and a load
  makes the register's `c->jseg` itself, so `jseg_sync()` after a far
  transfer finds it current.
- **The invariant**: a slot is made only while this generation's epoch of
  the selectors seen is live and holds its descriptor, so a hit is a load
  `jit16_seg_loaded()` would have passed unchanged. A load that BUMPED
  makes no slot: the next load then begins the epoch, and seeds it from the
  register's previous selector -- which a hit would skip, leaving a block
  compiled under that selector trusted after its entry moved.
- **Measured** on the dev host (`wfw_bench.py`, best of 3, against
  bd485d38f): 8.51 s to 6.87 s (-19%), the same memory digest; 99.8% of
  150 million loads answered by the memo.
- **Tested** by `gpmjit.asm`'s new step (DS held across the load that
  began a generation, away by a load the memo answered, back after its
  entry moved) and three positive controls, all red: the entry's bytes not
  compared, the generation not compared, and a slot made by a load that
  bumped.

### The block after a far transfer by its site -- BUILT 2026-12-15

With the far transfers in the block and the loads by memo, `jc_get()`
was WfW's hottest function (9.5%, `wfw_bench.py --perf`): 97.7 million
lookups in the run, 84 million of them after a far transfer, and each
two dependent loads missing L1 -- the slot, then the block's key spread
over two cache lines. The lookup was cheap; there were simply many.

- **What QEMU and DOSBox do**: QEMU does not chain a far transfer -- the
  helper loads CS (`helper_lcall_protected()`), then
  `lookup_and_goto_ptr` goes through `tb_jmp_cache`, our shape. DOSBox's
  dynamic core ends the block at every far transfer. SaunaOS goes a step
  further: a direct far CALL or JMP has one target, and WfW's RETFs
  mostly return to one place.
- **Built** (`jit16.c`, "THE FAR SITE"; `jit16_x86.c`'s `pm_far()`): a
  16-bit block of the program's own protected mode ends at its far
  transfer, so it keeps one `struct jfar` -- the block it went on into
  last, with the key `jc_get()` checked it by (CS:IP, generation, mode,
  stack size). `jit16_gpm_far_to()` loads CS through the table as before,
  then answers the block itself: the site's when its key matches, else
  the jump cache's, the site refilled. One call where there were two, and
  on a hit neither the slot nor the target's struct is read.
- **Not a chained jump**: CS's entry is still read at every transfer, as
  a 386 does (and checked: by its bytes since, the next section), so the transfer stays a call; and under
  paging a link may join blocks on one linear page only (`link()`), where
  the site goes anywhere.
- **The invariant**: a site's hit is what `jc_get()` would answer. Its
  block is live while no block was dropped since (`block_drop()` counts,
  and is the one way a block goes before a flush), and its page's slots
  were not emptied while no INVLPG came since (counted; a CR3 load moves
  the generation). **The trap**: the lookup on a miss may run a DPMI host
  stub's BOP, and a flush there frees the block holding the site -- the
  site is written only if no flush came.
- **Measured** on the dev host (`wfw_bench.py`, best of 3, against
  66bbb4dad): 6.89 s to 6.53 s (-5%), the same memory digest; 82.6 of
  83.4 million direct transfers went on through their site, and
  `jc_get()` fell to 3.0%. Less than the lookup's share, because what
  remains is the transfer's own work (~20%, roadmap).
- **Tested** by a step each in `gpmjit.asm` (a far CALL into code a
  store rewrites halfway: its block dropped) and `pgjit.asm` (a 16-bit
  far CALL into a page INVLPG remaps alone), and three positive controls,
  all red at their step: the generation, the drops and the INVLPGs not
  compared.

### A far transfer whole from its site -- BUILT 2026-12-26

What was left was the transfer itself: five functions a time
(`cpu16_gpm_cs_to()`, `gpm_entry()`, `gpm_set_cs()`, `jit16_gpm_hit()`,
`jseg_sync()`), ~20% of the host's time in WfW's real work and none of
it a cache miss -- the same checks on the same bytes, 84 million times.

- **What QEMU does**: `helper_lcall_protected()` reads the descriptor
  through its softmmu TLB and makes every check at every transfer.
  SaunaOS reads it at every transfer too, and compares it instead.
- **Built** (`jit16.c`, "THE FAR SITE"): the site also keeps CS's entry's
  eight bytes and what loading them made of CS -- its hidden descriptor
  and its reach, from the memo's slot. `jit16_gpm_far_to()` reads the
  entry through the soft TLB (`entry_is()`); the same selector, offset
  and bytes, and it writes CS from the site and answers the block, with
  no call made. Anything else takes the old way and refills the site.
- **The entry is found from the table loaded NOW**, inside its limit:
  LGDT and LLDT change what a selector means and bump no generation.
  Where it lay the last time need not be kept -- the same bytes under
  the same selector are the same load, wherever they were read.
- **Neither CPL nor the mode is compared**: a block runs in the mode it
  was made in, and its site is its own.
- **Not emitted in the block**: the call and its compares are ~5% of the
  time now, and inlining them would save a part of that for a second copy
  of the TLB probe and the site's checks in the translator.
- **Measured** on the dev host (`wfw_bench.py`, best of 3, against
  7846a3cc9): 6.47 s to 5.51 s (-15%), the same memory digest.
- **Tested** by `gpmjit.asm`'s new step (a far CALL through an LDT's
  selector, LLDT to another LDT halfway, then to one cut short: one #GP;
  the GDT holds the first LDT's entry at the same index), `pgjit.asm`'s
  (the far CALL's page put back by a CR3 load), and four more positive
  controls, red at their step: the entry not read, the GDT read for an
  LDT's selector, the limit not asked, the offset not compared.

### Less code for the same instructions -- BUILT 2026-12-26

Redguard's 3Dfx build is the first game here with a FLAT profile: ~9
million instructions a frame spread over ~5,000 blocks, none of them hot,
in the extender's own protected mode. Its translated code missed the
host's instruction cache 720 times in 1,000 guest instructions, at 19
host instructions each. So the work was the code's size, not a new case.

- **Cold paths out of line** (`struct cold`, `cold_emit()`): the call-out
  of a device window and the exact look at a code line are written after
  the block's body; the body keeps one compare and a jump not taken. A
  store tests its line and the next with one compare. A limit compare that
  the arena's bound already implies is not emitted, and a window at the
  arena's end is folded into that bound.
- **Flags stay in the host's shape** (`c->jit_fl`: LAHF's byte and OF)
  while translated code runs, and become FLAGS only where a run ends or
  C reads them (`flags_in()`, `flags_out()` in `jit16.c`). A host without
  LAHF in 64-bit mode merges into FLAGS as before. TRAP: every C function a
  block calls that reads or writes `c->flags` goes through those two.
- **The budget is one compare at a block's head**; the one at its end is
  kept only for a wait loop's.
- **No test for a pending x87 exception while all six are masked**
  (`c->x87_traps`): nothing can become pending. TRAP: whatever changes the
  control word goes through `note_cw()`, which drops the translations when
  the answer changes; a translated FLDCW that would unmask leaves to it.
- **The x87's pointers are owed** (`struct owe`): FIP, CS and the opcode
  are constants of a 32-bit block, so they are stored once a run of x87
  code, at every exit and before every call-out, FDP waiting in r10 or r11.
  TRAP: FDS is no constant. In the program's own tables a block runs on
  after DS took another selector for the same segment, back to its own head
  too, so the selector is read as FDS is stored.
- **32-bit code reads through CS in the block** (`cs_reads()`): loads, and
  the JMP and CALL through a table that Watcom makes of a switch. A store
  through CS is still the interpreter's.
- **The 3D card's clock** asks `pc16_before()`, which needs no division, at
  each of a frame's ~69,000 writes.
- **Measured** on the dev host (650 million of Redguard's instructions,
  the CPU thread alone, the same frames, triangles and pixels): 1,145 ms
  to 555; 19.0 host instructions to 11.6 for each of the guest's, 720
  instruction-cache misses to 178 for each 1,000. On the ASUS in the ship
  level, over the same 20 s: 12.9 frames a second to 21.4.
- **Tested** by `cpu16_check.c`'s random cases with a device window at the
  arena's end, `jit_cs32_test()`, a second build that believes the host
  has no LAHF, `gpmjit.asm`'s step on FDS, and a positive control for each
  part in `cpu16_hostcheck.py` and `dos16_hostcheck.py`.
- **Not done**: the jump cache's look inlined at an indirect exit (~7% of
  the CPU's thread), registers kept in the host's across a block, and ES
  operands in 32-bit code.

## The oracle

Every stage keeps the interpreter as the reference:

- `tools/hostchecks/cpu16_hostcheck.py`'s 32-bit and 16-bit cases run
  through the translator as one-instruction blocks and as sequences, and
  its fuzz as random blocks, against the host CPU and the interpreter
  both -- the 16-bit ones with every segment in an arena, an address
  wrapping at 64 KiB, SP wrapping, a case ending the code segment's
  64 KiB, segment loads and loops, the instruction counts compared too;
- DOOM's picture (32-bit code) and Tyrian's (16-bit) through the JIT are
  the interpreter's byte for byte (`dos16_hostcheck.py`), and gdi.exe's
  window (`w16_gui_test.py`'s `jit_picture`);
- `tools/bench/cpu16_bench.py`'s checksum must stay equal, and its MIPS
  is the number to beat;
- a `jit=off` program setting (the `~/.config/win16/<program>.conf` file
  Lighthouse already has) and a `--no-jit` switch, so a program the JIT
  breaks still runs, and a bug can be bisected to it.

## What it is expected to buy

DOSBox's dynamic core runs 32-bit game code several times faster than
its normal core; a basic-block translator with lazy flags and chaining
is the same shape. A 3-5x gain would put the ASUS at Lighthouse's
recommended machine. NOT established: that is the expected range from
the systems named, not a measurement here.

## Not this plan

- **More cores.** Programs run on every core (`docs/design/smp-design.md`,
  stage 5), so w16 and the compositor can already land on different
  cores; one program's interpreter is still one thread. Splitting w16's
  drawing off its CPU thread is a separate lever.
- **Running Win386 code natively in a ring-3 32-bit segment** (weighed
  and declined 2026-11-15). x86-64 long mode has compatibility mode, so
  32-bit code CAN run directly -- Wine does on Linux, and
  `tools/w16/cpu16_check.c` does through `modify_ldt` -- but a
  compatibility-mode segment reaches only linear addresses below 4 GiB,
  and in every SaunaOS process that is PML4[0], the kernel's identity
  map (`kernel/include/kernel/uaddr.h`: user memory starts at 512 GiB). So it needs a
  higher-half kernel first, then per-process LDTs switched on every
  context switch, and every thunk and `INT 21h` turned from a #GP into a
  signal w16 handles. Faster than any JIT, and a different project.

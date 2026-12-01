# cc

**a `/usr/bin` program** -- GCC's C compiler driver; `gcc` is the same program.

**Category:** Programming

## Synopsis

    cc [options] file... [-o output]
    gcc [options] file... [-o output]

## Description

Compiles C on the machine: `cc hello.c -o hello && ./hello`. It is GCC
16.2 with binutils 2.47, built for SaunaOS (`docs/design/cc-design.md`, stage
3), and the same compiler the tree is built with -- every GCC option
works as GCC documents it, `-c`, `-S`, `-E`, `-O2`, `-g`, `-Wall`,
`-std=c23` included. `cc` runs `cc1`, then `as`, then `ld`, as child
processes, with temporary files in the scratch directory
(`storage.tmpdir`).

**THE LINK LINE IS THIS SYSTEM'S**, built into the driver's specs: a
DYNAMIC program, as every `/bin` program is, at the same base, with
`/lib/ld-toy.so` as its interpreter and `/lib/libc.so` as its C library;
`-static` gives a static one from the archives instead. Either is built
against the SDK in `/usr/include` and `/usr/lib`, with libgcc and the
stack protector on; the toolkit is there to name (`-lui -lmedia -lnet
-lbase`, in that order), and SDL as `-lSDL3` or `-lSDL2`
(`pkg-config sdl3`, `sdl2-config --cflags --libs`). A program built here runs as `./name` or under
`spawn`. No flag is needed for any of it, and the flags the tree passes
by hand (`-fpie`, `-mno-direct-extern-access`) are the defaults, and
the stack protector reads GCC's usual `%fs:0x28` guard, random per
process. A GNU C nested function's trampoline goes on the heap
(`-ftrampoline-impl=heap` is the default); `-ftrampoline-impl=stack`
marks the program as needing an executable stack, which it then gets.

## What it deliberately does not do

- **It is not a way to rebuild SaunaOS.** The tree needs `nasm`,
  Python and the ISO tools, none of which are here (GNU make is:
  `docs/commands/make.md`, for programs' own Makefiles); the kernel's
  flags (`-mcmodel=kernel` and the rest) are a cross build's. This
  compiles programs, not the system (`docs/design/cc-design.md`, "This is NOT
  self-hosting").
- **No C++ shared library**: libstdc++ is built for a program, not
  `-fpic`. A C one links with `-shared -fpic`.
- **No LTO, no plugins, no OpenMP, no sanitizers** -- configured off.
- **`-time` and `-ftime-report`'s child times** are not available:
  the system does not add a reaped child's CPU time to its parent, so
  `wait4()` refuses to report one.

## The trap

The compiler is on the disk only when the image was built after `make
native-toolchain`; a default image has no `/usr/bin/cc`. And it finds
its own `cc1` by looking its name up on `PATH`: a program started with
no environment (from the kernel's debug console, say) must be given
`PATH=/bin:/usr/bin`, which every login session already has.

It needs memory: `cc1` takes about 50 MB on a small C file, and `c++`
far more (`docs/commands/c++.md`); all of it runs on a 256 MiB machine.

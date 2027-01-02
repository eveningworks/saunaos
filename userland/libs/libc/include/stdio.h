#ifndef ULIB_STDIO_H
#define ULIB_STDIO_H
// glibc's and musl's guard as well: code asks "is FILE declared?" by
// testing it, and gmp.h declares its FILE functions only when it is.
#define _STDIO_H 1

#include <stddef.h>
#include <stdarg.h>
#include <sys/types.h> // ssize_t, for getline()/getdelim()
#include <kfmt.h> // the toolkit's formatter; no name clash, unlike string.h's
#ifdef __cplusplus
extern "C" {
#endif

// The C library's stream layer and formatted output, for ring 3 only.
// `#include <stdio.h>`. See <string.h>'s header comment for the shared
// rationale -- this is its other half, and the two were built together.
//
// THE CONVERSION SET IS kfmt's, NOT A FULL printf's -- but it is most
// of one now: %d %i %u %o %x %X %c %s %p %%, plus %f %e %g (%F %E %G),
// which are RING 3 ONLY and so are usable here. C's flags (- + space #
// 0), width (digits or `*`), precision (.N or .*, honoured by the
// integer and float conversions and ignored by %s) and the l/ll/z/h/hh
// length modifiers are all parsed. Missing: %n, %a and the wide-char
// conversions. An unrecognised conversion is emitted literally and
// consumes no argument, so a typo shows up in the output rather than
// desynchronising every argument after it. Read kfmt.h before assuming
// a conversion exists.
//
// WHAT A STREAM IS HERE: C's. "r", "w" and "a" read or write; with a
// '+' the stream does both, over one read-write descriptor
// (SYS_O_RDWR), and turns direction by itself on the first call the
// other way -- C asks the caller for an fflush or a seek between the
// two, and a caller who skipped it still gets the right bytes.
//
// BUFFERING is the standard policy and it is the reason this layer
// exists at all: an unbuffered printf() is one syscall per call, which
// is worse than the sys_print()-shaped code it replaces. stderr is
// unbuffered, a stream on a terminal or a log (a service's stdout) is
// line buffered, everything else is fully buffered. Which one it is are
// SYS_FSTAT's SYS_STAT_TTY and SYS_STAT_LOG flags, asked once per stream.
//
// THE TRAP THAT COMES WITH BUFFERING: output written but not yet
// flushed is LOST if the process leaves without going through exit().
// crt0 calls exit() when main() returns, and exit() flushes every
// stream -- but a program that calls sys_exit() directly (rt/sys.h)
// bypasses all of it, as does a crash. If you mix printf() with
// sys_write(1, ...) in one program the two orders will not agree
// either; pick one per stream.

typedef struct _FILE FILE;

extern FILE *const stdin;
extern FILE *const stdout;
extern FILE *const stderr;

#define EOF (-1)

// One flush is one write syscall, so this trades memory for syscalls.
// **WHAT IT COSTS DEPENDS ON HOW THE PROGRAM IS LINKED**, measured on
// hardware by diffing `ps` across the change: a STATIC program (init,
// /tests) pays 2 x BUFSIZ at spawn, because elf_load() zeroes every
// page up to p_memsz -- init went 92 KB -> 116 KB. Everything linking
// /lib/libc.so paid NOTHING measurable: those buffers live in the
// library's .bss and arrive a page at a time as they are written, so a
// process that prints one short line still touches one page.
//
// 16384 is measured, on HARDWARE: writing 64-byte records to a TFS3
// disk it is 2.15x the throughput of 4096, and the sizes above it buy
// +34% and then +7% for each doubling of that resident cost.
// docs/design/libc-design.md has the curve and the two runs behind it.
//
// **DO NOT RE-TUNE THIS UNDER QEMU.** An emulated disk made the same
// sweep look flat above 4096 (+4%, against 12x on the real one), which
// is how it was first set too low.
//
// **FIXTURES IN stdio_test.c ARE SIZED FROM THIS.** A test that means
// "larger than the buffer" must say so in terms of BUFSIZ -- three were
// written as literals against an older value and silently stopped
// crossing a boundary when it moved.
#define BUFSIZ 16384

// C's minimum for streams open at once. NOT A CAP: the stream pool
// (libc/stdio.c) grows a block at a time, so a program meets the
// kernel's descriptor limit first.
#define FOPEN_MAX 8

// The longest path a char array must hold for fopen() -- ISO C's, and
// PATH_MAX's value here (limits.h), as glibc's is: a path past it is
// refused by the kernel before any array this sizes could overflow.
#define FILENAME_MAX 4096

#define _IOFBF 0 // fully buffered
#define _IOLBF 1 // line buffered
#define _IONBF 2 // unbuffered

// The same three values SYS_LSEEK takes (abi/syscall_abi.h), named as C
// spells them.
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

// mode is "r", "w" or "a", optionally with '+' (update: read and write)
// and a 'b' that is accepted and ignored (there is no text/binary
// distinction here). Anything else returns NULL with EINVAL.
FILE *fopen(const char *path, const char *mode);
// Flushes, closes the descriptor and releases the slot. Returns 0, or
// EOF if the final flush failed -- which is the one place a buffered
// write reports a disk error, since the write() that failed happened
// long after the fputc() that queued it.
int   fclose(FILE *f);
// NULL flushes every open stream. Returns 0, or EOF on a write error.
int   fflush(FILE *f);
// Only mode changes are supported and only before any I/O on the
// stream; `buf` must be NULL and `size` is ignored. Returns 0, or -1.
// It exists so a program can turn the buffering OFF -- without it there
// is no escape hatch from a policy this layer chose.
int   setvbuf(FILE *f, char *buf, int mode, size_t size);
// setbuf() is setvbuf() with C's two fixed choices and no way to report
// failure, which is why setvbuf() is the one to reach for.
void  setbuf(FILE *f, char *buf);
int   fileno(FILE *f);

// A stream over an fd stdio did not open (a pipe, a socket, an inherited
// descriptor), and a reopen that KEEPS the caller's FILE * -- which is
// what redirecting stdout needs, since its address is a constant.
FILE *fdopen(int fd, const char *mode);
FILE *freopen(const char *path, const char *mode, FILE *f);

// --- explicit locking -------------------------------------------------
//
// Every stdio function above already takes the stream's lock, so each is
// atomic against the others. These exist for what that does NOT cover: a
// SEQUENCE which must not be interleaved -- a prompt and the read of its
// answer, or a report that spans several calls.
//
// The lock is REENTRANT, so holding it across calls that take it again
// is safe and is the intended use.
void  flockfile(FILE *f);
void  funlockfile(FILE *f);
int   ftrylockfile(FILE *f);   // 0 if acquired, non-zero if it would block

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *f);
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *f);

int   fgetc(FILE *f);
int   getc(FILE *f);
int   getchar(void);
// ONE byte of pushback, which is all C promises and all this
// implements. It is NOT a backward seek: a pipe and a terminal have no
// position, and implementing it as a seek would break on both.
int   ungetc(int c, FILE *f);
char *fgets(char *s, int size, FILE *f);

int   fputc(int c, FILE *f);
int   putc(int c, FILE *f);
int   putchar(int c);
int   fputs(const char *s, FILE *f);
// Appends a newline, as C requires and as fputs() does not.
int   puts(const char *s);

// UNBOUNDED -- it writes as much as the format produces and cannot be
// told how big `out` is. It exists because C requires it and ported code
// uses it; snprintf() is the one to reach for in code written here.
int   sprintf(char *out, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int   vsprintf(char *out, const char *fmt, va_list ap);

// Reads formatted input from a STRING. Conversions: %d %i %u %o %x %c
// %s %f/%e/%g %n %%, with a width, `*` to suppress the assignment, and
// the h/hh/l/ll/z length modifiers. Returns the number of items
// assigned, or EOF if input ran out before the first one.
//
// scanf()/fscanf() read from a STREAM through the same scanner -- see
// userland/libs/libc/scanf.c, where a string and a stream differ only in
// where the next character comes from. Note that fgets() plus sscanf()
// is usually the better combination on a terminal, because a failed
// fscanf leaves the offending input in the stream and the obvious retry
// loop spins on it forever.
int   sscanf(const char *s, const char *fmt, ...) __attribute__((format(scanf, 2, 3)));
int   vsscanf(const char *s, const char *fmt, va_list ap);
int   scanf(const char *fmt, ...) __attribute__((format(scanf, 1, 2)));
int   fscanf(FILE *f, const char *fmt, ...) __attribute__((format(scanf, 2, 3)));
int   vscanf(const char *fmt, va_list ap);
int   vfscanf(FILE *f, const char *fmt, va_list ap);

int   printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int   fprintf(FILE *f, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int   vprintf(const char *fmt, va_list ap);
int   vfprintf(FILE *f, const char *fmt, va_list ap);

// Seeking works only on a stream over a FILE -- a terminal, a pipe and
// a socket have no position, and these report that as -1 with errno
// ESPIPE rather than pretending. A pending write is flushed first and a
// read buffer is discarded, so the position means what the caller
// thinks it means.
int      fseek(FILE *f, long offset, int whence);
long     ftell(FILE *f);
void     rewind(FILE *f);

int   feof(FILE *f);
int   ferror(FILE *f);
void  clearerr(FILE *f);

// --- formatting into a buffer ---------------------------------------
//
// These two are not part of the stream layer at all: they are kfmt's
// formatter under its C name, and they were here before FILE existed.

// **THEY RETURN int, WHICH IS WHAT C SAYS, and they used to return
// size_t.** The difference is not cosmetic: C specifies a NEGATIVE
// return for an encoding error, so `if (snprintf(...) < 0)` is the
// documented way to check one -- and against an unsigned return that
// comparison is always false, which the compiler folds away silently.
// It also made every `int n = snprintf(...)` a narrowing conversion.
// k_snprintf keeps its size_t signature: it is the kernel's API and has
// no failure value, so the conversion happens here, at the C boundary.
//
// OUT OF LINE (stdio.c), not the `#define snprintf k_snprintf` this
// once was nor the static inlines after it: a hosted compiler knows both
// as builtins and emits calls to them by name -- libstdc++'s number
// formatting calls __builtin_vsnprintf() -- and only a symbol answers
// those. The format attribute keeps GCC's checking at the call site.
int vsnprintf(char *out, size_t cap, const char *fmt, va_list ap)
    __attribute__((format(printf, 3, 0)));
int snprintf(char *out, size_t cap, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
// The result in a malloc()ed string sized to fit, which the caller
// frees -- POSIX 2024's, long GNU's and BSD's. -1, and *out NULL, when
// the allocation fails.
int vasprintf(char **out, const char *fmt, va_list ap)
    __attribute__((format(printf, 2, 0)));
int asprintf(char **out, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

// --- files, by name ---------------------------------------------------
//
// ISO C's two file-management functions. They ARE `sys_unlink()` and
// `sys_rename()` under another name, and this header used to list them
// as deliberately absent for exactly that reason -- a wrapper adding
// nothing. That was the wrong bar and is now reversed: `tolibc` aims to
// be COMPLETE, because its audience is code not yet written
// (docs/design/libc-design.md), and code not yet written calls `remove()`. The
// first real caller was Doom's savegame handling, which is precisely the
// "somebody else's program" case the argument is about.
//
// Both return 0, or -1 with errno set. rename() REPLACES an existing
// file, as POSIX says (ENOTSUP on a filesystem that cannot do it
// atomically); `mv` uses sys_rename(), which refuses.
int   remove(const char *path);
int   rename(const char *oldpath, const char *newpath);

// perror() writes "<s>: <strerror(errno)>" to stderr, and the errno it
// reports is the one from BEFORE the call -- printing must not be able
// to change the thing being printed.
void  perror(const char *s);

// fpos_t is an OPAQUE position, which is the difference between this
// pair and fseek/ftell: C lets an implementation put more in it than a
// byte offset. Here it is the offset, and saying so costs nothing --
// but a caller must still treat it as a token to hand back.
typedef long fpos_t;
int   fgetpos(FILE *f, fpos_t *pos);
int   fsetpos(FILE *f, const fpos_t *pos);

// tmpnam() names a file in the volatile scratch directory, which is a
// SETTING (api/tmppath.h) rather than a spelled path. The name carries
// the pid and a counter, so neither two processes nor one process
// asking twice can collide.
#define L_tmpnam 64
char *tmpnam(char *s);

// getline()/getdelim() -- POSIX, not ISO C, and here because reading a
// file a line at a time is what most C actually does. The buffer is
// GROWN as needed: *lineptr may be NULL and *n 0 on the first call, and
// the caller frees it at the end. Returns the byte count (the delimiter
// included) or -1 at end of file.
ssize_t getdelim(char **lineptr, size_t *n, int delim, FILE *f);
ssize_t getline(char **lineptr, size_t *n, FILE *f);

// An update ("w+") stream on a new file in the temporary directory,
// which fclose() removes. **REMOVED AT THE CLOSE, NOT AT THE OPEN** as
// POSIX's is: a descriptor here names its file by path, so a file
// unlinked while open is gone for the descriptor too. A program that
// exits without fclose() leaves the file in a directory that a reboot
// empties.
FILE *tmpfile(void);

// The controlling terminal's name, "/dev/tty" (open() makes it the
// terminal). With NULL, a static buffer; else `s`, L_ctermid bytes.
#define L_ctermid 9
char *ctermid(char *s);

#ifdef __cplusplus
}
#endif

#endif

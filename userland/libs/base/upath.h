#ifndef UPATH_H
#define UPATH_H

#ifdef __cplusplus
extern "C" {
#endif

// Paths for a ring-3 program, SIZED TO FIT: joining a directory and a
// name, and the PATH lookup for a program that has to RUN another one.
//
// Every answer here is a heap string the caller free()s -- glibc's
// getcwd(NULL, 0) and GIO's g_build_filename() shape. A fixed budget
// below FS_PATH_MAX is a deep folder that silently names a different
// one (the 64-byte tosh/ls budgets did exactly that).
//
// `kernel/shell/shell_path.c` is the KERNEL shell's version of the
// search and cannot use this one (ring 0, PATH from /etc/saunaos.conf),
// which is why the search ORDER is stated in both places. The list is
// fixed here rather than read from the environment: an inherited,
// mangled PATH silently running the wrong binary is worse.

// `dir` + "/" + `name`, with no doubled slash at the root ("/" + "x" is
// "/x") and `name` alone when `dir` is "" or NULL. NULL only when out of
// memory (errno ENOMEM).
char *upath_join(const char *dir, const char *name);

// The folder `path` and every one above it that is not there yet (`mkdir -p`).
// A folder already there is accepted, anything else in the way fails as mkdir()
// would. 0, or -1 with errno. `*made` (NULL: not asked) says whether the last
// one was made here, not found.
int upath_mkdirs(const char *path, int *made);

// Everything before the last component, as k_path_dirname() answers it
// ("/a/b" -> "/a", "x" -> "/"). NULL only when out of memory.
char *upath_dirname(const char *path);

// 1 when `a` and `b`, from the current folder, spell one path ("x", "./x",
// "/tmp/../tmp/x"). Hard links are different paths. 0 out of memory.
int upath_same(const char *a, const char *b);

// `path` as a person reads it: the home folder ($HOME) written `~`
// ("/home/user/Documents" -> "~/Documents", the home itself "~"), any
// other path as it is -- a shell's and KDE's way of naming a place.
// NULL only when out of memory (errno ENOMEM).
char *upath_tilde(const char *path);

// Replaces the heap string `*field` with a copy of `s` (NULL clears it).
// 0 out of memory (errno ENOMEM), and `*field` is then left as it was.
int upath_set(char **field, const char *s);

// `input` against `base` (when relative), "." and ".." collapsed --
// k_path_resolve() with the scratch and the answer sized to the two.
// NULL only out of memory (ENOMEM).
char *upath_resolve(const char *base, const char *input);

// Finds the program `name` names and stores a heap copy of its path in
// `*out` (free() it); `*out` is NULL unless the answer is 1. A name
// containing '/' is a path and is used as given.
//
// **THREE ANSWERS, NOT TWO**: 1 if `*out` names a program, 0 if no PATH
// entry had it, and -1 if the search could not be COMPLETED (errno says
// why: ENOMEM, or EMFILE from a probe). The third is not a shade of "no"
// -- a machine with a full fd table once reported "not found" for a
// command sitting right there. See docs/design/errno-design.md.
int upath_find_program(const char *name, char **out);

// The search list, by index, for anything that has to ENUMERATE what a
// bare name could be rather than resolve one -- Tab completion's first
// word. The same shape kernel/shell/shell.h exposes for the kernel shell's PATH,
// so one engine can walk either (api/completion.h).
int upath_dir_count(void);
const char *upath_dir(int index);

#ifdef __cplusplus
}
#endif

#endif

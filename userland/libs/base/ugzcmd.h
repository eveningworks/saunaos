#ifndef ULIB_UGZCMD_H
#define ULIB_UGZCMD_H

// ugzcmd -- what `gzip` and `gunzip` share: a file made into FILE.gz or
// back, each with the other's mode and date, and stdin to stdout. And the
// -0..-9 that zip takes too.

#ifdef __cplusplus
extern "C" {
#endif

struct ugzcmd {
    const char *name;       // "gzip": what its messages start with
    // The options, as uargs leaves them: zero or not.
    int unpack, to_stdout, keep, force, test, list, verbose;
    int depth;              // a udeflate_level to pack with
};

// Every operand in turn; none, or "-", is stdin to stdout. The exit status.
int ugzcmd_run(struct ugzcmd *c, char *const *arg, int n);

// Takes the words "-0" to "-9" out of argv, before uargs sees them, and
// returns the last one's digit, or -1 with none.
int ugzcmd_level(int *argc, char **argv);
// That digit as udeflate_level_into()'s depth; 0 stores.
int ugzcmd_depth(int digit);

#ifdef __cplusplus
}
#endif

#endif

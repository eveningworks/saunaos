// echo -- print the arguments, separated by single spaces.
//
// A BACKSLASH IS A BACKSLASH unless `-e` says otherwise: POSIX leaves it
// to the implementation, and here `echo C:\new` must say what was typed.
// The shell's own echo is the same code (base/uecho.h).
//
// It does not re-split or collapse whitespace: `echo  a   b` prints
// "a b" because the shell did the splitting.
#include "base/uecho.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv) {
    size_t n;
    char *text = uecho_text(argv, argc, &n);
    if (!text) { fputs("echo: out of memory\n", stderr); return 1; }
    for (size_t at = 0; at < n;) {
        ssize_t w = write(1, text + at, n - at);
        if (w <= 0) return 1;
        at += (size_t)w;
    }
    free(text);
    return 0;
}

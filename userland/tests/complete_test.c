// Tab completion, in RING 3.
//
// WHY THIS EXISTS RATHER THAN ONLY A KTEST -- the same reason
// klineedit_test.c does. kernel/lib/completion.c has KTESTs
// (kernel/test/completion_test.c) covering its logic through the KERNEL
// shell's environment, and they would go on passing whether or not a
// single line of it were reachable from a ring-3 program. What is new is
// the LINK: the engine is compiled a second time into libbase so
// `/bin/tosh` shares one definition of what completion means, and a
// KTEST runs inside the kernel and cannot see that build at all.
//
// So this asserts the RING-3 environment (userland/libs/base/ucomplete.c):
// that its filesystem hooks reach real directories through ulistdir()
// and sys_stat(), that its builtin list is offered in first position,
// that `cd` filters to directories -- the one command-specific rule
// tosh has -- and that its variable hooks read the real environment:
// `~/` and `$NAME/` list the folder, `$NA` completes the name.
//
// It builds its own fixture rather than assuming the disk: a test that
// completes against whatever happens to be in / passes or fails on
// unrelated files. Prints one line per case and exits with the number of
// failures.
#include <stdint.h>
#include "rt/sys.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "base/ucomplete.h"

#include "base/utest.h"

static struct completion_result g_r;

static int run(const char *line) {
    return completion_run_env(ucomplete_env(), line, (int)strlen(line), &g_r);
}

static int has(const char *want) {
    for (int i = 0; i < g_r.count; i++)
        if (strcmp(g_r.candidates[i], want) == 0) return 1;
    return 0;
}

// The call sites here read `check(what, ok, detail)`; the harness takes
// the boolean first. One adapter rather than transposing a hundred call
// sites: a transposed argument pair compiles and INVERTS the check,
// which is the failure a green suite hides.
static void check(const char *what, int ok, const char *detail) {
    utest_check_detail(ok, what, detail);
}

// The fixture: a directory and a FILE sharing a prefix, which is what
// makes the `cd` check discriminating -- with files included there are
// two candidates and completion can only reach the common prefix, so a
// broken filter is visible as a shorter insert rather than as nothing.
#define DIR_A  "/ct_probe_dir"
#define FILE_A "/ct_probe_file"

static void fixture_make(void) {
    sys_mkdir(DIR_A);
    int fd = sys_open(FILE_A, SYS_O_CREAT | SYS_O_WRITE | SYS_O_TRUNC);
    if (fd >= 0) { sys_write(fd, "x", 1); sys_close(fd); }
}

static void fixture_remove(void) {
    sys_unlink(FILE_A);
    sys_unlink(DIR_A);   // sys_unlink removes an empty directory too
}

int main(void) {
    utest_begin("complete_test", "the shared completion engine, built for ring 3", 0);
    fixture_remove();   // a previous run's leftovers would change the counts
    fixture_make();

    char detail[160];

    // 1. FIRST WORD: a builtin tosh dispatches itself.
    run("jo");
    check("a builtin completes in first position",
          g_r.count == 1 && has("jobs"), g_r.count == 1 ? "" : "count != 1");

    // 2. FIRST WORD: a real program, found by walking PATH through the
    // env's list_dir hook. This is the half a KTEST cannot reach.
    run("gre");
    snprintf(detail, sizeof detail, "count %d", g_r.count);
    check("a PATH program completes in first position", has("grep"), detail);

    // 3. A DIRECTORY IS NOT A COMMAND. /bin/wm is a directory, so `wm/`
    // must not be offered as a first word -- it could never run.
    run("w");
    check("a directory in PATH is not offered as a command", !has("wm/"), "");

    // 4. PATH COMPLETION on an argument, through ulistdir().
    run("cat /ct_probe_f");
    check("an argument completes as a path",
          g_r.count == 1 && has("/ct_probe_file"), detail);

    // 5. THE DISCRIMINATING ONE: `cd` sees the directory and NOT the
    // file beside it, so a single candidate remains and completion can
    // finish the word. Without the filter both match and `insert` stops
    // at the shared prefix.
    run("cd /ct_probe_");
    snprintf(detail, sizeof detail, "count %d, insert '%s'", g_r.count, g_r.insert);
    check("cd offers directories only", g_r.count == 1 && has(DIR_A "/"), detail);

    // 6. ...and the control beside it: the same word after a command
    // whose arguments are ordinary paths sees BOTH.
    run("cat /ct_probe_");
    snprintf(detail, sizeof detail, "count %d", g_r.count);
    check("...and an ordinary command still sees both", g_r.count == 2, detail);

    // 7. A directory candidate does NOT get a trailing space: the user
    // is probably continuing the path.
    //
    // **A UNIQUE prefix, not the shared one.** Asking this of
    // "/ct_probe_" made the check pass for the wrong reason -- two
    // candidates never set add_space at all, so it stayed green under a
    // positive control that broke the filter above it.
    run("cd /ct_probe_d");
    snprintf(detail, sizeof detail, "count %d, add_space %d",
             g_r.count, g_r.add_space);
    check("a lone directory candidate is not followed by a space",
          g_r.count == 1 && g_r.add_space == 0, detail);

    // 8. Nothing matches -> nothing offered, and nothing inserted.
    run("zzzznosuchthing");
    check("an unmatched word offers nothing",
          g_r.count == 0 && g_r.insert[0] == '\0', "");

    // 9. PAST THE OLD BUDGETS: a 200-byte name in a folder whose path is
    // past 64 bytes, and sixty candidates where 48 were kept.
    {
        static char dir[160], file[400], word[400], want[400];
        snprintf(dir, sizeof dir, "/ct_probe_long_%s",
                 "0123456789abcdefghij0123456789abcdefghij0123456789abcdefghij");
        char name[201];
        for (int i = 0; i < 200; i++) name[i] = (char)('a' + i % 26);
        name[200] = '\0';
        snprintf(file, sizeof file, "%s/%s", dir, name);
        sys_mkdir(dir);
        int fd = sys_open(file, SYS_O_CREAT | SYS_O_WRITE | SYS_O_TRUNC);
        if (fd >= 0) sys_close(fd);
        snprintf(word, sizeof word, "cat %s/abc", dir);
        run(word);
        snprintf(want, sizeof want, "%s/%s", dir, name);
        snprintf(detail, sizeof detail, "count %d", g_r.count);
        check("a 200-byte name in a deep folder completes whole", g_r.count == 1 && has(want), detail);
        sys_unlink(file);
        sys_unlink(dir);

        sys_mkdir("/ct_probe_many");
        char f[64];
        for (int i = 0; i < 60; i++) {
            snprintf(f, sizeof f, "/ct_probe_many/f%02d", i);
            fd = sys_open(f, SYS_O_CREAT | SYS_O_WRITE | SYS_O_TRUNC);
            if (fd >= 0) sys_close(fd);
        }
        run("cat /ct_probe_many/f");
        snprintf(detail, sizeof detail, "count %d, truncated %d", g_r.count, g_r.truncated);
        check("sixty candidates are all offered", g_r.count == 60 && !g_r.truncated &&
              has("/ct_probe_many/f59"), detail);
        for (int i = 0; i < 60; i++) {
            snprintf(f, sizeof f, "/ct_probe_many/f%02d", i);
            sys_unlink(f);
        }
        sys_unlink("/ct_probe_many");
    }

    // 10. `~` AND `$NAME` FIND THE FOLDER THROUGH getenv(), and what was
    // typed stays: `cat ~/ct_probe_f` lists $HOME, here the root.
    setenv("HOME", "/", 1);
    setenv("CT_PROBE_VAR", "/", 1);
    run("cat ~/ct_probe_f");
    snprintf(detail, sizeof detail, "count %d, insert '%s'", g_r.count, g_r.insert);
    check("`~/` lists $HOME and keeps the `~`",
          g_r.count == 1 && has("~/ct_probe_file") && !strcmp(g_r.insert, "ile"), detail);
    run("cat $CT_PROBE_VAR/ct_probe_f");
    snprintf(detail, sizeof detail, "count %d, insert '%s'", g_r.count, g_r.insert);
    check("`$NAME/` lists its value", g_r.count == 1 && has("$CT_PROBE_VAR/ct_probe_file"), detail);

    // 11. A NAME BEING TYPED completes from environ, with `/` after one
    // whose value is a folder.
    run("echo $CT_PROBE_V");
    snprintf(detail, sizeof detail, "count %d, insert '%s'", g_r.count, g_r.insert);
    check("`$NA` completes a variable's name from the environment",
          g_r.count == 1 && !strcmp(g_r.insert, "AR/"), detail);
    unsetenv("CT_PROBE_VAR");

    fixture_remove();

    return utest_end();
}

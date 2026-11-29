// tosh's command language, through the library a shell runs lines with:
// `;` `&&` `||`, variables and `export`/`unset`, a command's own
// `NAME=value`, globbing, aliases, comments, ~/.toshrc, subshells
// (`( list )`, `a && b &`, a backgrounded builtin), and lines, argument
// lists and pipelines past the sizes the shell used to cap.
//
// What each command saw is read back as BYTES, from a file it wrote --
// and the argument split through /tests/argv_test, which prints one
// `[arg]` per line, since `a b` as one argument and as two look the
// same once echo joins them.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "base/tosh.h"
#include "base/tosh_jobs.h"   // tosh_jobs_any
#include "base/utmppath.h"
#include "base/utest.h"
#include "rt/sys.h"   // sys_getpgid, sys_sleep_ms

static char g_out[8192];   // what the shell itself printed, this line
static int g_len;

static void capture(void *ctx, const char *text, int len) {
    (void)ctx;
    if (g_len + len >= (int)sizeof g_out) len = (int)sizeof g_out - 1 - g_len;
    memcpy(g_out + g_len, text, (size_t)len);
    g_len += len;
    g_out[g_len] = 0;
}

static struct tosh g_sh;
static char g_dir[256], g_file[300];

static int run(const char *line) {
    g_len = 0;
    g_out[0] = 0;
    return tosh_run_line(&g_sh, line);
}

// The file's bytes, every newline but the last turned into `|`.
static const char *file_text(void) {
    static char buf[4096];
    buf[0] = 0;
    int fd = open(g_file, O_RDONLY);
    if (fd >= 0) {
        int n = (int)read(fd, buf, sizeof buf - 1);
        buf[n > 0 ? n : 0] = 0;
        close(fd);
    }
    size_t l = strlen(buf);
    if (l && buf[l - 1] == '\n') buf[--l] = 0;
    for (char *p = buf; *p; p++) if (*p == '\n') *p = '|';
    return buf;
}

// Runs `line`, which writes to $F, and answers what it wrote.
static const char *out_of(const char *line) {
    unlink(g_file);
    run(line);
    return file_text();
}

// Runs a line ending in `&`, then reaps until its job reports `Done` or
// `Exit N` (bounded), and answers what it wrote to $F. g_out keeps the
// `[1] pid` and the report.
static const char *bg_out(const char *line) {
    unlink(g_file);
    run(line);
    for (int i = 0; i < 250 && !strstr(g_out, "Done") && !strstr(g_out, "Exit "); i++) {
        sys_sleep_ms(20);
        tosh_reap_jobs(&g_sh);
    }
    return file_text();
}

static void touch(const char *name) {
    char p[400];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) close(fd);
}

int main(void) {
    utest_begin("toshlang_test", "tosh's ; && ||, variables, globs, aliases", UTEST_VERDICT_FILE);
    tosh_init(&g_sh, capture, 0);
    snprintf(g_dir, sizeof g_dir, "%s", utest_path(TMP_VOLATILE, "toshlang.d"));
    mkdir(g_dir, 0755);
    snprintf(g_file, sizeof g_file, "%s/out", g_dir);
    setenv("F", g_file, 1);
    const char *got;

    // --- sequencing -----------------------------------------------------
    got = out_of("echo a >> $F; echo b >> $F");
    utest_checkf(!strcmp(got, "a|b"), "`a; b` runs both in order (got '%s')", got);
    got = out_of("cd /no/such && echo x >> $F; cd / || echo y >> $F; "
                 "cd /no/such || echo z >> $F; cd / && echo w >> $F");
    utest_checkf(!strcmp(got, "z|w"), "&& runs on success only, || on failure only (got '%s')", got);
    got = out_of("cd /no/such && echo x >> $F || echo y >> $F");
    utest_checkf(!strcmp(got, "y"), "`fail && x || y` runs y (got '%s')", got);
    got = out_of("cd /no/such; echo $? > $F");
    utest_checkf(!strcmp(got, "1"), "$? is the previous command's on the same line (got '%s')", got);
    got = out_of("echo a;echo b>>$F");
    utest_checkf(!strcmp(got, "b"), "operators need no spaces around them (got '%s')", got);

    // The whole line is checked before any of it runs.
    unlink(g_file);
    int rc = run("echo ran > $F; | echo b");
    utest_checkf(rc == TOSH_ST_SYNTAX && access(g_file, F_OK) != 0 && strstr(g_out, "syntax error"),
                 "`a; | b` is refused and runs nothing (rc %d, %s)", rc, g_out);
    rc = run("echo a &&");
    utest_checkf(rc == TOSH_ST_SYNTAX && strstr(g_out, "ends after"), "a line ending in && is refused (%s)", g_out);
    rc = run("echo a ;; echo b");
    utest_checkf(rc == TOSH_ST_SYNTAX, "`;;` is refused (rc %d)", rc);
    rc = run("echo a ; ");
    utest_checkf(rc == 0, "a trailing ; is allowed (rc %d, %s)", rc, g_out);
    got = out_of("echo kept > $F # echo lost > $F");
    utest_checkf(!strcmp(got, "kept"), "# starts a comment (got '%s')", got);
    got = out_of("echo a#b > $F");
    utest_checkf(!strcmp(got, "a#b"), "# inside a word is not a comment (got '%s')", got);

    // --- variables ------------------------------------------------------
    run("export TL_A='one two'");
    utest_checkf(getenv("TL_A") && !strcmp(getenv("TL_A"), "one two"), "export sets the environment");
    got = out_of("/tests/argv_test $TL_A > $F");
    utest_checkf(!strcmp(got, "argc=3|[one]|[two]"), "unquoted $VAR splits into fields (got '%s')", got);
    got = out_of("/tests/argv_test \"$TL_A\" ${TL_A}x > $F");
    utest_checkf(!strcmp(got, "argc=4|[one two]|[one]|[twox]"), "\"$V\" stays whole, ${V}x joins (got '%s')", got);
    got = out_of("/tests/argv_test a $TL_UNSET b \"\" '' > $F");
    utest_checkf(!strcmp(got, "argc=5|[a]|[b]|[]|[]"), "an unset $V is no field, \"\" is one (got '%s')", got);
    got = out_of("/tests/argv_test '$TL_A' \\$TL_A > $F");
    utest_checkf(!strcmp(got, "argc=3|[$TL_A]|[$TL_A]"), "quoted or escaped $ stays (got '%s')", got);
    run("TL_B=plain");
    utest_checkf(getenv("TL_B") && !strcmp(getenv("TL_B"), "plain"), "a bare NAME=value sets it");
    run("export TL_C=$TL_A");
    utest_checkf(getenv("TL_C") && !strcmp(getenv("TL_C"), "one two"),
                 "export NAME=$V is one value, not split");
    run("unset TL_B TL_C");
    utest_checkf(!getenv("TL_B") && !getenv("TL_C"), "unset removes them");
    rc = run("export 1x=2");
    utest_checkf(rc == TOSH_ST_ERROR && strstr(g_out, "not a valid name"), "export refuses a bad name (%s)", g_out);
    got = out_of("TL_D=only /bin/env > $F");
    utest_checkf(strstr(got, "TL_D=only") != 0 && !getenv("TL_D"),
                 "NAME=value cmd reaches cmd and is gone after (%s)", got);
    run("export TL_E=old");
    run("TL_E=new /bin/env > $F");
    utest_checkf(getenv("TL_E") && !strcmp(getenv("TL_E"), "old"), "a prefix puts back the old value");
    g_len = 0;
    run("export");
    utest_checkf(strstr(g_out, "export TL_A='one two'\n") != 0, "export lists, quoted to type back in");
    setenv("HOME", g_dir, 1);
    got = out_of("echo ~ ~/x a~ > $F");
    static char want[700];
    snprintf(want, sizeof want, "%s %s/x a~", g_dir, g_dir);
    utest_checkf(!strcmp(got, want), "~ is $HOME at a word's start only (got '%s')", got);
    got = out_of("echo $$ > $F");
    utest_checkf(atoi(got) == getpid(), "$$ is the shell's pid (got '%s')", got);

    // --- globbing -------------------------------------------------------
    run("cd /");
    touch("b.c"); touch("a.c"); touch(".h.c"); touch("x.h"); touch("sp ace.c");
    static char line[700];
    snprintf(line, sizeof line, "cd %s && /tests/argv_test *.c > $F", g_dir);
    got = out_of(line);
    utest_checkf(!strcmp(got, "argc=4|[a.c]|[b.c]|[sp ace.c]"),
                 "*.c is sorted, skips the hidden one, keeps a space whole (got '%s')", got);
    got = out_of("/tests/argv_test ?.h .*.c '*.c' \"*\".c *.none > $F");
    utest_checkf(!strcmp(got, "argc=6|[x.h]|[.h.c]|[*.c]|[*.c]|[*.none]"),
                 "?, a written dot, quotes and no match (got '%s')", got);
    snprintf(line, sizeof line, "cd / && /tests/argv_test %s/[ab].c > $F", g_dir);
    got = out_of(line);
    snprintf(want, sizeof want, "argc=3|[%s/a.c]|[%s/b.c]", g_dir, g_dir);
    utest_checkf(!strcmp(got, want), "a bracket in an absolute path (got '%s')", got);
    run("export TL_G='*.h'");
    snprintf(line, sizeof line, "cd %s && /tests/argv_test $TL_G \"$TL_G\" > $F", g_dir);
    got = out_of(line);
    utest_checkf(!strcmp(got, "argc=3|[x.h]|[*.h]"), "an unquoted $V globs, a quoted one not (got '%s')", got);

    // --- aliases --------------------------------------------------------
    run("alias tl='echo aliased'");
    got = out_of("tl > $F");
    utest_checkf(!strcmp(got, "aliased"), "an alias runs its value (got '%s')", got);
    got = out_of("echo tl > $F");
    utest_checkf(!strcmp(got, "tl"), "only the command word is an alias (got '%s')", got);
    run("alias echo='echo E'");
    got = out_of("echo hi > $F; tl >> $F");
    utest_checkf(!strcmp(got, "E hi|E aliased"), "an alias may name itself, and nests once (got '%s')", got);
    run("unalias echo");
    run("alias tlpre='echo ' tlw=word tlnb=echo");
    got = out_of("tlpre tlw > $F; tlnb tlw >> $F");
    utest_checkf(!strcmp(got, "word|tlw"),
                 "only a value ending in a blank makes the next word an alias too (got '%s')", got);
    rc = run("'tl'");
    utest_checkf(rc == TOSH_ST_NOTFOUND && strstr(g_out, "not found") != 0,
                 "a quoted word is never an alias (rc %d, %s)", rc, g_out);
    rc = run("alias tlnew=pwd; tlnew");
    utest_checkf(rc == TOSH_ST_NOTFOUND, "an alias takes effect from the next line, as in bash (rc %d)", rc);
    g_len = 0;
    run("alias");
    utest_checkf(strstr(g_out, "alias tl='echo aliased'\n") && strstr(g_out, "alias tlnew='pwd'\n"),
                 "alias lists them (%s)", g_out);
    rc = run("unalias tl tlnew tlpre tlw tlnb");
    utest_checkf(rc == 0 && run("unalias tl") == TOSH_ST_ERROR, "unalias removes, then reports not found");

    // --- subshells -------------------------------------------------------
    run("unalias -a");
    snprintf(line, sizeof line, "cd %s", g_dir);
    run(line);
    got = bg_out("cd /no/such && echo x > $F || echo y > $F &");
    int bgpid = g_sh.last_bg_pid;
    utest_checkf(!strcmp(got, "y") && bgpid > 0 && bgpid != getpid(),
                 "`a && b || c &` runs the whole list behind the prompt (got '%s', $! %d)", got, bgpid);
    snprintf(want, sizeof want, "[1] %d\n", bgpid);
    utest_checkf(strstr(g_out, want) && strstr(g_out, "Done"),
                 "...as ONE job, announced and reaped (%s)", g_out);
    got = bg_out("cd /no/such && echo x > $F &");
    utest_checkf(!got[0] && strstr(g_out, "Exit 1"), "a failed list reports Exit 1 (%s)", g_out);
    unlink(g_file);
    run("/bin/sleep 1 && echo late > $F &");
    bgpid = g_sh.last_bg_pid;
    int pg = sys_getpgid(bgpid);
    utest_checkf(pg == bgpid, "the background subshell leads its own group (pgid %d, pid %d)", pg, bgpid);
    utest_checkf(!file_text()[0], "...and the prompt is back before it is done");
    for (int i = 0; i < 250 && !strstr(g_out, "Done"); i++) { sys_sleep_ms(20); tosh_reap_jobs(&g_sh); }
    utest_checkf(!strcmp(file_text(), "late"), "...which it then finishes (%s)", g_out);

    // Builtins behind `&` run, and change nothing here.
    got = bg_out("cd / &");
    char *here = getcwd(0, 0);
    utest_checkf(here && !strcmp(here, g_dir) && strstr(g_out, "Done"),
                 "`cd / &` runs in a subshell; this shell stays in %s (%s)", here ? here : "?", g_out);
    free(here);
    bg_out("export TL_BG=1 &");
    utest_check(!getenv("TL_BG"), "`export X=1 &` sets nothing here");
    bg_out("exit 3 &");
    utest_checkf(!g_sh.exit_requested && strstr(g_out, "Exit 3"), "`exit 3 &` ends only its subshell (%s)", g_out);
    got = bg_out("/bin/echo prog > $F &");
    utest_checkf(!strcmp(got, "prog") && strstr(g_out, "[1] "),
                 "`cmd > f &` says `[1] pid` on the terminal, not in f (got '%s')", got);
    got = bg_out("pwd > $F &");
    utest_checkf(!strcmp(got, g_dir), "`pwd > f &` prints (got '%s')", got);
    got = bg_out("pwd | /bin/cat > $F &");
    utest_checkf(!strcmp(got, g_dir), "a builtin stage of a backgrounded pipeline runs (got '%s')", got);
    bg_out("cd / | /bin/cat &");
    here = getcwd(0, 0);
    utest_checkf(here && !strcmp(here, g_dir), "...and changes nothing here (%s)", here ? here : "?");
    free(here);
    got = out_of("/bin/sleep 0 & echo $! > $F");
    utest_checkf(atoi(got) == g_sh.last_bg_pid && g_sh.last_bg_pid > 0, "$! is the last job's pid (got '%s')", got);
    for (int i = 0; i < 100 && tosh_jobs_any(); i++) { sys_sleep_ms(20); tosh_reap_jobs(&g_sh); }

    // ( list )
    got = out_of("(cd / && pwd > $F)");
    here = getcwd(0, 0);
    utest_checkf(!strcmp(got, "/") && here && !strcmp(here, g_dir),
                 "`(cd / && pwd)` runs there and leaves this shell where it was (got '%s')", got);
    free(here);
    got = out_of("(echo a; echo b) > $F");
    utest_checkf(!strcmp(got, "a|b"), "a redirection takes the group's whole output (got '%s')", got);
    got = out_of("(echo a; echo b) | /bin/cat > $F");
    utest_checkf(!strcmp(got, "a|b"), "a group as a pipeline's first stage (got '%s')", got);
    got = out_of("echo in | (/bin/cat; echo two) > $F");
    utest_checkf(!strcmp(got, "in|two"), "...and as its last, reading the pipe (got '%s')", got);
    got = out_of("echo a | (/bin/cat | /bin/cat) | /bin/cat > $F");
    utest_checkf(!strcmp(got, "a"), "a pipeline inside a group inside a pipeline (got '%s')", got);
    got = out_of("(exit 7); echo $? > $F");
    utest_checkf(!strcmp(got, "7"), "`(exit 7)` is the group's status, not this shell's end (got '%s')", got);
    utest_check(!g_sh.exit_requested, "...and this shell stays");
    got = out_of("((echo nested)) > $F");
    utest_checkf(!strcmp(got, "nested"), "groups nest (got '%s')", got);
    got = out_of("(export TL_SUB=1; echo $TL_SUB > $F); echo \"[$TL_SUB]\" >> $F");
    utest_checkf(!strcmp(got, "1|[]"), "a group's variables stay in it (got '%s')", got);
    run("alias tl='echo aliased'");
    got = out_of("(tl) > $F");
    utest_checkf(!strcmp(got, "aliased"), "an alias applies inside a group (got '%s')", got);
    run("unalias tl");
    got = out_of("(echo $$ > $F)");
    utest_checkf(atoi(got) == getpid(), "$$ in a subshell is the shell's pid, as POSIX (got '%s')", got);
    got = out_of("(echo a;) > $F");
    rc = run("(/bin/sleep 0 &)");
    utest_checkf(!strcmp(got, "a") && rc == 0, "a group may end in its `;` or `&` (got '%s', rc %d)", got, rc);
    struct { const char *line, *why; } bad[] = {
        { "( )", "near `)`" }, { "(echo a", "ends inside" }, { "echo a )", "near `)`" },
        { "(echo a) b", "near `b`" }, { "echo (a)", "near `(`" }, { "(echo a |)", "near `)`" },
        { 0, 0 } };
    for (int i = 0; bad[i].line; i++) {
        rc = run(bad[i].line);
        utest_checkf(rc == TOSH_ST_SYNTAX && strstr(g_out, bad[i].why),
                     "`%s` is a syntax error (rc %d, %s)", bad[i].line, rc, g_out);
    }
    run("cd /");

    // --- sizes the shell used to cap -------------------------------------
    {
        size_t cap = 300 * 8 + 64;
        char *big = malloc(cap);
        size_t n = (size_t)snprintf(big, cap, "/tests/argv_test");
        for (int i = 0; i < 300; i++) n += (size_t)snprintf(big + n, cap - n, " w%d", i);
        snprintf(big + n, cap - n, " > $F");
        got = out_of(big);
        utest_checkf(!strncmp(got, "argc=301|[w0]|", 14) && strstr(got, "[w299]"),
                     "300 words on one line, %zu bytes (got '%.40s...')", strlen(big), got);
        free(big);
    }
    got = out_of("echo deep | /bin/cat | /bin/cat | /bin/cat | /bin/cat | /bin/cat | /bin/cat > $F");
    utest_checkf(!strcmp(got, "deep"), "a seven-stage pipeline (got '%s')", got);

    // --- ~/.toshrc ------------------------------------------------------
    {
        char rc_path[400];
        snprintf(rc_path, sizeof rc_path, "%s/rc", g_dir);
        FILE *f = fopen(rc_path, "w");
        fputs("# a comment line\n\nalias tlrc='echo from rc'\nexport TL_RC=yes\r\n", f);
        fclose(f);
        utest_checkf(tosh_source(&g_sh, rc_path) == 0, "tosh_source reads the file");
        got = out_of("tlrc > $F");
        utest_checkf(!strcmp(got, "from rc") && getenv("TL_RC") && !strcmp(getenv("TL_RC"), "yes"),
                     "an rc file's aliases and exports stick (got '%s')", got);
        utest_checkf(tosh_source(&g_sh, "/no/such/rc") < 0, "a missing rc file is -1");
        unlink(rc_path);
    }

    const char *names[] = { "a.c", "b.c", ".h.c", "x.h", "sp ace.c", "out", 0 };
    for (int i = 0; names[i]; i++) {
        char p[400];
        snprintf(p, sizeof p, "%s/%s", g_dir, names[i]);
        unlink(p);
    }
    rmdir(g_dir);
    return utest_end();
}

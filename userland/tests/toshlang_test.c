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
#include "base/uappend.h"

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

static const char *val(const char *name) { return tosh_var_get(&g_sh, name); }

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
    got = out_of("echo $TL_B > $F; /bin/env | /bin/grep -c TL_B >> $F");
    utest_checkf(!getenv("TL_B") && !strcmp(got, "plain|0"), "a bare NAME=value stays in the shell (got '%s')", got);
    run("export TL_B");
    utest_checkf(getenv("TL_B") && !strcmp(getenv("TL_B"), "plain"), "...until `export` passes it on");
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

    // --- redirection, per command ----------------------------------------
    // /tests/argv_test prints on fd 1; `cat MISSING` on fd 2 alone.
    snprintf(line, sizeof line, "cd %s", g_dir);
    run(line);
    #define MISSING "/bin/cat /no/such/file"
    got = out_of(MISSING " 2> $F");
    utest_checkf(strstr(got, "/no/such/file") != 0, "`2>` takes a program's errors (got '%s')", got);
    got = out_of("(/bin/echo out; " MISSING ") 2> $F > side; /bin/cat side >> $F");
    utest_checkf(strstr(got, "/no/such/file") && strstr(got, "|out"), "`2> a > b` splits them (got '%s')", got);
    got = out_of(MISSING " > $F 2>&1");
    utest_checkf(strstr(got, "/no/such/file") != 0, "`> f 2>&1` sends both to f (got '%s')", got);
    got = out_of("(" MISSING " 2>&1 > side) > $F; /bin/wc -c < side >> $F");
    utest_checkf(strstr(got, "/no/such/file") && strchr(got, '|') && atoi(strrchr(got, '|') + 1) == 0,
                 "`2>&1 > f` sends the errors where the output WAS (got '%s')", got);
    got = out_of("/bin/echo first 2>> $F; " MISSING " 2>> $F; " MISSING " 2>>$F");
    utest_checkf(strstr(got, "|") && !strstr(got, "first"), "`2>>` appends (got '%s')", got);
    got = out_of(MISSING " 2>&1 | /bin/wc -l > $F");
    utest_checkf(atoi(got) == 1, "`a 2>&1 | b`: the error goes down the pipe (got '%s')", got);
    got = out_of(MISSING " 2> /dev/null | /bin/wc -l > $F");
    utest_checkf(!strcmp(got, "0") || atoi(got) == 0, "`a 2> f | b`: and otherwise does not (got '%s')", got);
    got = out_of("/bin/echo a > $F | /bin/wc -c > side; /bin/cat side >> $F");
    utest_checkf(!strncmp(got, "a|", 2) && atoi(got + 2) == 0,
                 "`a > f | b`: f is a's, and b reads nothing (got '%s')", got);
    got = out_of("/bin/echo lost | /bin/cat < side > $F");
    utest_checkf(atoi(got) == 0 && !strstr(got, "lost"), "`a | b < f`: b reads f, not the pipe (got '%s')", got);
    got = out_of("/bin/echo b > side > $F; /bin/wc -c < side >> $F");
    utest_checkf(!strncmp(got, "b|", 2) && atoi(got + 2) == 0, "`> a > b` creates both and writes the last (got '%s')", got);
    got = out_of("/bin/echo e 1>&2 2> side | /bin/wc -c > $F");
    utest_checkf(atoi(got) == 0, "`1>&2` leaves the pipe empty (got '%s')", got);
    got = out_of("cd /no/such 2> $F");
    utest_checkf(strstr(got, "cd: /no/such") && !g_out[0], "a builtin's error follows `2>` (got '%s', %s)", got, g_out);
    got = out_of("cd /no/such > $F");
    utest_checkf(!got[0] && strstr(g_out, "cd: /no/such"), "...and not `>` (got '%s')", got);
    got = out_of("no-such-command 2> $F");
    utest_checkf(strstr(got, "not found") && !g_out[0], "`not found` follows `2>` (got '%s')", got);
    got = out_of("no-such-command 2>&1 | /bin/cat > $F");
    utest_checkf(strstr(got, "not found") != 0, "...and `2>&1 |` (got '%s')", got);
    got = out_of("./no-such 2> $F");
    utest_checkf(strstr(got, "./no-such") && strstr(got, "not found") && !g_out[0],
                 "...all of it, for one given by path (got '%s', out '%s')", got, g_out);
    got = out_of("pwd 2>&1 | /bin/cat > $F");
    utest_checkf(!strcmp(got, g_dir), "a builtin with `2>&1` in a pipeline (got '%s')", got);
    got = out_of("/bin/cat < /dev/null > $F; echo $? >> $F");
    utest_checkf(!strcmp(got, "0"), "a program reads a device as its input (got '%s')", got);
    got = out_of("/bin/echo 2 > $F; /bin/echo a2>>$F; /bin/echo 2>&1>>$F");
    utest_checkf(!strcmp(got, "2|a2|"), "a digit is a descriptor only right before the sign (got '%s')", got);
    struct { const char *line, *why; } badr[] = {
        { "echo a 12> x", "only 0 to 9" }, { "echo a 2>& x", "expected 0 to 9" },
        { "echo a 2>&", "after the redirect" }, { "echo a 2>&9", "is not open" }, { 0, 0 } };
    for (int i = 0; badr[i].line; i++) {
        rc = run(badr[i].line);
        utest_checkf(rc == TOSH_ST_SYNTAX && strstr(g_out, badr[i].why), "`%s` is refused (rc %d, %s)",
                     badr[i].line, rc, g_out);
    }
    {   // Every descriptor a line opened is closed again.
        int before = dup(0);
        close(before);
        for (int i = 0; i < 5; i++)
            run("/bin/echo a 2>&1 > side > side | /bin/cat 2> side 2>&1 < side > side; "
                "pwd > side 2>&1; cat < /no/such > side; x=$(pwd)");
        int after = dup(0);
        close(after);
        utest_checkf(before == after, "no descriptor is left open (the next was %d, is %d)", before, after);
    }

    // --- $( ) ---------------------------------------------------------------
    got = out_of("/tests/argv_test $(/bin/echo 'a  b'; echo c) > $F");
    utest_checkf(!strcmp(got, "argc=4|[a]|[b]|[c]"), "$(cmd) splits into words (got '%s')", got);
    got = out_of("/tests/argv_test \"$(/bin/echo 'a  b'; echo c; echo; echo)\" x$(echo y)z > $F");
    utest_checkf(!strcmp(got, "argc=3|[a  b|c]|[xyz]"),
                 "\"$(cmd)\" is one word, less its last newlines (got '%s')", got);
    got = out_of("/tests/argv_test $(echo $(echo in)ner \")\" ')') > $F");
    utest_checkf(!strcmp(got, "argc=4|[inner]|[)]|[)]"), "$( ) nests, and a quoted `)` closes nothing (got '%s')", got);
    got = out_of("/tests/argv_test '$(echo no)' \\$HOME > $F");
    utest_checkf(!strcmp(got, "argc=3|[$(echo no)]|[$HOME]"), "single quotes keep it as typed (got '%s')", got);
    got = out_of("TL_S=$(cd / && pwd) && echo \"$TL_S $(pwd)\" > $F");
    snprintf(want, sizeof want, "/ %s", g_dir);
    utest_checkf(!strcmp(got, want), "x=$(cmd), and its `cd` stays inside (got '%s')", got);
    got = out_of("TL_S=$(exit 7); echo $? > $F; TL_S=$(exit 7) || echo or >> $F; TL_S=x; echo $? >> $F");
    utest_checkf(!strcmp(got, "7|or|0"), "x=$(cmd)'s status is cmd's (got '%s')", got);
    got = out_of("TL_S=$(no-such-command 2> $F)");
    utest_checkf(strstr(got, "not found") && val("TL_S") && !*val("TL_S"),
                 "an error is not the output (got '%s', x='%s')", got, val("TL_S"));
    // An alias is not replaced in a `$( )` of its own value, when the line
    // is read or when the `$( )` runs -- and another alias there is.
    run("alias tl_a='/bin/echo $(tl_a)'");
    got = out_of("(tl_a) 2> $F");
    utest_checkf(strstr(got, "tl_a: not found") != 0, "an alias inside its own $( ) is the command (got '%s')", got);
    run("alias tl_b='/bin/echo \"$(tl_c)\"'; alias tl_c='/bin/echo deep'");
    got = out_of("tl_b > $F");
    utest_checkf(!strcmp(got, "deep"), "...and another alias there is replaced (got '%s')", got);
    run("unalias tl_a tl_b tl_c");
    got = out_of("echo $() > $F");
    utest_checkf(!got[0], "$() is nothing (got '%s')", got);
    {   // More than a pipe holds: the reader must drain while cmd writes.
        FILE *f = fopen("side", "w");
        for (int i = 0; i < 20000; i++) fputs("abcdefghi\n", f);
        fclose(f);
        run("TL_S=$(/bin/cat side)");
        const char *v = val("TL_S");
        utest_checkf(v && strlen(v) == 199999, "200 KB comes back whole (%zu bytes)", v ? strlen(v) : 0);
        run("unset TL_S");
    }
    unlink(g_file);
    rc = run("echo ran > $F; echo $(echo a | )");
    utest_checkf(rc == TOSH_ST_SYNTAX && access(g_file, F_OK) != 0,
                 "a mistake inside $( ) refuses the whole line before it runs (rc %d, %s)", rc, g_out);
    rc = run("echo $(echo a");
    utest_checkf(rc == TOSH_ST_SYNTAX && strstr(g_out, "no `)`"), "`$(` left open is refused (%s)", g_out);
    got = out_of("echo $((1 + 2)) > $F");
    utest_checkf(!strcmp(got, "3"), "$(( )) counts (got '%s')", got);
    unlink("side");
    run("cd /");

    // --- sizes the shell used to cap -------------------------------------
    {
        struct k_text t;
        uappend_grow(&t);
        k_append(&t, "/tests/argv_test");
        for (int i = 0; i < 300; i++) k_append(&t, " w%d", i);
        k_append(&t, " > $F");
        char *big = uappend_take(&t);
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

    // --- where dash is no oracle (toshscript_test) ----------------------
    got = out_of("echo 'a\\tb' > $F; echo -e 'a\\x41\\0102\\\\' >> $F; echo -ne 'c\\cd' >> $F; echo -e; echo -x -e >> $F");
    utest_checkf(!strcmp(got, "a\\tb|aAB\\|c-x -e"), "echo reads escapes with -e alone (got '%s')", got);
    static char builtin[256];
    snprintf(builtin, sizeof builtin, "%s", got);
    got = out_of("/bin/echo 'a\\tb' > $F; /bin/echo -e 'a\\x41\\0102\\\\' >> $F; /bin/echo -ne 'c\\cd' >> $F; /bin/echo -x -e >> $F");
    utest_checkf(!strcmp(got, builtin), "...and /bin/echo is the same (got '%s')", got);
    got = out_of("/bin/env -i /bin/tosh -c 'set -u; echo $PATH' > $F");
    utest_checkf(!strcmp(got, "/bin:/usr/bin"), "started with no PATH, a shell has one (got '%s')", got);
    snprintf(line, sizeof line, "cd %s", g_dir);
    run(line);
    got = out_of("{ read a; echo \"$a\"; /bin/cat < /dev/stdin; } <<E > $F\none\ntwo\nE\n");
    utest_checkf(!strcmp(got, "one|two"), "/dev/stdin is the command's fd 0, not the shell's (got '%s')", got);
    got = out_of("echo x | { [ -p /dev/stdin ] && echo pipe; } > $F; [ -p /dev/stdin ] < side || echo no >> $F");
    utest_checkf(!strcmp(got, "pipe|no"), "...and so test sees it (got '%s')", got);
    got = out_of("{ echo five > /dev/fd/5; } 5> $F");
    utest_checkf(!strcmp(got, "five"), "/dev/fd/5 is fd 5 (got '%s')", got);
    got = out_of("./no-dir/x 2>&1; / 2> $F; echo $? >> $F");
    utest_checkf(strstr(got, "is a directory|126") != 0, "a folder does not run: 126 (got '%s')", got);
    got = out_of("(exit 300); echo $? > $F");
    utest_checkf(!strcmp(got, "44"), "a status is a byte (got '%s')", got);
    got = out_of("f() { echo $LINENO; }\n\nf > $F; echo $LINENO >> $F");
    utest_checkf(!strcmp(got, "1|3"), "$LINENO is the line in the text (got '%s')", got);
    got = out_of("cd / && cd \"\" 2> side; echo $? > $F; cd - > side; cd \"\" 2> side; pwd >> $F");
    snprintf(want, sizeof want, "1|%s", g_dir);
    utest_checkf(!strcmp(got, want), "cd \"\" goes nowhere, and says so (got '%s')", got);
    // dash crashes on `kill --`.
    got = out_of("kill -s 0 -- $$; echo $? > $F; (/bin/sleep 9 & kill -TERM -- $!; wait $!; echo $?) >> $F");
    utest_checkf(!strcmp(got, "0|143"), "`kill -- PID` (got '%s')", got);
    got = out_of("exec no-such-program > side; echo back > $F");
    utest_checkf(!strcmp(got, "back"), "a mistyped exec leaves the shell and its output (got '%s')", got);
    run("exec no-such-program > side; pwd");
    utest_checkf(strstr(g_out, "not found") != 0, "...and says so where the errors go (%s)", g_out);
    run("pwd");
    utest_checkf(strstr(g_out, g_dir) != 0, "...and what comes next is seen (%s)", g_out);
    got = out_of("cd; pwd > $F; cd - > side; cd /no/such 2> side || echo $? >> $F");
    snprintf(want, sizeof want, "%s|1", g_dir);
    utest_checkf(!strcmp(got, want), "cd alone goes home, and a failed one is 1 (got '%s')", got);
    unlink("side");
    run("cd /");

    // --- a command over several lines ------------------------------------
    struct { const char *text; int more; } open_[] = {
        { "echo a\n", 0 }, { "if true\n", 1 }, { "if true; then echo a; fi\n", 0 }, { "echo 'a\n", 1 },
        { "echo a |\n", 1 }, { "echo a \\\n", 1 }, { "f() {\n", 1 }, { "cat <<E\nx\n", 1 },
        { "cat <<E\nx\nE\n", 0 }, { "echo $(\n", 1 }, { "for i in 1 2\n", 1 }, { "done\n", 0 },
        { "echo )\n", 0 }, { "# if\n", 0 }, { "case x in\n", 1 }, { 0, 0 } };
    for (int i = 0; open_[i].text; i++)
        utest_checkf(tosh_needs_more(&g_sh, open_[i].text) == open_[i].more, "`%s` %s", open_[i].text,
                     open_[i].more ? "asks for another line" : "is whole, or wrong already");
    got = out_of("for i in 1 2\ndo\n  echo $i\ndone > $F\n");
    utest_checkf(!strcmp(got, "1|2"), "...and runs once it is whole (got '%s')", got);
    rc = run("f() { return 4; }\nf");
    utest_checkf(rc == 4 && !g_sh.exit_requested, "a function's status is the line's (rc %d)", rc);
    rc = run("${x!}; pwd");
    utest_checkf(rc == TOSH_ST_SYNTAX && !strstr(g_out, "/\n") && !g_sh.exit_requested,
                 "a bad `${ }` ends the line and not the session (rc %d, %s)", rc, g_out);

    const char *names[] = { "a.c", "b.c", ".h.c", "x.h", "sp ace.c", "out", 0 };
    for (int i = 0; names[i]; i++) {
        char p[400];
        snprintf(p, sizeof p, "%s/%s", g_dir, names[i]);
        unlink(p);
    }
    rmdir(g_dir);
    return utest_end();
}

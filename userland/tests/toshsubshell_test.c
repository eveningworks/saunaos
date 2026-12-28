// tosh's subshells under job control, on a terminal: /bin/tosh runs on
// a pty, and the keys go in as a person types them. toshlang_test has
// what a subshell DOES; this has who holds the terminal while it runs.
//
// Each check names the broken version it catches:
//   - Ctrl-C ends a foreground `( list )` whole -- a subshell that kept
//     the shell's ignored SIGINT would run on to its next command.
//   - Ctrl-Z stops it whole and `fg` resumes it whole -- a subshell left
//     running would park the shell's wait (no `Stopped`, no prompt), and
//     one resumed without its children would never print.
//   - A foreground group reads the terminal -- one not handed it stops
//     on SIGTTIN at its first read.
//   - `a && b &` gives the prompt back at once and reports `Done` later.
//   - A background `(cat) &` is reported Stopped: SIGTTIN stops the
//     reader's whole group, so the subshell stops with it.
//   - A stage that leads the group from behind a pipe -- `pwd |`'s
//     builtin runs last -- still gets the terminal, forked or spawned: a
//     handover through fd 0, which is the pipe by then, left the shell in
//     front and Ctrl-C reaching nobody.
//   - A forked stage joins its pipeline's group after the first stage
//     has exited (a zombie is still a member): without that,
//     `echo x | (sleep 30)` left the sleep where Ctrl-C does not reach.
//     The raw setpgid() check at the end is the kernel's half.
//   - A plain program gets Ctrl-C although the shell ignores it -- a
//     spawn that passed the shell's SIG_IGN on would leave it running.
//   - `&` inside a subshell ignores SIGINT and reads /dev/null (job
//     control off, POSIX): without it Ctrl-C ends the job with the
//     foreground one, and `cat` waits on the terminal. A `<` still wins,
//     and `$!` names the command itself, or a pipeline's last stage --
//     spawned from the subshell, not from a forked copy of it.
//   - `cmd < file` gets the terminal, so Ctrl-C reaches it: handed over
//     through fd 0, which was the file by then, it did not.
//   - Ctrl-C ends a `$( )` and the line it is in; one behind `&` gives
//     the prompt back at once.
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>
#include "rt/sys.h"
#include "tty_abi.h"
#include "signal_abi.h"   // SIGKILL, PGID_NEW
#include "base/utest.h"

static char *acc;              // everything tosh wrote, grown, never cleared
static int acc_len, acc_cap;

static void drain(int master) {
    for (;;) {
        if (acc_cap - acc_len < 4097) {
            char *g = realloc(acc, (size_t)acc_cap * 2 + 8192);
            if (!g) return;
            acc = g;
            acc_cap = acc_cap * 2 + 8192;
        }
        int n = (int)sys_read(master, acc + acc_len, 4096);
        if (n <= 0) return;
        acc_len += n;
        acc[acc_len] = 0;
    }
}

static int find_from(const char *needle, int from) {
    int nl = (int)strlen(needle);
    for (int i = from; i + nl <= acc_len; i++)
        if (!memcmp(acc + i, needle, (size_t)nl)) return i + nl;
    return -1;
}

// Waits up to `ms` for `needle` at or after `from`; the position just
// past it, or -1.
static int waited(int master, const char *needle, int from, int ms) {
    for (int t = 0; t <= ms; t += 20) {
        drain(master);
        int at = find_from(needle, from);
        if (at >= 0) return at;
        sys_sleep_ms(20);
    }
    return -1;
}

static void put(int fd, const char *s) { sys_write(fd, s, strlen(s)); }

static const char PROMPT[] = "/$ ";

// Waits for a job to take the terminal from the shell, then drains what
// came before: the answer is where to look for the prompt that follows
// the job, or -1. `/$ ` alone is no sign the job ended -- the editor
// repaints it on every key -- and a line typed while the job still reads
// goes to the job, or is dropped as the shell restores raw mode.
static int job_in_front(int master, int shell) {
    for (int t = 0; t <= 5000; t += 20) {
        int fg = sys_tcgetpgrp(master);
        if (fg > 0 && fg != shell) {
            sys_sleep_ms(300);   // the job at its first read, not still starting
            drain(master);
            return acc_len;
        }
        sys_sleep_ms(20);
    }
    return -1;
}

// ...and for the shell to hold it again and print a prompt after `from`.
static int back_in_front(int master, int shell, int from) {
    for (int t = 0; t <= 5000; t += 20) {
        if (sys_tcgetpgrp(master) == shell) return waited(master, PROMPT, from, 5000);
        sys_sleep_ms(20);
    }
    return -1;
}

static int command(int master, int mark, const char *line, const char *want);

// Ctrl-C on a foreground `line` once it holds the terminal, then
// `echo s$?t`: 130 says the SIGINT reached the job's group.
static int ctrl_c_status(int master, int shell, const char *line) {
    put(master, line);
    int from = job_in_front(master, shell);
    if (from < 0) {
        utest_notef("`%.*s` never took the terminal from the shell (%d)",
                    (int)strlen(line) - 1, line, shell);
        return -1;
    }
    put(master, "\003");
    int at = back_in_front(master, shell, from);
    if (at < 0) {
        utest_notef("after `%.*s`: the terminal's group is %d, the shell's %d",
                    (int)strlen(line) - 1, line, sys_tcgetpgrp(master), shell);
        return -1;
    }
    return command(master, at, "echo s$?t\n", "s130t");
}

// Sends `line`, waits for `want` in what follows, then for the prompt
// after it. Answers the new mark, or -1 (and the caller's check fails).
static int command(int master, int mark, const char *line, const char *want) {
    put(master, line);
    int at = waited(master, want, mark, 10000);
    if (at < 0) return -1;
    int p = waited(master, PROMPT, at, 5000);
    return p < 0 ? at : p;
}

int main(void) {
    utest_begin("toshsubshell_test", "subshells under job control, on a pty", UTEST_VERDICT_FILE);
    int master = -1, slave = -1;
    if (sys_openpty(&master, &slave) < 0 || sys_set_nonblock(master, 1) < 0) {
        utest_check(0, "a pty for the shell");
        return utest_end();
    }
    struct tty_winsize ws = { 50, 200 };
    sys_tcsetwinsz(master, &ws);
    chdir("/");
    int saved_in = sys_dup(0), saved_out = sys_dup(1), saved_err = sys_dup(2);
    sys_dup2(slave, 0);
    sys_dup2(slave, 1);
    sys_dup2(slave, 2);
    int pid = sys_spawn_group("/bin/tosh", 0, -1, 0, PGID_NEW);
    sys_dup2(saved_in, 0);  sys_close(saved_in);
    sys_dup2(saved_out, 1); sys_close(saved_out);
    sys_dup2(saved_err, 2); sys_close(saved_err);
    if (pid < 0) { utest_check(0, "/bin/tosh starts on the pty"); return utest_end(); }
    sys_tcsetpgrp(master, pid);

    int mark = waited(master, PROMPT, 0, 10000);
    utest_check(mark >= 0, "the shell prompts");
    if (mark < 0) mark = 0;

    int at;
    // --- a plain program still gets the Ctrl-C the shell ignores ---------
    put(master, "/bin/sleep 30; echo P$?Q\n");
    sys_sleep_ms(700);
    put(master, "\003");
    at = command(master, mark, "echo s$?t\n", "s130t");
    utest_check(at >= 0, "Ctrl-C ends a plain `sleep`: the shell's ignored SIGINT is not passed on");
    if (at > 0) mark = at;

    // --- `&` inside a subshell: job control off --------------------------
    // The job shares the foreground group, so POSIX has it ignore SIGINT
    // -- and the sleep it spawns ignores it too, or this prints A130B.
    put(master, "((/bin/sleep 2; echo A$?B) & /bin/sleep 30)\n");
    sys_sleep_ms(700);
    put(master, "\003");
    at = command(master, mark, "echo s$?t\n", "s130t");
    utest_check(at >= 0, "Ctrl-C ends `( job & sleep 30 )`'s foreground sleep");
    if (at > 0) mark = at;
    at = waited(master, "A0B", mark, 5000);
    utest_check(at >= 0, "...but not the job behind `&`, nor the sleep it spawned");
    if (at > 0) mark = at;
    // ...and reads /dev/null: from the terminal, cat would wait for a line
    // and then stop on SIGTTIN once the subshell left the front.
    at = command(master, mark, "((/bin/cat; echo C$?E) & /bin/sleep 1)\n", "C0E");
    utest_check(at >= 0, "`( cat & )` reads /dev/null and ends at once, typing nothing");
    if (at > 0) mark = at;
    // ...unless the command says otherwise.
    if ((at = command(master, mark, "echo R$?S > /tmp/toshsub_in; echo W$?X\n", "W0X")) > 0)
        mark = at;
    at = command(master, mark, "(/bin/cat < /tmp/toshsub_in &)\n", "R0S");
    utest_check(at >= 0, "...while a `<` on it still wins");
    if (at > 0) mark = at;
    sys_unlink("/tmp/toshsub_in");
    // `$!` is the command, not a copy of the shell waiting on it -- which
    // `kill $!` would end, leaving the command running. ps's row for $!
    // must name the sleep (G0H), not a tosh (G1H).
    at = command(master, mark,
                 "(/bin/sleep 3 & /bin/ps | /bin/grep \"^ *$! .*sleep$\"; echo G$?H)\n",
                 "G0H");
    utest_check(at >= 0, "`$!` inside a subshell is the command `&` started");
    if (at > 0) mark = at;
    // ...and after a pipeline, its LAST stage, spawned from the subshell
    // itself (bash's) -- not a forked tosh running the pipeline (K1L).
    at = command(master, mark,
                 "(/bin/sleep 3 | /bin/cat & /bin/ps | /bin/grep \"^ *$! .*cat$\"; echo K$?L)\n",
                 "K0L");
    utest_check(at >= 0, "`$!` after `a | b &` inside a subshell is the last stage");
    if (at > 0) mark = at;

    // --- Ctrl-C ends a foreground group whole --------------------------
    put(master, "(/bin/sleep 30; echo N$?O)\n");
    sys_sleep_ms(700);
    put(master, "\003");
    at = waited(master, "^C", mark, 5000);
    utest_check(at >= 0, "Ctrl-C on `( sleep; echo )` prints ^C");
    if (at > 0) mark = at;
    if ((at = waited(master, PROMPT, mark, 5000)) > 0) mark = at;
    at = command(master, mark, "echo s$?t\n", "s130t");
    utest_check(at >= 0, "...and the group's status is 130, SIGINT's");
    if (at > 0) mark = at;
    sys_sleep_ms(300);
    drain(master);
    utest_check(find_from("N0O", 0) < 0 && find_from("N130O", 0) < 0,
                "...and nothing after the sleep ran: the subshell died with it");

    // --- Ctrl-Z stops it whole, fg resumes it whole ---------------------
    put(master, "(/bin/sleep 2; echo z$?z)\n");
    sys_sleep_ms(500);
    put(master, "\032");
    at = waited(master, "Stopped", mark, 5000);
    utest_check(at >= 0, "Ctrl-Z on `( sleep 2; echo )` reports it Stopped");
    if (at > 0) mark = at;
    at = waited(master, PROMPT, mark, 5000);
    utest_check(at >= 0, "...and the prompt comes back");
    if (at > 0) mark = at;
    sys_sleep_ms(2500);
    drain(master);
    utest_check(find_from("z0z", 0) < 0, "...and the sleep is stopped too: nothing printed past its 2 s");
    at = command(master, mark, "jobs\n", "Stopped");
    utest_check(at >= 0, "jobs lists it, stopped");
    if (at > 0) mark = at;
    put(master, "fg\n");
    at = waited(master, "z0z", mark, 8000);
    utest_check(at >= 0, "fg resumes the sleep AND its subshell, which goes on to echo");
    if (at > 0) mark = at;
    if ((at = waited(master, PROMPT, mark, 5000)) > 0) mark = at;

    // --- a foreground group holds the terminal -------------------------
    put(master, "(/bin/cat)\n");
    sys_sleep_ms(500);
    put(master, "typed-in\n");
    at = waited(master, "typed-in\r\ntyped-in", mark, 5000);
    utest_check(at >= 0, "`(cat)` reads what is typed and writes it back");
    if (at > 0) mark = at;
    put(master, "\004");
    if ((at = back_in_front(master, pid, acc_len)) > 0) mark = at;
    at = command(master, mark, "echo c$?d\n", "c0d");
    utest_check(at >= 0, "...ends at Ctrl-D with status 0, never stopped by SIGTTIN");
    if (at > 0) mark = at;
    drain(master);
    utest_check(find_from("Stopped", mark) < 0, "...nothing reported stopped");

    // --- a && b & -----------------------------------------------------
    put(master, "/bin/sleep 1 && echo b$?g &\n");
    at = waited(master, "[1] ", mark, 5000);
    utest_check(at >= 0, "`sleep 1 && echo &` announces a job");
    if (at > 0) mark = at;
    at = command(master, mark, "echo p$?q\n", "p0q");
    utest_check(at >= 0, "...and the prompt is back at once");
    if (at > 0) mark = at;
    at = waited(master, "b0g", mark, 5000);
    utest_check(at >= 0, "...the list finishes behind it");
    if (at > 0) mark = at;
    put(master, "\n");
    at = waited(master, "Done", mark, 5000);
    utest_check(at >= 0, "...and is reported Done at the next prompt");

    // --- (cat) & stops, and says so ------------------------------------
    put(master, "(/bin/cat) &\n");
    at = waited(master, "[1] ", mark, 5000);
    if (at > 0) mark = at;
    sys_sleep_ms(500);
    put(master, "\n");
    at = waited(master, "Stopped", mark, 5000);
    utest_check(at >= 0, "`(cat) &` reading the terminal is reported Stopped");
    if (at > 0) mark = at;
    if ((at = waited(master, PROMPT, mark, 5000)) > 0) mark = at;
    put(master, "fg\n");
    int from = job_in_front(master, pid);
    put(master, "\004");
    if ((at = from < 0 ? -1 : back_in_front(master, pid, from)) > 0) mark = at;
    at = at < 0 ? -1 : command(master, mark, "echo f$?g\n", "f0g");
    utest_check(at >= 0, "...and fg gives it the terminal, where Ctrl-D ends it");
    if (at > 0) mark = at;

    // --- a group led by a stage that is not the pipeline's first --------
    // `pwd`'s stage is a builtin, run after the others, so the forked or
    // spawned stage behind it leads the group -- with its pipe already
    // on fd 0, which is no way to reach the terminal. (So does one behind
    // a command not found: this check began as `/bin/true |`, and there
    // is no /bin/true.)
    at = ctrl_c_status(master, pid, "pwd | (/bin/sleep 30; echo L$?M)\n");
    utest_check(at >= 0, "Ctrl-C reaches `pwd | (sleep)`, which leads the group: $? is 130");
    if (at > 0) mark = at;
    at = ctrl_c_status(master, pid, "pwd | /bin/sleep 30\n");
    utest_check(at >= 0, "Ctrl-C reaches `pwd | sleep`, spawned to lead the group: $? is 130");
    if (at > 0) mark = at;
    // `echo` exits at once, and the forked stage joins its group after.
    at = ctrl_c_status(master, pid, "/bin/echo x | (/bin/sleep 30; echo L$?M)\n");
    utest_check(at >= 0, "Ctrl-C reaches `(sleep)` after `echo |` has exited: $? is 130");
    if (at > 0) mark = at;
    sys_sleep_ms(300);
    drain(master);
    utest_check(find_from("L0M", 0) < 0 && find_from("L130M", 0) < 0,
                "...and each `( sleep; echo )` ends whole");

    // --- a redirected command holds the terminal too --------------------
    at = ctrl_c_status(master, pid, "/bin/sleep 30 < /etc/passwd\n");
    utest_check(at >= 0, "Ctrl-C reaches `sleep < file`: $? is 130");
    if (at > 0) mark = at;

    // --- a line that starts no program ------------------------------------
    // The interactive shell ignores SIGINT, and with no job in front the
    // key used to be a byte nobody read: this loop could not be stopped.
    put(master, "while :; do :; done; echo after\n");
    sys_sleep_ms(700);
    drain(master);
    from = acc_len;
    put(master, "\003");
    at = back_in_front(master, pid, from);
    at = at < 0 ? -1 : command(master, at, "echo s$?t\n", "s130t");
    utest_check(at >= 0, "Ctrl-C ends `while :; do :; done`: $? is 130");
    if (at > 0) mark = at;
    drain(master);
    utest_check(find_from("\nafter", from) < 0, "...and the line it is in");

    // --- an unfinished command asks on ------------------------------------
    put(master, "if true\n");
    at = waited(master, "> ", mark, 5000);
    utest_check(at >= 0, "`if true` prompts for the rest with `> `");
    put(master, "then echo m$?n; fi\n");
    at = at < 0 ? -1 : waited(master, "m0n", at, 5000);
    utest_check(at >= 0, "...and runs when it is whole");
    if (at > 0) mark = at;
    if ((at = waited(master, PROMPT, mark, 5000)) > 0) mark = at;

    // --- $( ) -------------------------------------------------------------
    at = ctrl_c_status(master, pid, "echo Q$(/bin/sleep 30)R; echo T$?U\n");
    utest_check(at >= 0, "Ctrl-C ends a `$( )`: $? is 130");
    if (at > 0) mark = at;
    drain(master);
    utest_check(find_from("\nQR", 0) < 0 && find_from("T130U", 0) < 0, "...and the line it is in");
    put(master, "echo V$(/bin/sleep 2; echo W)X &\n");
    at = waited(master, "[1] ", mark, 1500);
    utest_check(at >= 0, "`echo $(sleep 2) &` gives the prompt back before the sleep ends");
    if (at > 0) mark = at;
    at = waited(master, "VWX", mark, 6000);
    utest_check(at >= 0, "...and prints when it has");

    put(master, "exit\n");
    sys_sleep_ms(300);
    sys_kill(pid, SIGKILL);
    int code = 0;
    sys_waitpid(pid, &code);
    sys_close(master);
    sys_close(slave);
    // The kernel's half of the last one, without the shell: a group whose
    // only member has exited but not been reaped can still be joined.
    int lead = fork();
    if (lead == 0) { setpgid(0, 0); _exit(0); }
    if (lead > 0) setpgid(lead, lead);
    sys_sleep_ms(200);                    // a zombie now, unreaped
    int joiner = lead > 0 ? fork() : -1;
    if (joiner == 0) _exit(setpgid(0, lead) == 0 && getpgid(0) == lead ? 0 : 1);
    int jcode = -1;
    if (joiner > 0) sys_waitpid(joiner, &jcode);
    utest_checkf(jcode == 0, "setpgid() joins a group whose leader is an unreaped zombie (child said %d)", jcode);
    if (lead > 0) sys_waitpid(lead, &code);

    if (utest_failed() && acc)   // the tail: the editor repaints the line on every key
        utest_notef("the shell's last output:\n%s", acc + (acc_len > 600 ? acc_len - 600 : 0));
    return utest_end();
}

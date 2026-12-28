// /bin/tosh -- the standalone SaunaOS shell.
//
// The thin main() userland/libs/base/tosh.h has promised since it was
// written: an editor plus a read loop. Everything a shell DOES lives in
// the library, which the GUI Terminal drives from its own event loop --
// so this file is only the half a terminal already owns, the part that
// turns keystrokes into a line.
//
// What made it possible is a blocking stdin. Until fd 0 could be read
// (kernel/tty/tty_fd.c's console_read), a ring-3 program
// had only the non-blocking SYS_READ_KEY and would have had to
// spin-poll the keyboard for its entire idle life.
//
// LINE EDITING IS THE KERNEL'S OWN EDITOR, compiled a second time.
// kernel/lib/klineedit.c is the readline-style buffer/cursor/kill-ring
// the physical shell and the GUI Terminal already share, and it turned
// out to be freestanding already -- it includes klineedit.h, string.h
// and keyboard.h and touches no kernel state -- so this is the
// shared-source rule (geom.c, etc_config.c), not a port.
// There is ONE definition of what Ctrl-A means on this machine.
//
// THERE IS NO ECHO FROM THE KERNEL, BECAUSE THIS SHELL ASKS FOR NONE.
// main() calls sys_tty_raw(0) -- ICANON and ECHO off, ISIG on -- so
// bytes arrive as typed and what the user sees is what redraw() prints.
// There IS a line discipline now (kernel/tty/ldisc.c); a program with
// its own editor turns it off, exactly as readline does on Linux. The
// call is unconditional, which is what lets this one binary run on the
// physical console and inside a Terminal window without knowing which.
#include "rt/sys.h"
#include "query_abi.h"   // QUERY_REMOTE_COMMAND
#include "base/tosh.h"
#include "base/usetting.h"
#include "base/ubuild.h"  // ubuild_version_full, for the banner
#include <string.h>
#include <stdlib.h>
#include "base/uhistory.h"
#include "klineedit.h"
#include "base/uline.h"   // the paint, shared with /bin/dash
#include "base/ucomplete.h"
#include "histsearch.h" // the Ctrl-R loop, shared with the kernel shell
#include "signal_abi.h" // SIGCHLD, SIGWINCH, struct k_sigaction -- see main()
#include <stdio.h>     // snprintf -- redraw() builds two escape sequences
#include <unistd.h>

// Static, not local: `struct kline_edit` is ~1.2 KiB and `struct
// uhistory` ~4 KiB, against USERLAND_CFLAGS' -Wframe-larger-than=2048
// and a 16 KiB ring-3 stack with ONE guard page below it.
// The terminal as it was before this shell put it in raw mode. Restored
// around every command, so a child gets a normal, canonical, echoing
// terminal -- which is what a program that knows nothing about terminals
// expects, and is the state its own Ctrl-D and Ctrl-C work in.
static struct tty_termios g_tio_saved;

static struct kline_edit g_ed;
// The terminal decoder's state -- one per input stream.
static struct termkey_state g_keys;

// Ring 3's allocator, for the editor. klineedit.c is compiled into both
// rings and can name neither malloc() nor kmalloc() (klineedit.h);
// without this the line stops at 128 characters and undo does nothing.
static void *ed_alloc(unsigned long n) { return malloc((size_t)n); }
static void ed_free(void *p) { free(p); }
// No ceiling: tosh_run_line() allocates to fit whatever it is given.
static const struct kline_mem ed_mem = { ed_alloc, ed_free, 0 };
static struct uhistory   g_hist;
static struct tosh       g_sh;

static const char USAGE[] =
    "Usage: tosh [-eux...] [FILE [ARGUMENT...]]\n"
    "       tosh [-eux...] -c COMMANDS [NAME [ARGUMENT...]]\n"
    "       tosh -s [ARGUMENT...]\n"
    "The SaunaOS shell: at a prompt with no arguments, else a script's.\n"
    "\n"
    "  -c          run COMMANDS and exit\n"
    "  -s          read the commands from standard input\n"
    "  -e          stop at the first command that fails\n"
    "  -u          a variable that is not set is an error\n"
    "  -x          print each command before it runs\n"
    "  -h, --help  show this text\n"
    "\n"
    "The language, and `set`'s other options: doc tosh\n";

// Which SCREEN ROW of the last paint the caret was left on, counted from
// the row the prompt starts on. Redrawing needs it to get back to the top
// of a line that wrapped; erasing needs nothing, since ESC[J clears to
// the end of the display.
static int g_row_shown;

static void put(const char *s) { write(1, s, (size_t)strlen(s)); }

// `<cwd>$ `. The `$` is what says RING 3 -- the kernel's own shell shows
// `<cwd># `, Unix's convention for the privileged one -- and the cwd is
// what this prompt was missing: it was a bare `$`, the one shell on the
// machine that could not tell you where it was standing.
//
// ASKED OF THE KERNEL EVERY TIME, not cached. The cwd belongs to the
// PROCESS (SYS_CHDIR), so a copy here would be a second record of it
// and would show as a prompt naming a directory this shell is not in.
// Cheap: one syscall per prompt, and a prompt is drawn when a human has
// just pressed a key.
static char *g_prompt;

// The lines typed so far of a command that is not finished -- an open
// quote, an `if` with no `fi` -- and NULL at an ordinary prompt.
static char *g_pending;

static const char *prompt(void) {
    if (g_pending) return "> ";
    // Sized to the directory, however deep (getcwd(NULL, 0)). Rebuilt
    // each call; uline keeps no pointer to the last one. "?" when the
    // cwd cannot be had: a "/" here once claimed a deep folder was the
    // root.
    char *here = getcwd(0, 0);
    const char *dir = here ? here : "?";
    size_t n = strlen(dir);
    char *p = malloc(n + 3);
    if (p) {
        memcpy(p, dir, n);
        memcpy(p + n, "$ ", 3);
        free(g_prompt);
        g_prompt = p;
    }
    free(here);
    return g_prompt ? g_prompt : "$ ";
}

// The terminal's width in columns, asked of the kernel rather than
// assumed. A window that has been resized reports the new width, because
// the emulator sends SYS_TCSETWINSZ on every resize -- and SIGWINCH is
// what tells this shell to come back and ask again.
static int term_cols(void) { return uline_cols(); }

static void cursor_up(int n) {
    if (n <= 0) return;
    char buf[16];
    snprintf(buf, sizeof buf, "\x1b[%dA", n);
    put(buf);
}

// Repaints prompt + line and leaves the caret at ed.cursor.
//
// **IT COUNTS SCREEN ROWS, because a line can be wider than the window.**
// This used to be two passes using only '\r', on the reasoning that a
// ring-3 process cannot reach vga_cursor_move() and fd 1 carries no
// cursor control. The first half is still true; the second stopped being
// true when the TTY layer landed -- both terminals under this shell run
// kernel/lib/ansi.c, so ESC[J, ESC[A and ESC[G are as available here as
// the ESC[2J Ctrl-L already sends.
//
// THE TRAP THIS SHAPE AVOIDS: the two terminals disagree about where the
// caret sits after a row has been filled to its last column (this one
// wraps lazily, on the next character), so nothing here may depend on an
// automatic wrap. Rows are ended with an explicit '\n' and the caret is
// then placed from a row/column this function computed itself.
//
// g_row_shown is how the NEXT repaint finds the top of this one; a path
// that prints anything else must reset it (end_line(), fresh_prompt()).
static void redraw(void) { uline_paint(prompt(), &g_ed, &g_row_shown); }

// --- news from a background job ----------------------------------------
//
// **THE HANDLER DOES NOTHING BUT SAY IT HAPPENED**, and that is not
// laziness -- it is the async-signal-safety rule. A handler runs between
// two arbitrary instructions of whatever this shell was doing, so it may
// not print (sys_write into a half-written prompt), may not touch the
// job table (tosh_reap_jobs() walks it, and reap_and_repaint() below may
// be halfway through the same walk), and may not call anything that
// allocates. Setting one flag is the whole POSIX-safe repertoire, and it
// is what every real shell's SIGCHLD handler does. bash's is three
// lines of exactly this shape.
//
// `volatile` because the read loop's only other view of this variable is
// through a syscall the compiler is entitled to think cannot change it.
static volatile int g_child_news;

static void on_sigchld(int sig) { (void)sig; g_child_news = 1; }

// The window changed size. Same one-flag repertoire, and for the same
// reason -- a handler may not print. What it costs is one interrupted
// read(); the loop repaints on the way past.
static volatile int g_size_news;

static void on_sigwinch(int sig) { (void)sig; g_size_news = 1; }

// What the flag means when the shell gets round to it: erase the line
// being typed, print whatever the jobs did, and put the line back.
//
// **THE LINE HAS TO BE ERASED, NOT JUST SCROLLED PAST.** A report printed
// on top of a half-typed command leaves the old characters on screen with
// nothing to say they are stale, and the line may occupy several rows.
static void reap_and_repaint(void) {
    g_child_news = 0;

    cursor_up(g_row_shown);
    put("\r");
    put("\x1b[J");
    g_row_shown = 0;

    tosh_reap_jobs(&g_sh);
    redraw();
}

// --- Tab -------------------------------------------------------------
//
// Candidate generation is the SHARED engine (api/completion.h), the same
// source the kernel shell runs; everything here is this shell's own idea
// of how to show the result.
//
// **THE COLUMNS ARE FITTED TO THE REAL TERMINAL WIDTH** (term_cols()),
// which this shell can ask for and the kernel shell cannot -- kernel/shell/shell.c
// prints a fixed 4x16 grid and its own comment says that is because it
// "can't actually query" the console width.
static void end_line(void);

// Ends the line and runs it. TWO CALLERS: Enter, and a Ctrl-R search the
// user ended with Enter -- which in bash runs the match straight away
// rather than merely recalling it. Extracted rather than duplicated,
// because a second path into tosh_run_line() is a second place the
// terminal has to be handed back correctly.
static void fresh_prompt(void);
static void prompt_mark(const char *mark);

// Adds the line typed to what is pending: the whole of it, or NULL out of
// memory.
static char *with_pending(void) {
    size_t have = g_pending ? strlen(g_pending) : 0, cap = have + (size_t)g_ed.len + 2;
    char *text = malloc(cap);
    if (!text) return 0;
    strlcpy(text, g_pending ? g_pending : "", cap);
    strlcat(text, g_ed.buf, cap);
    strlcat(text, "\n", cap);
    return text;
}

static void drop_pending(void) {
    free(g_pending);
    g_pending = 0;
}

static void run_text(const char *text) {
    // THE TERMINAL GOES BACK TO HOW IT WAS FOR THE CHILD, and raw
    // again afterwards. A child inherits this terminal, and a
    // program that knows nothing about terminals -- `cat` with no
    // arguments is the one that proves it -- needs canonical mode
    // with echo: it is where Ctrl-D means end of input and where the
    // person can see what they are typing. readline brackets a
    // command exactly this way.
    sys_tcsetattr(0, &g_tio_saved);
    tosh_run_line(&g_sh, text);
    sys_tty_raw(0);
    char done[24];
    snprintf(done, sizeof done, "D;%d", g_sh.last_status);
    prompt_mark(done);
}

static void accept_line(void) {
    end_line();
    if (g_ed.len > 0 || g_pending) {
        if (g_ed.len > 0) {
            uhist_add(&g_hist, g_ed.buf);
            uhist_persist(g_ed.buf);
        }
        // WHAT A REMOTE SESSION IS DOING, so the machine's owner can
        // watch it from the tray. Dropped by the kernel unless this
        // session actually arrived over the network, so a local shell
        // reports nothing (abi/syscall_abi.h's SYS_REMOTE_LOG). The
        // LINE is logged rather than the spawn because a builtin --
        // `cd`, a `config set` -- spawns nothing at all.
        sys_remote_log(QUERY_REMOTE_COMMAND, 0, g_ed.buf);
        char *text = with_pending();
        drop_pending();
        if (!text) put("tosh: out of memory\n");
        else if (tosh_needs_more(&g_sh, text)) g_pending = text;
        else { run_text(text); free(text); }
    }
    if (!g_sh.exit_requested) fresh_prompt();
}

// Ctrl-R. THE LOOP IS SHARED (kernel/lib/histsearch.c) -- the kernel
// shell runs the same one, so there is one answer to what Ctrl-R means.
// What is here is the three things a front end owns: its history, its
// blocking key read, and how the search row is painted.
//
// The blocker this replaces was real when it was written and had
// expired: the comment here said Ctrl-R "needs a second prompt line,
// which needs the caret control redraw() does not have". It needs
// neither. The kernel shell has always done it on ONE row, and both
// terminals under this shell parse ESC[K now -- the same argument that
// let Ctrl-L send ESC[2J.
static int hs_count(void *ctx) { (void)ctx; return uhist_count(&g_hist); }

static const char *hs_entry(void *ctx, int i) {
    (void)ctx;
    return uhist_at(&g_hist, i);
}

static int hs_getkey(void *ctx) {
    (void)ctx;
    for (;;) {
        char c;
        int64_t n = read(0, &c, 1);
        if (n == 1) return (unsigned char)c;
        // A resize or a finished job lands here as EINTR. Neither ends a
        // search: swallow it and read again, having repainted nothing --
        // the next paint is one keystroke away and drawing the search row
        // over a job report would be worse than the report scrolling.
        if (n < 0 && sys_errno() == EINTR) continue;
        return -1;
    }
}

static void hs_paint(void *ctx, const char *pattern, const char *match) {
    (void)ctx;
    put("\r\x1b[K");
    put("(reverse-i-search)`");
    put(pattern);
    put("': ");
    if (match) put(match);
}

// Leaves the matched line in g_ed, and RUNS it when the user pressed
// Enter -- both shells answer the same way because both ask the same
// engine which key ended the search.
static void reverse_search(void) {
    static const struct histsearch_env env = {
        0, hs_count, hs_entry, hs_getkey, hs_paint,
    };
    const char *match = 0;
    enum histsearch_result r = histsearch_run(&env, &match);

    put("\r\x1b[K");
    g_row_shown = 0;
    if (r != HISTSEARCH_CANCELLED && match) kline_set(&g_ed, match);
    if (r == HISTSEARCH_ACCEPTED) accept_line();
    else redraw();
}

// `$NA` completes to this shell's own variables too, not only what it exports.
static const char *var_get(const char *name) { return tosh_var_get(&g_sh, name); }
static void var_each(void (*fn)(const char *name)) { tosh_var_each(&g_sh, fn); }

static void complete_line(void) {
    // Reused: each run releases the last one's candidates.
    static struct completion_result r;
    static struct completion_env env;
    env = *ucomplete_env();
    env.getvar = var_get;
    env.list_vars = var_each;
    if (completion_run_env(&env, g_ed.buf, g_ed.cursor, &r) == 0) return;

    if (r.insert[0]) kline_insert_str(&g_ed, r.insert);
    if (r.add_space) kline_insert_str(&g_ed, " ");

    if (r.count <= 1) { // a single candidate needs no list
        redraw();
        return;
    }

    // Ambiguous: list what is available, then reprint the prompt and the
    // line so the user is back where they were with more information.
    end_line();

    int widest = 0;
    for (int i = 0; i < r.count; i++) {
        int l = uline_width(r.candidates[i]);
        if (l > widest) widest = l;
    }
    int colw = widest + 2;
    int cols = term_cols() / colw;
    if (cols < 1) cols = 1;   // a candidate wider than the window gets a row

    int col = 0;
    for (int i = 0; i < r.count; i++) {
        put(r.candidates[i]);
        if (++col == cols || i + 1 == r.count) { put("\n"); col = 0; continue; }
        for (int p = uline_width(r.candidates[i]); p < colw; p++) put(" ");
    }
    if (r.truncated) put("... (more matches not shown)\n");

    g_row_shown = 0;
    redraw();
}

// Ends the current line on screen and starts a fresh one. Used before
// anything that prints (a command's output, ^C) so it does not land on
// top of the line being edited.
static void end_line(void) { uline_end(prompt(), &g_ed, &g_row_shown); }

// TELL THE TERMINAL WHERE THIS SHELL IS STANDING.
//
// `ESC]0;<text>BEL` is the sequence every terminal has taken as "set
// your title" since xterm defined it, and it is what puts a useful
// label on a tab instead of "Shell 2". A terminal that does not
// implement it swallows the sequence whole -- the physical console
// does exactly that (kernel/drivers/vga.c's default case), so this
// costs a `text` boot nothing.
//
// **ONLY WHEN THE DIRECTORY CHANGES.** prompt() is called several times
// per repaint, and a title emitted from there would put an escape
// sequence between every keystroke and its echo. The cwd is what the
// title says, so the cwd is what decides whether to say it again.
static char *g_titled;

static void announce_title(void) {
    char *here = getcwd(0, 0);
    if (!here) return;
    if (g_titled && strcmp(here, g_titled) == 0) { free(here); return; }
    free(g_titled);
    g_titled = here;

    put("\033]0;");
    put(here);
    put("\007");
}

// SAY WHERE A COMMAND ENDS AND A PROMPT BEGINS: OSC 133, the semantic
// prompt marks of FinalTerm that Konsole, kitty, WezTerm, VS Code and
// Windows Terminal read (api/ansi.h's ANSI_OSC_PROMPT): `D;<status>`
// after a line ran, `A` as a prompt is drawn. No `B`: prompt() repaints
// on every key, and a mark there would sit between a keystroke and its
// echo. No `C` until a terminal here reads it. A terminal that knows
// none of it swallows it.
static void prompt_mark(const char *mark) {
    put("\033]133;");
    put(mark);
    put("\007");
}

static void fresh_prompt(void) {
    announce_title();
    // A PROMPT IS WHERE BACKGROUND NEWS GOES. Every path that draws one
    // comes through here -- a finished command, a bare Enter, a
    // cancelled line -- so this is the one place `[1]+ Done` can be
    // printed without landing in the middle of something else. Before
    // the repaint, so the report scrolls above the prompt rather than
    // over it.
    tosh_reap_jobs(&g_sh);

    kline_free(&g_ed);          // the previous line's buffer and undo stack
    kline_init_mem(&g_ed, &ed_mem);
    uhist_reset(&g_hist);
    g_row_shown = 0;
    prompt_mark("A");
    redraw();
}

// Alt-. -- the last whitespace-delimited word of the previous command.
static void insert_last_arg(void) {
    uline_insert_last_arg(&g_ed, uhist_last(&g_hist));
}

// --- not at a prompt ------------------------------------------------------
//
// `tosh -c TEXT [NAME [ARG...]]`, `tosh FILE [ARG...]`, and commands on a
// pipe. **NONE OF THEM TOUCHES THE TERMINAL**: no raw mode, no history, no
// job control, no prompt. A `system()` from a GUI app inherits whatever
// terminal that has, and would leave it raw for its parent.

// `tosh -c ls /bin`: the arguments joined to the command. **ONLY WHERE sh
// COULD NOT TELL.** POSIX makes them $0, $1..., and a command that is one
// plain word has no `$1` in it to see them with -- so this takes nothing
// away, and the kernel's `#` shell, which splits a line and quotes
// nothing, can still say `tosh -c echo hi > /tmp/f`.
static char *joined(int argc, char **argv) {
    size_t need = 1;
    for (int i = 0; i < argc; i++) need += strlen(argv[i]) + 1;
    char *line = malloc(need);
    if (!line) return 0;
    strlcpy(line, argv[0], need);
    for (int i = 1; i < argc; i++) {
        strlcat(line, " ", need);
        strlcat(line, argv[i], need);
    }
    return line;
}

static int one_plain_word(const char *s) {
    return *s && !strpbrk(s, " \t\n'\"\\$`|&;<>(){}*?[]#~=!");
}

static int run_command_text(int argc, char **argv) {
    char *text = one_plain_word(argv[0]) ? joined(argc, argv) : strdup(argv[0]);
    if (!text) { put("tosh: out of memory\n"); return TOSH_ST_ERROR; }
    if (argc > 1 && !one_plain_word(argv[0])) {
        g_sh.name = argv[1];
        if (!tosh_set_params(&g_sh, argv + 2, argc - 2)) return TOSH_ST_ERROR;
    }
    int code = tosh_run_line(&g_sh, text);
    free(text);
    return code;
}

// The options before the operands, `-c` and `set`'s letters, `+x` too: the
// index of the first operand, or -1 after saying which is wrong.
static int options(int argc, char **argv, int *command, int *from_stdin) {
    int i = 1;
    for (; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) return i + 1;
        for (const char *c = argv[i] + 1; *c; c++) {
            if (*c == 'c') *command = 1;
            else if (*c == 's') *from_stdin = 1;
            else if (*c != 'i' && *c != 'l' && !tosh_set_option(&g_sh, *c, argv[i][0] == '-')) {
                fprintf(stderr, "tosh: %s: no such option\n%s", argv[i], USAGE);
                return -1;
            }
        }
    }
    return i;
}

// The end of a session: `trap ... EXIT`, which may run programs.
static int leave(void) {
    sys_tcsetattr(0, &g_tio_saved);
    return tosh_finish(&g_sh, g_sh.exit_requested ? g_sh.exit_code : 0) & 0xff;
}

int main(int argc, char **argv) {
    tosh_init(&g_sh, tosh_fd_sink, (void *)1L);
    static char banner[sizeof "tosh -- SaunaOS " + sizeof ubuild_version_full];
    snprintf(banner, sizeof banner, "tosh -- SaunaOS %s", ubuild_version_full);
    g_sh.banner = banner;

    int console = argc == 2 && !strcmp(argv[1], "--console");
    if (argc > 1 && !console) {
        if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) { put(USAGE); return 0; }
        int command = 0, from_stdin = 0;
        g_sh.script = 1;
        int at = options(argc, argv, &command, &from_stdin), code;
        if (at < 0) return TOSH_ST_SYNTAX;
        g_sh.err_ctx = (void *)2L;
        if (command) {
            if (at >= argc) { fputs("tosh: -c needs a command\n", stderr); return TOSH_ST_SYNTAX; }
            // AN EXIT STATUS IS A BYTE: a negative one is ring 0's CRASHED.
            code = run_command_text(argc - at, argv + at);
            return tosh_finish(&g_sh, code) & 0xff;
        }
        if (at < argc && !from_stdin) {
            g_sh.name = argv[at];
            if (!tosh_set_params(&g_sh, argv + at + 1, argc - at - 1)) return TOSH_ST_ERROR;
            code = tosh_run_file(&g_sh, argv[at]);
            return tosh_finish(&g_sh, code) & 0xff;
        }
        if (at < argc && !tosh_set_params(&g_sh, argv + at, argc - at)) return TOSH_ST_ERROR;
        g_sh.script = from_stdin && !isatty(0);
    }
    if (!isatty(0)) {
        g_sh.script = 1;
        g_sh.err_ctx = (void *)2L;
        int code = tosh_run_fd(&g_sh, 0);
        return tosh_finish(&g_sh, code) & 0xff;
    }

    uhist_init(&g_hist);
    uhist_load(&g_hist);

    // --- job control, in two lines -----------------------------------
    //
    // A SHELL LEADS ITS OWN GROUP. Started by init, this shell would
    // otherwise be in init's, and putting init's group in front of the
    // console would point every Ctrl-C at pid 1.
    // AND A SHELL THAT WAS IN FRONT STAYS IN FRONT (bash's init_job_stuff):
    // started inside another program's job -- `sudo /bin/tosh` -- this
    // leaves that group for a new one, which nothing else would put in
    // front of the terminal, and its first read would wait forever.
    int was_front = sys_tcgetpgrp(0) == sys_getpgid(0);
    sys_setpgid(PGID_SELF, PGID_SELF);
    if (was_front) sys_tcsetpgrp(0, sys_getpgid(0));
    // AND IGNORES SIGINT, which every real shell does. Whenever no job
    // is running, this shell's own group is the console's foreground
    // group -- so a SIGINT sent by hand (`kill -INT`) would end the
    // shell. The INTR KEY does not send one in that state (kernel/tty.h
    // delivers the byte instead, so Ctrl-C still abandons the line
    // below), but a signal that arrives some other way must not be
    // fatal either. Belt and braces, cheaply.
    sys_signal(SIGINT, (sighandler_t)SIG_IGN);
    g_sh.spawn_sigdefault = 1u << SIGINT;   // ...but not for what it runs

    // AND THE TERMINAL IS PUT IN RAW MODE, because this shell edits for
    // itself (klineedit.c above) and would otherwise be fighting the
    // kernel's line discipline: canonical mode would hold every line
    // until Enter -- so redraw() would paint nothing as you type -- and
    // ECHO would double every character.
    //
    // **UNCONDITIONAL, AND THAT IS WHAT MAKES ONE BINARY WORK ON BOTH.**
    // tty0 already starts raw, so this changes nothing on the physical
    // console; a pty starts POSIX (abi/tty_abi.h), so in a Terminal
    // window this is what makes the shell usable. A shell that had to
    // know which kind of terminal it was on would mean the tty layer had
    // failed. Failure is ignored on purpose: a shell reading a pipe has
    // no terminal to configure and should still run.
    // ...AND SAVES WHAT IT WAS FIRST, because raw mode is this shell's
    // preference and not the terminal's state. Every command it runs
    // gets the terminal back the way it found it -- see run_line()
    // below. That is exactly what readline does around a command, and
    // without it `cat` with no arguments could never end: the shell
    // would have left the terminal raw, where there is no VEOF and
    // Ctrl-D is just a byte.
    sys_tcgetattr(0, &g_tio_saved);
    sys_tty_raw(0);

    // **NO SA_RESTART, AND THAT IS THE ENTIRE POINT OF INSTALLING IT.**
    // With the flag, the kernel rewinds the interrupted read and this
    // shell never learns anything happened -- which is what
    // sys_signal() would give (rt/sys.c sets SA_RESTART for every
    // handler it installs, the right default for code that does not
    // want to grow an EINTR loop). Here the interruption IS the message:
    // it is what turns a shell parked in read() into one that can
    // report a finished background job while nobody is typing.
    //
    // The blocking call that must NOT be interrupted -- waiting on a
    // foreground job -- is protected in libsys instead, where
    // sys_waitpid() retries on EINTR (rt/sys.c). That is the right place
    // for it: a wait for a named child means the same thing whether or
    // not a signal arrived, and every caller wants that, not just this
    // one.
    struct k_sigaction chld = {
        .handler  = (uint64_t)(uintptr_t)on_sigchld,
        .restorer = (uint64_t)(uintptr_t)__sigrestore,
        .flags    = 0,
    };
    sys_sigaction(SIGCHLD, &chld, 0);

    // SIGWINCH, the same way and for the same reason. Without a handler
    // installed the kernel does not raise it at all (its default action
    // is to be ignored), so this is also what stops a window drag
    // interrupting the read of every program that does not care.
    struct k_sigaction winch = {
        .handler  = (uint64_t)(uintptr_t)on_sigwinch,
        .restorer = (uint64_t)(uintptr_t)__sigrestore,
        .flags    = 0,
    };
    sys_sigaction(SIGWINCH, &winch, 0);

    // The console is CLAIMED BY READING IT, and the foreground group is
    // set at the same moment (kernel/tty.h) -- so nothing here has to
    // call tcsetpgrp: the first read(0, ...) below does it, and
    // job_foreground()/job_done() in the tosh library move it per job.

    // ONE LINE, THE BUILD: which SaunaOS this shell is on -- PowerShell's
    // banner, chosen 2026-10-06 -- since a machine that updates from a
    // dev server is often not on the build you think.
    put(g_sh.banner);
    put("\n");
    // THE CONSOLE'S OWN SHELL says how to get to the desktop: it is what is
    // left after Exit to shell, and all there is on a text boot. Told by who
    // starts it (services.d/tosh, login) -- a shell cannot see which it is.
    if (console && access("/bin/wm/system/toywm", F_OK) == 0) {
        char target[16] = "";
        usetting_get("system.default_target", target, sizeof target);
        put("Type \033[96mdesktop\033[0m to ");
        put(!strcmp(target, "graphical") ? "go back to" : "start");
        put(" the desktop.\n");
    }

    // ~/.toshrc -- bash's ~/.bashrc: aliases and exports, one per line,
    // for an INTERACTIVE shell only: `tosh -c` returned above, and a shell
    // reading a pipe or a file is not one (bash's test too). The
    // terminal goes back to how it was found around it, as for a typed
    // line, since a line there may run a program.
    const char *home = getenv("HOME");
    if (home && home[0] && isatty(0)) {
        size_t hl = strlen(home);
        size_t cap = hl + sizeof "/.toshrc";
        char *rc = malloc(cap);
        if (rc) {
            memcpy(rc, home, hl);
            size_t at = hl - (home[hl - 1] == '/');
            strlcpy(rc + at, "/.toshrc", cap - at);
            sys_tcsetattr(0, &g_tio_saved);
            tosh_source(&g_sh, rc);
            sys_tty_raw(0);
            free(rc);
        }
        if (g_sh.exit_requested) return leave();
    }
    fresh_prompt();

    // A SHELL IS USABLE WHEN THERE IS A PROMPT ON THE SCREEN, which is
    // here and not at main(): everything above -- the signal handlers,
    // the job table, the terminal -- has to be in place before a typed
    // Ctrl-C means anything. init reads this for a service whose
    // descriptor says `Ready=notify` (data/etc/services.d/README.md);
    // it is a no-op for the far more common case of a tosh started from
    // another shell or by a pty, so this needs no test for how it was
    // started. Deliberately AFTER the interactive setup and never
    // reached by `tosh -c`, which returns long before this point.
    sys_notify_ready();

    for (;;) {
        char buf[32];

        // **THE FLAG IS TESTED BEFORE THE READ, NOT ONLY AFTER IT**, and
        // without this line a job that finishes in the gap between one
        // read returning and the next one starting is reported at the
        // NEXT keystroke instead of now -- which is the whole of what
        // this was built to avoid, failing in exactly the case it was
        // built for (a `&` job that exits almost immediately).
        //
        // On Unix this test-then-block is the classic race that pselect()
        // and sigsuspend() exist to close: the signal can arrive after
        // the test and before the sleep, and be missed. It is NOT a race
        // here, and the reason is where this kernel delivers -- a signal
        // that becomes pending in that window is acted on at SYSCALL
        // ENTRY, before the read runs at all (kernel/signal.h), so it
        // comes straight back as EINTR rather than being swallowed by a
        // read that already parked. What closes the window is the
        // kernel's delivery point, not anything this loop does.
        if (g_child_news) reap_and_repaint();

        // A RESIZE ONLY EVER REPAINTS -- it never asks what changed.
        // redraw() reads the width itself, so the flag's whole job is to
        // say "come round again". The rows it erases first are the ones
        // the OLD width produced, which is why the erase happens before
        // anything is measured.
        if (g_size_news) { g_size_news = 0; redraw(); }

        // Blocks. The kernel parks this process on SCHED_WAIT_KEY and
        // the keyboard IRQ releases it, so an idle shell costs nothing
        // -- `ps` shows it blocked, not ready.
        int64_t n = read(0, buf, sizeof buf);

        // **INTERRUPTED, NOT BROKEN.** A background job finishing is the
        // one thing that reaches this shell while it is parked here with
        // nothing to do, and SIGCHLD is deliberately installed WITHOUT
        // SA_RESTART (see main()) so that it does: the read fails with
        // EINTR, the news gets printed, and the read is entered again.
        // SIGWINCH rides the same path, for the same reason.
        // Without this branch the -1 would fall into the `n <= 0` exit
        // below and a finished background job would close the shell.
        if (n < 0 && sys_errno() == EINTR) {
            if (g_child_news) reap_and_repaint();
            if (g_size_news) { g_size_news = 0; redraw(); }
            continue;
        }
        if (n <= 0) break; // a console has no EOF; this is an error

        for (int64_t i = 0; i < n; i++) {
            // UNSIGNED: a Latin-1 letter is one byte above 0x7F.
            int key = (unsigned char)buf[i];

            // **DECODED, because fd 0 is a TERMINAL.** A special key
            // arrives as an ANSI sequence (api/termkey.h), which is what
            // every terminal sends and what a ported program expects;
            // kline_feed() turns it back into the code the keymap
            // switches on. An ordinary byte passes straight through.
            switch (kline_feed(&g_ed, &g_keys, key)) {
            case KLINE_REDRAW:
                redraw();
                break;

            case KLINE_ACCEPT:
                accept_line();
                if (g_sh.exit_requested) return leave();   // `exit`
                break;

            case KLINE_CANCEL:
                end_line();
                put("^C\n");
                drop_pending();
                fresh_prompt();
                break;

            case KLINE_EOF:
                put("\n");
                if (g_pending) { drop_pending(); fresh_prompt(); break; }
                return leave();

            case KLINE_HISTORY_PREV: {
                const char *e = uhist_prev(&g_hist, g_ed.buf);
                if (e) { kline_set(&g_ed, e); redraw(); }
                break;
            }

            case KLINE_HISTORY_NEXT: {
                const char *e = uhist_next(&g_hist);
                if (e) { kline_set(&g_ed, e); redraw(); }
                break;
            }

            case KLINE_LAST_ARG:
                insert_last_arg();
                redraw();
                break;

            case KLINE_CLEAR_SCREEN:
                // ESC[2J ESC[H -- erase the display, put the caret at
                // the top -- then repaint the prompt and whatever was
                // being typed, which is what "keeping the line you're
                // typing" means and what the kernel shell has always
                // done.
                //
                // **THIS USED TO PRINT A NEWLINE**, on the reasoning
                // that "there is no terminal under this yet". That was
                // true when it was written and stopped being true when
                // the TTY layer landed: the GUI Terminal is a real
                // emulator with kernel/lib/ansi.c behind it, the
                // physical console runs the same parser, and /bin/edit
                // already draws whole screens through it. The comment
                // outlived its fact, and Ctrl-L quietly scrolled by one
                // line instead of clearing for as long as it did.
                //
                // Both front ends now reach the same behaviour by
                // different means -- the kernel shell calls the console
                // directly, this writes the escape -- which is the
                // split klineedit.h describes: the core decides WHAT
                // Ctrl-L means and each front end owns HOW.
                uline_clear_screen(prompt(), &g_ed, &g_row_shown);
                break;

            case KLINE_COMPLETE:
                complete_line();
                break;

            case KLINE_SEARCH:
                reverse_search();
                break;

            case KLINE_IGNORED:
                break;
            }
        }
    }
    return 0;
}

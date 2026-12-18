#!/usr/bin/env python3
"""newapp -- a new C GUI app's files in one go, building, launchable and tested.

    tools/dev/newapp.py NAME "Title" [--menu] [--in apps|demos]
    tools/dev/newapp.py --check

Writes (docs/design/app-commands-design.md, stage 2):

  userland/apps/<in>/<name>/component.mk   the manifest (no Makefile edit)
  userland/apps/<in>/<name>/<name>.ui      the window: a line of text and a
                                           button; with --menu a menu bar,
                                           a toolbar with the one-bar ≡,
                                           File > Exit and Help
  userland/apps/<in>/<name>/<name>.c       main(), the names table,
                                           on_command, item_flags
  data/wm/applications/<name>.desktop      its Start-menu entry
  tools/tests/gui/<name>_test.py           a GUI tool with its RUNNER header:
                                           opens the app, requires a drawn
                                           window and its widgets, clicks
  tools/hostchecks/uitest/<name>_uitest.c  with --menu: a host app test --
                                           each command reaches on_command,
                                           a greyed one's key does nothing
  docs/tools/tests-gui.md                  the GUI tool's entry, which
                                           check_docs.py wants

Every file passes the static checks as written, and both tests pass as
generated, so a new app starts green. `--check` generates one with --menu
into a scratch directory and checks it: check_control_states on it, the
GUI tool compiled, and -- the part that cannot rot unseen -- its host test
is run by tools/hostchecks/uitest_hostcheck.py, which does the same in
every preflight (its `newapp` case, through template_case() below).

NAME is the program's file name and app id: lower case, a letter first.
It refuses to overwrite anything.
"""

import argparse
import ast
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
ROOT = toolpath.REPO

NAME_RE = re.compile(r"^[a-z][a-z0-9_]{1,30}$")
CHECK_NAME = "newapp"   # the scratch app --check and uitest_hostcheck generate

# --- the templates --------------------------------------------------------------------
#
# Placeholders are @NAME@, @TITLE@, @IN@. A block between @MENU{ and }MENU@ is
# kept with --menu, one between @PLAIN{ and }PLAIN@ without it.

COMPONENT_MK = """\
# apps/@IN@/@NAME@/ -> /bin/wm/@IN@/@NAME@. Every .c here is linked in;
# @NAME@.c has main(). Fields: Makefile, "component manifests".
"""

UI = """\
// @TITLE@'s window. The language: /usr/share/doc/guide/ui-files.md.
// Read when the program starts -- edit this on the disk
// (/usr/share/ui/@NAME@.ui) and reopen it. An accel= is the key itself;
// a std= row is the desktop's standard command.

window #main title="@TITLE@" app-id=@NAME@ size=60x16 min=420x240 resizable focus=hello autofocus {
@MENU{    column margin=none gap=none {
        menubar #menu menu=bar fill-w
        // One bar: the menus fold behind ≡, the toolkit's `menu` command;
        // Ctrl+M shows the menu bar above it again.
        toolbar #toolbar fill-w {
            item "Say hello" icon=tb-play tip="Say hello" command=hello role=create
            item "Start again" icon=tb-refresh tip="Count from nought again" command=reset role=nav
            item icon=tb-menu tip="Menu" command=menu end
        }
        column margin=large gap=medium fill {
            label #status "Nobody has said hello yet."
            row {
                button #hello "Say hello" command=hello default
            }
        }
    }
}MENU@@PLAIN{    column margin=large gap=medium {
        label #status "Nobody has said hello yet."
        row {
            button #hello "Say hello" command=hello default
        }
    }
}PLAIN@
}
@MENU{
menu #bar {
    menu "File" {
        item std=quit
    }
    menu "Edit" {
        item "Start again" command=reset accel="Ctrl+R"
    }
    menu "Help" {
        item std=keys
        item std=about
    }
}
}MENU@"""

C = """\
// @TITLE@ -- made by tools/dev/newapp.py; the window is @NAME@.ui.
//
// EVERY COMMAND ARRIVES IN on_command (ui/uapp.h): the button, @MENU{the menu
// rows, the toolbar and every accel= in the .ui file -- uapp binds those
// keys itself. File > Exit, Help > Keyboard shortcuts and Help > About are
// the desktop's standard commands (std=) and never reach this file.
// item_flags says which commands cannot act right now; a greyed one's row,
// button and key do nothing.}MENU@@PLAIN{and, once the .ui file
// has menus, their rows and keys too (`tools/dev/newapp.py --menu` shows
// how).}PLAIN@
#include <stdio.h>
#include "ui/uapp.h"
#include "ui/uui_builder.h"
#include "ui/uui_label.h"
#include "ui/uui_menubar.h"   // UUI_MI_DISABLED, what item_flags answers
#include "ui/ugfx.h"
#include "base/ulog.h"

// The commands, one int each; NAMES gives the .ui file's words for them.
enum { CMD_HELLO = 1@MENU{, CMD_RESET}MENU@ };
static const struct uui_builder_name NAMES[] = {
    { "hello", CMD_HELLO },@MENU{
    { "reset", CMD_RESET },}MENU@
};

static struct uui_builder *g_ui;   // never freed: the window lives in it
static struct uui_label *g_status;
static char g_text[64] = "Nobody has said hello yet.";
static int g_count;

static void set_count(struct uapp *a, int n) {
    g_count = n;
    if (n) snprintf(g_text, sizeof g_text, "Hello! Said %d time%s.", n, n == 1 ? "" : "s");
    else snprintf(g_text, sizeof g_text, "Nobody has said hello yet.");
    uui_label_set_text(g_status, g_text);
    ulogf("@NAME@: count %d\\n", n);   // what a test reads
    uapp_redraw(a);
}

static void on_command(struct uapp *a, int code) {
    switch (code) {
    case CMD_HELLO: set_count(a, g_count + 1); break;@MENU{
    case CMD_RESET: set_count(a, 0); break;}MENU@
    default: break;
    }
}

// Greyed, not offered: a command that cannot act says so here.
static unsigned item_flags(int code) {
    switch (code) {@MENU{
    case CMD_RESET: return g_count ? 0 : UUI_MI_DISABLED;}MENU@
    default: return 0;
    }
}

// The layout report a test drives the app by: each named widget's rect.
static void on_draw(struct uapp *a, struct uapp_draw *d) {
    (void)d;
    uapp_log_layout(a, "@NAME@");
}

int main(void) {
    if (!ugfx_font_init()) return 2;   // every size comes from the font
    g_ui = uui_builder_load("@NAME@", NAMES, (int)(sizeof NAMES / sizeof NAMES[0]));
    g_status = uui_builder_widget(g_ui, "main", "status", "label");
    if (uui_builder_error(g_ui)) return uui_builder_run_error(g_ui);
    struct uapp_desc desc = {
        .on_command = on_command,
        .item_flags = item_flags,
        .on_draw = on_draw,
    };
    // The title, app id, size, layout, widgets and focus are the file's.
    if (!uui_builder_window(g_ui, "main", &desc)) return uui_builder_run_error(g_ui);
    return uapp_run(&desc);
}
"""

DESKTOP = """\
# @TITLE@ -- made by tools/dev/newapp.py; the format is this directory's README.md.
Name=@TITLE@
Exec=/bin/wm/@IN@/@NAME@
Category=@CATEGORY@
Comment=Says hello
Icon=@LETTER@
ShowIn=startmenu
"""

GUI_TEST = '''\
#!/usr/bin/env python3
"""@TITLE@, opened and clicked (made by tools/dev/newapp.py).

WHAT IT CHECKS, and what a broken version would still pass:

  - the window opens and its client reports its widgets -- `hello` and
    `status` by name, the names in @NAME@.ui;
  - the window is DRAWN: the status line's rect holds dark text pixels
    in a settled frame -- a window that only responded would show none;
  - a click on Say hello reaches on_command: the app logs `count 1`, and
    the status line's pixels change with its text.
"""

RUNNER = {"covers": "@TITLE@: opens, draws its widgets, Say hello reaches on_command"}

import os
import re
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from gui_debug import DebugConsole, enter_gui   # noqa: E402
from qmp_test import QMPSession                 # noqa: E402
import port_guard  # noqa: E402
from harness import Results, poll  # noqa: E402

APP = "/bin/wm/@IN@/@NAME@"
TITLE = "@TITLE@"

_res = Results()
check = _res.check


def ink(qmp, tmp, win, rect):
    """Dark pixels in `rect` (content-relative) of a settled frame."""
    from PIL import Image
    shot = os.path.join(tmp, f"@NAME@_{os.getpid()}.png")
    qmp.screenshot(shot)
    im = Image.open(shot).convert("RGB")
    os.unlink(shot)
    c = win["content"]
    x0, y0, w, h = c["x"] + rect["x"], c["y"] + rect["y"], rect["w"], rect["h"]
    return [(x, y) for y in range(y0, y0 + h) for x in range(x0, x0 + w) if sum(im.getpixel((x, y))) < 300]


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    port_guard.add_instance_args(ap)
    ap.add_argument("--in-gui", action="store_true")
    ap.add_argument("--tmp", default=tempfile.gettempdir())
    args = ap.parse_args()
    port_guard.resolve_instance(args, "@NAME@_test")

    qmp = QMPSession(port=args.qmp_port)
    if not args.in_gui:
        enter_gui(qmp, args.sock)
    dbg = DebugConsole(args.sock)
    print("@TITLE@: open, draw, click")

    dbg.logs("@NAME@:", clear=True)
    win = dbg.spawn(APP, TITLE)
    win = dbg.window_settled(TITLE) or win
    widgets = dbg.widgets(TITLE) if win else {}
    if not check("it opens and reports its widgets by name", win and "hello" in widgets and "status" in widgets,
                 f"window={bool(win)} widgets={sorted(widgets)}"):
        return finish(dbg)

    status = widgets["status"]
    before = ink(qmp, args.tmp, win, status)
    check("its status line is drawn", len(before) > 0, f"{len(before)} dark pixels")

    x, y = dbg.widget_center("hello", TITLE)
    dbg.send(f"gui click {x} {y}")
    said = poll(lambda: [ln for ln in dbg.logs("@NAME@: count", clear=False) if re.search(r"count 1$", ln)], 6.0)
    dbg.window_settled(TITLE)
    after = ink(qmp, args.tmp, win, status)
    check("Say hello reaches on_command, and the status line is redrawn", bool(said) and after != before,
          f"log={said[-1:] if said else None} pixels changed={after != before}")
    return finish(dbg)


def finish(dbg=None):
    if dbg:
        dbg.close_window(TITLE)
    return _res.finish("@NAME@_test")


if __name__ == "__main__":
    sys.exit(main())
'''

HOST_TEST = """\
// uitest-app: userland/apps/@IN@/@NAME@
// @TITLE@ on the host, headless (made by tools/dev/newapp.py): each way a
// command is given reaches on_command -- the button, the Edit menu's
// accel, the menu itself -- and a greyed command's key does nothing.
// The app's own log (`@NAME@: count N`) says what arrived.
#include <stdio.h>
#include <string.h>

#include "uitest_app.h"
#include "keyboard.h"

// The last `@NAME@: count N` logged since `mark`, or -1.
static int count_since(size_t mark) {
    char line[96];
    if (!uitest_log_find(mark, "@NAME@: count ", line, sizeof line)) return -1;
    int n = -1;
    sscanf(strstr(line, "count ") + 6, "%d", &n);
    return n;
}

static int after_key(int key, unsigned mods) {
    size_t m = uitest_log_mark();
    uitest_app_key(key, mods);
    return count_since(m);
}

int main(void) {
    uitest_begin("@NAME@", "@TITLE@: every command reaches on_command");
    char *argv[] = { "@NAME@", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();

    utest_check(uitest_app_has_widget("hello") && uitest_app_has_widget("status"),
                "the window has its button and its status line");
    size_t m = uitest_log_mark();
    uitest_app_click("hello");
    uitest_check_int("a click on Say hello reaches on_command", count_since(m), 1);

    uitest_check_int("Ctrl+R, Edit > Start again's accel, reaches on_command", after_key(0x12, KEY_MOD_CTRL), 0);
    uitest_check_int("...and at nought it is greyed: its key does nothing",
                     after_key(0x12, KEY_MOD_CTRL), -1);

    uitest_app_click("hello");
    // F10 opens the folded menus under ≡; E opens Edit, S commits its row.
    m = uitest_log_mark();
    uitest_app_key(KEY_F10, 0);
    uitest_app_key('e', 0);
    uitest_app_key('s', 0);
    uitest_check_int("Edit > Start again chosen from the menu reaches on_command", count_since(m), 0);

    char line[128];
    m = uitest_log_mark();
    uitest_app_key(KEY_F1, 0);
    utest_check(uitest_log_find(m, "\\"Start again\\" \\"Edit\\" [Ctrl]+[R]", line, sizeof line),
                "F1's shortcut list names Edit > Start again's key");

    uitest_app_close();
    return uitest_end();
}
"""


def fill(text, name, title, where, menu):
    text = re.sub(r"@MENU\{(.*?)\}MENU@", lambda m: m.group(1) if menu else "", text, flags=re.S)
    text = re.sub(r"@PLAIN\{(.*?)\}PLAIN@", lambda m: "" if menu else m.group(1), text, flags=re.S)
    return (text.replace("@NAME@", name).replace("@TITLE@", title).replace("@IN@", where)
            .replace("@CATEGORY@", "utility" if where == "apps" else "demos")
            .replace("@LETTER@", title[:1].upper()))


def files(name, title, where, menu):
    """{repo-relative path: content} for one app."""
    d = f"userland/apps/{where}/{name}"
    out = {
        f"{d}/component.mk": COMPONENT_MK,
        f"{d}/{name}.ui": UI,
        f"{d}/{name}.c": C,
        f"data/wm/applications/{name}.desktop": DESKTOP,
        f"tools/tests/gui/{name}_test.py": GUI_TEST,
    }
    if menu:
        out[f"tools/hostchecks/uitest/{name}_uitest.c"] = HOST_TEST
    return {p: fill(t, name, title, where, menu) for p, t in out.items()}


def write(base, name, title, where, menu, overwrite=False):
    made = files(name, title, where, menu)
    clash = [p for p in made if os.path.exists(os.path.join(base, p))]
    if clash and not overwrite:
        sys.exit("newapp: refusing to overwrite " + ", ".join(clash))
    for p, text in made.items():
        path = os.path.join(base, p)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as fh:
            fh.write(text)
        if p.endswith(".py"):
            os.chmod(path, 0o755)
    return sorted(made)


TOOLS_DOC_ENTRY = """\
- **`@NAME@_test.py`** -- @TITLE@ (`userland/apps/@IN@/@NAME@/`, made by
  `tools/dev/newapp.py`): it opens and reports its widgets by name, its
  status line is DRAWN (dark pixels in its rect, from a settled frame),
  and a click on Say hello reaches `on_command` -- the app logs `count 1`
  and the status line's pixels change. In `gui_regress.py`.

"""


def add_tools_doc(name, title, where):
    """The GUI tool's entry in docs/tools/tests-gui.md, newest first, and
    the file's generated list of entries brought up to date."""
    path = os.path.join(ROOT, "docs", "tools", "tests-gui.md")
    with open(path) as fh:
        text = fh.read()
    at = text.index("\n- **`", text.index("<!-- END SECTIONS -->")) + 1
    text = text[:at] + fill(TOOLS_DOC_ENTRY, name, title, where, False) + text[at:]
    with open(path, "w") as fh:
        fh.write(text)
    subprocess.run([sys.executable, os.path.join(ROOT, "tools", "gen", "gen_section_tocs.py"), "--write"],
                   capture_output=True)
    subprocess.run([sys.executable, os.path.join(ROOT, "tools", "gen", "gen_tools_index.py"), "--write"],
                   capture_output=True)


def static_problems(base, name, where):
    """What the build's static checks would say about the generated app."""
    import check_control_states
    problems = []
    d = os.path.join(base, "userland", "apps", where, name)
    with open(os.path.join(d, f"{name}.ui")) as fh:
        ui = fh.read()
    with open(os.path.join(d, f"{name}.c")) as fh:
        c = fh.read()
    check_control_states.check_text(f"{name}.c", c, problems)
    check_control_states.check_ui(name, ui, c, problems)
    test = os.path.join(base, "tools", "tests", "gui", f"{name}_test.py")
    try:
        with open(test) as fh:
            source = fh.read()
        compile(source, test, "exec")   # a syntax error, without writing a .pyc
        tree = ast.parse(source)
        runner = [n for n in tree.body if isinstance(n, ast.Assign) and any(
            isinstance(t, ast.Name) and t.id == "RUNNER" for t in n.targets)]
        if not runner or "covers" not in ast.literal_eval(runner[0].value):
            problems.append(f"{name}_test.py: no RUNNER = {{\"covers\": ...}} header")
    except (SyntaxError, ValueError) as e:
        problems.append(f"{name}_test.py does not compile: {e}")
    return problems


def template_case(base):
    """For uitest_hostcheck: the --menu template generated under `base`.
    (its host case's path, [static problems])."""
    write(base, CHECK_NAME, "New App Check", "demos", True, overwrite=True)
    return (os.path.join(base, "tools", "hostchecks", "uitest", f"{CHECK_NAME}_uitest.c"),
            static_problems(base, CHECK_NAME, "demos"))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("name", nargs="?", help="the program's file name and app id: lower case, a letter first")
    ap.add_argument("title", nargs="?", help="what the window and the Start menu call it")
    ap.add_argument("--menu", action="store_true", help="a menu bar, a toolbar with ≡, File > Exit and Help")
    ap.add_argument("--in", dest="where", choices=("apps", "demos"), default="apps",
                    help="userland/apps/apps (a Start-menu app) or userland/apps/demos")
    ap.add_argument("--check", action="store_true",
                    help="generate the --menu template in a scratch directory and check it, host test included")
    args = ap.parse_args()

    if args.check:
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "hostchecks", "uitest_hostcheck.py"),
                            CHECK_NAME])
        return r.returncode
    if not args.name or not args.title:
        ap.error("NAME and \"Title\" are needed (or --check)")
    if not NAME_RE.match(args.name):
        sys.exit(f"newapp: {args.name!r} is not a program name: lower case letters, digits and _, a letter first")
    if os.path.exists(os.path.join(ROOT, "userland", "apps", "apps", args.name)) or \
            os.path.exists(os.path.join(ROOT, "userland", "apps", "demos", args.name)):
        sys.exit(f"newapp: there is already a program called {args.name}")
    made = write(ROOT, args.name, args.title, args.where, args.menu)
    add_tools_doc(args.name, args.title, args.where)
    for p in made + ["docs/tools/tests-gui.md (an entry)"]:
        print(f"  wrote {p}")
    problems = static_problems(ROOT, args.name, args.where)
    for p in problems:
        print(f"newapp: {p}")
    print(f"""
Next:
  make iso && make run       then Start -> {'Utilities' if args.where == 'apps' else 'Demos'} -> {args.title}
  python3 tools/runners/gui_regress.py --only {args.name} --logs /tmp/{args.name}""" +
          (f"\n  python3 tools/hostchecks/uitest_hostcheck.py {args.name}" if args.menu else "") +
          "\n  git add the files above; docs/guides/gui-app-tutorial.md walks through them")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())

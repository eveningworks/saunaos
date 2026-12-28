# Writing a GUI app in C

A walk through a small but complete SaunaOS desktop app: a window with a
label, a bar drawn by hand, and two buttons in a row. By the end it
builds, appears in the Start menu, answers the mouse and the keyboard,
and tells a test what it did.

**To start an app of your own, let the generator write it**:
`tools/dev/newapp.py NAME "Title" [--menu]` writes the program's folder,
its `.ui` window, its C, its Start-menu entry and its tests, all passing
as generated (section 10). This page explains what those files are.

**The example is real code: `userland/apps/demos/counter/counter.c`.** It is in the
tree so it has to build, and it is what the snippets below are cut from.
Read it beside this page; if the two ever disagree, the file is right and
this page is the one to fix.

What it looks like after three clicks:

    ┌ Counter ──────────── – □ × ┐
    │ Clicked 3 times            │
    │ [██████░░░░░░░░░░░░░░░░░]  │
    │ [ +1 ] [ Reset ]           │
    └────────────────────────────┘

## The smallest app

`userland/apps/demos/hello/hello.c`, the whole of it:

```c
#include "ui/uapp.h"

static void draw(struct uapp *a, struct uapp_draw *d) {
    (void)a;
    uapp_text(d, 20, 20, "Hello, SaunaOS!");
}

int main(void) {
    return uapp_run(&(struct uapp_desc){ .title = "Hello", .on_draw = draw });
}
```

What it does not say, the library answers: a window with no size opens at
`UAPP_DEFAULT_COLS` by `UAPP_DEFAULT_ROWS` characters, `on_draw` finds the
theme's background already painted, and `uapp_text()` draws in the theme's
colours (`uapp_text_centred()` and `uapp_text_right()` place it in a
width). A window that cannot open says why in the log
(`uapp: no window for "Hello": ...`), which a program started from Terminal
prints there too. Fixed positions like `20, 20` are for a demo: a real
window lays its widgets out, as Counter below does.

## What an app is here

A GUI app is an ordinary **ring-3 process**, dynamically linked against
the toolkit libraries it calls (`libui.so` and those under it) and
`libc.so`. It asks the compositor, `toywm`,
for a window, and draws into a buffer the compositor shows. You never
talk to the window server directly: **`uapp_run()`** owns the event loop,
and your code is a set of callbacks in a `struct uapp_desc`
(`userland/libs/ui/uapp.h`, whose comments are the API reference).

The pieces:

| Piece | Header | What it is |
|---|---|---|
| the app | `ui/uapp.h` | the window, the loop, the callbacks |
| widgets | `ui/uui.h` (+ `ui/uui_label.h`) | buttons, text boxes, lists, dropdowns... each with an **ops table** |
| layout | `ui/uui_layout.h` | rows, columns and grids that size and place widgets |
| drawing | `ui/ugfx.h` | rectangles, text, images, into the window's surface |
| theme | `ui/utheme.h` | the palette (`UTHEME_TEXT`, `UTHEME_ACCENT`, ...) and font-derived metrics |
| logging | `base/ulog.h` | lines into the kernel log, which is how a test reads your app |

## 1. Where the file goes -- no Makefile edit

A program is a DIRECTORY, `userland/apps/<class>/<name>/`, under one of
`apps/` (applications), `system/` (system tools), `demos/`, `savers/` or
`wallpapers/`. It holds `<name>.c` with `main()` and a `component.mk`,
and **the class directory is the install path**:
`userland/apps/demos/counter/` becomes `/bin/wm/demos/counter`. `make
all` finds it by its `component.mk`.

Counter's manifest is one comment, because a one-file program needs
nothing else:

```make
# apps/demos/counter/ -> /bin/wm/demos/counter. Every .c here is linked in;
# counter.c has main(). Fields: Makefile, "component manifests".
```

A second `.c` in the directory is linked in by itself. The manifest is
for what the directory cannot say -- objects from elsewhere (`EXTRA =
common/w16prefs`), a shared library (`ULIBS = $(BUILD)/lib/libhash.so`), a
different on-disk name (`INSTALL_AS = uterm`), a port it is useless
without (`NEEDS_PORT = netsurf`) -- and `tools/checks/check_components.py`
refuses anything else.

## 2. The widgets, as data

Widgets are plain structs you own. A **`struct uui_item`** pairs one with
its **ops table** -- the functions that measure, place, draw and hit-test
it -- plus an `id` for your callbacks and a `name` for tests:

```c
static char g_text[32] = "Clicked 0 times";
static struct uui_label g_label;
static struct uui_custom g_bar;          // a widget you draw yourself
static struct uui_button g_add, g_reset;

enum { ID_ADD = 1, ID_RESET };
```

**Layouts nest by being items themselves.** A row of the two buttons,
inside a column of label, bar and row:

```c
static struct uui_item g_row_items[] = {
    UUI_ITEM(button, g_add, "add", .id = ID_ADD),
    UUI_ITEM(button, g_reset, "reset", .id = ID_RESET),
};
static struct uui_layout g_row = {
    .dir = UUI_ROW, .items = g_row_items,
    .count = sizeof g_row_items / sizeof g_row_items[0],
};
static struct uui_item g_items[] = {
    UUI_ITEM(label, g_label, "label"),
    UUI_ITEM(custom, g_bar, "bar", .flags = UUI_FILL_W | UUI_FILL_H),
    UUI_ITEM(layout, g_row, "row"),
};
static struct uui_layout g_root = {
    .dir = UUI_COLUMN, .items = g_items,
    .count = sizeof g_items / sizeof g_items[0],
};
```

- **`UUI_ITEM(type, widget, name, ...)`** is `{ .ops = &uui_type_ops,
  .widget = &widget, .name = name, ... }`, any other field after the name.
  A widget type of your own writes the struct out.
- **Derive counts with `sizeof`**, never write `.count = 3`: a literal
  that drifts from the array sends the toolkit past its end.
- `UUI_FILL_W` / `UUI_FILL_H` let the bar take the room left over when
  the window grows. A layout never SHRINKS a child below its natural
  size -- it overflows instead -- so a page that can grow goes in a
  `uui_scrollview` (`userland/CLAUDE.md`).
- **`ui/uui.h` is the umbrella header but does not include
  `ui/uui_label.h`** -- include it yourself.

**The same tree can be a FILE instead** -- `counter.ui` beside the
source, read at start by `ui/uui_builder.h`, the C keeping only the
behaviour and looking widgets up by name; editing it on the disk and
reopening the program needs no rebuild. Crash Reports is the worked
example, and `docs/design/ui-files-design.md` is the language. Counter stays in
C so this page can show what the file stands for.

## 3. Drawing your own widget

A `uui_custom` is a rectangle the layout places and your function paints.
Draw **inside `c->x, c->y, c->w, c->h`** and nowhere else:

```c
static void draw_bar(struct ugfx_surface *s, const struct uui_custom *c) {
    ugfx_fill_rect(s, c->x, c->y, c->w, c->h, UTHEME_OUTLINE);
    ugfx_fill_rect(s, c->x + 1, c->y + 1, c->w - 2, c->h - 2, UTHEME_PANEL_BG);
    int n = g_count > GOAL ? GOAL : g_count;
    int fill = (c->w - 4) * n / GOAL;
    if (fill > 0) ugfx_fill_rect(s, c->x + 2, c->y + 2, fill, c->h - 4, UTHEME_ACCENT);
}
```

**Colours come from the theme**, not from `ugfx_rgb()` constants, so the
app follows the desktop's palette. For free-form drawing of a whole
window there is also `on_draw` (paints under the widgets) and
`on_draw_over` (on top), and `uui_canvas` for lines, circles and polygons
in local coordinates -- `userland/apps/demos/gfxdemo/gfxdemo.c` uses both.

## 4. Behaviour: commit on RELEASE

With `.widgets` set, the library hit-tests, routes and grabs the mouse
for you. **A button's click is a command**, and arrives as `on_action`
with the code you gave the button:

```c
static void on_action(struct uapp *a, int code) {
    if (code == ID_ADD) set_count(a, g_count + 1);
    else if (code == ID_RESET) set_count(a, 0);
}
```

**A button acts when it is released over itself**, never on the press --
a press can still be cancelled by dragging off, which is the rule in
`docs/gui-guidelines.md` and what every button here does. The library
enforces it: `on_action` fires only for a completed click (or Space/Enter
on a focused button), and a press or a hover never reaches the app.

**Every other widget reports through `on_widget(a, id, reason)`** -- a
checkbox toggled, a list's selection moved, a slider dragged. The value
is read from the widget struct itself inside that callback. The two are
kept apart on purpose: when commands and widget changes shared one
callback, a table whose id equalled a command's code ran that command on
every hover. Ids must also be unique -- an app declaring one twice is
refused at startup.

Changing state means changing the widget and asking for a repaint:

```c
static void set_count(struct uapp *a, int n) {
    g_count = n;
    snprintf(g_text, sizeof g_text, "Clicked %d time%s", n, n == 1 ? "" : "s");
    uui_label_set_text(&g_label, g_text);
    ulogf("counter: count %d\n", n);     // what a test reads
    uapp_redraw(a);
}
```

Keys the app owns go to `on_key`. **Esc closes nothing**: closing is the
title bar's × or Alt+F4, handled by the window manager (`on_close` can
refuse it, e.g. for unsaved work).

```c
static void on_key(struct uapp *a, int key, unsigned mods) {
    (void)mods;
    if (key == '+' || key == ' ') set_count(a, g_count + 1);
    else if (key == 'r' || key == 'R') set_count(a, 0);
}
```

(A widget that takes keys itself -- a text box -- needs a **focus ring**,
`.focus` in the descriptor; `userland/apps/system/about/about.c` shows one. The
build checks that such a widget is reachable: `check_key_routing.py`.)

## 5. `main()`: the font first, then describe the app

```c
int main(void) {
    if (!ugfx_font_init()) return 2;   // metrics come from the font

    uui_label_init(&g_label, g_text);
    uui_button_set(&g_add, "+1", ID_ADD);
    uui_button_set(&g_reset, "Reset", ID_RESET);
    g_add.outlined = g_reset.outlined = 1;

    g_bar.w = ugfx_text_width("Clicked 10 times") * 2;   // font-derived
    g_bar.h = ugfx_char_h() * 2;
    g_bar.draw = draw_bar;

    struct uapp_desc desc = {
        .title = "Counter",
        .app_id = "counter",
        .layout = &g_root,          // sizes and draws the window
        .widgets = g_items,         // routes the mouse, nested rows included
        .widget_count = sizeof g_items / sizeof g_items[0],
        .on_action = on_action,
        .on_key = on_key,
        .flags = UAPP_RESIZABLE,
    };
    return uapp_run(&desc);
}
```

- **`ugfx_font_init()` before any measurement.** Without it every
  text width and line height is 0 and the window collapses silently.
- **A button says its label and its code**; the layout gives it its place
  and the theme its colours (`uui_button_set_default(&b, 1)` for the one
  Enter means, `uui_button_init()` for colours of its own). The window's size is
  the layout's natural size -- nothing here is a pixel constant, so the
  app reflows with the session font. An app with no layout sizes itself
  with `on_size`, from `ugfx_char_h()` and `ugfx_text_width()` -- or
  with `cells_w`/`cells_h`, a size in character cells.
- `app_id` is the app's identity to the desktop (taskbar grouping, single
  instance with `UAPP_SINGLE_INSTANCE`).
- Everything else is optional: `on_open`, `on_tick` (a timer, every
  `tick_ms`, 33 ms if you name none), `on_resize`, `on_close`, raw `on_press`/`on_release`/`on_motion`
  for canvas-style apps. `uapp.h` documents each.

## 6. Into the Start menu

One file in `data/wm/applications/` (the format is that directory's
`README.md`):

```
# Counter -- the worked example of docs/guides/gui-app-tutorial.md.
Name=Counter
Exec=/bin/wm/demos/counter
Category=development
Comment=The GUI tutorial's example app
Icon=#
ShowIn=startmenu
```

- `Category` picks the Start menu folder: `utility`, `graphics`,
  `multimedia`, `games`, `system` or `development`.
- `Icon=` is a name from `data/icons/` (generated by `tools/gen/gen_icons.py`
  -- add a `def icon_<name>()` and an entry in its `ICONS` table), or a
  single character, which draws a letter tile.
- `ShowIn=startmenu` leaves it off the desktop; the default is both.
- **Never write into `seed/sync/`** -- it is build staging. The source is
  `data/`, and `git status` should show the new file.

## 7. Build it and run it

```
make iso          # builds everything and puts it on disk.img
make run          # boots it in a window
```

Then **Start → Development → Counter**, or type `/bin/wm/demos/counter`
in the Terminal. From a test or the serial debug console, `gui open
Counter` (the `Name=`, exactly). What `ulogf()` printed is in `dmesg`:

```
[4.85] counter: count 1
[5.21] counter: count 2
```

After the first boot, an edit does not need another one: with a guest
from `tools/t vm start` (or a real machine, `--host`), `tools/t app_push
counter` builds the program, sends what changed and starts it again
(`docs/tools/dev.md`).

## 8. Rules that bite

`docs/gui-guidelines.md` is binding for anything drawn; the ones that
catch a first app:

- **Text in a fixed box is drawn with `ugfx_draw_string_clipped()`** --
  plain `ugfx_draw_string()` does not clip, and a long label runs over
  whatever is next to it.
- **Sizes are font-derived** (`ugfx_char_h()`, `ugfx_text_width()`,
  `utheme_pad()`, `utheme_control_h()`), never pixel constants.
- **Act on release**, and never on a hover.
- **An app cannot draw outside its window**, and a clip rect with a zero
  or negative size draws NOTHING.
- **A widget you write yourself** fills its ops table against
  `ui/uui_widget.h`: `draw` needs `natural_size` and `set_geometry`,
  `press` needs `release`, `hit` returns a BOOLEAN. `make verify` runs
  `check_widget_ops.py` and `check_key_routing.py`, which fail on these.
- **Before inventing a widget, check `userland/libs/ui/`** -- and ask whether
  what you are building should be a reusable one.

## 9. Testing it

Log what a test needs to know -- the app's state, and where its widgets
are -- and have the test ask rather than guess:

```python
con = DebugConsole(sock_path=".vm.0.serial")    # tools/lib/gui_debug.py
con.open_app("Counter")
x, y = con.widget_center("add")                 # the item's .name
con.click(x, y)                                 # exact, from the WM's own geometry
```

Then assert on the `counter: count` line, and read PIXELS for anything
visual (`tools/lib/pixel_probe.py`) -- "it responded" is not "it is drawn".
A new test tool in `tools/tests/gui/` needs a `RUNNER = {"covers": ...}`
header and an entry in `docs/tools/tests-gui.md`; `tools/runners/gui_regress.py`
finds it by its folder. `docs/guides/testing.md` has the rest, including the ways a GUI test passes
without testing anything.

## 10. Menus, toolbars and keys: `on_command`

Counter's two buttons arrive through `on_action`. An app with MENUS
sets `uapp_desc.on_command` instead, and then every way a command can be
given -- a button, a menu row, a toolbar item, a key -- arrives there as
one int (`docs/conventions/gui-toolkit.md`, "AN APP WITH `on_command`
ROUTES NOTHING BY HAND"). The menus are a `.ui` file's, and a row's
`accel=` IS its key:

```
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
```

```c
enum { CMD_HELLO = 1, CMD_RESET };
static const struct uui_builder_name NAMES[] = { { "hello", CMD_HELLO }, { "reset", CMD_RESET } };

static void on_command(struct uapp *a, int code) {
    switch (code) {
    case CMD_HELLO: set_count(a, g_count + 1); break;
    case CMD_RESET: set_count(a, 0); break;
    }
}

// Greyed, not offered: Start again with nothing counted. A greyed
// command's row, toolbar item AND key do nothing.
static unsigned item_flags(int code) {
    return code == CMD_RESET && !g_count ? UUI_MI_DISABLED : 0;
}
```

- **There is no `case 0x12:` for Ctrl+R**: uapp read `accel="Ctrl+R"`
  and bound it. A focused text field still gets its own keys first.
- **`std=` rows are the desktop's standard commands** -- one label and
  key everywhere. Exit, Keyboard shortcuts and About never reach
  `on_command`: uapp closes the window as Alt+F4 does, lists every key
  the menus bind (F1), and opens an About window from the Start-menu
  entry. Copy, Open, Save as... and the others arrive as `UUI_CMD_COPY`
  and so on (`ui/uui_stdcmd.h`).
- **`command=menu` on a toolbar item is the ≡** the menu bar folds
  behind; F10 opens it, Ctrl+M shows the bar again.
- **A right-click menu is a `.ui` `menu #name` too**: read its rows with
  `uui_builder_menu()` and, on the secondary button's release, call
  `uapp_context_menu(a, rows, n, x, y)`; its pick arrives at
  `on_command` like any other.
- **Content the app draws itself that needs a key a row binds** (a
  document's Delete, letters typed into a box) says so in
  `uapp_desc.wants_key`, asked before the accelerators.

`tools/dev/newapp.py NAME "Title" --menu` writes exactly this app, with
a GUI test and a host test that drive each route.

## 11. The same app in C++

With the SDK's cross compiler (`make toolchain EXTRAS=1`), `uixx/app.hpp`
is a C++ layer over the same toolkit, in gtkmm's shape
(`docs/design/uixx-design.md`). The widgets become MEMBERS of a window class,
the layout is written as nested constructors, and a click is a lambda.
`userland/libs/uixx/examples/counter/counter.cpp` is this page's Counter,
whole:

```cpp
class Counter : public ui::Window {
public:
    Counter() : Window("Counter", "counterxx") {
        set_root(ui::Column{label_.name("label"), bar_.fill().name("bar"),
                            ui::Row{add_.name("add"), reset_.name("reset")}.name("row")});
        add_.on_click([this] { set_count(count_ + 1); });
        reset_.on_click([this] { set_count(0); });
    }
protected:
    void on_key(int key, unsigned) override { ... }   // as section 4's
private:
    ui::Label label_{"Clicked 0 times"};
    Bar bar_;                                         // a ui::Widget: overrides draw()
    ui::Button add_{"+1"}, reset_{"Reset"};
};
int main() { return ui::run<Counter>(); }            // the font first, then the window
```

What changes from the C version:

- **No ids and no `on_action` switch.** `set_root()` numbers the items
  and routes each commit back to its button's `on_click`.
- **No focus ring to declare.** Every widget that takes keys joins the
  Tab ring in tree order.
- **Section 3's custom item is a subclass**: override `natural_size()`
  and `draw()`, and `press()`/`key()` if it takes input; `rect()` is where
  the layout put it, and `redraw()` asks for a repaint.
- **Strings are owned.** `label_.set_text(std::string)` keeps the text,
  where the C label keeps a pointer to yours.
- **A value widget reports through `on_change`** -- `ui::Checkbox`,
  `ui::Switch`, `ui::Textbox`, `ui::Dropdown`, `ui::Slider`,
  `ui::Listbox` -- with the new value, on input only: a `set_*()` from
  your own code never calls it. `userland/libs/uixx/examples/widgets/`
  is a form of all of them.
- **Menus, pages, timers and questions are classes too.** A
  `ui::MenuBar` is a tree of `ui::Menu`/`ui::MenuItem`/`ui::MenuCheck`
  whose shortcut text ("Ctrl+L") is also its key binding; `ui::Tabs`
  holds pages added before `set_root()`; a `ui::Timer` member calls a
  lambda every so often; `ui::message_box` asks a question and hands the
  answer to a lambda. `userland/libs/uixx/examples/notes/` uses them all.
- **Size a window in character cells** -- `set_size_cells(40, 10)` --
  which follows the font, as section 5's sizes do.
- **Name a child, or write a Row in place -- never a temporary
  widget.** A named member is referenced; a nested `ui::Row{...}` is
  owned by its parent; `ui::Column{ui::Label{"x"}}` does not compile.

Build it on the host and copy it in:

    x86_64-saunaos-g++ -std=c++20 -O2 counter.cpp -o counter++ -lui -lmedia -lnet -lbase

## Where to read next

- `userland/apps/system/about/about.c` -- free drawing with `on_draw`, footer
  buttons placed by hand, a focus ring.
- `userland/apps/apps/calculator/calculator.c` -- a window file, a grid of
  buttons, a menu behind the toolbar and a side panel.
- `userland/apps/demos/uidemo/uidemo.c` -- every stock widget in one window.
- `userland/libs/ui/uapp.h` -- every callback and flag, with the reason for each.
- `docs/design/uixx-design.md` -- the C++ layer, and how it maps onto the C one.
- `docs/gui-guidelines.md` and `docs/conventions/INDEX.md` -- how things
  must look and behave, and why.

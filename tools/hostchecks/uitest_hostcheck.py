#!/usr/bin/env python3
"""The host widget harness: every tools/hostchecks/uitest/*_uitest.c, built
against the REAL toolkit with the host gcc and run in seconds, no QEMU
(docs/design/gui-unittest-design.md, stage 1).

WHAT IT BUILDS. Every .c in userland/libs/{base,net,media,ui}/ and the
kernel/lib sources ring 3 shares (read from the Makefile's
`$(BUILD)/userland/shared/NAME.o` list, so a new one is picked up with no
edit here), compiled against SaunaOS's own libc headers as the guest
compiles them, into one archive under build/hostui/. Objects are rebuilt
when their source or any header they included (gcc -MMD) is newer, so a
second run compiles nothing. Each case links the harness
(tools/lib/uitest/) and the archive with --gc-sections, which keeps only
what the case reaches.

WHAT IS STUBBED is the platform, not the toolkit: the sys_* calls, in
tools/lib/uitest/uitest_sys.c. A widget reaching a call nobody stubbed
fails to LINK, naming it. The C library underneath is the host's glibc,
and that is the trap this tool guards: the toolkit is compiled against
TOLIBC's headers, so any glibc call taking a struct both libcs define
differently (stat, readdir, struct tm) would be handed the wrong layout
and corrupt memory quietly. After each link the binary's glibc imports
are compared against ABI_UNSAFE; one of those is a refusal, and the fix
is a stub in uitest_sys.c in tolibc's own layout.

THE ROOT. A guest path resolves under build/hostui/root/ (UITEST_ROOT):
/usr/share/fonts is the tree's data/fonts, /usr/share/ui every program's
.ui file (as the Makefile stages them), the rest of /usr/share the
tree's data/usr/share bar its settings, /tmp is empty, and there is no
/etc -- so no setting exists unless a case declares it
(uitest_setting, or a declaration written with uitest_file()) and the
host's own files never answer. /etc and /home are EACH CASE'S OWN
(root/private.<pid>/), since cases run in parallel over one root.

`--positive-control` rebuilds the archive with each control's edit
applied to a COPY of its source, and requires every case the control
names to go red while the others stay green. `--keep DIR` writes each
case's uitest_keep() frames there as PPMs. `--list` names the cases;
positional names run a subset. Needs gcc.

THE `newapp` CASE is not a file here: tools/dev/newapp.py's --menu
template, generated each run into build/hostui/newapp/ (its app, its .ui
and its host test) and run like any case, after the static checks a new
app must pass -- so the generator's output cannot rot unseen. A
generated app's directory and .ui resolve there when the tree lacks them.

A C++ APP (`uitest-app:` naming a directory of .cpp sources, the uixx
layer's examples) is built with the host g++ against glibc and libstdc++,
not tolibc, and linked with g++; its `main()` takes no arguments. Without
g++ on PATH that case fails to compile, naming it.
"""

# The toolkit's widgets, driven by name through the real router on the
# host: every tools/hostchecks/uitest/*_uitest.c against a host build of
# userland/libs/*. gcc and glibc. Carries a --positive-control that must
# go red.
RUNNER = {"name": "uitest_host", "covers": "widgets by name through the real router, on the host (tools/hostchecks/uitest/)",
          "parallel": True, "gate": True}

import argparse
import concurrent.futures
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
ROOT = toolpath.REPO

BUILD = os.path.join(ROOT, "build", "hostui")
NEWAPP = os.path.join(BUILD, "newapp")   # newapp.py's template, generated per run
HARNESS = os.path.join(ROOT, "tools", "lib", "uitest")
CASES = os.path.join(ROOT, "tools", "hostchecks", "uitest")
LIBS = ("base", "net", "media", "ui")
# Shared kernel/lib sources that are NOT the toolkit's on the host: the
# allocator (glibc's malloc is the one in use) and UBSan's runtime.
SHARED_SKIP = {"heap_core", "ubsan", "ubsan_cases"}

# ccache in front of gcc when it is installed, as the Makefile does: a
# preflight starts from `make clean`, which takes build/hostui/ with it,
# and ccache turns that cold rebuild of every toolkit source into lookups.
GCC = (["ccache"] if shutil.which("ccache") else []) + ["gcc"]
GXX = (["ccache"] if shutil.which("ccache") else []) + ["g++"]

INC_LIBC = ["-Iuserland/libs/libc/include"]
INC_API = ["-Ikernel/include/api", "-Ikernel/include/abi", "-Ibuild/gen", "-Iuserland", "-Iuserland/libs"]
# -fno-asynchronous-unwind-tables as on the guest: a C++ exception that
# unwinds into the toolkit must terminate here as it does there, or a case
# could not see the C++ layer's guard missing (throwxx_app).
TOOLKIT_FLAGS = ["-std=gnu11", "-ffreestanding", "-O2", "-g", "-w", "-fno-strict-aliasing",
                 "-ffunction-sections", "-fdata-sections", "-fno-tree-loop-distribute-patterns",
                 "-fno-asynchronous-unwind-tables"]
EXTRA = {   # per-source flags the Makefile adds
    "userland/libs/media/uvid_indeo3.c": ["-Iuserland/third_party/indeo3/upstream",
                                          "-Iuserland/third_party/indeo3/glue"],
}
# The guest's warnings (USERLAND_CFLAGS), made errors -- less the two the
# guest's positional initialisers and utest.h's bounded lines trip.
CASE_FLAGS = ["-std=gnu11", "-ffreestanding", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
              "-Wno-missing-field-initializers", "-Wno-format-truncation"]
# A C++ app (the uixx layer's, docs/design/uixx-design.md) is compiled HOSTED,
# against glibc and the host's libstdc++: tolibc's headers cannot sit under
# libstdc++'s, and the kernel's come AFTER the system's, since abi/ has an
# errno.h of its own. Only the toolkit's headers are shared, and they lay
# out nothing a libc defines.
CXX_FLAGS = ["-std=c++20", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Iuserland", "-Iuserland/libs",
             "-idirafter", "kernel/include/api", "-idirafter", "kernel/include/abi", "-idirafter", "build/gen"]

# glibc calls whose argument or result is a struct tolibc lays out
# differently (or whose state the toolkit reads through tolibc's macros).
# A binary importing one of these from glibc is REFUSED: give the call a
# stub in uitest_sys.c in tolibc's layout instead.
ABI_UNSAFE = {
    "stat", "fstat", "lstat", "fstatat", "stat64", "fstat64", "lstat64", "statx",
    "opendir", "readdir", "readdir64", "closedir", "scandir", "fdopendir",
    "localtime", "localtime_r", "gmtime", "gmtime_r", "mktime", "timegm", "strftime",
    "localeconv", "nl_langinfo", "setlocale", "newlocale", "uselocale",
    "sigaction", "signal", "getdents64",
    "pthread_mutex_init", "pthread_mutex_lock", "pthread_mutex_unlock", "pthread_mutex_destroy",
    "pthread_cond_wait", "pthread_cond_signal", "pthread_once", "pthread_attr_init",
    "pthread_create", "pthread_join",
    # Not a struct but the same trap: tolibc's O_* values are SYS_O_*'s,
    # not Linux's, and a path glibc is handed is never put under the root,
    # so the HOST's own files would answer (or be unlinked).
    "open", "open64", "openat", "creat", "access", "unlink", "unlinkat", "rename", "renameat",
    "remove", "rmdir", "mkdir", "truncate",
    # The account databases: glibc's read the HOST's /etc/passwd through
    # NSS, never the case's own (uitest_file()) -- tolibc's pwd.c and grp.c
    # read it with the wrapped fopen.
    "getpwnam", "getpwuid", "getpwent", "setpwent", "endpwent", "getpwnam_r", "getpwuid_r",
    "getgrnam", "getgrgid", "getgrent", "setgrent", "endgrent", "getgrnam_r", "getgrgid_r",
    "getgrouplist",
}

# tolibc's OWN implementation of a call in ABI_UNSAFE, compiled into the
# harness so it sits on uitest_sys.c's stubs in tolibc's own layout.
# printf_float.c is not an ABI matter: it is kfmt's %f, which only ring 3's
# libc carries (the kernel has no FPU state to spare).
# AN ARCHIVE, ahead of glibc on the link line: a member comes in only when
# something reaches it, and then wins over glibc's symbol of that name.
LIBC_OWN = ["userland/libs/libc/stat.c", "userland/libs/libc/time.c", "userland/libs/libc/tz.c", "userland/libs/libc/tz_rules.c",
            "userland/libs/libc/locale.c", "userland/libs/libc/printf_float.c",
            "userland/libs/libc/access.c", "userland/libs/libc/pthread.c",
            "userland/libs/libc/pwd.c", "userland/libs/libc/grp.c", "userland/libs/libc/etcdb.c"]

# Each control: (source, before, after, cases that must go red). The edit
# is applied to a COPY; the checked-in file is never touched.
CONTROLS = [
    # Caps Lock's mark over the end of a long password, and on every field.
    ("userland/libs/ui/uui_textbox.c",
     "    if (uui_textbox_caps_lock(f)) avail -= f->h - 2 * ugfx_px(3);",
     "",
     ["textbox_reveal"]),
    ("userland/libs/ui/uui_textbox.c",
     "    if (!f->masked || !f->active || f->disabled) return 0;",
     "",
     ["textbox_reveal"]),
    # A dialog's Esc that a control had already used: the list closed and the dialog with it.
    ("userland/libs/ui/uapp_window.c",
     "    if (!t->key_taken && key == 0x1B && w->desc.cancel_button) {",
     "    if (key == 0x1B && w->desc.cancel_button) {",
     ["default_button"]),
    # The Options window sized by the page and the sidebar alone, the scroll
    # bar's strip forgotten: a stacked segmented row past its card's padding.
    ("userland/libs/ui/uui_prefs.c",
     "        uui_layout_natural_size(&g_root_l, &nw, 0);",
     "        uui_layout_natural_size(&g_page_l, &nw, 0);\n        nw += ugfx_char_advance('n') * 22 + 2;",
     ["prefswidth"]),
    # -- a grid one click opens, a field with an icon, a tree with picture tiles --
    ("userland/libs/ui/uui_grid.c",
     "if (g->click_opens || (i == g->last_click",
     "if ((i == g->last_click",
     ["pictures"]),
    ("userland/libs/ui/uui_grid.c",
     "notches * (g->cell_h * 4 > g->h ? g->cell_h : g->cell_h * 2)",
     "notches * (g->cell_h * 2)",
     ["pictures"]),
    # A grid's sections: Down stopped by a heading; a heading's room left out of where a click lands.
    ("userland/libs/ui/uui_grid.c",
     "        if (r.n) return r.first + (col < r.n ? col : r.n - 1);",
     "        if (0) return r.first + (col < r.n ? col : r.n - 1);",
     ["pictures"]),
    ("userland/libs/ui/uui_grid.c",
     "int i = (at - r.body) / g->cell_h * c + col;",
     "int i = (at - r.top) / g->cell_h * c + col;",
     ["pictures"]),
    # A click in the field measured from where the text was without the icon.
    ("userland/libs/ui/uui_textbox.c",
     "int rel = cx - (f->x + text_left(f));\n    if (rel < 0) rel = 0;",
     "int rel = cx - (f->x + UUI_TEXTBOX_PAD);\n    if (rel < 0) rel = 0;",
     ["pictures"]),
    # The label drawn from the tile's own edge.
    ("userland/libs/ui/uui_tree.c",
     "return tile_lead(t, node) + t->tile_w + ugfx_px(8);",
     "return tile_lead(t, node);",
     ["pictures"]),
    # -- a theme taken apart and written again, and the Theme Editor on it --
    # A working copy that keeps what it drew before; a line found by the start of its name.
    ("userland/libs/ui/ustyle.c",
     "        empty(w);\n        if (strcmp(w->dir, dir)) {",
     "        if (strcmp(w->dir, dir)) {",
     ["ustyle_edit"]),
    ("userland/libs/ui/ustyle.c",
     "        if (q->e[i].key_len == n && !memcmp(q->e[i].key, key, n)) {",
     "        if (!memcmp(q->e[i].key, key, n)) {",
     ["ustyle", "ustyle_edit"]),
    # The app: the keys a control used are the list's too; a number still typed is not saved.
    ("userland/apps/apps/themeedit/themeedit.c",
     "    if (!g_list_key) return;\n    g_list_key = 0;",
     "    if (key != KEY_ARROW_DOWN && key != KEY_ARROW_UP) return;",
     ["themeedit_app"]),
    ("userland/apps/apps/themeedit/themeedit_parts.c",
     "int  parts_dirty(void) { return typing() || ",
     "int  parts_dirty(void) { return ",
     ["themeedit_app"]),
    # The last theme's size written into the one loaded.
    ("userland/apps/apps/themeedit/themeedit_parts.c",
     "    g_metric = -1;\n"
     "    g_n = 0;\n"
     "    commit_spins();",
     "    commit_spins();",
     ["themeedit_app"]),
    # A number typed, lost to the click on another control.
    ("userland/apps/apps/themeedit/themeedit_parts.c",
     "(id >= ID_COLOUR && id < ID_PX)) commit_spins();",
     "(id >= ID_COLOUR && id < ID_PX)) { }",
     ["themeedit_app"]),
    # ...or that click lost to the number.
    ("userland/apps/apps/themeedit/themeedit_parts.c",
     "unsigned st = g_card_state[card];\n        g_states.selected = card;",
     "unsigned st = g_card_state[g_states.selected];",
     ["themeedit_app"]),
    # A list open taken for a choice; a colour cancelled into being; a state gone and its line still shown.
    ("userland/apps/apps/themeedit/themeedit_parts.c",
     "int kind = g_kind->open ? l->kind : uui_dropdown_selected(g_kind);",
     "int kind = uui_dropdown_selected(g_kind);",
     ["themeedit_app"]),
    ("userland/apps/apps/themeedit/themeedit_parts.c",
     "    if (name == g_ask_was.name && rgb == g_ask_was.rgb) strlcpy(w, g_ask_was.word, sizeof g_layer[0].colour[0]);\n"
     "    else if (name == 0) strlcpy(w, \"face\", sizeof g_layer[0].colour[0]);\n"
     "    else if (name > 0 && name < g_ask_roles) w[0] = '\\0';\n",
     "    if (name == 0) strlcpy(w, \"face\", sizeof g_layer[0].colour[0]);\n",
     ["themeedit_app"]),
    ("userland/apps/apps/themeedit/themeedit_parts.c",
     "    fill_cards();       // first: a state whose card went with its line is not shown\n"
     "    ustyle_line_key(shown()->part, g_state, key, sizeof key);",
     "    ustyle_line_key(shown()->part, g_state, key, sizeof key);\n"
     "    fill_cards();",
     ["themeedit_app"]),
    # Save at the close, without the number being typed.
    ("userland/apps/apps/themeedit/themeedit.c",
     "    parts_commit(g_app);      // Save in",
     "    // Save in",
     ["themeedit_app"]),
    # "Same as" offered a line that comes back to this one.
    ("userland/libs/ui/ustyle_edit.c",
     "found = leads(d, l.name, key, left);",
     "found = !strcmp(l.name, key);",
     ["ustyle_edit"]),
    ("userland/libs/ui/uui_colourbutton.c",
     "    if (q) q->change(q->ctx, q->first, q->first_rgb);\n",
     "",
     ["themeedit_app"]),
    # A row moved by the keys, only picked.
    ("userland/libs/ui/uui_orderlist.c",
     "(mods & KEY_MOD_ALT) && cur >= 0 ? UUI_ORDER_MOVE : UUI_ORDER_PICK",
     "UUI_ORDER_PICK",
     ["orderlist", "themeedit_app"]),
    # -- a theme's own parts (ustyle): the corner, the ground, a name, the way back --
    ("userland/libs/ui/ustyle.c",
     "            ugfx_fill_rect(s, X + W - 1, Y, 1, H - 1, b);",
     "            ugfx_fill_rect(s, X + W - 1, Y + 1, 1, H - 2, b);",
     ["ustyle"]),
    ("userland/libs/ui/ustyle.c",
     "    if (n == 0 || n >= sizeof ((struct picture *)0)->name || name[0] == '.') return 0;\n    for (size_t i = 0; i < n; i++) {",
     "    if (n == 0 || n >= sizeof ((struct picture *)0)->name) return 0;\n    for (size_t i = n; i < n; i++) {",
     ["ustyle", "ustyle_edit"]),
    ("userland/libs/ui/ustyle.c",
     "    if (++b->read > LAYERS_MAX || ",
     "    if (",
     ["ustyle"]),
    # A mark that stays its 100 % size, as before 2026-12-25; a scale's own size ignored.
    ("userland/libs/ui/ustyle.c",
     "    const struct glyph *g = glyph_for(st, ref, pct);\n    int of = g->pct;",
     "    const struct glyph *g = glyph_for(st, ref, pct);\n    pct = 100;\n    int of = 100;",
     ["ustyle"]),
    ("userland/libs/ui/ustyle.c",
     "        if (SCALE_STEP[i] <= pct) lo = i;\n",
     "        if (SCALE_STEP[i] <= pct) continue;\n",
     ["ustyle"]),
    # A chosen row's own ink, and a tab's second light line.
    ("userland/libs/ui/utheme.c",
     "    return t->selection_text == t->text ? ink : t->selection_text;",
     "    return ink;",
     ["ustyle", "themelook"]),
    ("userland/libs/ui/ustyle.c",
     "    ugfx_fill_rect(s, x + 1, y + 2, 1, h - 2, light);\n",
     "",
     ["ustyle"]),
    # A list's frame given back, a slider's second light line, an ON drawn as OFF.
    ("userland/libs/ui/uui_listbox.c",
     "    *x = s->x - s->well; *y = s->y - s->well; *ow = s->w + 2 * s->well; *oh = s->h + 2 * s->well;",
     "    *x = s->x; *y = s->y; *ow = s->w; *oh = s->h;",
     ["ustyle"]),
    ("userland/libs/ui/ustyle.c",
     "        if (j && r - 2 > l) ugfx_put_pixel(s, l + 1, y + j, light);\n",
     "",
     ["ustyle"]),
    ("userland/libs/ui/ustyle.c",
     "if (s == USTYLE_CHECKED && says_on(part)) continue;",
     "",
     ["ustyle"]),
    # A size past 255 wrapped, a bold name left plain, a front window's button like the others.
    ("userland/libs/ui/ustyle.c",
     "static const struct { const char *name; uint16_t min, max; } METRIC",
     "static const struct { const char *name; uint8_t min, max; } METRIC",
     ["ustyle"]),
    ("userland/libs/ui/ustyle.c",
     "{ b->f.bold = 1; return 1; }",
     "return 1;",
     ["ustyle"]),
    ("userland/libs/ui/ustyle.c",
     "|| part == USTYLE_TASK_BUTTON || part == USTYLE_START_BUTTON;",
     ";",
     ["ustyle"]),
    # The keyboard's ring on a themed row, a drop-down's lit row, a mark under the pointer,
    # half a segmented control, and a role taken along by a colour that passed it.
    ("userland/libs/ui/uui_primitives.c",
     "    if (f && selected == UUI_CHOSEN_FOCUSED) uui_row_ring(s, x, y, w, h);\n",
     "",
     ["ustyle"]),
    ("userland/libs/ui/uui_dropdown.c",
     "    if (lit_row(d) >= 0) shown.selected = lit_row(d);\n",
     "",
     ["ustyle"]),
    ("userland/libs/ui/uui_table.c",
     "int hot = idx == t->hovered && !(tint &&",
     "int hot = idx == t->hovered && !(0 &&",
     ["ustyle"]),
    ("userland/libs/ui/uui_segmented.c",
     "return ustyle_face(USTYLE_SEGMENT, UUI_STATE_REST) && ustyle_face(",
     "return 0 != ustyle_face(",
     ["ustyle"]),
    ("userland/libs/ui/utheme_file.c",
     "if (of == mine && following(t, p)) *p = rgb;",
     "if (of == mine && *p == *mine) *p = rgb;",
     ["ustyle"]),
    # The names under a slider's stops, spread over the widget rather than the track.
    ("userland/libs/ui/uui_slider.c",
     "    int half = s->name_all ? (name_w(s) + 1) / 2 + 1 : 0;",
     "    int half = 0;",
     ["slider"]),
    ("userland/libs/base/udisplaysize.c",
     "    if (width_px <= 0 || w_mm <= 0) return 0;",
     "    if (width_px <= 0 || w_mm <= 0) return 125;",
     ["scalerec"]),
    ("userland/libs/ui/utheme_file.c",
     "    for (int i = UTHEME_BUNDLE_COUNT - 1; i >= 0; i--) if (!b.value[i][0]) give_back(i);",
     "    for (int i = 0; i < UTHEME_BUNDLE_COUNT; i++) if (!b.value[i][0]) give_back(i);",
     ["ustyle"]),
    ("userland/libs/media/ttf.c",
     "            f->strike = (uint16_t)ppem;",
     "            f->strike = 0;",
     ["ustyle"]),
    # -- a taller bar keeps the small buttons, floating in it --
    ("userland/libs/ui/ustyle.c",
     "        if (ustyle_metric(m, px + 1) <= px) best = SCALE_STEP[i];",
     "        if (ustyle_metric(m, px + 1) <= -px) best = SCALE_STEP[i];",
     ["ustyle"]),
    # -- a size only doubled dots come near is drawn blocky --
    ("userland/libs/base/ufontface.c",
     "    if (ttf_strike_px(best, px) > best && access(",
     "    if (ttf_strike_px(best, px) > 9999 && access(",
     ["ustyle"]),
    # -- the title bar's buttons (caption) --
    ("userland/libs/ui/uui_caption.c",
     "    if (kind == UUI_CAPTION_CLOSE && hot) {",
     "    if (kind == UUI_CAPTION_CLOSE) {",
     ["caption"]),
    ("userland/libs/ui/uui_caption.c",
     "    int gx = x + (c->w - c->size) / 2, gy",
     "    int gx = x, gy",
     ["caption"]),
    # -- the shared look (roundlook): square again, solid again, scrolled past --
    ("userland/libs/ui/uui_primitives.c",
     "    uui_fill_round_rect(s, x, y, sz, sz, r, ",
     "    uui_fill_round_rect(s, x, y, sz, sz, 0, ",
     ["roundlook"]),
    ("userland/libs/ui/uui_toolbar.c",
     "            uui_fill_round_rect(s, x + 1, y, w - 2, h, t->round ? UUI_CAPSULE : uui_control_radius(0), bg);",
     "            ugfx_fill_rect(s, x + 1, y, w - 2, h, bg);",
     ["roundlook"]),
    ("userland/libs/ui/uui_medialist.c",
     "    if (first) uui_medialist_select(m, m->selected);",
     "    (void)first;",
     ["roundlook"]),
    # The page's shown text counted without its line breaks: a copy runs its lines together.
    ("userland/libs/ui/uui_markdown.c",
     "    if (c->live && !c->nl) c->nl = 1;\n",
     "",
     ["mdselect"]),
    # A point asked of the page as if it stood at its top.
    ("userland/libs/ui/uui_markdown.c",
     ".hy = cy - m->y + m->scroll,",
     ".hy = cy - m->y,",
     ["mdselect"]),
    # A link followed by the drag that selected its word.
    ("userland/libs/ui/uui_markdown.c",
     " && !uui_markdown_has_selection(m))\n",
     ")\n",
     ["mdselect"]),
    # Ctrl+Backspace that takes the line break with the word above it.
    ("userland/libs/ui/uui_edit.c",
     "        if (kind == 0) return n ? at : to;\n",
     "",
     ["wordkeys"]),
    # A password field that deletes by word, and so shows where its words are.
    ("userland/libs/ui/uui_edit.c",
     "    if (e->flags & UUI_EDIT_MASKED) return dir < 0 ? 0 : len;\n",
     "",
     ["wordkeys"]),
    # An edit that leaves the later lines' syntax states standing: a comment opened above does not reach them.
    ("userland/libs/ui/utext.c",
     "        while (t->syn.n > 0 && t->syn.idx[t->syn.n - 1] > at) t->syn.n--;\n",
     "",
     ["syntax"]),
    # JSON's names looked for past the string they follow: `"x", "b":` read as one name.
    ("userland/libs/base/usyntax.c",
     "            if (r->flags & F_ONCE && here(buf, i, end, r->open, r->nopen)) return -1;\n",
     "",
     ["syntax"]),
    # A comment that ends with its line.
    ("userland/libs/base/usyntax.c",
     "        if (r->flags & F_MULTI) sc->state = ri + 1;\n",
     "",
     ["syntax"]),
    # Bold's marks taken for italic's: Italic on bold text strips a star of each.
    ("userland/apps/apps/notepad/np_format.c",
     "    return run % 2 == 1;\n",
     "    return 1;\n",
     ["npformat"]),
    # The row a tree's menu is about, lit only while the pointer is on it.
    ("userland/libs/ui/uui_tree.c",
     "node == t->hovered || (menu_id >= 0 && nd->id == menu_id);",
     "node == t->hovered;",
     ["tree_menu"]),
    # A menu's owner outliving it: the next menu, about no row, lights the last one's.
    ("userland/libs/ui/uui_ctxmenu.c",
     "    g_owner = 0;\n",
     "",
     ["tree_menu"]),
    # A details row a handle to its file along its whole width: no rectangle from it.
    ("userland/libs/ui/uui_fileview.c",
     "    fv->press_bare = !tb_on_name(fv, row, cx);\n",
     "    fv->press_bare = 0;\n",
     ["fileview_band"]),
    # A band that adds, begun from nothing rather than from what is chosen.
    ("userland/libs/ui/uui_fileview.c",
     "    int rows = add && fv->mark_count ? uui_fileview_row_count(fv) : 0;\n",
     "    int rows = 0;\n",
     ["fileview_band"]),
    # A view switch turned round half way, starting again from the far end.
    ("userland/libs/ui/uui_toolbar.c",
     "sl->from = sl->off = x0 + stood - x1;",
     "sl->from = sl->off = x0 - x1; (void)stood;",
     ["toolbar_slide"]),
    # Every face of a Markdown line drawn from the line's own top.
    ("userland/libs/ui/uui_markdown.c",
     "fy = y + lead + ugfx_baseline_shift(f, text);",
     "fy = y + lead;",
     ["mdline"]),
    # A Markdown page given the terminal's letters: every accented one a "?".
    ("userland/libs/ui/uui_markdown.c",
     "#define PAGE_WALK (UMD_WALK_EMPHASIS | UMD_WALK_UTF8)\n",
     "#define PAGE_WALK UMD_WALK_EMPHASIS\n",
     ["mdline"]),
    # A Markdown button as two steps of the history: one Ctrl+Z leaves half the marks.
    ("userland/libs/ui/uui_undo.c",
     "void uui_undo_begin(struct uui_undo *u) {\n",
     "void uui_undo_begin(struct uui_undo *u) {\n    if (u) return;\n",
     ["npformat"]),
    # Replace offered with nothing found.
    ("userland/libs/ui/uui_findbar.c",
     "    if (f->pressed >= 0 && greyed(f, f->pressed)) f->pressed = -1;\n    else if",
     "    if",
     ["findbar"]),
    # The alpha pass left to the first ground alone: what is half there comes out opaque.
    ("userland/libs/ui/uapp_window.c",
     "        top_paint(&w->top, &on, w->desc.layout, 0, w, k ? 0xFFFFFFu : 0);\n",
     "        top_paint(&w->top, &on, w->desc.layout, 0, w, 0);\n",
     ["alphawin"]),
    # Every press and held motion the whole window again.
    ("userland/libs/ui/uui_route.c",
     "ops->damage(w, &x, &y, &dw, &dh) != 2) { r->dmg_all = 1; return; }",
     "ops->damage(w, &x, &y, &dw, &dh) != 3) { r->dmg_all = 1; return; }",
     ["alphawin"]),
    # A drag from outside gone, and the folder it lit not repainted.
    ("userland/libs/ui/uui_route.c",
     "        r->target_ops->drag_over(r->target, UUI_NOWHERE, UUI_NOWHERE, &r->drag);\n    dmg_held(r, r->target_ops, r->target);\n",
     "        r->target_ops->drag_over(r->target, UUI_NOWHERE, UUI_NOWHERE, &r->drag);\n    r->dmg_none = 1;\n",
     ["alphawin"]),
    # A band let go that says nothing changed: it stays on the screen.
    ("userland/libs/ui/uui_fileview.c",
     "    fv->deferred_clear = 0;\n    return band;\n",
     "    fv->deferred_clear = 0;\n    return 0;\n",
     ["alphawin"]),
    # A second window's drag kept from the compositor.
    ("userland/libs/ui/uapp_window.c",
     "        if (drags) drag_moved(w->app, &w->top, was_dragging);\n",
     "",
     ["alphawin"]),
    # A carried icon's last place not reported: it is left drawn along the drag.
    ("userland/libs/ui/uui_fileview_desk.c",
     "    damage_lit(fv, d->over ? d->dx : 0, d->over ? d->dy : 0);\n",
     "",
     ["desk"]),
    # An icon dropped on the bare desktop told to the app as files dropped there.
    ("userland/libs/ui/uui_fileview_desk.c",
     "    if (on >= 0) return 1;\n",
     "    return 1;\n",
     ["desk"]),
    # A Ctrl band that forgets what was selected before it.
    ("userland/libs/ui/uui_fileview_desk.c",
     "                if (uui_fileview_is_marked(fv, i)) rb_select(&fv->band, i, 1);\n",
     "                continue;\n",
     ["desk"]),
    # uapp's defaults: no ground under an app without widgets; one under an app that paints it all;
    # a zeroed label's black on black; a window with no size refused, as it was.
    ("userland/libs/ui/uapp_window.c",
     "|| !whole) ugfx_fill(s, ground);",
     ") ugfx_fill(s, ground);",
     ["hello_app"]),
    ("userland/libs/ui/uapp_window.c",
     "|| !whole) ugfx_fill(s, ground);",
     "|| 1) ugfx_fill(s, ground);",
     ["hello_app"]),
    ("userland/libs/ui/uui_label.c",
     "int unset = !l->fg && !l->bg;",
     "int unset = 0;",
     ["hello_app"]),
    ("userland/libs/ui/uapp.c",
     "    if (a->w <= 0) a->w = UAPP_DEFAULT_COLS * ugfx_char_advance('n');\n",
     "    if (a->w <= 0) return 0;\n",
     ["hello_app"]),
    # The short forms: a font not put back; centred text measured from the wrong end of its box;
    # a question whose Cancel is a yes.
    ("userland/libs/ui/ugfx_text.c",
     "    int cut = ugfx_draw_string_elided(s, x, y, max_w, str, color, bg);\n    ugfx_set_font(was);\n",
     "    int cut = ugfx_draw_string_elided(s, x, y, max_w, str, color, bg);\n    (void)was;\n",
     ["shortforms", "sectionpage", "themelook", "volinfo"]),
    # A cut line's mark drawn past a box narrower than the mark.
    ("userland/libs/ui/ugfx_text.c",
     "    if (cut_w < 0) {\n",
     "    if (cut_w < 0) cut_w = 0;\n    if (0) {\n",
     ["shortforms"]),
    ("userland/libs/ui/ugfx_text.c",
     "in = room > 0 ? room * num / 2 : 0;",
     "in = room * num / 2;",
     ["shortforms"]),
    ("userland/libs/ui/uui_msgbox.c",
     '{ "Cancel", 0, UUI_MSGBOX_ESCAPE } };\n    const struct uui_msgbox m',
     '{ "Cancel", 1, UUI_MSGBOX_ESCAPE } };\n    const struct uui_msgbox m',
     ["shortforms"]),
    # A folder's count that goes into what is mounted below it, as du does.
    ("userland/libs/media/ufileinfo.c",
     "                if (is_mount(child)) continue;",
     "                if (0) continue;",
     ["volinfo"]),
    # A volume's rest that is the files beside the folders, not the filesystem's own figure.
    ("userland/libs/ui/uui_fileinfo.c",
     "            w->rest = vi->used > sum ? vi->used - sum : 0;\n",
     "            w->rest = walk->bytes - sum;\n",
     ["volinfo"]),
    # A volume's long value cut at its row's end.
    ("userland/libs/ui/uui_fileinfo.c",
     "    int n = w->vi ? utextflow_measure(",
     "    int n = 0 ? utextflow_measure(",
     ["volinfo"]),
    # A disk's bar full of what is used, the free part nowhere.
    ("userland/libs/ui/uui_fileinfo.c",
     "        b.total = v->total;\n",
     "",
     ["volinfo"]),
    # Tab into scrolled sums jumping back to the top.
    ("userland/libs/ui/uui_sumlist.c",
     "        l->grid.selected = top < l->count ? top : l->count - 1;\n",
     "        uui_grid_select(&l->grid, 0);\n",
     ["sumlist"]),
    # A run of clicks not ended by a press elsewhere: field, button, field is a double click.
    ("userland/libs/base/udclick.c",
     "    if (!unbroken(r)) r->n = 0;\n",
     "",
     ["newpassword"]),
    # The grid not moved down under a page over it: the first files drawn under the tiles.
    ("userland/libs/ui/uui_fileview.c",
     "    g.origin_y = fv->table.y + ic_pad() - ic_eff_scroll(fv) + ic_head_h(fv);",
     "    g.origin_y = fv->table.y + ic_pad() - ic_eff_scroll(fv);",
     ["sectionpage"]),
    # A tile not its folder's row: a click, a right-click and a drop on it find no row.
    ("userland/libs/ui/uui_fileview.c",
     "            return fv->head_t0 + item;",
     "            return -1;",
     ["sectionpage"]),
    # The tiles capped at a quarter over their least width: a strip left at the row's right.
    ("userland/libs/ui/uui_sectionpage.c",
     "    g.tile_w = (inner - (g.cols - 1) * g.gap) / g.cols;\n",
     "    g.tile_w = (inner - (g.cols - 1) * g.gap) / g.cols;\n    if (g.tile_w > min_w * 5 / 4) g.tile_w = min_w * 5 / 4;\n",
     ["sectionpage"]),
    # A picture of its tile's own size blitted over the pale tile, its corners square.
    ("userland/libs/ui/uui_tree.c",
     "            int whole = ic && !ic->has_alpha && ic->w == t->tile_w && ic->h == t->tile_h;",
     "            int whole = 0;",
     ["tree_picture"]),
    # A sidebar's overlay bar reserving a classic bar's width: a gap between the pill and the thumb.
    ("userland/libs/ui/uui_tree.c",
     "    return !floats(t) && uui_tree_scrollbar_visible(t) ? uui_sbar_width() : 0;",
     "    return uui_tree_scrollbar_visible(t) ? uui_sbar_width() : 0;",
     ["treebar"]),
    # The same bar floating under a theme that draws it: an opaque trough over a drive's free space.
    ("userland/libs/ui/uui_tree.c",
     "return t->bar_overlay && !uui_scrollbar_themed();",
     "return t->bar_overlay;",
     ["treebar"]),
    # A scroll bar's arrow that never looks pressed; one that stays down with the pointer off it.
    ("userland/libs/ui/uui_scrollbar.c",
     "            if (g_arrow.listening) {",
     "            if (0) {",
     ["treebar"]),
    ("userland/libs/ui/uui_scrollbar.c",
     "    if (off == g_arrow.off) return 0;",
     "    return 0;",
     ["treebar"]),
    # A tab's cross at half a line, the hairline diagonal it was: "way too small".
    ("userland/libs/ui/uui_tabs.c",
     "    int n = ugfx_char_h() * 3 / 4;",
     "    int n = ugfx_char_h() / 2;",
     ["tabs_close"]),
    # The "+" on the strip's centre line rather than the crosses' boxes'.
    ("userland/libs/ui/uui_tabs.c",
     "    uui_tab_new_draw(s, x + (w - b) / 2, t->y + (t->h - b) / 2, b, b, UTHEME_TEXT,",
     "    uui_tab_new_draw(s, x + (w - b) / 2, t->y + (t->h - b) / 2 - 2, b, b, UTHEME_TEXT,",
     ["tabs_close"]),
    # No middle-click op on the tab strip: a middle click closes nothing.
    ("userland/libs/ui/uui_tabs.c",
     "    .middle       = ops_middle,\n",
     "",
     ["tabs_close"]),
    # A dragged tab that passes a neighbour at its near edge, not its middle.
    ("userland/libs/ui/uui_tabdrag.c",
     "        if (x > at + w / 2) to = k + 1;\n",
     "        if (x > at) to = k + 1;\n",
     ["tabs_drag"]),
    # The neighbours laid out with the held tab still among them.
    ("userland/libs/ui/uui_tabdrag.c",
     "        int w = width(s, k < d->from ? k : k + 1);\n",
     "        int w = width(s, k);\n",
     ["tabs_drag"]),
    # The held tab drawn at its own place, not under the pointer.
    ("userland/libs/ui/uui_tabdrag.c",
     "    if (tab >= 0 && tab == uui_tabdrag_held(d, s->total)) return s->x0 + d->x;\n",
     "",
     ["tabs_drag"]),
    # A drop at the last motion's place, not the release's.
    ("userland/libs/ui/uui_tabs.c",
     "    drag_to(t, cx);   // a quick drag's last step comes as the release alone\n",
     "",
     ["tabs_drag"]),
    # A press that does not remember how many tabs there were.
    ("userland/libs/ui/uui_tabdrag.c",
     "    if (!d->live && s->total != d->press_n) { uui_tabdrag_reset(d); return 0; }\n",
     "",
     ["tabs_drag"]),
    # A drop that leaves the selection on the place, not the tab.
    ("userland/libs/ui/uui_tabs.c",
     "        t->selected = uui_tabdrag_moved_index(t->selected, from, to);\n",
     "",
     ["tabs_drag"]),
    # Ctrl+Right at the word's end, as Ctrl+Delete and tosh have it.
    ("userland/libs/ui/uui_edit.c",
     "    while (at < len && kind_at(ops, text, at, len) == 1) at = char_next(ops, text, at, len);\n",
     "",
     ["wordkeys"]),
    # Ctrl+arrow that forgets Shift.
    ("userland/libs/ui/uui_edit.c",
     "word_next(e, ops, text, len), (mods & KEY_MOD_SHIFT) != 0);",
     "word_next(e, ops, text, len), 0);",
     ["wordkeys"]),
    # A bell drawn without room of its own: the title starts under it.
    ("userland/libs/ui/uui_tabs.c",
     "        tx += BELL_W;\n",
     "",
     ["tabs_bell"]),
    # A recent row's hover damaging only its band: the hairline above it is left drawn.
    ("userland/libs/ui/uui_sectionpage.c",
     "        *y -= 1;\n        *ph = g->row_h + 1;",
     "",
     ["sectionpage"]),
    # Ctrl+Backspace taken by a listing as Backspace: the chooser leaves the folder.
    ("userland/libs/ui/uui_fileview.c",
     "    if (key == '\\b') return mods & KEY_MOD_CTRL ? 0 : uui_fileview_up(fv);",
     "    if (key == '\\b') return uui_fileview_up(fv);",
     ["placescol"]),
    # The path's readout squeezed into a third of the bar: "12 items" drawn as "12 it..".
    ("userland/libs/ui/uui_pathbar.c",
     "    return w > p->w / 3 ? 0 : w;",
     "    return w > p->w / 3 ? p->w / 3 : w;",
     ["pathnote"]),
    # A quick toggle's title given the chevron's room too: a long title runs over the split.
    ("userland/libs/ui/uui_capsule.c",
     "    int room = (cw ? cx : p->x + p->w - p->h / 3) - tx - 4;",
     "    int room = p->x + p->w - tx;",
     ["capsule"]),
    # A ?'s bubble letting presses through: the button under it hears a press on it, and a press elsewhere.
    ("userland/libs/ui/uui_helptip.c",
     "    return 1;                                         // on the bubble or not, nothing under it hears this press",
     "    return 0;",
     ["helptip"]),
    # A shortcut recorded without asking who owns it: another action's key is taken with no conflict line.
    ("userland/libs/ui/uui_keylist.c",
     "    const char *owner = mine < 0 && k->owner_of ? k->owner_of(k->ctx, text) : 0;",
     "    const char *owner = 0; (void)mine;",
     ["keylist"]),
    # A drag off the rows taken as past the sheet's end: a heading mid-sheet selects the last rows.
    ("userland/libs/ui/uui_shortcuts.c",
     "    for (int i = 0; r < 0 && i < n; i++)",
     "    for (int i = n; r < 0 && i < n; i++)",
     ["shortcuts"]),
    # The frame-rate readout counting only the newest half second: a reading half the rate.
    ("userland/libs/ui/uui_fpsmeter.c",
     "    uint32_t n = m->in_slot + m->prev_slot;",
     "    uint32_t n = m->in_slot;",
     ["fpsmeter"]),
    # The header stopping at the scrollbar's column: the bare corner the
    # File Manager and the file picker showed above their bar.
    ("userland/libs/ui/uui_table.c",
     "    if (hh > 0 && cw_all < t->w) {",
     "    if (0) {",
     ["table_tree"]),
    # uui_sbar hands the painter a TOP-based position, unconverted: the
    # mirrored thumb rule 10 (userland/CLAUDE.md) is about. The scroll
    # case's table and hex grid embed the bar, so they go red with it, and
    # so do tree_reorder, whose thumb drag starts where the thumb is drawn,
    # and treebar, which looks for the thumb at the top of a column at its top.
    ("userland/libs/ui/uui_sbar.c",
     "return b->horiz ? b->top : max_top(b) - b->top;",
     "return b->top;",
     ["sbar", "scroll", "tree_reorder", "treebar", "orderlist"]),
    # The bar flush with its strip again: handle and groove against the edge.
    ("userland/libs/ui/uui_scrollbar.c",
     "    int in = inset * geo / 255;",
     "    int in = 0;",
     ["sbar"]),
    # uui_grid's painter handed its from-the-top scroll raw, as three
    # widgets once did: the Retro Launcher's mirrored thumb.
    ("userland/libs/ui/uui_grid.c",
     "uui_scrollbar_flip(uui_grid_content_h(g), g->h, g->scroll), uui_grid_c_bg(g)",
     "g->scroll, uui_grid_c_bg(g)",
     ["scroll"]),
    # Esc in an open dropdown keeps what the arrows moved to, instead of
    # the choice the list opened with: the bug this harness found first.
    ("userland/libs/ui/uui_dropdown.c",
     "    if (d->opened_with >= -1 && d->opened_with < d->list.count) d->list.selected = d->opened_with;",
     "",
     ["settings_rows"]),
    # The scroll view's hit answering everywhere: it no longer clips its
    # children, so the clipped half of a straddling control takes a click.
    ("userland/libs/ui/uui_scrollview.c",
     "    return cx >= sv->x && cx < sv->x + sv->w && cy >= sv->y && cy < sv->y + sv->h;",
     "    (void)sv; (void)cx; (void)cy; return 1;",
     ["settings_rows"]),
    # A button that commits on a release dragged OFF it -- the rule every
    # control keeps; Calculator's own main must show the 9 it should not,
    # and the C++ Counter its count of 1.
    ("userland/libs/ui/uui_button.c",
     "    int was = b->pressed;\n    b->pressed = 0;",
     "    int was = 1;\n    b->pressed = 0;",
     ["calculator_app", "counterxx_app"]),
    # A plain button's face filled square again, as it was beside the
    # rounded outlined one (System Settings' square buttons).
    ("userland/libs/ui/uui_primitives.c",
     "    uui_fill_round_rect(s, x, y, w, h, uui_control_radius(0), fill);\n    uui_button_draw_label",
     "    ugfx_fill_rect(s, x, y, w, h, fill);\n    uui_button_draw_label",
     ["button_corners"]),
    # Where a value came from, blind to the person's file: the editor's
    # From column says Machine for a value of the person's own.
    ("userland/libs/base/usetting_schema.c",
     "    return o->has_user ? USCHEMA_FROM_USER :",
     "    return 0 ? USCHEMA_FROM_USER :",
     ["confedit_app"]),
    # Process Monitor's store keeping everything past its history size:
    # the oldest event kept never moves.
    ("userland/apps/system/procmon/pm_store.c",
     "        while (g_ch_n && g_bytes + size > g_cap) drop_oldest();",
     "",
     ["procmon_app"]),
    # Its find field sharing the keys with the focus ring: Enter typed into
    # Find opens the filter editor the ring had focused.
    ("userland/apps/system/procmon/procmon.c",
     "    uui_focus_set(&g_focus, -1);\n    find_count();",
     "    find_count();",
     ["procmon_app"]),
    # The tree's chevron back in the muted grey, its hover chip gone, and
    # a double-click on a row that toggles nothing -- the three picks of
    # 2026-11-25 for every uui_tree.
    ("userland/libs/ui/uui_tree.c",
     "utheme_on_selection(ugfx_blend(fg, bg, 40)) : ugfx_blend(fg, bg, 40));",
     "utheme_on_selection(ugfx_blend(fg, bg, 120)) : ugfx_blend(fg, bg, 120));",
     ["tree_expander"]),
    ("userland/libs/ui/uui_tree.c",
     "            if (node == t->exp_hot) {",
     "            if (0 && node == t->exp_hot) {",
     ["tree_expander"]),
    ("userland/libs/ui/uui_tree.c",
     "    if (!t->no_dbl_toggle && n >= 0 && !on_exp",
     "    if (0 && !t->no_dbl_toggle && n >= 0 && !on_exp",
     ["tree_expander", "confedit_app"]),
    # uui_chart's legend measured on every ask again: n squared text
    # measurements a frame at sixteen lines (the code review's finding).
    ("userland/libs/ui/uui_chart.c",
     "    if (!(k->valid && k->w == c->w",
     "    if (1 || !(k->valid && k->w == c->w",
     ["chart_lines"]),
    # A glide that asks for a redraw on every call, not on a whole pixel.
    ("userland/libs/ui/uui_chart.c",
     "    if (px == c->shift) return 0;\n    c->shift = px;",
     "    c->shift = px;",
     ["chart_lines"]),
    # Gliding to the NEWEST sample: the right edge extrapolated, not one behind.
    ("userland/libs/ui/uui_chart.c",
     "    p->behind = c->smooth && lines_on(c)",
     "    p->behind = 0 && c->smooth && lines_on(c)",
     ["chart_lines"]),
    # Off no longer stepped: the chart glides whatever desktop.animations says.
    ("userland/libs/ui/uui_chart.c",
     "    return c->smooth && !c->fit && c->sample_ms > 0 && c->newest_ns;",
     "    return !c->fit && c->sample_ms > 0 && c->newest_ns;",
     ["chart_lines"]),
    # Lines mode counting the undrawn main series as drawn: hover_index() +
    # sample() then name a column the pointer is not over.
    ("userland/libs/ui/uui_chart.c",
     "    if (lines_on(c)) return 0;   // the main series is filled, never drawn\n",
     "",
     ["chart_lines"]),
    # Minesweeper records a flag and never draws it -- "it responds" is
    # not "it is drawn" (a spared-3x3 control would not do: the fixed
    # board opens nine cells either way, the ~88% the GUI tool notes).
    ("userland/apps/apps/mines/mines.c",
     "        draw_flag(s, x, y + dy, c);",
     "        (void)dy;",
     ["mines_app"]),
    # The file view's paths cut at the 256 bytes it once held: a folder
    # past that descends to, and hands out, a path that names another.
    ("userland/libs/ui/uui_fileview.c",
     "    return upath_join(fv_dir(fv), e->name);\n",
     "    char *p = upath_join(fv_dir(fv), e->name);\n    if (p && strlen(p) > 255) p[255] = '\\0';\n    return p;\n",
     ["deeppath"]),
    # The path bar's old cap on the segments it lays out: a folder deeper
    # than its slots showed a folder ABOVE the one you are in, as the last.
    ("userland/libs/ui/uui_pathbar.c",
     "    int n = seg_count(p);\n    int room",
     "    int n = seg_count(p);\n    if (n > UUI_PATHBAR_SEGS - 1) n = UUI_PATHBAR_SEGS - 1;\n    int room",
     ["deeppath"]),
    # A menu that never scrolls: taller than its bounds, it runs off them,
    # and a window list stops at the rows that fit.
    ("userland/libs/ui/uui_menubar.c",
     "        scroll = cap > 0 && h > cap && cap >= 4 * row_height();\n        if (scroll) h = cap;\n        place(",
     "        scroll = 0;\n        place(",
     ["menuscroll"]),
    # The folded bar (ui/uui_menubar.h, FOLDED): a popup with titles behind
    # it walking out into them, the toggle never ticked, the bar keeping its row.
    ("userland/libs/ui/uui_menubar.c",
     "    if (m->count <= 0 || m->open_root < 0) return;\n    int i = m->open_root;\n",
     "    if (m->count <= 0) return;\n    int i = m->open_root;\n    if (i < 0) i = 0;\n",
     ["onebar"]),
    ("userland/libs/ui/uui_menubar.c",
     "    if (it->code == UUI_MENU_SHOW_BAR) return m->folded ? 0 : UUI_MI_CHECKED;\n",
     "",
     ["onebar"]),
    ("userland/libs/ui/uui_menubar.c",
     "        // An empty rect, so a caller that hit-tests it anyway hits nothing.\n        if (x) *x = 0;\n        if (y) *y = 0;\n        if (w) *w = 0;\n        if (h) *h = 0;\n",
     "",
     ["onebar"]),
    ("userland/libs/ui/uui_menubar.c",
     "    if (out_h) *out_h = m->folded ? 0 : ugfx_char_h() + 7;",
     "    if (out_h) *out_h = ugfx_char_h() + 7;",
     ["onebar", "onebarapp", "appcmd", "calculator_app", "themeedit_app"]),
    # An icons-only sidebar's tooltip that comes back after the press it answered.
    ("userland/libs/ui/uui_sidebar.c",
     "    uui_tip_hover(&s->tip, -1);   // answered: not again until the pointer moves to another\n",
     "",
     ["rail"]),
    # ...and a sidebar with an overlay and no damage of its own: every hover
    # repaints the window, in System Settings too.
    ("userland/libs/ui/uui_sidebar.c",
     "    .damage = damage_op,\n",
     "",
     ["rail"]),
    # ...and its icons in their own dark ink, which a dark theme swallows.
    ("userland/libs/ui/uui_sidebar.c",
     "    if (uui_glyph_ink(s->rows[row].icon, fg, on ? UTHEME_SELECTION : bg, &ink))",
     "    (void)fg; (void)on; (void)ink;\n    if (0)",
     ["rail"]),
    # A toolbar that folds while its text field still has room to give.
    ("userland/libs/ui/uui_toolbar.c",
     "        used += least_w(t, n) + gap_before(t, n);\n",
     "        used += item_w(t, &t->items[n]) + gap_before(t, n);\n",
     ["rail"]),
    # A code-less submenu row asked about: ≡'s titles greyed by an app that greys what it does not know.
    ("userland/libs/ui/uui_menubar.c",
     "    if (it->code == 0 && is_sub(it)) return 0;\n",
     "",
     ["onebar"]),
    # A recorded shortcut sent past the control recording it, as any other is.
    ("userland/libs/ui/uapp_window.c",
     "    if (t->ops == &APP_OPS && uapp_of(t)->recording && record_key(t, ev->a, ev->mods)) return;\n",
     "",
     ["appcmd"]),
    # Ctrl+M asked of the accelerators, which do not have it: the bar never unfolds.
    ("userland/libs/ui/uapp_window.c",
     "    if (t->ops == &APP_OPS && uapp_cmd_onebar_key(uapp_of(t), ev->a, ev->mods)) { t->dirty = 1; return; }\n",
     "",
     ["appcmd", "calculator_app"]),
    # The first layout run before uapp folds the bar: it opens with the bar's height.
    ("userland/libs/ui/uapp.c",
     "    if (!cmds) uapp_cmd_open(a);\n    else uapp_cmd_bounds(a);\n"
     "    if (desc->layout) uui_layout_run(desc->layout, 0, 0, a->w, a->h);\n",
     "    if (desc->layout) uui_layout_run(desc->layout, 0, 0, a->w, a->h);\n"
     "    if (!cmds) uapp_cmd_open(a);\n    else uapp_cmd_bounds(a);\n",
     ["appcmd"]),
    # A power raised again with no bracket round it: 3³ cubed is 3^27.
    ("userland/apps/apps/calculator/calc_engine.c",
     "    if (at != operand_start(c, c->len)) bracket(c, at);\n",
     "",
     ["calc_engine"]),
    # >> of a signed word filling with zeros, and C's precedence with AND no tighter than OR.
    ("userland/apps/apps/calculator/calc_prog.c",
     "        return t.is_unsigned ? a >> b : (uint64_t)(sa >> b);",
     "        return low >> b;",
     ["calc_prog"]),
    ("userland/apps/apps/calculator/calc_prog.c",
     '{ PROG_AND, 2, " AND ", "&" }',
     '{ PROG_AND, 0, " AND ", "&" }',
     ["calc_prog"]),
    # A number carried to another mode though nothing was typed: 2.5 looked at in Programmer comes back 2.
    ("userland/apps/apps/calculator/calculator.c",
     "    if (same) return;\n",
     "",
     ["calculator_app"]),
    # A bit past the word taking a click.
    ("userland/libs/ui/uui_wordview.c",
     "(!v->blank && cell - BIT0 < v->type.bits)",
     "!v->blank",
     ["wordview", "calculator_app"]),
    # ...and a window sized from its layout measured with the bar still up: its height left empty at the foot.
    ("userland/libs/ui/uapp.c",
     "        uapp_cmd_open(a);\n        cmds = 1;\n",
     "",
     ["calculator_app", "themeedit_app"]),
    # A submenu's value never measured: the popup no wider for it, "Speed  Pentium >" cut or overdrawn.
    ("userland/libs/ui/uui_menubar.c",
     "        if (it->accel) {                     // a submenu's too",
     "        if (!is_sub(it) && it->accel) {      // a submenu's too",
     ["menuvalue"]),
    # The icon cache capped again (an LRU at 96 dropped a menu's warmed
    # icons), and its not-found pool unbounded (a client's names, kept).
    ("userland/libs/media/icon_cache.c",
     "    if (g_count == g_cap) {\n",
     "    if (g_count >= 96) return NULL;\n    if (g_count == g_cap) {\n",
     ["iconcache"]),
    ("userland/libs/media/icon_cache.c",
     "#define ICON_MISSING_MAX 64\n",
     "#define ICON_MISSING_MAX 100000\n",
     ["iconcache"]),
    # A hidden file shown at full strength: the fade never asks the name,
    # and the icons view washes only a cut's art.
    ("userland/libs/ui/uui_fileview.c",
     "    return e && e->name[0] == '.';\n",
     "    return 0;\n",
     ["hiddendim"]),
    ("userland/libs/ui/uui_fileview.c",
     "        if (fv_faded(fv, src)) ic_wash(",
     "        if (uui_fileview_is_dimmed(fv, src)) ic_wash(",
     ["hiddendim"]),
    ("userland/libs/ui/ugfx.c",
     "            if (opacity != 255) a = (a * opacity + 127) / 255;\n",
     "",
     ["hiddendim"]),
    # The rename box at the default 128 bytes: a long name opens cut, and
    # Enter renames the file to the cut name.
    ("userland/libs/ui/uui_fileview.c",
     "    uui_textbox_init_max(&fv->rename_box, label ? label : e->name, UUI_TEXTBOX_NAME_MAX);\n",
     "    uui_textbox_init(&fv->rename_box, label ? label : e->name);\n",
     ["listcaps"]),
    # A filter bar whose positives on one field AND instead of OR: each is
    # its own group, so "Process is notepad" and "is fontd" match nothing.
    ("userland/libs/ui/uui_filterbar.c",
     "        for (int j = i; j < b->count && !any; j++) {",
     "        for (int j = i; j <= i && !any; j++) {",
     ["filterbar"]),
    # The x's hit area gone: a click on it edits the pill instead.
    ("userland/libs/ui/uui_filterbar.c",
     "            if (cx >= rx) p = UUI_FB_REMOVE;",
     "            if (0) p = UUI_FB_REMOVE;",
     ["filterbar", "procmon_app"]),
    # desc.on_command (ui/uapp.h), one route each. A menu bar's and a
    # toolbar's commit no longer taken to on_command.
    ("userland/libs/ui/uapp_window.c",
     "    if (uapp_cmd_tell(a, id)) return;",
     "",
     ["appcmd", "confedit_app", "procmon_app", "recent", "themeedit_app"]),
    # A lone button's commit to on_action only, which a converted app lacks.
    ("userland/libs/ui/uapp_window.c",
     "    if (b) { if (committed) uapp_cmd_commit(a, b->code); return; }",
     "    if (b) { if (committed && d->on_action) d->on_action(a, b->code); return; }",
     ["appcmd", "calculator_app", "newapp", "themeedit_app"]),
    # An open menu and F10 offered after the focused widget, or not at all.
    ("userland/libs/ui/uapp_window.c",
     "    if (t->ops == &APP_OPS && uapp_cmd_menu_key(uapp_of(t), ev->a, ev->mods)) { t->dirty = 1; return; }",
     "",
     ["appcmd", "newapp", "recent"]),
    # The table asked for a key the focused widget already used.
    ("userland/libs/ui/uapp_window.c",
     "    if (!t->key_taken && !(a->desc->wants_key && a->desc->wants_key(a, key, mods)) &&",
     "    if (!(a->desc->wants_key && a->desc->wants_key(a, key, mods)) &&",
     ["appcmd"]),
    # A greyed command's key firing it.
    ("userland/libs/ui/uapp_cmd.c",
     "        if (greyed(d, ac->code)) return 1;",
     "",
     ["appcmd", "newapp"]),
    # Alt+F4 bound because a row says it.
    ("userland/libs/ui/uapp_cmd.c",
     "    if (compositor_owns(&k)) {\n        list_key(a, &k, code, label, menu);\n        return;\n    }",
     "    (void)compositor_owns;",
     ["appcmd"]),
    # A greyed submenu's row firing from its key.
    ("userland/libs/ui/uapp_cmd.c",
     "            if (greyed(d, ac->branch[b])) return 1;",
     "            (void)b;",
     ["appcmd"]),
    # The menu bar's keys ahead of an open drop-down.
    ("userland/libs/ui/uapp_cmd.c",
     "    if (uui_router_overlay_open(&a->top.router)) return 0;",
     "",
     ["appcmd"]),
    # An accel delivered straight to on_command: the ≡'s reserved code with it.
    ("userland/libs/ui/uapp_cmd.c",
     "        dispatch(a, ac->code, ac->from);",
     "        d->on_command(a, ac->code);",
     ["appcmd", "newapp"]),
    # "Ctrl-C", the older menus' spelling, left unbound.
    ("userland/libs/ui/uapp_cmd.c",
     "buf[i] = text[i] == '-' && text[i + 1] ? '+' : text[i];",
     "buf[i] = text[i];",
     ["appcmd"]),
    # The standard commands (stage 1b). Help > Keyboard shortcuts delivered
    # to the app instead of carried out.
    ("userland/libs/ui/uapp_cmd.c",
     "    case UUI_CMD_KEYS: uapp_std_keys(a); return 1;",
     "",
     ["appcmd", "newapp"]),
    # File > Exit swallowed instead of asking on_close.
    ("userland/libs/ui/uapp_cmd.c",
     "    case UUI_CMD_QUIT: uapp_close_asked(a, 0); return 1;",
     "    case UUI_CMD_QUIT: return 1;",
     ["appcmd"]),
    # The shortcut list leaving out a key the compositor owns (Exit's Alt+F4).
    ("userland/libs/ui/uapp_cmd.c",
     "    if (compositor_owns(&k)) {\n        list_key(a, &k, code, label, menu);\n        return;\n    }",
     "    if (compositor_owns(&k)) return;",
     ["appcmd"]),
    # A std= row without its standard key.
    ("userland/libs/ui/uui_builder.c",
     "            mi->accel = std->accel;",
     "",
     ["appcmd", "newapp", "uibuilder"]),
    # F10 doing nothing while the bar is folded behind ≡.
    ("userland/libs/ui/uapp_cmd.c",
     "        uui_onebar_open(c->onebar, c->onebar_tb, UUI_CMD_MENU);\n        a->top.dirty = 1;\n        return 1;",
     "        return 1;",
     ["appcmd", "newapp"]),
    # std=about's row left as the bare "About".
    ("userland/libs/ui/uui_builder.c",
     "    if (!b->d.error[0]) name_about(b);",
     "",
     ["appcmd", "uibuilder"]),
    # The unsaved marker before the name, as Notepad's "*notes.txt" was: not "notes.txt* - Notepad".
    ("userland/libs/ui/uui_document.c",
     '    if (asprintf(&t, "%s%s - %s", uui_document_name(g_active), g_active->dirty ? "*" : "",',
     '    if (asprintf(&t, "%s%s - %s", g_active->dirty ? "*" : "", uui_document_name(g_active),',
     ["document"]),
    # Don't save heard as Cancel: the document is never let go, and the window never closes.
    ("userland/libs/ui/uui_document.c",
     "    } else if (code == ANSWER_DISCARD) {",
     "    } else if (code == -ANSWER_DISCARD) {",
     ["document"]),
    # Save carried out but the close stopped after it, as Cancel does.
    ("userland/libs/ui/uui_document.c",
     "    if (result == UUI_DOC_DONE) settled(d);\n    else stop();",
     "    stop();",
     ["document", "themeedit_app"]),
    # A failed save treated as a done one: the close goes on and the window closes over unsaved work.
    ("userland/libs/ui/uui_document.c",
     "    if (result == UUI_DOC_DONE) settled(d);\n    else stop();",
     "    settled(d);",
     ["document"]),
    # The window's close asking only about the first unsaved document, then closing.
    ("userland/libs/ui/uui_document.c",
     "    if (d->desc->closed) d->desc->closed(d);   // may fini `d`\n    step();",
     "    if (d->desc->closed) d->desc->closed(d);   // may fini `d`\n    end_walk();\n    if (g_app) uapp_quit(g_app, 0);",
     ["document"]),
    # Recent files from every app's files, not this app's: the other app's newer ones fill the rows.
    ("userland/libs/ui/uui_recent.c",
     "urecent_list_of(r->app, items, r->max)",
     "urecent_list(items, r->max)",
     ["recent"]),
    # The submenu's own check of its files gone: a file deleted since stays listed.
    ("userland/libs/ui/uui_recent.c",
     "            gone = sys_stat(r->files[i].path, &st) != 0;",
     "            gone = 0 && sys_stat(r->files[i].path, &st) != 0;",
     ["recent"]),
    # Clear list taking every app's files off the system list.
    ("userland/libs/base/urecent.c",
     "forget(is_app, app, 0)",
     "forget(any_line, app, 0)",
     ["recent"]),
    # Forgetting history dropping a pinned line too: Clear list loses the pins.
    ("userland/libs/base/urecent.c",
     "            if (!all[i].pinned) { free(all[i].path); *changed = 1; continue; }",
     "            if (1) { free(all[i].path); *changed = 1; continue; }",
     ["recent"]),
    # A full list ageing out its oldest line pinned or not: newer files push a pin out.
    ("userland/libs/base/urecent.c",
     "        while (i < n && all[i].pinned) i++;",
     "        while (0 && i < n && all[i].pinned) i++;",
     ["recent"]),
    # A deleted pinned file kept for ever: nothing could unpin it.
    ("userland/libs/base/urecent.c",
     "            if (slash && sys_stat(dir, &st) == 0) all[i].pinned = 0;",
     "            if (0 && slash && sys_stat(dir, &st) == 0) all[i].pinned = 0;",
     ["recent"]),
    # A click on a row's button committing the row: the jump list's pin opens the file.
    ("userland/libs/ui/uui_menubar.c",
     "uui_hit(bx, by, bw, bh, cx - lv->x, cy - lv->y) ? it->btn_code : it->code;",
     "0 ? it->btn_code : it->code;",
     ["menubutton"]),
    # No room kept for a row's button: a long label runs under it.
    ("userland/libs/ui/uui_menubar.c",
     "    if (buttons) w += row_btn_side() + unit();",
     "    if (0) w += row_btn_side() + unit();",
     ["menubutton"]),
    # A home's name as a prefix taken for the home: /home/username shown as ~name.
    ("userland/libs/base/upath.c",
     "(path[hn] == '\\0' || path[hn] == '/')",
     "(1)",
     ["recent"]),
]


def run(cmd, **kw):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, **kw)


def shared_names():
    with open(os.path.join(ROOT, "Makefile")) as fh:
        body = fh.read()
    names = sorted(set(re.findall(r"\$\(BUILD\)/userland/shared/([A-Za-z0-9_]+)\.o", body)))
    return [n for n in names if n not in SHARED_SKIP and os.path.exists(os.path.join(ROOT, "kernel/lib", n + ".c"))]


def toolkit_sources():
    srcs = []
    for lib in LIBS:
        srcs += sorted(os.path.relpath(p, ROOT) for p in glob.glob(os.path.join(ROOT, "userland/libs", lib, "**/*.c"), recursive=True))
    srcs += ["kernel/lib/%s.c" % n for n in shared_names()]
    return srcs


def obj_name(src):
    return src.replace("/", "__")[:-2] + ".o"


def stale(obj, src):
    """Is obj older than src or than any header its .d names?"""
    if not os.path.exists(obj):
        return True
    t = os.path.getmtime(obj)
    if os.path.getmtime(os.path.join(ROOT, src)) > t:
        return True
    dep = obj[:-2] + ".d"
    if not os.path.exists(dep):
        return True
    with open(dep) as fh:
        text = fh.read().replace("\\\n", " ")
    for path in text.split(":", 1)[-1].split():
        p = path if os.path.isabs(path) else os.path.join(ROOT, path)
        if not os.path.exists(p) or os.path.getmtime(p) > t:
            return True
    return False


def compile_one(src, obj, staged=None):
    shared = src.startswith("kernel/lib/")
    flags = TOOLKIT_FLAGS + ([] if shared else INC_LIBC) + INC_API + EXTRA.get(src, [])
    if staged:   # a sibling `#include "x.h"` is looked for beside the COPY otherwise
        flags = flags + ["-I" + os.path.dirname(src)]
    r = run([*GCC, *flags, "-MMD", "-MF", obj[:-2] + ".d", "-c", "-o", obj, staged or src])
    return src, r.returncode, r.stderr


def flags_stamp():
    h = hashlib.sha256(repr((TOOLKIT_FLAGS, INC_LIBC, INC_API, EXTRA)).encode()).hexdigest()
    return h[:16]


def build_toolkit(jobs):
    """Every toolkit object up to date, and the archive over them."""
    objdir = os.path.join(BUILD, "obj")
    stamp = os.path.join(BUILD, "flags")
    if not os.path.exists(stamp) or open(stamp).read() != flags_stamp():
        shutil.rmtree(objdir, ignore_errors=True)   # a CFLAGS change is not dependency-tracked
    os.makedirs(objdir, exist_ok=True)
    with open(stamp, "w") as fh:
        fh.write(flags_stamp())
    srcs = toolkit_sources()
    todo = [(s, os.path.join(objdir, obj_name(s))) for s in srcs]
    todo = [(s, o) for s, o in todo if stale(o, s)]
    failed = []
    with concurrent.futures.ThreadPoolExecutor(jobs) as ex:
        for src, rc, err in ex.map(lambda so: compile_one(*so), todo):
            if rc:
                failed.append((src, err))
    if failed:
        for src, err in failed:
            print(f"uitest_host: host compile of {src} failed:\n{err}", file=sys.stderr)
        sys.exit(1)
    lib = os.path.join(BUILD, "libhostui.a")
    objs = [os.path.join(objdir, obj_name(s)) for s in srcs]
    # A source deleted or renamed recompiles nothing, but its member must go.
    members = os.path.join(BUILD, "members")
    listed = "\n".join(objs)
    same = os.path.exists(members) and open(members).read() == listed
    if todo or not same or not os.path.exists(lib):
        if os.path.exists(lib):
            os.unlink(lib)
        r = run(["ar", "rcs", lib, *objs])
        if r.returncode:
            sys.exit(f"uitest_host: ar failed:\n{r.stderr}")
        with open(members, "w") as fh:
            fh.write(listed)
    return lib, len(todo), len(srcs)


def control_archive(lib, control, pcdir):
    """(archive, override): a copy of the archive with one source rebuilt
    from an edited copy -- or, for an app's own source (userland/apps/),
    the archive as it is and {source: edited copy} for build_app()."""
    src, before, after, _ = control
    os.makedirs(pcdir, exist_ok=True)
    body = open(os.path.join(ROOT, src)).read()
    if before not in body:
        sys.exit(f"uitest_host: the positive control cannot find {before!r} in {src} -- the code moved, fix the control")
    staged = os.path.join(pcdir, os.path.basename(src))
    with open(staged, "w") as fh:
        fh.write(body.replace(before, after, 1))
    if src.startswith("userland/apps/"):
        return lib, {os.path.join(ROOT, src): staged}
    obj = os.path.join(pcdir, obj_name(src))
    # The copy sits elsewhere, so its own directory's headers must still be found.
    _, rc, err = compile_one(src, obj, staged=staged)
    if rc:
        sys.exit(f"uitest_host: compile of the control's {src} failed:\n{err}")
    pclib = os.path.join(pcdir, "libhostui.a")
    shutil.copy(lib, pclib)
    r = run(["ar", "r", pclib, obj])
    if r.returncode:
        sys.exit(f"uitest_host: ar failed:\n{r.stderr}")
    return pclib, {}


def build_harness():
    hdir = os.path.join(BUILD, "harness")
    os.makedirs(hdir, exist_ok=True)
    out = []
    for name, host in (("uitest", False), ("uitest_sys", False), ("uitest_host", True)):
        src = os.path.join(HARNESS, name + ".c")
        obj = os.path.join(hdir, name + ".o")
        flags = CASE_FLAGS + ([] if host else INC_LIBC + INC_API) + ["-I" + HARNESS]
        r = run([*GCC, *flags, "-c", "-o", obj, src])
        if r.returncode:
            sys.exit(f"uitest_host: compile of {name}.c failed:\n{r.stderr}")
        out.append(obj)
    own = []
    for src in LIBC_OWN:
        obj = os.path.join(hdir, "libc__" + os.path.basename(src)[:-2] + ".o")
        r = run([*GCC, *TOOLKIT_FLAGS, *INC_LIBC, *INC_API, "-c", "-o", obj, src])
        if r.returncode:
            sys.exit(f"uitest_host: compile of {src} failed:\n{r.stderr}")
        own.append(obj)
    # The app driver (stage 2) is in the archive too: only a case that
    # drives an app reaches it, and only such a case has uitest_app_main.
    obj = os.path.join(hdir, "uitest_app.o")
    r = run([*GCC, *CASE_FLAGS, *INC_LIBC, *INC_API, "-I" + HARNESS, "-c", "-o", obj,
             os.path.join(HARNESS, "uitest_app.c")])
    if r.returncode:
        sys.exit(f"uitest_host: compile of uitest_app.c failed:\n{r.stderr}")
    own.append(obj)
    lib = os.path.join(hdir, "libtolibc_own.a")
    if os.path.exists(lib):
        os.unlink(lib)
    r = run(["ar", "rcs", lib, *own])
    if r.returncode:
        sys.exit(f"uitest_host: ar failed:\n{r.stderr}")
    return out, lib


APP_LINE = re.compile(r"^//\s*uitest-app:\s*(\S+)")


def build_app(case, bindir, name, override):
    """A case whose first line is `// uitest-app: DIR` drives that app
    (stage 2): DIR's sources, compiled as the guest compiles a program but
    with main renamed uitest_app_main, which tools/lib/uitest/uitest_app.c
    runs on its own stack. ([objects], error)."""
    with open(case) as fh:
        m = APP_LINE.match(fh.readline())
    if not m:
        return [], None
    app = m.group(1).rstrip("/")
    base = ROOT if os.path.isdir(os.path.join(ROOT, app)) else NEWAPP
    srcs = sorted(glob.glob(os.path.join(base, app, "*.c")) + glob.glob(os.path.join(base, app, "*.cpp")))
    if not srcs:
        return [], f"`uitest-app: {app}` names no directory with sources"
    out = []
    for src in srcs:
        stem, ext = os.path.splitext(os.path.basename(src))
        obj = os.path.join(bindir, f"{name}__app__{stem}.o")
        if ext == ".cpp":
            # main() keeps C++ linkage, so it is renamed again and called from
            # a C-linkage shim with uitest_app_main's signature.
            cmd = [*GXX, *CXX_FLAGS, "-I" + os.path.join(base, app), "-Dmain=uitest_cxx_main"]
        else:
            cmd = [*GCC, *TOOLKIT_FLAGS, *INC_LIBC, *INC_API, "-I" + os.path.join(base, app),
                   "-Dmain=uitest_app_main"]
        r = run([*cmd, "-c", "-o", obj, override.get(src, src)])
        if r.returncode:
            return [], f"compile of {os.path.relpath(src, ROOT)} failed:\n{r.stderr}"
        out.append(obj)
    if any(s.endswith(".cpp") for s in srcs):
        shim = os.path.join(bindir, f"{name}__cxx_main.cpp")
        with open(shim, "w") as fh:
            fh.write('int uitest_cxx_main();\n'
                     'extern "C" int uitest_app_main(int, char **) { return uitest_cxx_main(); }\n')
        obj = shim[:-4] + ".o"
        r = run([*GXX, *CXX_FLAGS, "-c", "-o", obj, shim])
        if r.returncode:
            return [], f"compile of the C++ main shim failed:\n{r.stderr}"
        out.append(obj)
    return out, None


def link_case(case, harness, lib, bindir, override):
    harness, own = harness
    name = os.path.basename(case)[:-len("_uitest.c")]
    obj = os.path.join(bindir, name + ".o")
    exe = os.path.join(bindir, name)
    # userland/tests/ too: a case may share a fixture header with a guest test.
    r = run([*GCC, *CASE_FLAGS, *INC_LIBC, *INC_API, "-I" + HARNESS, "-Iuserland/tests", "-c", "-o", obj, case])
    if r.returncode:
        return name, None, f"compile failed:\n{r.stderr}"
    app_objs, err = build_app(case, bindir, name, override)
    if err:
        return name, None, err
    # g++ links a C++ app, so libstdc++ comes with it.
    linker = GXX if any(o.endswith("__cxx_main.o") for o in app_objs) else GCC
    r = run([*linker, "-o", exe, obj, *app_objs, *harness, "-Wl,--start-group", lib, own, "-Wl,--end-group",
             "-Wl,--gc-sections", "-Wl,--wrap=fopen", "-lm"])
    if r.returncode:
        return name, None, f"link failed:\n{r.stderr}"
    nm = run(["nm", "-D", "--undefined-only", exe])
    imports = {line.split()[-1].split("@")[0] for line in nm.stdout.splitlines() if line.strip()}
    bad = sorted(imports & ABI_UNSAFE)
    if bad:
        return name, None, ("imports " + ", ".join(bad) + " from glibc, whose structs differ from "
                            "tolibc's -- stub it in tools/lib/uitest/uitest_sys.c")
    # A RAW SYSCALL INSTRUCTION RUNS ON THE HOST'S KERNEL: SaunaOS's numbers
    # are not Linux's, so ugfx.c's WIN_REQ_FONT would be some other call
    # entirely. glibc is dynamic, so the binary's own text carries none
    # unless toolkit code with inline asm was reached.
    # Looked for as bytes first: the pattern over 6 MB of listing holds
    # Python's lock 0.16 s a case, which ran the positive controls one by one.
    dis = subprocess.run(["objdump", "-d", "--no-show-raw-insn", exe], cwd=ROOT, capture_output=True).stdout
    hits = [] if b"\tsyscall" not in dis and b" syscall" not in dis else sorted(
        {m.group(1) for m in re.finditer(r"<([^>]+)>:\n(?:(?!\n\n).)*?\ssyscall\b", dis.decode(errors="replace"), re.S)})
    if hits:
        return name, None, ("reaches a raw `syscall` instruction in " + ", ".join(hits) +
                            " -- on the host that is a LINUX syscall; keep the case off that path")
    return name, exe, None


def make_root():
    root = os.path.join(BUILD, "root")
    fonts = os.path.join(root, "usr", "share", "fonts")
    os.makedirs(os.path.dirname(fonts), exist_ok=True)
    if not os.path.islink(fonts):
        if os.path.exists(fonts):
            shutil.rmtree(fonts)
        os.symlink(os.path.join(ROOT, "data", "fonts"), fonts)
    # The rest of /usr/share is the tree's data/usr/share, as seeded --
    # all but the settings' declarations, so that no setting exists unless
    # a case declares it (in its own /etc/settings.d).
    share = os.path.join(root, "usr", "share")
    for entry in sorted(os.listdir(os.path.join(ROOT, "data", "usr", "share"))):
        dst = os.path.join(share, entry)
        if entry == "settings":
            if os.path.islink(dst):
                os.unlink(dst)
            continue
        if not os.path.lexists(dst):
            os.symlink(os.path.join(ROOT, "data", "usr", "share", entry), dst)
    # /usr/share/ui as the Makefile stages it: every program's .ui file,
    # tracked beside its source -- linked from there, never from seed/sync/.
    ui = os.path.join(root, "usr", "share", "ui")
    shutil.rmtree(ui, ignore_errors=True)
    os.makedirs(ui)
    for top in ("userland/apps", "userland/services", "userland/utils"):
        for path in (glob.glob(os.path.join(ROOT, top, "**", "*.ui"), recursive=True) +
                     glob.glob(os.path.join(NEWAPP, top, "**", "*.ui"), recursive=True)):
            dst = os.path.join(ui, os.path.basename(path))
            if not os.path.exists(dst):
                os.symlink(path, dst)
    tmp = os.path.join(root, "tmp")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    # Each case's own /etc and /home (uitest_host.c), from earlier runs.
    for old in glob.glob(os.path.join(root, "private.*")):
        shutil.rmtree(old, ignore_errors=True)
    return root


def run_case(name, exe, root, keep):
    # A person's files are under the ROOT's /home/user, whoever runs this: the
    # host's own $HOME (and an XDG_*_HOME) names a folder no case wrote.
    env = {k: v for k, v in os.environ.items() if not k.startswith("XDG_")}
    env.update(UITEST_ROOT=root, HOME="/home/user")
    if keep:
        env["UITEST_KEEP"] = keep
    try:
        r = subprocess.run([exe], cwd=root, env=env, capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        return name, False, "timed out after 60 s"
    out = r.stdout + r.stderr
    ok = r.returncode == 0 and re.search(r": all checks passed \(\d+ checks\)", out) is not None
    return name, ok, out


def run_all(cases, harness, lib, jobs, keep, root, quiet=False, override=None, bindir=None):
    bindir = bindir or os.path.join(BUILD, "bin")
    os.makedirs(bindir, exist_ok=True)
    results = {}
    with concurrent.futures.ThreadPoolExecutor(jobs) as ex:
        built = list(ex.map(lambda c: link_case(c, harness, lib, bindir, override or {}), cases))
        for name, exe, err in built:
            if err:
                results[name] = (False, err)
        runs = [ex.submit(run_case, n, e, root, keep) for n, e, err in built if not err]
        for f in runs:
            name, ok, out = f.result()
            results[name] = (ok, out)
    for name in sorted(results) if not quiet else ():
        ok, out = results[name]
        for line in out.splitlines():
            print(f"  {line}")
        print(f"{name}: {'PASS' if ok else 'FAIL'}")
    return results


def run_control(n, control, cases, harness, lib, jobs, root):
    """One control, in a folder of its own so several run at once: (what
    to print, what was wrong)."""
    src, before, _, reds = control
    where = f"{src} ({before.strip().splitlines()[0][:60]})"   # a file has several
    pcdir = os.path.join(BUILD, "control", str(n))
    pclib, override = control_archive(lib, control, pcdir)
    results = run_all(cases, harness, pclib, jobs, None, root, quiet=True, override=override,
                      bindir=os.path.join(pcdir, "bin"))
    shutil.rmtree(pcdir, ignore_errors=True)
    said, wrong = [f"uitest_host: control in {where} -- {', '.join(reds)} must go red"], []
    for name, (ok, out) in sorted(results.items()):
        if not ok:
            said += [f"  {line}" for line in out.splitlines() if "FAIL" in line] + [f"{name}: FAIL"]
        if not ok and out.startswith(("compile ", "link failed")):   # red, and says nothing about the case
            wrong.append(f"{name} did not build under the control in {where}:\n{out}")
        if name in reds and ok:
            wrong.append(f"{name} stayed GREEN under the control in {where}")
        elif name not in reds and not ok:
            wrong.append(f"{name} went red under the control in {where}, which it does not cover")
    return said, wrong


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("cases", nargs="*", help="case names (sbar, focusring, ...); default all")
    ap.add_argument("--list", action="store_true", help="name the cases and exit")
    ap.add_argument("--positive-control", action="store_true",
                    help="each control's edit must turn its cases red and leave the rest green; "
                         "with case names, only the controls that cover one of them")
    ap.add_argument("--keep", metavar="DIR", help="write uitest_keep() frames there as PPMs")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    args = ap.parse_args()

    if shutil.which("gcc") is None:
        sys.exit("uitest_host: needs gcc")
    if not os.path.exists(os.path.join(ROOT, "build", "gen", "kconfig.h")):
        sys.exit("uitest_host: build/gen/kconfig.h is missing -- run `make all` once first")
    import newapp   # tools/dev/
    newapp_case, newapp_problems = newapp.template_case(NEWAPP)
    all_cases = sorted(glob.glob(os.path.join(CASES, "*_uitest.c")) + [newapp_case])
    names = {os.path.basename(c)[:-len("_uitest.c")]: c for c in all_cases}
    if args.list:
        print("\n".join(names))
        return 0
    unknown = [c for c in args.cases if c not in names]
    if unknown:
        sys.exit(f"uitest_host: no case named {', '.join(unknown)} (--list)")
    controls = [c for c in CONTROLS if not args.cases or set(c[3]) & set(args.cases)]
    # Every edit is looked for before anything is built, IN AN ORDINARY RUN
    # TOO: the change that moves a control's code is the one to fix it, and
    # nobody runs the controls for that.
    moved = [f"{b!r} in {src}" for src, b, _, _ in controls if b not in open(os.path.join(ROOT, src)).read()]
    if moved:
        sys.exit("uitest_host: the code moved, fix the control: cannot find\n  " + "\n  ".join(moved))
    cases = [names[c] for c in args.cases] if args.cases else all_cases
    if args.keep:
        os.makedirs(args.keep, exist_ok=True)
        args.keep = os.path.abspath(args.keep)

    lib, rebuilt, total = build_toolkit(args.jobs)
    print(f"uitest_host: toolkit {total} sources, {rebuilt} rebuilt")
    harness = build_harness()
    root = make_root()

    if not args.positive_control:
        results = run_all(cases, harness, lib, args.jobs, args.keep, root)
        if newapp_case in cases and newapp_problems:
            for p in newapp_problems:
                print(f"  newapp: FAIL the template fails a static check: {p}")
            results[newapp.CHECK_NAME] = (False, "\n".join(newapp_problems))
        bad = [n for n, (ok, _) in results.items() if not ok]
        print(f"uitest_host: {len(results) - len(bad)} of {len(results)} cases passed"
              + (f"; FAILED: {', '.join(sorted(bad))}" if bad else ""))
        return 1 if bad else 0

    # A case is mostly one process at a time (link, objdump, run), so the
    # controls run side by side and share the jobs.
    side = max(1, min(args.jobs // 2, len(controls)))
    wrong = []
    with concurrent.futures.ThreadPoolExecutor(side) as ex:
        for said, bad in ex.map(lambda nc: run_control(nc[0], nc[1], cases, harness, lib,
                                                       max(2, args.jobs // side), root), enumerate(controls)):
            print("\n".join(said), flush=True)
            wrong += bad
    for w in wrong:
        print(f"uitest_host: {w}")
    print("uitest_host: positive control " + ("FAILED" if wrong else "passed: every control was caught"))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())

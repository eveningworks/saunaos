# GUI: text, fonts, colours and drawing

Measuring and drawing text, the font tiers and families, theme roles and colours, and pixel-level drawing.

`docs/gui-guidelines.md` is the separate, binding spec for how anything drawn should LOOK and BEHAVE; this file is how the machinery works and what breaks if you edit it the obvious way.

These are the conventions indexed by headline in
`docs/conventions/INDEX.md` but not carried in full there -- the index
holds the rule and this file holds the reasoning and the trap. **The
headline of every entry here also appears in that index**, so a session
can see the warning without loading the body; come here when you are
actually working in this area, or when a headline there tells you
something you did not know. CLAUDE.md itself carries only the
conventions that fire UNANNOUNCED.

Same bar as `docs/decisions.md`: an entry earns its length from the
INVARIANT (what must stay true) and the TRAP (what breaks if you edit
this the obvious way), not from how much history it accumulated.

---

- **MEASURE TEXT, NEVER MULTIPLY: `gfx_char_advance()` in the kernel,
  `ugfx_char_advance()` in ring 3.** A face loaded from
  `/usr/share/fonts` may be PROPORTIONAL, so `k_strlen(s) *
  gfx_char_w()` is no longer a width -- it is the width of the widest
  possible string of that length. Everything that measures or steps
  through text is built on the advance:
  `gfx_text_width()`/`gfx_text_fit_chars()` and their `ugfx` peers, and
  the string-drawing functions. **The trap is that the wrong version
  still LOOKS right on the default face**, because `dejavu-sans-mono`
  is monospace and every advance equals the cell -- so a call site that
  multiplies is invisible until somebody selects `liberation-sans`, at
  which point its labels overlap. `tools/tests/sweep/font_test.py`'s one
  load-bearing check exists for exactly this.

  **THE FIVE CHOKEPOINTS, and `tools/checks/check_text_measure.py` FAILS THE
  BUILD when something goes round them.** `ugfx_text_width()` for a
  whole string, `ugfx_text_width_n()` for a prefix (a caret, a selection
  edge), `ugfx_text_fit_chars()` for how much fits, and
  `ugfx_text_index_at_x()` for the inverse -- which character a click
  landed on. Reserving space for text that does not exist yet is the
  fifth and is NOT a measurement: `ugfx_char_advance('0')` for a column
  of digits, `('n')` for ordinary text. The check flags an arithmetic
  use of the cell width whose other operand is a NAME rather than a
  literal, because a variable paired with the cell is nearly always a
  character count while a literal is a layout unit (`char_w / 2` of
  padding is fine and always was). Waive with `text-measure-ok:
  <reason>`; the legitimate reason is a monospace bracket.

  **A SLICE IS MEASURED ON THE SLICE.** Kerning is counted between
  adjacent characters, so the width of `str[start..i]` is not the
  difference of two offsets into the whole string -- it includes a kern
  pair the drawing of that slice never applies. `uui_textbox` measures
  the exact `shown[]` buffer it draws, which is why its caret, its
  selection and its hit test cannot drift apart.

- **AND `UUI_COLOR_UNSET` IS A COLOUR UNTIL A WIDGET RESOLVES IT.** It
  is `0xFF000000`, so a widget that passes `l->bg` straight to
  `uui_state_bg()` draws opaque BLACK -- and not obviously: the hover
  state of black is a dark grey bar that looks like a deliberate, if
  ugly, choice. `uui_radio_list` and `uui_checkbox` both did this, and
  it only surfaced when an app followed the convention below instead of
  naming theme colours at build time the way System Settings does. If
  you add a `bg`/`fg` pair to a widget, resolve it in `draw()`.

- **A WIDGET RESOLVES ITS COLOURS WHEN IT DRAWS, NOT WHEN IT IS BUILT.**
  `UUI_COLOR_UNSET` in an init means "ask the theme", and
  `UUI_COLOR(v, UTHEME_ROLE)` at the draw is what asks. An init that
  copied `UTHEME_*` into the widget would freeze whatever palette was
  live at construction -- and every app builds its widgets once, at
  open -- so a theme change would reach only widgets created afterwards.
  GTK and Qt both resolve a style at paint for the same reason. An app
  that sets a colour explicitly still wins, because any other value is
  not the sentinel.

- **AN APP NAMES A ROLE WITH `UUI_ROLE(field)`, NEVER A `UTHEME_*`
  COPY -- AND `UTHEME_WHITE` IS NOT WHITE.** `list.sel_bg =
  UUI_ROLE(accent)` (and `uui_button_init(..., UUI_ROLE(control_bg),
  UUI_ROLE(text), ...)`) follows a theme switch; `= UTHEME_ACCENT` copies
  today's value and keeps it. A field that can hold a role must reach
  ugfx through `UUI_COLOR()`, or the tag draws as a wrong colour. A
  hint's grey is `label.dim = 1`, never `fg = uui_state_bg(UTHEME_TEXT,
  ...)`, which freezes it. `UTHEME_WHITE` is the FIELD role -- near-black
  in Dark -- so anything that means literal white (text on a dark pill
  over a picture, a print's border on the wallpaper, a pointer) is
  `ugfx_rgb(255, 255, 255)`, and ink on the accent is
  `UTHEME_ACCENT_TEXT`.

  **THE PALETTE HAS THREE GREYS AND THEY ARE NOT INTERCHANGEABLE.**
  `border` frames a window or a menu and is nearly black; `outline`
  edges something you can click (a field, a scrollbar thumb); and
  `separator` is a decorative rule (a table's grid lines). Drawing one
  with another's colour is immediately wrong, and Qt separates them too
  (WindowText against Mid/Dark). `selection_bg` is likewise not
  `accent`: a selected row here is a pale wash under ordinary dark text,
  while `accent` is the saturated colour a focus ring uses, and a dark
  mode has to move them independently.

- **A CRT EFFECT IS RUN BY THE APP OVER ITS OWN PIXELS, AND A CURVE
  MOVES WHAT IS UNDER THE POINTER.** `ucrt_apply()` goes last in the
  app's paint, over the rect it drew, with anything that must stay crisp
  (a scrollbar, a find bar, a menu) drawn after it. Under a curve the
  cell under the pointer is where the GLASS shows it: every pointer
  path of that rect goes through `ucrt_source_point()` (the Terminal's
  is `point_at()`), and the content keeps `ucrt_margin()` from the edge
  or the corners are cut. Flicker and noise make the window repaint
  every frame, so they are never on by default -- the caret-blink rule.

- **A SHARED GEOMETRY HELPER MEASURES IN WHATEVER FACE THE CALLER
  CURRENTLY HAS SELECTED, AND `ugfx_set_font()` IS PER PROCESS.** Font
  selection is a process-wide register, not an argument, so
  `uui_scrollbar_natural_size()` and every other toolkit measurement
  answers a different number depending on WHO IS ASKING and WHEN. An app
  that switches faces mid-frame -- Terminal and Notepad both do, to draw
  a document in the monospace family while their chrome stays in the
  interface one -- must call each helper from INSIDE the same bracket
  every time, or the two call sites disagree.

  The failure is silent and asymmetric: a scrollbar DRAWN in one face and
  HIT-TESTED in the other is a thumb that tracks the pointer at the wrong
  rate (measured: 52px of travel per 60px dragged), and a chrome height
  computed both ways clips a row. Neither looks like a font bug. The fix
  is to pin the face inside the helper's own wrapper --

  ```c
  static int bar_w(void) {
      const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_REGULAR));
      int w = 0, h = 0;
      uui_scrollbar_natural_size(&w, &h);
      ugfx_set_font(was);
      return w;
  }
  ```

  -- so there is one answer rather than one per call site. A single-face
  app never sees this, which is why it survived until the interface
  became proportional.

  **AND EVERY EARLY RETURN INSIDE A BRACKET LEAKS THE FACE**, leaving the
  whole process measuring in the document's font until something else
  sets it -- a handler's `if (!buttons) return;` is enough. Put the
  acquire BELOW the exits that measure nothing, and restore on the ones
  that remain; six of these were in the first version of Notepad's and
  Terminal's brackets.

- **A SEVERITY IS `utheme_severity()` AND A SHAPE, NEVER A HAND-PICKED
  RED.** Error and warning are theme roles of their own, apart from the
  action roles, and every place one is drawn adds a shape that differs
  too (`uui_loglist`'s cross-in-a-disc and bar-in-a-triangle), so colour
  is never the only signal. A log or a list of results reaches for
  `ui/uui_loglist.h` over `base/ulogset.h` before drawing its own rows --
  and `uui_table` is NOT a merge: its stable insertion sort is
  quadratic, right for a few hundred rows and wrong for a long log --
  the Log Viewer sorts its own lines (when the table also stopped
  sorting at 256 rows, a long log's program lines came out of time
  order).

- **`font glyph <char>` SHOWS WHAT WILL ACTUALLY BE DRAWN, AND IT READS
  BOTH SIDES.** `/bin/font` prints one glyph's coverage map, its line
  box and whether it has any ink -- from ring 0 (`QUERY_FONTGLYPH`) and
  from a client's own mapping of the atlas (`WIN_REQ_FONT`), and
  compares them with an FNV-1a hash over the coverage bytes. Five things
  to know:
  - **`ink NONE` is the point.** A glyph that rasterised to nothing is
    pixel-identical to a space, to a character the font does not carry,
    and to a font that failed to load; telling those apart had no answer
    anywhere, and the ambiguity cost a hunt (`docs/roadmap/bugs.md`'s
    session-font cell that read as blank while 101/101 glyphs had been
    built). **`peak` is the harder half** -- a glyph can have ink and
    still be far too faint to read, which no yes/no flag expresses.
  - **THE TWO VIEWS ARE DIFFERENT MEMORY, and the disagreement is the
    diagnosis.** The hash is what makes that answerable without shipping
    a bitmap across; "these two are identical" is not a question to
    answer by eye.
  - **THE PICTURES ARE DIFFERENT DEPTHS ON PURPOSE.** Client: 8-bit
    coverage as a grayscale ramp, because how dark the ink is belongs to
    whoever draws it and a collapsed anti-alias is present, non-blank
    and unreadable. Kernel: a 1-bit ink map, because where the ink is
    belongs to ring 0 -- and a query record is capped at 256 bytes
    (`api/query.h`), which no cell's coverage bytes fit in.
  - **THE CLIENT HALF NEEDS A COMPOSITOR** (`win_server_request()`
    refuses everything with no role holder and no ring-0 presentation
    layer) and a SCHEDULED process -- so with no compositor running (a `text`
    boot) only the kernel view is reachable. It
    says which refusal it hit rather than blaming the desktop.
  - **A CODEPOINT IS ACCEPTED AS WELL AS A CHARACTER** (`0x20`, `U+0020`,
    `32`), and that is not a convenience: a space cannot be passed as an
    argument through any shell here, and a space is exactly what you
    compare a suspected-blank glyph against.

- **AN ATLAS IS THE 191 BAKED SLOTS, AND RING 3 DRAWS THE REST FROM A
  GLYPH CACHE.** The boundary that surprises people who have just seen a
  real TTF load. An atlas rasterizes exactly the set `tools/gen/genttf.py`
  bakes -- ASCII 32-126 plus Latin-1 0xA0-0xFF (`font_ttf.h`'s
  `FONT_TTF_GLYPH_COUNT`) -- so a face's other ~3,000 glyphs are not in
  it, and the kernel console draws anything outside the set as `?`. That
  set is deliberate: it is what makes an atlas a DROP-IN for a baked
  variant everywhere from `gfx_draw_char()` to a client's own glyph
  indexing. **Do not "fix" it by widening the atlas alone**: the slot
  order is ABI, shared through `WIN_REQ_FONT`, so a client built against
  the old count indexes into the wrong glyph rather than failing. In ring
  3 a character past U+00FF is drawn by `ui/ugfx_glyph.c`'s per-process
  cache (the font's `.ttf`, then the fallback list's faces, then a box) -- that is
  the way past the ceiling, not a bigger atlas.

  (A ring-3 PRIVATE font has the same 191 slots -- `PRIV_SLOTS` in
  `ugfx.c` -- and records its file, so characters past them take the
  cache path too.)

- **A STEP IS A GRAPHEME CLUSTER, AND A CLUSTER IS ONE VALUE:
  `ugfx_text_decode()` returns a code point (TAGGED `UGFX_CP_EMOJI`/
  `UGFX_CP_TEXT` by a selector, COMPOSED when "e" U+0301 has a precomposed
  form) or a `UGFX_CP_CLUSTER` token; a grid that keeps cells makes one
  with `ugfx_cluster_token()`.** The clusters are UAX #29's
  (`api/kgrapheme.h`, compiled into the kernel and libbase), so a letter
  with its accents, ❤️, a ZWJ family, a flag and a skin-toned hand are each
  one character to measure, draw, hit-test, step over and select -- in
  `ugfx_text_prev()`/`_next()`, `uui_edit`, `utext`, `uvterm` and the shared
  line editor (`klineedit.c`, whose `klineedit_cases.h` asserts it in both
  rings). Two deliberate gaps: `\r\n` stays two characters (GB3 is not
  applied) and an Indic conjunct is two (no GB9c). **A token's VALUE is past
  U+10FFFF**, so a loop that masks `UGFX_CP_VALUE` and compares with `'\n'`
  or a letter never mistakes a cluster for one; ask `ugfx_cluster_cps()`
  for its code points. Every loop that measures AND draws through
  `ugfx_text_decode()` agrees by construction; one that decodes with
  `uutf8_decode()` and calls `ugfx_cp_advance()` on a bare value draws a
  family as three people and nothing fails. **Backspace is not the reverse
  of a step** (`ugfx_text_backspace()`, `kgrapheme_backspace()`, Pango's
  rule): an emoji cluster goes whole, any other loses its last code point,
  so a decomposed accent goes and its letter stays. **A fixed grid gives a
  cluster `uwcwidth_cluster()`'s cells** -- an emoji sequence two, a
  letter's marks none -- and the terminal and the line editor's columns
  both count with it, so the caret the shell puts lands where the
  terminal drew -- in the GUI Terminal, which says so with
  `TERM_PROGRAM` (`base/uline.h`); on a kernel virtual terminal, which
  draws each code point in its own cell, the painter counts code points. **With `utext`'s `show_ws` a character that draws nothing
  TAKES ITS LABEL'S CELLS** ("ZWSP", "ESC", base/uunicode.h's
  `uunicode_abbrev()`), and a selector folded into the character before
  it adds its own ("VS16") -- `cells_at()` counts them, so the caret, a
  click and a wrap agree with what is drawn. The wrap index is keyed on
  `show_ws` and the tab width as well as the text, the width and the wrap
  mode, since each changes how many cells a character takes. The
  terminal joins a character that extends the one before it into that
  cell (`uvterm.c`'s `join_prev()`), as VTE and kitty do.

- **A GLYPH CELL IS SIZED FROM `ttf_glyph_extent()`, NEVER FROM THE
  FONT'S ASCENT ALONE.** `ttf_render_glyph()` hints by default
  (`media/ttf_hint.c`), and rounding the x-height up lifts the capitals
  with it, so a Latin-1 capital's accent reaches past the font's own
  ascent at many sizes -- by two rows at some. A cell whose top row is
  the ascent silently loses the accent's top: nothing fails, the ring of
  an Å is just gone. fontd's atlas (`font_atlas_plan()`) and
  `ugfx_font_load()` grow the cell to the hinted ink of every slot; a new
  caller that rasterizes into its own fixed cell does the same, or draws
  unhinted (`ttf_set_hinting(f, 0)`) and says why.
  `tools/hostchecks/ttf_hint_hostcheck.py` holds the extent to the ink.

- **A FONT IS A HANDLE IN RING 3 AND A CONTEXT FLAG IN RING 0.** Ring 3
  passes `const struct ugfx_font *`, and `ugfx_set_font()` returns the
  previous one so save/restore is the shortest correct thing to write;
  `uui_label` has a `font` field. Ring 0 has `gfx_set_bold()`, which
  also returns the previous value. The asymmetry is deliberate -- ring
  0's callers are a console and a handful of drawing sites, while a
  widget tree is precisely where an unrestored global goes wrong, so the
  toolkit never got a `ugfx_set_bold()`.

  **A widget's font must be selected for MEASUREMENT as well as for
  drawing.** `natural_size()` is asked by the layout, long before and
  far away from any paint, so a bold label whose font is selected only
  at paint time is measured in regular and laid out too narrow -- text
  drawn into a box sized for a different font. That is why the font
  lives on the widget rather than being something an app sets around its
  draw call, and why `uui_label` wraps BOTH halves in a push/restore.

- **THERE ARE TWO FONT TIERS, AND THE SHARED ONE CANNOT GROW TO COVER
  THE OTHER.** `ugfx_font_session(weight)` is the desktop's face, mapped
  by the server, free, shared, and it changes under a running app -- one
  face, two weights, one size, and nothing else. Anything else is the
  app's own: `ugfx_font_load()` rasterizes a `.ttf` into memory the app
  owns, with the same `ttf.c` the kernel uses, at any size or face, and
  follows no setting.

  **The two tiers size their cell differently on purpose.** The session
  font's cell is squeezed (`ascent*0.89 + descent*0.60`, `genttf.py`'s
  formula) because it IS the layout grid and a looser one makes the whole
  UI taller; it clips descenders slightly, as every fixed-cell terminal
  font does. A private font is not a grid, so it uses the FULL ascent and
  descent -- copying the squeeze there just clips a 'g' for no benefit,
  which is what it did until somebody looked at a 24px heading.

  **Do not "fix" this by teaching `WIN_REQ_FONT` to serve arbitrary
  combinations.** An atlas is NEVER FREED -- clients hold the mappings
  and nothing can ask them to let go -- so that change is really "an
  unbounded product of faces, weights and sizes in a never-evicted ring-0
  cache". See `docs/decisions.md`.

- **THERE ARE TWO FONT FAMILIES: A PROPORTIONAL ONE FOR THE INTERFACE
  AND A FIXED-CELL ONE FOR TERMINALS AND CODE.**
  `system.font.face` and `system.font.mono`, both a face name, both
  rasterized by `/bin/fontd` at the one shared `system.font.size`. GNOME
  keeps `font-name` beside `monospace-font-name` and Windows pairs its
  UI font with Consolas, for the same reason: no face is good at both
  jobs, and a grid of cells drawn in a proportional face does not line
  up.

  **A WIDGET SAYS NOTHING AND GETS THE UI FAMILY.**
  `ugfx_font_session(weight)` IS the UI family -- which is why adding
  the second one changed no existing call site -- and
  `ugfx_font_mono(weight)` is the other. Ask for mono only where a
  fixed cell is part of the MEANING: a terminal grid, a hex dump, a
  code view. Naming the unusual case is what makes a terminal silently
  drawing proportional text a visible mistake rather than an inherited
  default.

  **THE SLOT IS `family * weights + weight`, ENCODED INTO THE OLD
  NAME.** `font.0`/`font.1` still mean exactly what they meant -- the UI
  family's two weights -- and mono was added at `font.2`/`font.3`, so
  the ABI grew by addition and no client had to move.
  `FONT_SHM_SLOT()` (`abi/font_shm.h`) and `UGFX_FONT_SLOT()`
  (`ui/ugfx.h`) are the two sides of that arithmetic and must agree.
  The `family` field was APPENDED to `struct font_shm` for the same
  reason: every table in it is reached through an explicit offset, so a
  reader that predates the field computes the same addresses and simply
  never looks.

  **THE KERNEL FALLBACK HAS NO FAMILIES AND DOES NOT NEED ANY.** Its
  baked tables are monospace, so a mono slot falling back to them is
  right and a UI slot falling back to them is what every client did
  before this existed. Only the WEIGHT crosses that seam.

  **NOTHING REFUSES A PROPORTIONAL FACE IN THE MONO SLOT** -- whether
  every advance is equal is knowable only once the face is rasterized,
  which happens in fontd -- but fontd says so in its log and the
  published header carries a `monospace` flag for a client that wants
  to check.

- **BOLD IS A WEIGHT OF A FAMILY, AND A FAMILY IS A FILENAME RULE.**
  `<name>.ttf` plus an optional `<name>-bold.ttf` is ONE face, listed
  once, with both weights loaded and both mapped
  (`win_font_vaddr(weight)`). A family with no bold file still HAS a
  bold: the regular outlines are smeared (`ttf_embolden`) and every
  advance grows to match, which is what GDI does. `vera-mono` ships
  without a bold companion on purpose, so that path is exercised on
  every image rather than merely written.

  **Bold is not reliably WIDER, so do not test it that way.** On a
  monospace face a designed bold has exactly the regular advances, so a
  width probe reports a perfectly working bold as a fallback. What is
  true of every bold is more INK in the same letter -- `fontdemo.c`'s
  `glyph_ink()` reads it out of the atlas the client already has mapped.

- **KERNING IS APPLIED BY EVERY TEXT PATH, AND MEASURING MUST MATCH
  DRAWING.** `gfx_kern()`/`ugfx_kern()` give the pair adjustment, and
  every width, fit-count and draw loop in both rings applies it. A path
  that draws kerned and measures unkerned cuts a clipped string at a
  different character from the one it draws -- which is why the clipped
  ring-3 draw applies the kern ITSELF rather than leaving it to the
  one-character `ugfx_draw_string()` calls it makes (a run of one
  character has no preceding character, so its own loop always computes
  0).

  Only the legacy format-0 `kern` table is read; a GPOS-only face
  renders unkerned, on purpose (doing it properly is a shaping engine).
  `liberation-sans` and `liberation-serif` are the shipped faces that
  kern, so **a kerning check on the default monospace face passes
  vacuously** -- switch faces first.

  **The overlap trap, and it exists only in ring 0.** A glyph cell there
  is OPAQUE, so a negative kern makes the new cell's leading columns
  erase the tail of the letter just drawn ("To" lost the tip of the T's
  crossbar). `draw_glyph_kerned()` blends exactly those columns instead.
  Ring 3 needs none of it -- `ugfx_draw_char()` already skips
  fully-background pixels.

- **THE FONT CAN CHANGE UNDER A RUNNING CLIENT, AND `WIN_EV_FONT` IS
  HOW IT FINDS OUT.** A client maps the font once, at
  `ugfx_font_init()`, and caches the cell size; a face or size change
  makes every one of those numbers stale. The server broadcasts
  `WIN_EV_FONT` to every window AND to the compositor, and `uapp`
  handles it for an app that has never heard of fonts (re-map, re-run
  the layout, repaint) exactly as it handles `WIN_EV_RESIZE`. **The
  trap, which cost a debugging cycle: the compositor owns no window**,
  so a broadcast that only walks the window table reaches every client
  and misses the process that draws the chrome, the taskbar and the
  icons -- and the symptom is indistinguishable from the event never
  being delivered at all. `tell_compositor()` is a separate call, on
  purpose.

- **A FONT FACE IS NAMED BY ITS FILENAME, AND `builtin` IS NOT A
  FACE.** `/usr/share/fonts/dejavu-sans-mono.ttf` is the face
  `dejavu-sans-mono`, the same convention cursor themes use for
  directories, so listing what is available is a directory listing and
  nothing parses a font's internal `name` table. `builtin` names the
  ABSENCE of a face -- the glyphs `tools/gen/genttf.py` baked into the
  kernel image -- so "go back to the built-in font" is a value the
  setting can hold and round-trip rather than a missing key. **The
  baked font is the guaranteed fallback and is not optional**: it is
  what draws before the filesystem is mounted, on the panic path, and
  whenever a face is missing or malformed. A console that could not
  draw text until a disk font loaded could not report why the disk font
  did not load.

- **A CORNER RADIUS COMES FROM `utheme_radius(group)`, NEVER A LITERAL.**
  Five groups (`enum utheme_round`: control, popup, window, selection,
  scrollbar) from `desktop.corners` -- a preset or Custom's
  `desktop.corners_*` pixels, capped at 16. Controls draw their frame with
  `uui_control_frame()`; a selection rounds with `uui_select_radius()`.
  The value is cached; `utheme_settings_reload()` runs on WIN_EV_SETTING
  in both uapp and the WM, so an open app changes at once. **A popup that
  belongs to a control** (a dropdown's list) opens with
  `UUI_POPUP_CONTROL`, carried to the WM as `WIN_POPUP_CONTROL`, and the
  compositor cuts it at the CONTROLS radius instead of the popup one.
  Pixels, not line heights: the groups are what the user sets in pixels,
  Windows 11's own unit.

- **AN OUTLINED BUTTON AND A STRONG SELECTION ARE OPT-IN STYLES**:
  `uui_button.outlined = 1` draws a 1px border darker than the face with
  soft corners, and `uui_tree.sel_style = UUI_SEL_STRONG` fills the
  selected row in the accent with its text colour and draws no focus ring
  on it (the fill is the indicator, so a strong tree looks the same
  focused or not) -- both the look of the
  2026-09-28 Device Manager mockup, which uses them. The defaults (flat,
  pale wash) are unchanged, so no existing app moved.

- **A FIXED PIXEL GOES THROUGH `ugfx_px()`; A MEASURE FROM THE FONT
  MUST NOT.** `display.scale` reaches ring 3 twice: fontd rasterizes the
  atlas at text size x scale, so anything from `ugfx_char_h()` already
  follows, and the beacon carries the percent, so a constant -- a gap, a
  pad, a radius, a band -- is written at 100% and wrapped
  (`#define TB_GAP ugfx_px(4)`). Wrapping a font-derived value scales it
  twice. A 1 px STROKE stays 1 px (the window frame, a control's
  border). A ring-3 setting reaches no client by the kernel, so the WM
  sends `WIN_EV_FONT` itself when its `ugfx_font_recheck()` sees the
  scale move -- after fontd has republished -- re-reads the taskbar's
  height, the cursor set and the desktop's icons, and grows every normal
  window by new/old (`wm_scale_changed()`). `tools/tests/gui/scale_test.py`.

## THE SELECTED FONT IS THE PROCESS'S: A FUNCTION THAT SELECTS ONE PUTS BACK THE ONE IT FOUND.

`ugfx_set_font()` is not a widget's setting, it is the whole process's:
whatever a widget leaves selected is what the NEXT widget measures and
draws in. Help Viewer's topic widget selected its zoomed face to draw and
returned without restoring, and the magnifier zoomed the toolbar, the
tree and the status bar with it (2026-10-21) -- a bug that reads as "the
whole window zoomed" and sits nowhere near the line that caused it.

The idioms, all in the toolkit already: `was = ugfx_set_font(f); ...;
ugfx_set_font(was)`; `saved = ugfx_font_current()` and the same back; a
push helper that RETURNS the old font (`return ugfx_set_font(f)`) with the
caller restoring; or ending on `ugfx_set_font(NULL)`, the session's
regular face. Put the restore before EVERY return -- an early return
inside a draw was where it kept getting lost.

`tools/checks/check_font_state.py` fails a function in `userland/` that calls
`ugfx_set_font()` and does none of those. Setting a variable back counts
only under the toolkit's own names for a saved font (`was`, `saved`,
`prev`, `prior`, `old`, `orig`, `restore`): `f = font_for(...)` then
`ugfx_set_font(f)` is the selection, which is the bug. The waiver,
`font-ok: <whose job the restore is>`, is for a helper its callers
bracket, or a screensaver that owns the whole screen. `--positive-control`
takes the restores out of the widget that shipped the bug and checks that
it is refused.

## A STRING IS UTF-8: STEP IT BY CHARACTER, AND EVERY INDEX IS A BYTE OFFSET ON A CHARACTER BOUNDARY.

Since UTF-8 step 1 (`docs/design/utf8-design.md`) every ring-3 `char *` is
UTF-8, decoded where it is drawn or edited. A byte that starts no valid
sequence is ONE character, drawn as its Latin-1 letter -- so text from
before UTF-8 draws as it did -- and never U+FFFD. Three things follow:

- **Step with `ugfx_text_decode()`, `ugfx_text_next()` and
  `ugfx_text_prev()`, never `i + 1`**, and measure or draw the
  codepoint (`ugfx_cp_advance()`, `ugfx_draw_cp()`).
  `ugfx_char_advance()`/`ugfx_draw_char()` take one byte as Latin-1 --
  right for `'n'`, wrong for `s[i]`, which draws `ż` as `Å¼`.
  `tools/checks/check_text_loops.py` fails the build on that shape.
- **Every index the text calls take or return is a BYTE offset**, on a
  boundary: `ugfx_text_width_n(s, n)` is the first `n` bytes,
  `ugfx_text_fit_chars()` returns bytes. A cut for a buffer goes through
  `uutf8_cut()` (`base/uutf8.h`), or the last character is split and its
  lead byte draws as a stray letter.
- **A font with its own 0x7F-0x9F cells is a CODE-PAGE font** (w16's
  Windows-1252) and is decoded one byte per character
  (`ugfx_font_codepage()`). Text drawn in it must already be in that
  code page; convert at the edge, as w16's clipboard does.

The clipboard follows the same rule: `uclip_set_text()` stores UTF-8,
re-encoding a stray Latin-1 byte as its letter, and an edge that needs
another encoding converts at its own border (w16 to Windows-1252, VNC to
Latin-1). The Terminal takes it as it is: since step 2 its cells hold
characters and the shell's line editor reads UTF-8.

## CHROME IS MEASURED IN THE INTERFACE FACE, EVEN INSIDE A DOCUMENT'S

- **Every toolkit size is font-derived from the CURRENT face** -- bar
  heights, the scrollbar strip, the splitter's band. Code that runs with
  a document face selected (Notepad's `doc_font()`) must measure the
  chrome in the interface face (Notepad's `IN_UI_FONT`), or the drawing
  and the hit-testing disagree by a few pixels: Notepad's text started
  4 px low and its thumb was cut to 1 px under the splitter.

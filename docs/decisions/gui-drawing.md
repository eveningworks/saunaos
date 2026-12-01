# Decisions: GUI: drawing, text, images and themes

Rasterising, fonts and text measurement, image codecs, colours, themes and effects.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## Angles are measured in turns, not radians

`kernel/lib/fixed.c`'s `fx_sin()`/`fx_cos()` take an angle where
`FX_ONE` is one FULL rotation, not `2*pi` radians and not 360 degrees.

Three reasons, in order of how much they matter here:

- **Wrapping is free.** A rotation counter that just increments forever
  wraps correctly on its own, because the units and the fixed-point
  representation agree. In radians, wrapping means a modulo against an
  irrational constant, done in fixed point, every frame.
- **The quarter angles are EXACT.** `fx_sin(FX_ONE/4)` is exactly
  `FX_ONE`. A radian API cannot promise that -- `pi/2` is not
  representable, so the answer is 0.9999-something, and every test of
  the trig has to carry a tolerance instead of an equality.
- **Pi never enters the code.** In a fixed-point path its only possible
  contribution is rounding error.

The cost is that a caller thinking in degrees converts (`deg * FX_ONE /
360`), which is one multiply and reads fine. Callers here think in
rotations anyway -- "a quarter turn per second" is the natural way to
say what an animation does.

See `kernel/lib/geom_test.c`'s first three tests, which are equalities
rather than tolerances precisely because of this choice.

## The geometry rasteriser draws through a callback, not into a framebuffer

`kernel/lib/geom.c` never touches memory that looks like a screen. Its
entire output interface is:

    struct geom_target { void (*plot)(void*, int, int, uint32_t, uint8_t); void *ctx; };

The obvious alternative -- take a surface pointer, a stride and a format
-- would be faster (no indirect call per pixel) and is what a real
graphics stack does at the bottom. It was rejected because it forces the
module to know about pixel formats, clipping and address spaces, and
each of those has more than one answer here:

- `gfx.c` plots into the kernel's framebuffer, routing opaque pixels to
  `gfx_put_pixel()` and partial ones to `gfx_blend_pixel()`.
- A ring-3 app plots into its own window surface, in a different address
  space, through `userland/libs/ui/ugfx.c`.
- `uui_canvas` wraps that again to CLIP -- which is the case that
  justifies the design on its own, see the next entry.
- `kernel/lib/geom_test.c` plots into an array and asserts on
  coordinates, with no framebuffer, no window and no display driver
  involved at all. That test file could not exist against a
  surface-pointer API without faking a surface.

The per-pixel indirect call is a real cost. At the sizes this OS draws
-- a few thousand pixels per shape per frame -- it is not a measurable
one, and it buys four callers that would otherwise be four copies.

## The default font size is a one-line change, and that is the point

`kernel/drivers/gfx.c`'s `cur_font_size` has moved three times now
(16x32 -> 11x22 -> FONT_SIZE_18 -> FONT_SIZE_14), each time because
there was more real UI on screen than the previous default had been
chosen against.

It stays a one-liner because every layout in the system is
font-DERIVED, not font-assuming: window sizes come from each app's
`default_size()` (called at open time with the active font), chrome
heights from `gfx_char_h()`, the desktop's column pitch from
`gfx_char_w()`, the Start menu's row height and origin from both. The
14pt change was verified by running the full GUI regression suite --
82 checks across 7 tools -- unchanged, and all of it passed.

The exception is worth knowing, because it has now cost three
re-measurements: HARDCODED PIXEL CONSTANTS IN TEST TOOLS do not
reflow. `tools/lib/gui_flow.py`'s `TASKBAR_H`/`ITEM_H` are calibrated
numbers, and a stale one doesn't fail loudly -- it clicks the wrong
row. That is the standing argument for
`DebugConsole.menu_row(label)`/`gui menu --json`, which ask the kernel
where things actually are, over any constant a tool writes down.

## `gfx_draw_string()` doesn't clip to a width -- callers that need that do their own

`gfx_draw_string()` (`kernel/drivers/gfx.c`) takes no width parameter at
all -- it draws every character it's given, one `gfx_char_w()` cell at a
time, and only stops at a real newline or the end of the string.
Whatever clipping happens is `gfx_put_pixel()`'s ordinary
screen/window-bounds check, not anything aware of a caller's intended
box. `widget_textfield_draw()` (`apps/widgets.h`/`.c`) used to have a
doc comment claiming text longer than the field was "simply clipped the
same way every other text-drawing call in this codebase already is" --
that was never true, there's no such clipping to inherit, and a long
filename actually drew straight past the field's border into whatever
was next to it (a real user-reported bug, caught from a screenshot).
Fixed by having `widget_textfield_draw()` compute its own visible
character count from `w` and slice `tf->buf` before ever calling
`gfx_draw_string()`, sliding the visible window to keep the cursor in
view while the field is active. The lesson recorded at the time was:
`gfx_draw_string()` will not save you, budget the width yourself.

**That lesson did not hold, and the fix is now a function.** The very
next caller to draw text into a fixed box -- the Control Panel's applet
labels -- hit the identical bug, rendering `Date & TSystem Info`, in a
file written days after this entry existed. A rule that has to be
remembered at every call site is one that will be forgotten at some call
site, so the budgeting now has somewhere to live:
`gfx_draw_string_clipped(x, y, max_w, ...)` draws bounded and returns
whether the string fitted, and `gfx_text_width()`/`gfx_text_fit_chars()`
are the measurement half for callers doing their own windowing.
`gfx_draw_string()` itself is unchanged -- clipping it would alter every
existing caller -- so the guidance is now "use the clipped variant for a
fixed box" rather than "remember to do this by hand".

`gfx_text_width()` also pays a later debt: Milestone 21 (proportional
font metrics) lists exactly that function as something it needs, and
every `k_strlen(s) * gfx_char_w()` open-coded at a call site is a place
that silently breaks when a glyph stops being one cell wide. See
the git history.

**Same lesson, vertical axis:** a follow-up report caught the field's
height having the exact same problem one axis over -- `apps/notepad.c`
sized the field's row height to precisely `gfx_char_h()`, so the
glyphs' own opaque background painted flush against (and visually
erased) the border pixels on any row with a character. Budgeting width
isn't enough on its own; a fixed-box text widget needs real margin on
*both* axes, not just clipping on the one that happened to get bug
reports first. Fixed with a small `ROW_VPAD` constant reserving actual
vertical slack. See the commit that added it.

## An empty clip rect draws nothing -- it is not gfx_clear_clip_rect()

`gfx_set_clip_rect()` with a non-positive w/h sets an EMPTY clip: every
pixel write is rejected until the clip is changed or cleared. It used to
do the opposite -- treat non-positive as "clear the clip", full screen
drawable -- while `gfx.h` described that same case as "(nothing draws)".
The one caller that can produce an empty rect
(`userland/apps/system/toywm/wm_render.c`'s `clip_to_window_content()`, intersecting a
window's content with the frame's damage box) was written against the
words, not the behaviour, so a frame whose damage grazed a window's
border without reaching its content handed that app's `on_draw()` an
UNCLIPPED screen. That was the damage sweep's long-standing "20 px"
violation (the resize grip buried by a clock-tick frame) and the
intermittent 76k-px resize one; the recorded known-issue's own probe
detail turned out to be wrong, a fresh reminder to measure before
fixing. The rule worth keeping: the two states are different operations
on purpose -- `gfx_clear_clip_rect()` is the only way to remove the
clip, and a computed rectangle with nothing in it must clip everything
out, for the same reason a formatter that can't fit writes nothing.
See the commit that added it for the full diagnosis.

## Text is MEASURED now, not multiplied -- one advance chokepoint per ring

Every string width in this OS used to be `length * cell_width`, which
was true because every glyph was one fixed cell wide. With a
proportional face loadable from `/usr/share/fonts` it stopped being
true, and the interesting part is how small the change turned out to be:
`gfx_char_advance(c)` in the kernel and `ugfx_char_advance(c)` in ring
3, with `gfx_text_width()`, `gfx_text_fit_chars()`,
`gfx_draw_string()`, `gfx_draw_string_clipped()` and their `ugfx` peers
all rebuilt on them.

**Nothing else had to change, and that is the payoff of a rule this repo
already had.** `gfx.h` has told callers for a long time to ask
`gfx_text_width()` rather than writing `k_strlen(s) * gfx_char_w()`
themselves, and `gfx_test.c` exists specifically to pin those
chokepoints down "while every answer is still obvious, so the migration
has something that fails when it breaks them". Widgets that obeyed the
rule needed no edit at all; the migration was four functions in each
ring rather than every call site in the toolkit. This is the strongest
evidence the project has that a chokepoint added before it is needed
pays for itself.

**Drawing a glyph and advancing past it are now two different widths.**
`gfx_draw_char()` still paints the WHOLE cell, background included,
because that is the contract the console depends on -- a character
replacing a wider one must leave nothing behind. String drawing paints
only the glyph's advance instead, so a proportional face does not lay
down a cell's worth of background past the last letter and over whatever
the caller drew beside it.

**The console stays fixed-cell on purpose.** A terminal is monospace by
definition -- `fbcon` and the Windows console both are -- so a
proportional face gets a cell as wide as its WIDEST advance and the
console draws in it. Text in the console is then loosely spaced rather
than overlapping, which is the correct failure: ugly, and correct.

**Advances reach ring 3 in the font mapping, not in a second message.**
`WIN_REQ_FONT` already maps the glyph data; the advance table sits
immediately after it in the same allocation, and the request returns its
offset in `mods` (0 meaning "no advances -- every cell is `a` wide",
which is unambiguous because the glyph data always starts the mapping).
A separate request would have been a second thing a client could forget
to make, and a client that forgot would silently go back to multiplying.

## Fonts are TWO TIERS: a shared session font, and one an app rasterizes itself

A widget can now ask for a font -- a weight, a size, a face -- and the
answer comes from one of two places that deliberately do not resemble
each other.

**Tier 1, the session font.** The desktop's active face, in regular and
bold, rasterized once by `kernel/drivers/font_face.c` and mapped
read-only into every client by `WIN_REQ_FONT`. Free to a client, shared
between all of them, and it moves under them when `fontface`/`fontsize`
change (`WIN_EV_FONT`). This is the tier that makes every window's text
identical to the desktop's *by construction* rather than by each app
being careful, which is the property the request was built for.

**Tier 2, a private font.** An app opens a `.ttf` itself and rasterizes
it into its own heap (`ugfx_font_load`), at any size and any face. It
costs that app its memory and its rasterization time, nothing else can
see it, and no setting moves it.

**Why not one of them.** The obvious design is to extend tier 1 until it
covers everything: let `WIN_REQ_FONT` name a `(face, weight, px)` triple
and hand back a mapping. That fails on a property of this kernel rather
than on taste. **An atlas is never freed** -- clients hold long-lived
read-only mappings and there is no way to ask them to let go, which is
the hazard the poison-page fix (978ebf7) exists for -- so the cache is
bounded and refuses rather than evicting. A per-widget font is exactly
the workload that turns "8 sizes anyone tried" into an unbounded product
of faces, weights and sizes, in a cache that can only grow. Serving that
properly means refcounting mappings across processes, in ring 0, over
data parsed from untrusted files. The cost is real and the benefit is
sharing that almost nothing would use.

The opposite extreme -- delete tier 1, every client rasterizes
everything, which is exactly what Wayland does -- fails for two reasons
that are specific to this OS. The console and the panic path need glyphs
in ring 0 *before any process exists*, so the kernel keeps a rasterizer
whatever clients do. And "all text matches the desktop's setting" stops
being a fact and becomes something every app must honour separately.

So: the shared tier stays, bounded at two atlases (the two weights of
one face at one size), and anything it cannot express is the app's own
problem to solve with the same `ttf.c` -- which already compiled into
`libuapp.a` for exactly this, one commit earlier, with
`userland/tests/ttf_test.c` proving the link.

**The two tiers measure their CELL differently, and that is deliberate.**
`font_face.c` squeezes the session font's cell to
`ascent*0.89 + descent*0.60`, copying `tools/gen/genttf.py`, and is right to:
that cell IS the layout grid. `gfx_char_h()` sets console rows, window
chrome and every font-derived measurement on the machine, so a looser
cell makes the whole UI taller and stops matching the baked metrics. The
price is the slight descender clipping every fixed-cell terminal font
accepts.

A private font is not a grid -- it is a run of text one app draws,
measured by nothing else -- so `ugfx_font_load()` uses the font's full
ascent and descent. Paying the squeeze there buys nothing and costs a
visibly flat 'g': at 24px in `liberation-sans` it removes 2.03px of a
5.09px descender, which is most of the tail. The formula was copied from
the kernel side when the private tier was written, which is exactly the
kind of inheritance to check rather than assume.

**One handle for both.** `struct ugfx_font` is either kind and a widget
never asks which. That is what lets a heading start out as the session's
bold weight and later become 24px Liberation without the widget
changing, and it is why the private tier needed no new widget API at
all.

## A weight is not a size, and that is why both are mapped at once

`fontsize` re-maps in place: the machine is at one size, and a size
change means every client re-asks and gets the new atlas at the same
address. Bold cannot work that way -- a widget picks a weight *per run
of text*, so regular and bold have to be readable at the same instant.

Hence `win_font_vaddr(weight)`: `WIN_FONT_VADDR` plus a 4 MiB stride,
two slots, both mapped for the life of the client. 4 MiB because that is
`font_face.c`'s entire atlas cache budget, so no single atlas can
overrun its slot; the gap below `WIN_COMPOSITOR_BASE` is 256 MiB and
address space costs nothing here.

**The weight rides in `window`,** which is the one field `WIN_REQ_FONT`
never used -- a font belongs to the session, not to a window, and the
ABI comment already said so. Widening `struct win_request_msg` for it
would have put four more bytes on the path of every request including
`WIN_REQ_PRESENT`, the hot path.

## Bold prefers a real file and falls back to smearing the regular one

A face is a family: `dejavu-sans-mono.ttf` plus an optional
`dejavu-sans-mono-bold.ttf`, paired by FILENAME and listed once. Where
the bold file exists it is loaded and rasterized like any other face --
real letterforms, real metrics.

Where it does not, the regular outlines are rasterized and thickened
(`ttf_embolden`), and every advance grows by the smear width so the next
letter does not lap onto the last column of the one before it. **This is
what GDI does** when a family has no bold face, and what Cairo and
DirectWrite fall back to. It is visibly worse than a designed bold,
especially at small sizes where the smear closes a counter.

The alternative -- "a family with no bold file has no bold" -- was
rejected because the failure is silent: bold would draw as regular, a
heading would be identical to its body text, and nothing would say why.
A worse bold that is visibly bold beats a correct-looking one that is
not there. `vera-mono` ships deliberately without a bold companion so
this path is exercised on every image rather than merely written.

Pairing by filename rather than by the font's own `name`/`OS/2` tables
is the same call the face name already makes. fontconfig and DirectWrite
read the metadata because they must cope with whatever a user has
installed; this directory is small and seeded by the build.

## Kerning is baked into the atlas as a DENSE matrix, in slot space

`ttf.c` reads the legacy format-0 horizontal `kern` subtable, and
`font_face.c` evaluates every pair in the 101-glyph set at build time
into a `count x count` array of signed pixels appended to the atlas.

**Dense, not the sorted pair list the file itself uses.** 101x101 is
10 KB against an atlas that is 14 KB at 14px and ~640 KB at 64px, and
the lookup is on a path that runs once per character drawn -- in two
rings, in measuring and in drawing. A sorted list would save a few KB
and put a binary search in the inner loop of every string measurement.
Dense also makes the layout UNCONDITIONAL, which is what lets a client
DERIVE the kern offset (`win_font_kern_offset()`) instead of being told
it, and so needs no new ABI field.

**In SLOT space, not glyph ids**, because a client has no `cmap` -- it
has an atlas and an index. That also means the matrix is meaningless
outside its own atlas, which is correct: it is scaled to that size.

**GPOS first, the old table second (since 2026-11-18).** The matrix is
filled by `ttf_kern_units()`, which reads a face's GPOS PairPos lookups for
Latin and falls back to the format-0 `kern` table, so a GPOS-only face is
kerned too. A pair with a character OUTSIDE the atlas (Greek, Cyrillic) is
kerned by glyph id at draw time ("Grapheme clusters, pair kerning and emoji
sequences" below); the matrix stays for the pairs it can answer, the same
numbers by construction. `dejavu-sans-mono` has no kerning at all (it is
monospace, so kerning it would be wrong).

**The trap, and it only exists in ring 0.** A glyph cell there is
OPAQUE -- every pixel is written, background included, which is what
lets the console overwrite a character in place. A negative kern moves
the pen left, so the new cell's leading columns sit on the previous
glyph's last ones and painting background there erases the tail of the
letter just drawn ("To" lost the right tip of the T's crossbar, which
reads as a rasterizer bug rather than a spacing one).
`draw_glyph_kerned()` blends exactly those columns over the framebuffer
instead. Ring 3 needs none of this: `ugfx_draw_char()` already skips
fully-background pixels.

## A selected font face was never BUILT unless /etc had a size key

`font_face_select()` loads and validates a `.ttf`; the atlas that makes
it drawable comes from `gfx_set_font_px()`. `font_config_init()` called
the first and then returned early when `/etc/saunaos.conf` had no
`font_size` key -- so a machine with a `font_face` key, or with the
compiled-in default, had a face **active and unbuilt**. `fontface`
reported it by name while every glyph on screen came from the baked
tables.

**Why it survived a green suite for a whole feature's lifetime.** A
missing size key is the state of a freshly formatted disk and of no
developer's image: the key persists once anything writes it, and every
check in `tools/tests/sweep/font_test.py` set a size before measuring. So the bug
was invisible everywhere except the one configuration a user actually
boots into. What it cost was the entire runtime-font feature on a fresh
image -- proportional advances, kerning and both weights all silently
fell back to the baked font, and the way it finally surfaced was "bold
looks exactly like regular".

The fix applies the size already in effect when there is no key, so a
selected face is always a drawn face. The check lives in
`font_test.py` and runs FIRST, before anything sets a face or a size,
because every later check repairs the state it is looking for. **It
cannot be a KTEST**: the font KTESTs that would run before it build an
atlas and restore it, so the invariant already holds by the time one
could assert it, and such a test passes on the broken build.

The general shape, which is the part worth keeping: **a "choose" step
and an "apply" step that can silently disagree.** Whenever a setting has
both, the invariant to assert is that a chosen thing is an applied
thing -- not that the key was read.

## A central theme object splits palette (colours) from metrics (sizes), Qt's QPalette + QStyle

The ring-3 toolkit's "theme" was a handful of fixed colour MACROS
(`UTHEME_TEXT` = `ugfx_rgb(20,20,20)`) plus per-app `PAD`/`GAP` constants
and per-widget hardcoded sizes. No single place owned appearance, so a
dark mode or a user accent colour would have meant editing all 81
`UTHEME_*` call sites and every spacing constant. `userland/libs/ui/utheme.{h,c}`
makes it one live `struct utheme`.

**Why palette and metrics are split.** They change on different axes. A
palette does not move when the font size does, but a checkbox box or a
row's padding must -- so colours are struct fields (`utheme_current()`)
and metrics are FUNCTIONS of `ugfx_char_h()` (`utheme_pad/gap/indicator/
control_h`), which track `font_size` live with no rebuild. That is
exactly Qt's `QPalette` (colour roles) vs `QStyle` (pixel metrics), and
GTK's colours vs style properties. Rolling them into one struct would
have forced a rebuild-on-font-change for the colours too, for nothing.

**Why the `UTHEME_*` macros became accessors rather than a new API.**
They are redefined from `ugfx_rgb()` calls to `utheme_current()->role`,
so every existing site is theme-driven with no edit. This is only safe
because `ugfx_rgb()` is a FUNCTION -- the macros were already runtime
expressions, never usable in a file-scope static initialiser, so nothing
depended on them folding to a constant. Had any been a compile-time
constant, this would have had to be a mechanical migration of every site
instead. Checked before relying on it.

**Why the default values are apps/theme.h's, unchanged.** The whole
first step is a PURE REFACTOR with no visual change -- verified by the
full GUI suite staying green, since colours are used by every tool. Doing
it before any variant exists is the point: a dark mode is then a
`utheme_set()` swap that a green baseline can be diffed against, not a
change tangled up with the mechanism that enables it. See
`docs/roadmap/roadmap.md`'s "Theme switching" for what a variant still needs
(`WIN_EV_THEME` to tell live clients, a dark value per role).

## An image decoder is a RING-3 LIBRARY, and the kernel never sees a JPEG

The obvious place for a JPEG decoder in this project is beside
`userland/libs/media/ttf.c`: both parse a complicated file format, both feed
something drawn, and the font parser is already in ring 0 with every
read bounds-checked. Putting the image decoder there would have been
consistent, and it would have been wrong.

**What real systems do.** Linux has no image decoder in the kernel at
all -- its only in-kernel image is the boot logo, an UNCOMPRESSED PPM
converted to a C array at build time, precisely so nothing has to parse
anything. Windows keeps codecs in WIC, a USER-MODE pluggable codec
framework, and moved even font parsing out of the kernel into
`fontdrvhost` after a decade of GDI CVEs. Under Wayland the compositor
never parses an image format: a client hands it a buffer of pixels, and
KWin and Mutter decode a wallpaper in the shell process through Qt or
GdkPixbuf.

**Why SaunaOS follows rather than differs, when it deliberately differs
for fonts.** The font parser is in ring 0 because the CONSOLE needs
glyphs before any process exists -- a machine that cannot draw text
until a disk font has loaded cannot report why the disk font did not
load. Nothing in ring 0 needs an image. The desktop is a ring-3 process
now, so the one component that wants a decoded picture can simply call
`uimg_load()` itself. So the kernel gained no parser, no attack surface
and no syscall, and a malformed JPEG can at worst kill the one process
that opened it.

The concrete shape: `userland/libs/media/uimg.c` + `uimg_jpeg.c`, in
`libuapp.a`, used by `/bin/imginfo`, Image Viewer and the desktop. The
kernel is not involved anywhere.

## The codec table is a REGISTRY, with one row, on purpose

`uimg.c` dispatches on a table of `struct uimg_codec` -- probe by magic
bytes, then info/decode -- while exactly one format exists. A single
`if (looks_like_jpeg)` would have been shorter.

It is a table because this is the shape every system that ever gained a
second image format converged on (WIC's codec registry, GdkPixbuf's
loaders, Qt's image plugins) and because this project already has the
pattern and has been bitten by not applying it: `display_driver`,
`block_device`, `clocksource` and `syscall_table.c` are all registries,
and `tools/checks/check_dispatch.py` exists because `syscall.c` grew to 37
`else if`s with nothing noticing. Adding PNG or QOI is now a file and a
row rather than a second mechanism beside the first.

**The probe decides what a file is, not its extension.** Image Viewer
lists a directory by reading the first sixteen bytes of each file, so a
JPEG named `.dat` is offered and a text file named `photo.jpg` is not.
Every real image library sniffs, for the same reason: an extension is a
hint typed by a person.

## A refusal is a RESULT: `-ENOTSUP` and `-EINVAL` are different answers

The decoder returns `-ENOTSUP` for a progressive JPEG, arithmetic
coding, 12-bit samples or CMYK, and `-EINVAL` for a file that is
malformed or truncated -- with a sentence in `uimg_last_error()` either
way, which is libjpeg's `jpeg_error_mgr` message in effect.

Collapsing the two into "it failed" would be a lie about whose fault it
is. A progressive JPEG is a perfectly good file that this build cannot
show; telling a user it is corrupt sends them to re-export a file that
was never broken. It also makes the refusals testable as behaviour:
`/tests/uimg_test` asserts the exact code, so a decoder that answered
"broken" to everything would fail, where a test asking only whether it
failed would pass it.

Progressive is the one worth naming twice. It is common on the web, and
it needs a genuinely different decoder -- coefficients arrive across
many scans and cannot be inverse-transformed until the last one -- so
half-implementing it would produce a plausible, wrong picture, which is
the failure mode this project refuses everywhere else too.

## Chroma is upsampled with libjpeg's triangle filter, and the reason is testability as much as quality

The first version replicated chroma samples when expanding a 4:2:0
image back to full resolution: each stored sample painted a 2x2 block.
That is the obvious implementation and it is visibly wrong -- a
saturated edge gains a two-pixel staircase, because the colour step
lands on a block boundary rather than on the edge.

It was replaced with the TRIANGLE FILTER libjpeg calls "fancy
upsampling" (3/4 of the nearer stored sample plus 1/4 of the next, in
each axis), matching libjpeg's arithmetic rather than merely being
equivalent to it. Two things came out of that, and the second is the
one worth recording:

- The picture is what every other viewer shows.
- **The disagreement with libjpeg dropped from 70 to 3 per channel**,
  which is what makes `tools/hostchecks/uimg_hostcheck.py` a real test. A
  tolerance of 70 accepts a decoder with a genuinely wrong IDCT; a
  tolerance of 3 does not. The residual 3 is not slack either -- two
  conforming IDCT implementations are ALLOWED to differ, since the JPEG
  spec fixes the transform and not the arithmetic.

The 4:2:2 case is written out separately from the 4:2:0 one even though
the general form covers it, because libjpeg's `h2v1` path rounds
differently by one LSB, and that one unit is the difference between
agreeing to 3 and agreeing to 4.

## The decoder is checked against libjpeg, in three places, and each covers what the others cannot

A decoder tested against its own output is self-consistent, and so is a
decoder with a wrong round constant -- the same trap
`docs/roadmap/roadmap-details.md` records for the encryption milestone. So
every check here compares against libjpeg:

- **`tools/hostchecks/uimg_hostcheck.py`** compiles `uimg_jpeg.c` with the host gcc
  and runs ~180 generated images through both. This is the BREADTH: a
  JPEG decoder's bugs live in the combinations of subsampling, quality
  and dimensions, which is a sweep of hundreds of files rather than the
  handful anyone would commit.
- **`/tests/uimg_test`** runs nine committed vectors in RING 3, on this
  heap, in a real process -- the gap `/tests/klineedit_test` and
  `/tests/ttf_test` exist for. It says nothing new about the algorithm
  and everything about SaunaOS.
- **`tools/tests/gui/imgview_test.py`** compares the FRAMEBUFFER against libjpeg's
  decode of the same file. `aurora.jpg` is 1280x720 and so is the
  screen, so the default wallpaper is a pixel-for-pixel comparison with
  nothing resampled in between; its control is that the same samples
  must NOT match the other wallpaper.

## QOI is the second codec, and icons are why

The codec table's first extra row could have been PNG -- the format
anyone can produce -- and it is QOI instead. What forced the choice was
what an ICON needs, which is not what a photograph needs:

- **An alpha channel.** An icon is a rounded tile on transparency; it
  has to sit on a wallpaper. JPEG has no transparency at all, so an icon
  decoded from one arrives in an opaque rectangle.
- **Lossless edges.** At 48 pixels an icon is almost entirely edge, and
  a DCT rings around edges. The artefacts a photograph hides are exactly
  what a flat-colour pictogram shows.

Given those, QOI over PNG came down to cost and to testability. QOI is
one page of specification -- six chunk types, a 64-entry running hash,
no entropy coder -- which is ~150 lines here. PNG needs inflate before
it needs anything else, and inflate deserves a testing pass of its own
rather than arriving as a prerequisite of icons; it stays on the
roadmap, where its real argument is written down (any PNG from anywhere
just works).

The second half is that QOI is LOSSLESS, so the vectors compare
EXACTLY. JPEG's have to allow 3 per channel, which is the level two
conforming IDCTs may differ by -- a real tolerance, but one that a
subtly wrong decoder can hide inside. A tolerance of 0 cannot be hidden
inside.

**Nothing in this repo writes a QOI file.** Pillow encodes the icons and
the vectors, and Pillow's own decoder is the reference. That matters
more here than it did for JPEG: QOI is simple enough that writing an
encoder would have been easy, and then a misread chunk type would
round-trip perfectly through the matching bug -- self-consistent and
wrong, the failure this project keeps naming.

## An icon is a NAME, and the letter tile stayed as the fallback

`Icon=notepad` names an icon; `/usr/share/icons/notepad.qoi` is where
the lookup finds it. That is freedesktop's rule (a `.desktop` file names
an icon, the theme resolves it) and it is the third time this project
has made the same call: a font face is a filename in
`/usr/share/fonts`, a cursor theme is a directory in
`/usr/share/cursors`. Naming a PATH in the entry would have made every
entry carry a directory that only one component knows.

**A one-character `Icon=` is still a letter**, drawn in a tile exactly as
before, and a name whose file is missing falls back to it. That is what
let eleven entries keep working while the artwork was being drawn, and
it is why **Crash Test deliberately ships with no icon file**: the
fallback then runs on every boot rather than only in a test that
remembers to ask. `data/fonts/` plays the same trick, shipping
`vera-mono` with no bold companion so the synthesized-bold path is
exercised.

The cost, stated: an icon has to be IN that directory. A picture
elsewhere on the disk cannot be an app's icon without being copied in,
the same limit the wallpaper setting has.

## Icons are cached decoded-and-scaled, and the cache is what makes them affordable

`icon_get(name, size)` returns a borrowed pointer to an image decoded
from disk and resampled to that exact size, kept until the `.desktop`
entries reload. The desktop repaints its icon grid on every damage
event -- a mouse move, a window closing, a menu opening -- and decoding
eleven files and resampling each 64->48 on every one of those would be
milliseconds per frame spent producing the previous frame's pixels.

Two things fall out of it being a cache rather than a loader:

- **A missing file is cached as a negative result.** Crash Test has no
  icon; without remembering that, every repaint would attempt an open
  and log a failure, which is both slow and a log nobody can read.
- **The whole cache is dropped when the entries reload**, rather than
  entries being evicted individually. That is the one moment new artwork
  can have appeared, and an LRU here would be a policy with no
  measurement behind it. `gui icons` reports the count so a test can
  assert the cache IS a cache -- "the icon is drawn" says nothing about
  how often it was decoded.

## Window corners are rounded by blending over the saved backdrop, not by a mask the compositor has to understand

The maintainer asked for subtle rounded corners on windows that are
not maximized (2026-09-02). KDE Plasma and Windows 11 both do this,
and both square the corners of a maximized window; Plasma does it in
the decoration plugin and DWM in the compositor, and either way the
compositor knows the window's shape.

SaunaOS's compositor does not, and deliberately. The obvious design is
a per-window shape mask consulted by damage tracking, hit testing and
the blit; that is Wayland's `wl_surface.set_opaque_region` and X11's
SHAPE extension, and it touches every path that thinks a window is a
rectangle. What was built instead leans on one property this
compositor keeps: it paints back to front, and what a window above
covers is subtracted from the windows below only where it is OPAQUE --
its rect LESS its four r x r corner squares (see "A window is drawn
only where it can be seen"). So whatever is beneath a corner, desktop
or window, is painted this frame and on the surface the moment a
window starts to paint. (Until 2026-10-04 there was no occlusion
culling at all and this held trivially; a cull that treated a rounded
window as its full rect would leave last frame's pixels under every
corner.) The
renderer copies those few pixels aside, lets the window paint its
rectangle, then blends them back by a quarter-disc's coverage. No
other code learns that a corner is transparent. Hit testing stays
rectangular, which is also what Plasma and DWM do -- a click in the
corner is the window's.

The cost is honest: four small squares saved and blended per window
per frame, a few hundred pixel operations at a five-pixel radius, and
`CORNER_MAX_R` caps the static buffer. The one path that must not
change is `wm_render_cursor_move()`'s save-under, which never repaints
windows and therefore never sees a corner.

The radius is font-derived (`ugfx_char_h() / 2`, 8 px at the default
font, Plasma's) because every other chrome measurement here is -- a
third, the tab strip's radius, shipped first and the maintainer read
it as still square -- and hard pixels were
rejected for the same reason the title buttons are discs: at this size
an aliased arc reads as a staircase.

## A face is lit by two geom helpers, and the face list stays the caller's

`geom.h`'s 3D section says it is not an engine -- no matrices, no
faces, no depth buffer -- and Shapes' shaded cube (2026-09-09) is the
first thing that could have argued otherwise. What it needed was a
polygon fill, a face normal and a Lambert shade; what it did NOT need
was for geom to know what a face is.

**What real renderers do.** Flat shading with back-face culling is the
whole of a Quake-era software renderer's lighting for a convex solid:
one cross product per face, one dot with the light, and no sort at all,
because on a convex body the faces that face away are exactly the ones
that are hidden. A mesh type (vertices + faces + per-face colour +
`draw_mesh()`) is what every small 3D library grows next, and then a
depth buffer, and then clipping planes.

**What SaunaOS does.** `geom_fill_polygon()` is the roadmap's polygon
fill, even-odd and sampled at PIXEL CENTRES so two faces sharing an
edge tile with no seam and no double coverage -- a square from (10,10)
to (20,20) covers the same 100 pixels a rect fill would. `geom_face_
normal3()` and `geom_shade()` are the two sums a caller's own face list
needs; both scale by the largest component before anything is
multiplied, because the cross product of two 160-unit edges is already
past Q16.16. The FACE LIST, the winding, the culling test and the
painter's order stay in the app, and that is the line: geom answers a
geometric question about three points, it never walks a model. Declined:
a `geom_mesh` drawn by one call (the engine geom.h refuses, and its
first caller is a demo), and lighting inside `gfxdemo.c` alone (the
cross product and the overflow are exactly what a second 3D caller
would re-derive wrong).

The one convention it adds is the winding rule, stated in `geom.h`:
with x right, y down and z away from the eye, a face wound clockwise on
screen has a normal pointing away, so a model winds its faces so the
normals point OUT and tests visibility against the eye. Gouraud was
declined for the cube specifically -- averaging a corner's three face
normals smooths the one thing a cube has, its edges.

## Two font families, and why the slot is the old name plus arithmetic

The interface and a terminal want different faces. That is not a matter
of taste: a terminal is a GRID, and a grid drawn in a proportional face
does not line up. Every system that has both keeps both -- GNOME's
`font-name` beside `monospace-font-name`, Windows' UI font beside
Consolas, macOS's system font beside SF Mono.

SaunaOS had one, `system.font.face`, and it had to be monospace because
the Terminal used it. So the whole desktop looked like a terminal, and
the fix was never "pick a nicer face" -- it was that one setting could
not express the requirement.

**A WIDGET SAYS NOTHING AND GETS THE UI FAMILY.** The alternative was
`ugfx_font_session(family, weight)` at all 31 existing call sites, every
one of them a widget, every one of them saying `UI`. That was rejected:
it is 31 mechanical edits that prevent no bug. The case worth catching
is a TERMINAL silently drawing proportional text, and what catches that
is having to NAME `ugfx_font_mono()` -- the unusual requirement is the
one that gets spelled out. A widget inheriting the interface font is
the right default and reads better unqualified.

**THE SLOT IS `family * weights + weight`, ENCODED INTO THE EXISTING
ONE-NUMBER SHM NAME.** `FONT_SHM_NAME_FMT` was `"font.%d"` indexed by
weight; it is now indexed by slot, which leaves `font.0`/`font.1`
meaning precisely what they meant and adds the monospace family at
`font.2`/`font.3`. The ABI grew by addition rather than by a second
field and a new name format, so nothing that reads a font had to change
to keep working.

**`family` WAS APPENDED TO `struct font_shm`, NOT INSERTED.** Every
table in that object is reached through an explicit byte offset
(`glyph_off`, `adv_off`, `kern_off`) -- the header says so, and says
why -- so a reader built before the field computes the same addresses
and never looks at it. Inserting it beside `weight`, which is where it
belongs by meaning, would have shifted `cell_w` onwards and handed such
a reader plausible garbage metrics. Meaning lost to compatibility, and
the comment beside the field records that it was a choice.

**NOTHING REFUSES A PROPORTIONAL FACE IN THE MONOSPACE SLOT.** Whether
every advance is equal is knowable only after rasterizing, which
happens in ring 3; the setting's `apply` is in ring 0 and can validate
existence and nothing more -- the same honest limit `system.font.face`
already had. fontd logs it instead, and the published header carries a
`monospace` flag, so the condition is reportable rather than silent.

**Both defaults are the same face today**, so a machine that has never
been configured looks exactly as it did. This change adds the ability
to differ; choosing to is separate, and reversible in one setting.

## The text measurement functions are their own translation unit

`ugfx_text_width`, `_width_n`, `_fit_chars`, `_index_at_x`, `_next` and
`_prev` are in `userland/libs/ui/ugfx_text.c` rather than in `ugfx.c` with
the rest of the drawing. They are the only text functions that touch no
font state and no surface: they stand entirely on `ugfx_char_advance()`
and `ugfx_kern()`, which stay with the atlas.

That is what makes them compilable on the host, and the reason it was
worth a file. This is the arithmetic that decides where a caret sits and
which character a click selects, and it is arithmetic whose errors are
invisible on a monospace face -- `n * char_w` and a real measurement are
the same number, so every one of ~23 wrong sites looked correct for as
long as the interface face was `dejavu-sans-mono`.
`tools/hostchecks/ugfx_text_hostcheck.py` compiles these two files against a
synthetic face where `i` is 3px and `W` is 20 and sweeps ~4,400 checks,
including the round trip that the x a character is DRAWN at hit-tests
back to that character. None of that is reachable from a screenshot,
and a guest test could only ever sample a few strings.

**Kerning is why a slice must be measured on the slice.** It is counted
between adjacent characters, before the advance of the second, so the
width of `str[start..i]` is not the difference of two offsets into the
whole string -- an offset includes a kern pair that drawing the slice on
its own never applies. `uui_textbox` measures the exact buffer it draws
for this reason, and `ugfx_text_width_n` documents it, because the
faster-looking version (one subtraction instead of a walk) is wrong by a
pixel or two per scroll step and would be reintroduced by anyone
optimising it.

## Inflate is a library, and PNG stopped being write-only

PNG arrived here able to write and not read (the entry below records
why), and `uimg_decode()` answered `-ENOTSUP`. The decoder landed once
there was a reason to build inflate properly, and the question worth
recording is where inflate went.

**It is a library because it has two real callers, not because a
library is tidier.** `userland/libs/base/uinflate.c` serves the PNG codec and
`/bin/wget`'s gzip `Content-Encoding`; the deflate COMPRESSOR moved
there out of `uimg_png.c` at the same time, so one module owns both
directions and there is one place to test them. Had PNG stayed the only
caller it would have belonged inside the codec, which is where it sat
while it was write-only.

**It is ring 3 only, and the obvious-looking precedent does not
apply.** Linux carries `lib/zlib_inflate/` in the kernel -- but to
decompress its own kernel image and initrd. SaunaOS compresses neither,
so there is no ring-0 caller, and compiling it twice would be the
speculative generality this project's conventions warn against. The
file names nothing kernel-side, so the day a compressed module exists it
is a move rather than a rewrite.

**THE INPUT IS ONE CONTIGUOUS BUFFER AND THE OUTPUT IS A CALLBACK.**
This is the load-bearing decision. zlib's own interface streams both
ways, which is why its decoder is a state machine that can suspend
mid-symbol, mid-match and mid-block -- a dozen resume points whose bugs
appear only on input split at a particular byte. Consuming from one
buffer makes the decoder a straight loop, and emitting through a
callback means nothing needs the decompressed size in advance. The cost
is real and worth stating: a caller holds the whole compressed input.
For PNG that changed nothing (the IDAT chunks are concatenated before
inflating either way); for an HTTP body it is the compressed size,
which is what asking for gzip bought.

That cost is also why `wget` buffers a gzipped body and streams a plain
one -- the uncompressed path still goes straight to the sink.

**What the decoder refuses is as deliberate as what it reads.** 8-bit,
every colour type including palette, plus tRNS, not interlaced. The two
left out -- sub-byte and 16-bit depths, and Adam7 -- are where PNG
decoders go subtly wrong, and both are rare now. They are `-ENOTSUP`
rather than `-EINVAL` for the reason `uimg_jpeg.c` refuses progressive
that way: an app can say "this build cannot show 16-bit PNGs" instead of
calling a perfectly good file corrupt.

**SUPERSEDED 2026-10-12 for both**: the Web Browser met them on real
sites (optimised palette PNGs are often 1/2/4-bit), so the decoder reads
every depth and Adam7 now, and `tools/hostchecks/uimg_codec_hostcheck.py` checks
each -- the risk named above is answered by the check, not by refusing.

## PNG is written here and not read, and that is an honest state

**SUPERSEDED the same day, by the entry above: PNG reads now.** Kept
because the reasoning for shipping a write-only codec is still the
reasoning for the next format that arrives write-first, and because the
deflate half of it is unchanged.

`uimg.h`'s codec table now has an `encode` slot, and the PNG row fills
it while leaving `decode` NULL. That asymmetry is deliberate rather than
unfinished work waiting to be tidied.

PNG exists here for pictures that LEAVE the machine -- a host, a
browser, a bug report -- and reading one needs inflate, which is a
separate piece of work with its own testing pass. QOI covers everything
that stays: the Image Viewer already decodes it, it is lossless, and on
flat UI content it is smaller than PNG anyway. So the screenshot tools
default to QOI and offer PNG, and `uimg_decode()` answers `-ENOTSUP`
with a sentence saying this build writes the format and cannot read it.

That is a different answer from `-EINVAL`, and the distinction is the
reason `-ENOTSUP` exists in this library: an app can say "this build
cannot show PNGs" instead of calling a perfectly good file corrupt.

**The deflate is fixed-Huffman LZ77, and stored blocks were the trap.** A
spec-legal PNG can be written with uncompressed deflate blocks in about
thirty lines, and a 1920x1080 screenshot then weighs 6.2 MB -- which is
a minute per capture over the TFTP link this exists to serve. A desktop
is mostly flat colour, so a greedy match finder takes the same shot to a
few hundred KB, and that is what makes the bare-metal path usable at
all.

**Both encoders are checked by foreign decoders, never by ours.** An
encoder tested against this repo's own decoder passes whenever the two
share a mistake, and the two mistakes an image encoder actually makes
are exactly that shape: a QOI index table updated on the wrong chunk, or
a Huffman code packed least-significant-bit-first. Both produce a file
that round-trips perfectly here and that nothing else in the world can
open. `tools/hostchecks/uimg_codec_hostcheck.py` opens everything with Pillow and
additionally inflates each PNG with Python's `zlib`; the guest test
keeps the round trip only for what the host harness cannot see, which is
the encoders running in ring 3 on the machine that ships.

## Exif orientation is applied by the DECODER, not by whoever is showing the picture

A photograph shot in portrait is stored as the sensor read it, with a
tag saying how the camera was held. Somebody has to act on that tag, and
the two real answers disagree: libjpeg deliberately does NOT, handing
the caller markers and letting it decide, and GdkPixbuf makes it a
separate `gdk_pixbuf_apply_embedded_orientation()` call. Qt's
QImageReader has `setAutoTransform()`, off by default for source
compatibility and turned on by essentially every application that uses
it.

SaunaOS applies it in `uimg_jpeg.c`, because the library-versus-
application argument does not transfer. libjpeg and GdkPixbuf have
thousands of callers they cannot see, some of which genuinely want the
stored pixels; `uimg.h` has a handful in this tree, every one of which
is showing a picture to a person. An app that has to ask is an app that
will forget, and the failure is silent -- a sideways photograph looks
like a photograph. Browsers reached the same conclusion when CSS
`image-orientation: from-image` became the default.

Two consequences worth knowing. `uimg_info()` reports the size as it
will be SHOWN, dimensions swapped for the four orientations that
transpose, because the stored size is not a fact about the picture and a
caller sizing a window wants the one it will draw. And the transform
happens AS THE PIXELS ARE WRITTEN, inside the emit loop, rather than by
rotating a finished buffer: the second buffer for a 16-megapixel photo
is 64 MB, and the placement costs an index calculation.

## The JPEG encoder has no quality knob, and one integer is not worth an options struct

`uimg_encode()` takes an image and a format name. QOI and PNG need
nothing else; JPEG obviously could use a quality, and the obvious move
is to add an options struct so it can have one.

It has a constant instead (`J_ENC_QUALITY`, 85 -- libjpeg's default is
75 and every export dialog's is 85-92; 85 is where a photograph stops
ringing on a hard edge at normal viewing size). The bar this project
applies to adding API is a SECOND REAL CALLER, not a plausible one, and
there is one caller that writes a JPEG at all. An options struct that
exists to carry a single integer changes every call site in the tree,
makes the two formats that need no options carry a parameter they
ignore, and has to be designed now for knobs nobody has asked for --
subsampling, optimised tables, progressive output.

The knob should arrive when something needs to VARY it. A photo editor
with a save dialog is the case that forces it; a screenshot tool is not,
because it wants one answer and this is the answer.

## The greys are a ladder with the page in the middle, macOS/Windows 10 spacing, not Plasma's

The default palette's neutral rungs, brightest first: `field_bg` (a
text box, a list) sits well above the page; `panel_bg` is the page an
app clears its window to; `bar_bg` (menu bar, status bar), `control_bg`
(a button face, a scrollbar track) and `window_bg` (the frame fill,
the tab-strip and scroll-view ground) are each a step BELOW the page;
`tab_rest` a step below those. A field is the thing that reads as
raised; chrome and faces read as recessed.

**Why the page moved down.** The page had been 245 against a 255
field -- a ten-level fill delta, weaker than any shipping light theme
(Plasma 239/252, Windows 10 240/255, macOS 236/255) -- and the
maintainer read a text box as barely a box. The ground is 236 now, the
macOS value, with every rung below it moved by about the same amount
so the ordering is unchanged.

**Why faces stay DARKER than the page rather than flipping to Plasma's
shape.** Plasma and Windows 11 draw a button lighter than its window
and give it an outline; this toolkit's buttons are flat fills with no
outline, so a lighter face would need a border drawn on every button
to keep its edge, and every button on the desktop would change
character for a change that was asked of the ground. macOS and
Windows 10 keep the face a step below the window, which is the shape
already here, so the fix moved the rungs and kept the shape.

**Why the change was a ladder edit and not one number.** Four widgets
had copied a rung as a literal: `uui_label` and `uui_slider` carried
their own 245, `uui_menubar` and `uui_statusbar` their own 235, and
the disabled wash blended toward a literal 235. Moving `panel_bg`
alone left labels as lighter boxes on every page and the menu bar
level with the page. Those default to `UUI_COLOR_UNSET` and resolve
at draw now, the bars through a `bar_bg` role that did not exist
because nothing had needed it to -- two callers made it one.

## Shadows are a cached corner tile and a falloff table, drawn under the window, and part of its damage

Every toplevel casts a drop shadow (`userland/apps/system/toywm/wm_shadow.c`): larger
and darker when focused, smaller when not, none when maximized or
fullscreen; every popup -- a Toykit menu, the context menu, the Start
menu, a tray flyout -- casts a small one. `desktop.shadows` turns them
all off.

**Why no blur.** Mutter renders one blurred rounded rect per size class
and 9-slices it; Plasma ships a tile set. Neither blurs per frame, and a
software compositor with a 7 ms full frame on the laptop cannot afford
to either. (Frosted glass does blur live now, but only its own rects, at
half resolution and cached -- "Transparency is glass the compositor
paints" below.) Here the falloff past an edge is a quadratic table and each
corner a tile of `(radius + corner radius)^2` alphas computed once per
kind from the signed distance to the arc, mirrored to the four corners.
A shadow costs a perimeter band of blends and no square roots per
frame. Under TCG that band was measured at ~12 ms a damage-limited
frame for a 510x379 window; the laptop figure is the one that matters
and is what `gui compositor` reports.

**Why it is drawn BEFORE the window, not composited after.** The
rounded corners are cut by `corners_save()`/`corners_round()`, which
save what is beneath the corner and blend it back through the arc. With
the shadow already in the scene, what is beneath is shadow, so the cut
reveals a shadowed corner rather than bare desktop. Drawing the shadow
after the window would need a second pass under the arcs.

**Why the focused shadow differs.** Mutter, DWM and macOS all draw the
active window's shadow larger and darker; it says which window is up
without reading a title bar, which matters most when the title bars are
the same colour. Plasma's default strength is 50%, which is the
focused alpha here; the inactive one is smaller and lighter as Plasma's
inactive shadow is.

**Why the shadow is part of the damage rect.** A shadow is pixels
outside the window's rect, so the invariant `docs/gui-guidelines.md`
calls "the damage invariant" now reaches `wm_shadow_margin()` past the
frame. Rather than pad at each of the ~30 sites by hand, the sites that
damage a WINDOW's rect call `wm_damage_window_rect()`, which pads; the
ones that damage part of a window (a title bar) or something else (the
drag outline) do not. `window_intersects_damage()` grows the same way,
so a damage box that touches only a shadow still repaints the window
that casts it. `tools/tests/manual/damage_sweep.py` ran clean over 43 interactions
with the shadows on and its positive control still fired.

**Why overlapping shadows take the darkest, not the product.** Each
shadow used to blend over whatever was beneath it, so N windows stacked
exactly (eleven Notepads opened from Crash Reports, all at the
remembered geometry) darkened the band around them to (1-a)^N -- a solid
black ring. An occluder over an occluder casts no extra shade, so a
pixel's shadow is now the largest alpha any shadow asked of it since an
opaque paint last covered it: a byte per screen pixel in `wm_shadow.c`,
cleared by every opaque paint (`wm_shadow_cover()`, and implicitly by
`wm_shadow_draw()` over the rect whose body comes next). Cascaded
windows benefit too, where three or four edges met. The cost is 2 MiB at
1080p and a memset of each painted window rect per frame.
`tools/tests/gui/shadow_test.py` stacks three windows and requires one window's
shadow.

**Why the radii are line heights.** Plasma's medium shadow is about a
title bar tall at the default font; a fixed pixel radius would be right
at exactly one font size (`docs/gui-guidelines.md`, "Size everything
from the font").

## Transparency is glass the compositor paints: three kinds, a client marks its region, and the blur is cached by what is under it

Settings > Appearance > Transparency (`desktop.transparency*`) makes the taskbar, Start, every menu and --
by choice -- windows see-through. `userland/apps/system/toywm/wm_glass.c` paints it;
`userland/libs/ui/ugfx_blur.c` blurs.

**What real systems do.** Windows 11 has two materials: **Acrylic**, a
live blur of whatever is behind plus a tint, on Start, the taskbar,
menus and flyouts; and **Mica**, the WALLPAPER blurred once and sampled,
on window backgrounds -- cheap because nothing behind a window is ever
read. Its whole UI is one switch, "Transparency effects". Windows 7's
Aero blurred live, with a "colour intensity" slider. KDE splits it in
two: the **Blur** effect blurs behind a surface that asks
(`org_kde_kwin_blur`; Wayland's newer `ext-background-effect-v1`), and
**Translucency** sets whole-window opacity per category (inactive,
moving, menus). picom on X11 reads `_NET_WM_WINDOW_OPACITY`, has
`inactive-opacity` and a blur. In every one the CLIENT names the region
and the COMPOSITOR owns the effect.

**SaunaOS follows that split, and offers all three looks (Clear,
Frosted, Wallpaper), chosen PER SURFACE -- taskbar, Start, menus,
windows -- ** because each is a different trade:
Clear is a straight blend, nearly free, and text behind it stays sharp
enough to compete; Frosted is Acrylic; Wallpaper is Mica, and shows no
window that is under the glass. Whole-window opacity (none, title bars
only, inactive windows, all, and while dragging) is KWin's Translucency,
applied by the compositor: it keeps what was beneath the window, draws
the window, and lays the saved pixels back over it -- blurred first when
the window glass is Frosted, the wallpaper instead when it is Wallpaper.
One kind for everything was the first cut; a per-surface choice was asked
for once it could be seen, and costs one setting each.

**Why a client MARKS its glass rather than drawing with alpha.** Client
buffers are XRGB, and every ugfx primitive writes the top byte as zero.
A real alpha channel would make every widget's fill and every glyph
premultiply against an unknown backdrop, in every app. Instead a popup
opened with `WIN_POPUP_GLASS` fills its ground with `colour | 0xFF000000`
and the compositor shows glass tinted that colour there; a compositor
with transparency off -- or one that has never heard of the flag --
shows the colour, so the client marks whether or not glass is on. The
cost is that text on a marked ground is opaque, its edges blended
against the tint, which shows as a faint fringe at a low opacity.

**Why the blur is affordable after "Why no blur" (the shadows entry).**
That entry is about the SHADOWS, which still cost no blur per frame; it
held because a full blur per frame on a 7 ms software frame was out of
reach. Three things made a live blur fit: it covers only glass rects; a
wide one runs at HALF RESOLUTION and is upsampled bilinearly (KWin's
dual-Kawase blur leans on the same fact: a blurred picture has no detail
to keep), with the column passes walking rows so they do not miss the
cache; and **each rect's blur is cached, keyed by a hash of the scene
under it**. Most frames that repaint a frosted rect change nothing
beneath it -- the Start menu's caret blinks, a row lights, the clock
ticks -- so the copy is reused, and a WM surface keeps its FINISHED
ground beside it (tint and Start's lighter column included), so an
unchanged frame is one copy. The scene is still repainted under the rect
every time; that is what makes the hash a measurement rather than a
guess. Measured under KVM at 1280x720, a damage-limited frame with Start
open: 1.9 ms off, 3.2 ms Clear, 3.3 ms Wallpaper, 3.4 ms Frosted -- the
first Frosted cut was 11.8 ms (46 ms worst), half resolution brought it
to 10.9, the blur cache to 5.1 and the ground cache to 3.4. On the ASUS
at 1080p, before the ground cache: 4.4 ms off, 7.4 Clear and Wallpaper,
14.6 Frosted.

**Why a glass surface casts a HOLLOW shadow.** `wm_shadow_draw()` shades
under the edges of its own casting rect -- a band a corner radius deep --
because an opaque body painted over it. Through Clear glass at 40% that
band read as a dark outline round the floating taskbar and along the top
of a glass title bar (Frosted smeared it, Wallpaper never shows it);
`wm_shadow_draw_hollow()` leaves the body alone but for its corner
boxes, which the rounded cut reveals.

**Why frosted glass is part of its rect's damage.** A blurred pixel reads
its neighbours, so a damage box touching part of a frosted rect would
blur pixels this frame never repainted -- a previous frame's, perhaps
already glass. `wm_render_frame()` grows the box over every frosted rect
it touches first. Clear and Wallpaper are per-pixel and need nothing.
`tools/tests/gui/glass_test.py` runs under the damage verifier, and dropping the
growth turns it red.

**Why it is off by default.** Every GUI tool probes colours on an opaque
desktop, and the cost on the laptop's 1080p panel is unmeasured.
Windows ships it on; flipping the default is one line in
`data/etc/settings.d/desktop.transparency` once that number exists.

## Window animations are ghosts: one snapshot, scaled and faded, in place of the window

A toplevel opens by scaling in from 92% while fading in, closes by
scaling out while fading, minimizes by shrinking into its taskbar
button and comes back from it -- 150 ms, ease-out, `userland/apps/system/toywm/wm_anim.c`.
`desktop.animations` turns them off. Maximize and restore-from-maximize
are not animated yet.

**Why a snapshot and not the live window.** DWM and KWin animate a
window's TEXTURE: the compositor already holds every window as one, so
scaling and fading it is a transform. Here a window is painted
procedurally into one back buffer -- chrome by `draw_window_chrome()`,
content by a blit -- and there is no per-window layer to transform.
Rendering the window once into a buffer of its own
(`wm_render_window_into()`, which points `wm_surface()` at that buffer
for the duration) gives it the texture DWM has for free, and every
animation is then the same operation: `ugfx_blit_scaled_alpha()` of
that buffer at a tweened rect and alpha. It also makes the ghost
INDEPENDENT of the window: a client that has exited still shrinks away,
because the ghost owns its pixels and `windows[]` can compact under it.

**Why the live window is hidden while its ghost runs.** An open or a
restore has a live window at the destination and a ghost on the way
there; drawing both would show the window pop in at full size under a
fading ghost. `wm_anim_hides()` keeps the window out of the scene until
the ghost lands, identified by (pid, window id) rather than by index,
since indices move.

**Why the starters run BEFORE the state changes.** The snapshot reads
the window's buffers and geometry as they are; `on_window_destroyed()`
unmaps the buffers a line later, and a minimize is skipped by the
scene the frame after. So every site calls the starter first. The open
animation starts at the FIRST PRESENT rather than at creation, for the
same reason: at creation there is nothing to snapshot.

**Why nearest-neighbour scaling and a constant alpha.** The ghost is on
screen for 150 ms; a bilinear filter would cost a multiply-add per
channel per pixel for a difference nobody sees in nine frames. The
source's own alpha byte is ignored: a window has none.

**Why the frames come from the WM loop's wait.** The loop parks up to
100 ms waiting for input; a ghost in flight caps that at
`WM_ANIM_FRAME_MS` and `wm_anim_step()` sets `redraw_pending` while it
moves, so the compositor runs at ~60 Hz only while something animates.
It is the same shape the toolkit uses for smooth scrolling.

**Why `gui state` reports `anims`.** Fifty GUI tools compare settled
frames. A frame captured mid-ghost is neither the before nor the after,
so `DebugConsole.settle()` waits for `anims` to reach zero exactly as it
waits for `pending` -- without it the suite would flake on every open.

## ugfx's fills anti-alias by default, as Cairo's and Direct2D's do

`ugfx_fill_circle()`, `_ellipse()` and `_polygon()` blend their edge
pixels by coverage for every caller (`userland/libs/ui/ugfx_fill.c`); there
is no flag. Until 2026-10-01 they were geom's aliased fills, and three
things drawn in one afternoon -- a play button, a speaker, a generated
cover -- were each called out as jagged on sight.

What the others do decided it. Cairo and Direct2D anti-alias every fill
unless told not to; Qt makes it a per-painter hint that nearly every
widget turns on; GDI and X11 core drawing never did, and look it. A
per-surface switch (Qt's shape) was the alternative: it leaves every
existing caller as it was until someone remembers, which is the failure
being fixed. The footprint was kept -- an integer point is a pixel's
centre and a circle reaches r + 1/2 -- so switching changed edges and
nothing else.

THE EXCEPTION IS A MESH: faces that share an edge each blend it half
way and the ground shows through. `uui_canvas` (Shapes, the teapot)
therefore still fills through `geom_fill_*` and its pixel-centre rule,
and lines keep their per-call `GEOM_AA`. Coverage is sixteen
sub-scanlines with exact horizontal spans in 1/256 px, a span's whole
pixels through a difference array; `tools/hostchecks/ugfx_fill_hostcheck.py`
holds it to Pillow at 64x.

## Every menu is one card, Windows 11's, and the compositor cuts a popup's corners

Chosen from mockups (2026-10-01) over Plasma's soft-accent menus and a
dark shell matching the taskbar, and applied to EVERY menu -- an app's
menu bar and right-click menus as well as the desktop's, the window
menu and the taskbar's. They are all `uui_menubar` already, so one
restyle reaches all of them, and the WM's context menu dropped the
panel colours it used to paint over the widget's: before this the
desktop's menu and an app's were two designs drawn by one widget.

**The card**: a ground a step lighter than the chrome, a hairline,
corners rounded at five-eighths of the line height, a shadow that
follows them but stays below the top edge, as before. **The rows** are
twice the line height plus air, with hover a
rounded pill inset from the edge; a row may carry an icon tinted by the
ACTION ROLE of what it does -- the colour the command bars already
give the same verbs -- and its key, right-aligned and dimmed. A file's
verbs can be a **command strip** across the top (Explorer's context
menu since Windows 11), and the hovered button names itself in a tip
inside the card, since a tooltip of its own would need a surface and a
timer the widget has neither of.

**A popup surface is painted SQUARE and the compositor rounds it**, as
it already rounds a window: it saves what is under the corners before
compositing the surface and cuts the arc after, reading the ring's
colour off the surface's own top edge. The alternative -- every widget
rounding its own surface -- blends the arc against the surface's stale
buffer, because a client never sees what is behind its popup; that is
why a window's corners were the compositor's in the first place.
Reading the edge colour rather than assuming one is what lets a menu, a
dropdown list and a tooltip, each with its own hairline, share one cut.
`uui_popup_radius()` is the one number both sides use.

**The desktop's Open > is grouped by the Start menu's categories.** It
was a flat list capped at sixteen, and with twenty desktop apps it lost
Task Manager, Terminal, System Update and UI Demo off the end without a
sign. KDE's and Openbox's root menus are categories; two levels of
submenu cost the context menu one more level in its row pool, and
nothing is capped any more.

**The desktop's selection is glass.** A solid accent block hid the
wallpaper and looked like a different control from the File Manager's
soft selection; white laid over the picture with a rounded edge is
Windows 11's desktop, and the hover state the desktop never had is the
same wash, fainter. Both use `uui_glass_round_rect()`, which the
rubber band now uses too: it was an outline only because the drawing
layer once had no alpha blend.

## A CRT effect is CPU passes the APP runs, from a shared library -- not a compositor effect

The Terminal can look like a CRT (mockups and choice, 2026-10-02):
glow, scanlines, a phosphor mask, a vignette and a curved tube. Other
programs do it in the app -- cool-retro-term and Windows Terminal
(`retroTerminalEffect`) for terminals, RetroArch and DOSBox Staging
(`glshader = crt-auto`) for games -- or in the compositor, per window or
per screen (picom's window shaders, Hyprland's `screen_shader`, KWin's
effects). Here there is no GPU: every pass is CPU time on every redrawn
frame, about 13-30 ms for the Terminal's grid under KVM. In the app,
that cost is paid only when the app repaints, and a Terminal repaints on
output; in the compositor it would land in every frame the WM composes,
for every window that asked. And only the app knows what the curve moves:
a click on a curved terminal must be mapped through the warp to find its
cell (`ucrt_source_point()`), and a game wants scanlines on its SOURCE
lines, not on screen pixels, which only it can scale for. So it is a
`userland/libs/ui/` library (`ucrt.h`) an app runs over its own rect after
drawing -- shared from the start, because DOOM is the next caller.
Flicker and noise animate the window and are off in every preset.

## The CRT effect's passes are SSE2, written with GCC's vector types

`ucrt` was 3x too slow for DOOM on the ASUS (2026-10-03: Classic 28.5 ms
a frame in the 640x480 window). Compiler flags moved it under 10% --
`-O3` and auto-vectorisation do nothing for loops whose channels are
packed into one word -- so the passes were rewritten for SSE2, which
every x86-64 CPU has and ring 3 is built without forbidding (the kernel
alone is `-mno-sse`). pixman, the compositing library under cairo and
the X server, has exactly these loops (blend, scale, bilinear) and
carries SSE2 versions of them beside its C ones; that is the shape
followed. **Written with GCC's vector types** (`vector_size`,
`__builtin_convertvector`, `__builtin_shufflevector`) rather than
`<emmintrin.h>`: the intrinsics header pulls `<mm_malloc.h>` and the C
library into a freestanding build, and the vector types say the
arithmetic in C operators. The one operation they cannot express,
SSE2's multiply-high, is the builtin `__builtin_ia32_pmulhuw128`. No
scalar fallback is kept, because SaunaOS is x86-64 only; the
straightforward integer arithmetic lives instead as the MODEL in
`tools/hostchecks/ucrt_hostcheck.py`, which the vector code must match within 1
per channel. Result on the ASUS: 8.4 ms, 58 fps in the window.

## BMP and GIF fill the format's gaps the way browsers do, and an animation is one canvas

Both decoders (2026-10-06) meet places where the file format says less
than it seems to, and each gap is filled with what Chromium and Firefox
do rather than what Pillow or GDI does -- browsers are where a person
has seen these files, so they are what "looks right" means.

- **A GIF's canvas starts transparent, and disposal 2 clears to
  transparent**, not to the logical screen's background colour. The 89a
  spec names the background colour; no browser has painted it in
  decades, and painting it would put an opaque box behind every
  animated sticker. Pillow agrees whenever the file has a transparent
  index, which is where the host check compares against it.
- **NETSCAPE2.0's loop count is repetitions**: N plays N+1 times, 0
  forever, no block once. ImageMagick's `-loop 3` writes 2, which only
  makes sense read that way.
- **A delay of 0 or 10 ms is 100 ms** (`uimg_anim_next()`), the browsers'
  clamp: such a file never chose a speed, and obeying it spins.
- **An RLE BMP pixel the stream skips is transparent** (GDI paints
  palette entry 0, a guess about intent), and **an alpha mask that is
  zero everywhere means opaque** -- a writer that never filled the byte.
  One non-zero alpha anywhere and every value is taken as written.
- **A mask channel narrower than 8 bits is widened by repeating its
  bits** (5-bit 31 is 255), as Chromium and libpng's sBIT do. Pillow
  rounds down and ImageMagick rounds or shifts; the three differ by one
  for 5- and 6-bit channels, and ImageMagick's 4-bit white is 240.

**An animation is an iterator over ONE canvas** (`struct uimg_anim`,
GdkPixbufAnimationIter's shape), not WIC's list of frames: a 300-frame
GIF costs one picture of memory, and each `next()` composites a frame
the way the file says. `uimg_decode()` is frame 0 of the same walk, so
every caller that wants a still -- thumbnails, the wallpaper, cover art
-- is unchanged, and a still opened as an animation is one frame, so a
caller never asks which it has. Image Viewer drives it from the window
timer, re-armed with each frame's own delay (`uapp_set_tick()`), so a
still costs the viewer nothing it did not already pay.

**A file is read up to its last whole frame**: a missing trailer or a
broken block after a complete frame ends the animation there; the same
before any frame, or a frame whose data ends before its pixels, is
`-EINVAL`. That is cutting at a block boundary, not guessing at pixels.

## The command bar's icons are a thin outline set, drawn by a supersampled pen

**Chosen 2026-10-06 by the maintainer, from mockups** (filled blocks,
thin outline, heavier outline, two-tone): Windows 11 Fluent's thin
rounded outline, for the WHOLE command bar and navigation row -- New,
Cut, Copy, Paste, Rename, Delete, Sort, View, More, the details pane,
Back/Forward/Up/Refresh, the view switch and the Recycle Bin's verbs --
so one bar is one style. The `tb-*` files are shared, so every app that
uses them follows.

**They stay SYMBOLIC** (one colour, tinted by the action roles), which
rules out Breeze's multi-coloured glyphs: a two-colour icon cannot be
tinted. **Pillow has no anti-aliased stroke**, so `tools/gen/gen_icons.py`'s
`_Pen` draws on a 24-unit grid at four times the 64-pixel master --
lines with a disc at every joint, so any corner is round -- and shrinks
it. The stroke is a little heavier than Fluent's 1.5 units because the
icon is resampled twice (to the master, then to the bar), and 1.5 came
out faint on a real frame. No new tool dependency: an SVG rasteriser
would have been the obvious way, and none is required to build.

## Corners are five theme groups in pixels, and scrollbars show always by default

On 2026-10-11 the maintainer found the dropdown's rounding too much,
asked for scrollbars that stay visible, then for "a setting for rounding
for different widgets" that is "a little bit more hidden". Picked from
mockups: a preset plus five groups, default Small, in Desktop >
Appearance behind Advanced; and an always-visible bar as a setting that
defaults to Always.

**What real systems do.** Windows 11 hard-codes its radii in pixels
(8 for windows and flyouts, 4 for controls and list selection) and lets
nobody change them; its "Always show scrollbars" (Accessibility >
Visual effects) is the one switch, off by default. macOS has "Show
scroll bars: Automatically / When scrolling / Always". Plasma's Breeze
radius is in the style plugin's code; GTK themes set `border-radius` per
CSS node, so a theme has one value per kind of thing. SaunaOS takes
GTK's shape -- one value per GROUP -- and Windows' numbers as the
default, and exposes the groups as Windows does not.

**Groups, not per widget.** Controls, Popups and menus, Windows,
Selection, Scrollbars: what a person sees as "the same kind of corner".
A per-widget table would be twenty rows nobody tunes; one global radius
would make windows and check boxes the same size of curve, which no
system does. A dropdown's open list follows CONTROLS, not Popups, because
it reads as the box unfolding (`WIN_POPUP_CONTROL` tells the compositor).

**Pixels, not line heights.** The old window radius was half the line
height and the popup's five-eighths of it; the groups are what the user
sets, and a setting in "fractions of a line" is unreadable. A bigger
interface font no longer rounds more -- Windows' radii do not grow with
text size either.

**Always shows the wide shape at rest; hover only darkens the thumb.**
The geometry no longer moves under the pointer, so nothing reflows and
the thumb is a fixed target; Automatically keeps the 2026-10-04 overlay
behaviour for anyone who preferred it. The bar sits flush with its
strip's far edge -- an inset left a column that a whole-widget focus
ring filled only while the selection was off-screen, which read as a
gap that came and went with scrolling.

## A theme is a bundle of colour roles, a few code-drawn frame styles and the settings it carries -- not artwork

Asked for "a proper theming system", three scopes were mocked up
(2026-10-12): A, colour schemes only; B, a GLOBAL theme -- every colour
role, a handful of frame styles drawn in code, and the desktop settings it
applies; C, artwork visual styles drawn from nine-slice images. The
maintainer chose B, with C on the roadmap ("Artwork visual styles").

KDE's Global Theme and Windows' `.theme` are the shape copied: a theme is
a bundle, and applying it WRITES ordinary settings (the wallpaper, the
corners, the taskbar's colour), each still changeable on its own
afterwards -- so a theme never becomes a second place a setting lives.
`config set desktop.theme` alone changes the palette and the frame and
leaves those settings be, Windows' split between a `.theme` file and the
registry values it writes. Artwork (KDE's Aurorae, Windows' `.msstyles`)
was deferred because it is a second drawing path through every widget,
and because broken artwork breaks drawing rather than colours -- the
reason Windows only loads signed styles.

**Widgets resolve colours at draw time and apps store ROLE REFERENCES**
(`UUI_ROLE()`), so a switch needs no restart and no new event: every
process already re-reads its appearance settings on `WIN_EV_SETTING`. A
local theme in `/etc/themes` wins over a shipped one of the same stem,
`/etc` over `/usr` as everywhere, and a shipped theme is never written
over -- the editor's first Save on one is a Save as.

Making one is in two places, as chosen: System Settings' Theme page is
the gallery (pick, Save as new, Import, Delete), and Customize... opens
the Theme Editor, whose preview draws the theme being edited without
touching the desktop until Apply. Both draw a theme with one widget,
`uui_themepreview`.

## The pixel loops are one table per CPU tier, chosen once, and every tier draws the same bytes

**Decision.** The loops under the glass and the blends live in
`userland/libs/ui/ugfx_pix.h`: a table of row-level operations (box passes,
2x resample, mix, blend) with a C implementation and an SSE2 one, and a
single pointer chosen on a process's first draw. The SIMD tier must be
**byte-identical** to C, not "within one", and
`tools/hostchecks/ugfx_pix_hostcheck.py` holds it there in `preflight.sh`.
`simd=off` (a boot word, passed to clients as `UGFX_SIMD=off`) and
`gui simd off` select C.

**What real systems do.** pixman builds an implementation chain at
startup (AVX2, SSSE3, SSE2, then generic C as the fallback that always
exists), each with fast paths for the operations it accelerates, and
`PIXMAN_DISABLE` turns a tier off; Skia's `SkOpts` and glibc's IFUNC
make the same choice once rather than per call. SaunaOS copies the
shape at the size it needs: one table, two tiers, a row per call so the
indirect call is paid per row and never per pixel.

**Why byte-identical.** The blur cache keys a rect by a hash of the
pixels it was made from (`wm_glass.c`); a tier that rounds differently
would make glass from one tier and glass from the other disagree, which
shows as a seam where two frosted rects meet and as cache misses after
a switch. It also makes the A/B honest: `gui simd off` then `auto` in
one boot changes the time and nothing else, so a `gui compositor`
difference is the loops and not what they drew. Exactness turned out
cheap: every formula has an exact 16-bit form (the box average as
multiply-high plus the low half's carry; `/255` as
`(y + 1 + (y >> 8)) >> 8`, exact for `y <= 65534`; the 2x upsample's
weights are only ever 0, 64 and 192), and the one input range that has
none -- a box sum past 16 bits, radius over 128 -- hands the call to C.
`ucrt` (2026-10-03) settled for within-one against a model; that was a
private effect with no cache, which is the difference.

**Why no SSSE3 or AVX2 tier yet.** None of these loops needs a
byte shuffle, so SSSE3 would be a second copy of the SSE2 code; SSE2
itself is part of x86-64, so the chain needs no CPUID test until AVX2,
which needs the kernel to save YMM state (XSAVE) first
(`docs/roadmap/roadmap.md`, "AVX/XSAVE support").

## Small text: our own light autohinter, blended in sRGB, grayscale only

Chosen 2026-11-16, from a canvas of real renders (`tools/dev/font_compare.py`).
Text from `ttf.c` was unhinted: below about 14 px an x-height or a
crossbar landing between rows smeared into two grey rows, visibly softer
than the baked console font FreeType had hinted offline.

**What others do.** FreeType's default for most fonts is its v40 TrueType
interpreter or its autohinter, both fitting VERTICALLY only in "light"
mode -- advances untouched, so layout does not move with the size; its
latin autohinter rounds the x-height (measured at the round letters'
overshoot) up from 3/8 px, scales the outline to match, snaps blue zones
and positions stems. DirectWrite hints vertically only too, blends at
gamma 1.8 with an "enhanced contrast" boost, and offers ClearType
subpixel rendering. macOS does no grid-fitting at all, darkens stems
instead, and dropped subpixel rendering in Mojave; Wayland only passes a
subpixel hint per output and leaves the choice to the client.

**SaunaOS hints with its own light autohinter** (`media/ttf_hint.c`, in
`ttf_render_glyph()`, so fontd's atlas, ugfx's glyph cache and private
fonts, Character Map and w16's TrueType all get it): FreeType's latin
autohinter cut down to what bounding boxes and one outline pass can say
-- blue zones from the face's own letters at `ttf_open()`, edges as flat
runs and on-curve extrema, stems that KEEP their thickness (light, not
"normal" mode), every point interpolated between the fitted rows.
`tools/hostchecks/ttf_hint_hostcheck.py` holds it to FreeType light's
rows: 95-100% of letters start and stop on the same row, against about
75% unhinted. Coverage stays blended in sRGB, and the rasterizer takes 16
sub-scanlines (32 px and under) where it took 4.

**THE LINE GROWS TO THE HINTED INK.** Rounding the x-height up lifts the
capitals with it, and a Latin-1 capital's accent then reaches past the
font's ascent; a cell sized from the ascent cut its top rows off (the
console's squeezed baked cell still does). fontd's atlas and
`ugfx_font_load()` size the cell from `ttf_glyph_extent()` over every
slot, as Windows sizes a line by usWinAscent: Liberation Sans at 14 px
keeps its 16 px line; at 10-12, 16-18, 20 and 23 px it is a pixel or two
taller.

**Not chosen:** running the font's own TrueType instructions (a stack VM
of ~200 opcodes executing hostile code, and nothing for a CFF face);
stem darkening with no grid-fitting (macOS's way: truest shapes, softest
at 9-11 px on a 96-dpi panel); linear-light blending (dark text on the
light window ground goes thin and grey even with a contrast boost --
FreeType pairs it with stem darkening for that reason); gamma 1.8 with
contrast (a little softer, not preferred on the canvas); subpixel/LCD
rendering, even as an option -- glass, blur, transparent and scaled
windows all break colour fringes, the glyph cache would triple, and
125% panels need it less.

**Left open:** a zone whose fitted row sits near half a pixel can round
the other way from FreeType (it measures zones from outline points, this
from bounding boxes), and a free stem centred within a hair of half a
pixel can land a row from where FreeType puts it -- the check's 90%/95%
bars, not 100%.

## Font fallback is an ordered list file; emoji are Twemoji's COLR layers, drawn by our own rasterizer

Chosen 2026-11-16, from a canvas of real renders. A character the
interface face lacked came from DejaVu Sans Mono or became a box: symbols,
arrows and math drew monospaced or not at all, and there was no emoji.

**What others do.** Android lists its fallback families in order in
`fonts.xml`; fontconfig ranks every installed font by how much of the text
it covers (`fc-match`); DirectWrite maps each script to a font. For emoji,
Windows' Segoe UI Emoji and Firefox's Twemoji are COLR (layers of ordinary
outlines, each one colour from a CPAL palette), Android and Linux ship
Noto Color Emoji as PNG strikes (CBDT), Apple as PNGs (sbix). All of them
pick emoji or text by Unicode's Emoji_Presentation property, overridden by
U+FE0F / U+FE0E.

**SaunaOS keeps Android's shape and Windows' emoji format.** One ordered
list, `/etc/fonts/fallback.conf` (compiled in too, for a machine or a
sandbox without it): the first face with the character draws it, and an
emoji goes to the face marked `emoji` first. The faces are Noto Sans,
Symbols 2, Symbols, Math (OFL) and Twemoji Mozilla (CC BY 4.0 artwork,
credited in About), in `/usr/share/fonts/fallback/` so the face picker
never offers them as the interface face. COLR v0 is read by `ttf.c` and
its layers filled by the same rasterizer as text, so an emoji is crisp at
any size or display scale for about 120 lines of code;
`tools/hostchecks/emoji_hostcheck.py` holds it to FreeType's own COLR
rendering (0.6/255 mean difference). Emoji_Presentation is generated from
Perl's Unicode data (`tools/gen/gen_emoji.py`), nothing fetched. The glyph
cache keys a character by its presentation, and `ugfx_text_decode()` steps
over a variation selector and tags the code point it returns, so every
loop that measures and draws through it agrees on what ❤️ is -- resolved
once in the decoder rather than in each caller, which a code review of
the first version (separate `_next` calls each caller had to remember)
showed half the callers missing.

**Not chosen:** fontconfig's coverage ranking (more code and an index to
cache, and less predictable which face draws a character); a per-script
table (DirectWrite's: needs script itemization the text path does not
have); Noto Color Emoji (10.7 MB of PNGs, a decode and a downscale, soft
at 14 px); monochrome Noto Emoji (no colour path to build, but line art
where people expect emoji); OpenMoji (CC BY-SA, and muddier at 14 px).

**Left open:** a COLR layer in the text colour draws black (Twemoji has
none). Emoji sequences -- ZWJ families, flags, skin tones, keycaps -- are
the face's GSUB ligatures, drawn as one glyph since step 5 ("Grapheme
clusters, pair kerning and emoji sequences"). The terminal's
cells tag a selector since the emoji picker's round (`uvterm_cell_cp()`).

## Grapheme clusters, pair kerning and emoji sequences -- not a shaping engine

Chosen 2026-11-18 (font round step 5) from a canvas of real renders, after
the research turned the planned step around.

**The finding.** The step was planned as "GPOS kerning and standard
ligatures". Measured on the shipped faces: **no face SaunaOS offers as the
interface font has a `liga` feature** (Liberation keeps fi/fl only in
`dlig`, which every system leaves off; DejaVu Sans Mono's `liga` is for
Arabic), and **Liberation's old `kern` table holds exactly its GPOS
kerning**, Greek and Cyrillic included. So ligatures would change nothing
on the desktop. The visible defects were elsewhere: Greek and Cyrillic sat
unkerned because the kern matrix is in ATLAS SLOT space (Latin-1 only); a
ZWJ family, a flag, a skin tone and a keycap drew as their parts; and a
decomposed accent (a Mac's NFD file names) drew as a letter beside a
floating mark.

**What others do.** Pango, DirectWrite and CoreText shape a RUN with
HarfBuzz (or their own engine) into glyphs and a cluster map; the caret
moves by grapheme cluster (ICU's BreakIterator, Pango's log attrs, UAX
#29); HarfBuzz composes a letter and its marks to the face's precomposed
glyph before shaping; an emoji sequence is the emoji face's own GSUB
ligature. Inside a ligature the caret positions are split evenly. Pango
lets Backspace delete one code point of most clusters
(`backspace_deletes_character`) but a whole emoji.

**SaunaOS takes the cluster model and the three cheap parts of shaping.**
`ugfx_text_decode()` -- the one loop every measure, draw, fit and hit-test
already went through -- returns one value per GRAPHEME CLUSTER
(`kernel/lib/kgrapheme.c`, UAX #29, compiled into the kernel and libbase
like the line editor): a code point, tagged by a selector or COMPOSED
(`base/ucompose.h`), or an interned `UGFX_CP_CLUSTER` token. Kerning is
between clusters' first characters BY GLYPH ID (`ttf_pair_kern_units()`:
GPOS PairPos for the character's script, else the `kern` table). An emoji
sequence is drawn as the emoji face's `ccmp` ligature (`ttf_ligate()`,
GSUB type 4); a cluster no face ligates draws as its parts, a mark with no
precomposed form centred over its letter (HarfBuzz's fallback). The
toolkit's editors, `utext`, the terminal's cells and the shared line
editor step and select by cluster; Backspace follows Pango
(`kgrapheme_backspace()`). The terminal puts a character that extends the
one before it INTO that cell, as VTE and kitty do, and an emoji sequence
takes two cells (UTS #51) -- counted by `uwcwidth_cluster()` in both the
terminal and the line editor, so the shell's caret lands where the
terminal drew: the wcwidth disagreement that misplaces carets between
shells and terminals elsewhere cannot happen when both ends are ours.
The kernel's virtual terminals still draw each code point in a cell of
its own, so the GUI Terminal tells its shell `TERM_PROGRAM=saunaos-terminal`
(macOS's Terminal and VS Code set the same variable) and the line painter
counts clusters only then; elsewhere it counts code points.

**Why tokens rather than runs.** A shaped-run API (glyph ids, positions,
a cluster map) is what general ligatures need, and it would have meant
rewriting every text loop in the toolkit. Clusters fit the existing
one-value-per-step loops unchanged -- every loop that measures AND draws
through the decoder agrees by construction. The token's VALUE is past
U+10FFFF, because a loop that masks `UGFX_CP_VALUE` and compares with
`'\n'` would otherwise take cluster number 10 for a line break. The
intern table only grows: a grid keeps tokens, so a token must outlive any
cache.

**Two deliberate gaps from UAX #29.** GB3 is not applied -- `\r\n` stays
two characters, as every caller treats a line break as one of its own --
and GB9c (Indic conjuncts) is not either, as SaunaOS does no Indic shaping
to draw one as a unit. `tools/hostchecks/grapheme_hostcheck.py` holds the
rest to Perl's `\X`.

**Not chosen:** HarfBuzz (tens of thousands of lines of C++, for features
no offered face uses); general `liga` over shaped runs (artboard E: it
helps only a face someone installs); GPOS mark attachment (lookup type 4)
and contextual lookups; GDEF ligature carets.

**Left open** (`docs/roadmap/roadmap.md`): ligatures for an installed face, which
need the run API; mark attachment for marks with no precomposed form; an
emoji sequence at a terminal row's last column, which stays one cell; the
ring-0 console, which still draws a cluster's parts.

## CFF outlines run by our own Type 2 interpreter, and a collection's face picked by index

**Decided 2026-11-19 (font round step 3).** An OpenType font with CFF
outlines (an `OTTO` file, which is what Noto Sans CJK, Source Sans and
most Adobe faces are) and a TrueType collection (`.ttc`, several faces
sharing tables) both open in `ttf.c`, which refused them before.

**What real systems do.** FreeType reads CFF with its own Type 2
charstring interpreter (the `cff` driver over `psaux`), name-keyed and
CID-keyed alike, and hints it with Adobe's CFF engine, which is itself
vertical-only; DirectWrite and Core Text do the same work in-house.
stb_truetype keeps the cubics and flattens them directly. A collection's
member is a FACE INDEX everywhere: FreeType's `face_index`, fontconfig's
`:index=`, DirectWrite's `IDWriteFontFace` index.

**SaunaOS: an interpreter of its own (`media/ttf_cff.c`) writing into the
same scaled outline the glyf decoder fills**, curves as `TTF_PT_CUBIC`
point pairs that `flatten_contour()` flattens beside the quadratics -- so
the autohinter, the fill and the colour-glyph path are shared, and
nothing allocates. The light autohinter fits CFF faces too: one hinter
for every face keeps CFF and TrueType text alike, and its blue zones come
from the outline's points where glyf has a stored box. Measured against
FreeType, unhinted, on Noto Sans CJK: mean 2.7/255, no pixel past 48 in
676 glyphs at 14-48 px.

**Ruled out.** Vendoring FreeType: a second parser of hostile input, with
its own allocator and many times the code, for a format this reads in
about 500 lines that are bounded (operators per glyph, subroutine depth,
coordinates in ems) and fuzzed under ASan (`cff_hostcheck.py`).
Converting cubics to quadratics at load: an approximation, and more points
against `TTF_MAX_POINTS` (Noto Serif CJK already peaks at 995 of 1,024).

**Refused rather than half-read:** `seac` accents (deprecated in OpenType
CFF), the deprecated arithmetic operators, and CFF2, the variable-font
table, which is a different format. A refused glyph draws as nothing and
the fallback list moves on. A collection's member is named `file:N` where a
list names a face (`fallback.conf`, from the CJK step on).

## Chinese, Japanese and Korean from one Noto Sans CJK collection, mapped and shared

**Decided 2026-11-19, from a canvas of real renders.** Han, kana and
Hangul come from Noto Sans CJK Regular, the whole `.ttc` (19.5 MB),
committed under `data/fonts/fallback/` and listed in `fallback.conf` as
`noto-sans-cjk-regular:2` -- its Simplified Chinese member. It is an
OPTIONAL COMPONENT ("Chinese, Japanese and Korean fonts"), so a machine
that never shows CJK can remove it in the Software app.

**One file, any region.** All ten members of the collection share one
15.5 MB CFF table; a member is its own `cmap` (and layout tables), which
points a code point at its region's form. So shipping one region costs
what shipping all five does, and the member index alone picks the shapes
骨, 過 or 写 take. **Simplified Chinese by default**, Android's first CJK
fallback (Windows' Segoe UI font link reaches a Japanese face first);
a user changes the number. Choosing the member by the TEXT'S language,
as Pango does, needs a language on every string: the roadmap's.

**Committed, not fetched.** Like the four Noto faces and Twemoji: CJK text
works on a fresh install with no network, and the build depends on no
host font. The cost is the repository (+19.5 MB) and one System Update
that carries the file. Ruled out: an `EXTRAS=1` fetch (a default build
would draw boxes) and a download from the Software app (CJK text needs
the internet first).

**Mapped, and shared through the system image cache.** The glyph cache
(`ui/ugfx_glyph.c`) maps a fallback face read-only instead of reading it
in, and `/usr/share/fonts/` joined `kernel/mm/imgcache.c`'s paths, so a
page of a font is one frame however many processes draw from it -- what
Linux's page cache does for fontconfig's mapped fonts. Measured: a
Notepad drawing CJK holds 4.4 MB (4.1 without the face), and the cache
held 504 KB of the collection with no page unshared. The fonts are not
CODE to that cache: `imgcache_code_path_ok()` keeps a sandbox's W^X
exception to `/bin`, `/lib` and `/tests`.

**The price, accepted 2026-11-19 after review:** the cache never gives a
page back while its file is unchanged (it has no per-frame map count), so
every font page any process touched stays resident until a restart --
bounded by the faces' size on disk, and reached only by something that
walks a face (Character Map scrolled through every Han character holds
most of the collection's 15.5 MB outline table). Private pages were the
alternative: freed when the process exits, but paid again by every
process. A map count in the cache would remove the price for code and
fonts alike (`docs/design/pagecache-design.md`).

**A font is paged in by path, so it changes at a restart**, as a library
does: System Update stages a set that replaces or removes one for the
boot, and removing the component removes the face at the next restart
(`update_paged_by_path()`). Deleted under a process that mapped it, the
face's next unread page would kill that process.

## Drawing reads one clock per frame

**What:** `wm_render_frame()` pins one instant in libui for the whole
frame (`uui_anim_frame_begin()`/`_end()`), and anything the compositor
draws from the time reads it: through `wm_frame_ns()` the taskbar's
button glide, Start's scrollbar width, the network card's busy bar, a
toast's age and timeout line, the setup spinner and the screenshot
flash, and through `uui_anim_now_ns()` the libui widgets it hosts (the
caret's blink, `uui_sbar`, `uui_scrollanim`). Between frames the pin is
released and both read the real clock, so a tween an event starts, or a
debug query, is not dated to the last frame -- GdkFrameClock's shape,
the clock in the toolkit rather than in each caller.

**Why:** a frame must be a pure function of the WM's state, or two
renders of it disagree. The damage verifier renders a frame two or
three times and compares them, so a draw that read the clock itself
made `glass_test` fail whenever the glide was in flight and the host was
slow enough to move it between renders: 14 runs in 101 from
2026-10-31, all in full parallel suites. It also makes
one frame internally consistent; two things animated from one clock no
longer drift apart by the time spent drawing between them. Mutter's
and KWin's frame clocks do the same, and Wayland gives a client one
timestamp per frame callback.

**Not chosen:** making the verifier ignore animated regions. That
removes the check from exactly the pixels most likely to go stale, and
it does nothing for a frame's consistency.

**The check that keeps it:** `gui damage verify skew <ms>` sleeps before
the reference render (at most 100 ms, under the frame watchdog's bound;
`verify off` clears it). With 60 ms, a draw that reads the clock differs on
every animated frame instead of by luck: the glide put back on the raw
clock failed `glass_test` 3 runs in 3, and the fix passed 3 in 3.

## Ring 0 parses no font: the console is baked, the desktop is fontd's

A `.ttf` is attacker-shaped data with a lot of offsets in it, and until
2026-09-09 it was parsed in ring 0 -- the surface Windows spent a decade
of GDI CVEs on before Windows 10 moved it to `fontdrvhost`. It is
`/bin/fontd` now, and the kernel image contains no TrueType parser at
all: `nm build/kernel.bin` finds no `ttf_*`, `font_atlas_*` or
`font_face_*` symbol.

**THE KERNEL IS NOT A CONSUMER EITHER, and that is the part worth
recording.** The first design had fontd hand its atlas back so the
kernel could go on serving glyphs to clients. The maintainer proposed
the simpler split instead: ring 0 draws its console, its shell and its
panic reports from the bitmap tables compiled into the image, and ring 3
gets TrueType. That deletes more -- the atlas cache, the contiguous
frame allocation and the request that mapped kernel glyphs into a client
all go with the parser -- and it removes a dependency the other design
keeps, because the kernel's glyphs then live in memory no ring-3 process
can free.

It is also the split Windows actually makes. Its bugcheck screen uses a
built-in font, not the font host.

**WHY THE BAKED TABLES CANNOT SIMPLY GO.** Three windows have no process
to ask: every line of the boot log before the scheduler exists, the
INIT_CONFIG stage where the setting is read, and a panic -- which must
draw with a process possibly already faulted. A console that cannot draw
until a service starts is a console that cannot report why that service
did not start.

**WHAT THIS COSTS, stated rather than glossed.** The text console and
the desktop render in DIFFERENT TYPEFACES: JetBrains Mono baked in
versus whatever face is selected. `fontface` no longer changes the
console, and `fontsize` there snaps to the five baked sizes because an
arbitrary size needs a rasteriser ring 0 no longer has. The desktop
still gets any size, because fontd rasterizes it.

**The BIOS font was considered and does not work here.** GRUB puts this
kernel in a linear framebuffer rather than VGA text mode, so there is no
hardware glyph rendering to borrow, and a UEFI boot has no VGA BIOS ROM
at all. The baked tables are the same idea done at build time, and
better for it: five sizes, anti-aliased, and six Latin-1 letters ASCII
does not have.

**What ring 0 kept is the SETTING, not the font.** `system.font.face`
lives in /etc/saunaos.conf like every other one, and the registry needs a
list of valid choices -- so `font_faces.c` lists a directory and
validates a name against it. It opens no file. Whether a `.ttf` actually
parses is fontd's question, which is the honest limit of what ring 0 can
answer about a font it never reads.

## Ring-3 clients draw for themselves, and the font is shared read-only

Two decisions that go together, both in `userland/libs/ui/ugfx.c`.

**No drawing syscalls.** A client renders into its own window buffer
with plain arithmetic -- there is no "draw text" or "fill rect" syscall,
and the drawing path crosses into the kernel exactly zero times. The
client only calls `WIN_REQ_PRESENT` when it has finished a frame. The
alternative would have put every client's rendering back inside the
kernel, which is what Milestone 41 is moving away from; drawing is not
a privileged operation, only the framebuffer is.

**The font is mapped, not copied.** `WIN_REQ_FONT` maps the kernel's
baked glyph tables (`kernel/drivers/font_ttf.c`) read-only into the
client. Those tables are ~11,800 lines and are ordinary kernel
`.rodata`, which this kernel already identity-maps, so sharing them is
just pointing more PTEs at the same frames -- no copy, one instance in
memory however many clients ask.

The size saving is the lesser reason. The real one is DRIFT: link a
copy of the font into each binary and a client keeps rendering at the
old size after the desktop's `font_size` setting changes, so client
text and desktop text quietly disagree. Sharing the kernel's own data
makes them identical by construction.

Read-only is load-bearing rather than tidiness -- these are pages of
the kernel image, and a writable mapping would let any client scribble
on kernel `.rodata`. `vmm_map_user_page_flags(..., writable=0,
executable=0)` is what enforces it.

Two details in the ABI exist because getting them wrong renders
convincing-looking garbage rather than failing: the glyph data does not
start on a page boundary, so the request returns glyph 0's offset
within the mapping; and the tables are coverage maps, not bitmasks, so
`ugfx` alpha-blends per pixel (a `> 128` threshold would render the
same letters visibly jagged).

The boundary this stops at: `ugfx` is a drawing runtime, not a widget
toolkit. The widgets Calculator needs were ported separately into
`userland/libs/ui/uui.c` -- see the next entry.

## The geometry module is shared source compiled twice, like the calculator engine

`build/userland/shared/geom.o` and `fixed.o` are `kernel/lib/geom.c` and
`fixed.c` built a second time with the userland flags. Same reasoning as
[Calculator's engine](gui-desktop.md#calculators-engine-is-shared-source-compiled-twice-not-copied),
and worth restating because this is now the established pattern rather
than a one-off: the objects genuinely cannot be shared (`-mcmodel=kernel`
vs the user model -- `-fpie -mcmodel=small` today), but the SOURCE can, and a second hand-written copy
of a rasteriser would drift from the first. When it drifted, the symptom
would be a ring-3 app drawing a slightly different circle from the
kernel -- a rendering difference with no obvious cause and no failing
test.

# UTF-8

**Status: Partly built**

A staged plan to carry UTF-8 in every string SaunaOS keeps, decoded only
where text is drawn or edited -- the move past Latin-1's 191 characters
that `docs/decisions/drivers.md` ("Nordic keyboard/character support:
Latin-1, not UTF-8") always named as the exit.

Written 2026-10-28. **Steps 1, 2 and 3 BUILT 2026-10-28** (the GUI:
drawing, editing, the clipboard; then the terminal, the shell's line
editor, the TTY, the kernel console and typing past Latin-1; then the
disk: the one-time conversion, FAT32's long names, SMB); **step 4's three named pieces BUILT 2026-10-30** (VNC's Extended Clipboard, the console's line drawing, `ps --tree`); the roadmap's leftover UTF-8 items are its tail. Step markers go on the list below as they land.

## The finding that shapes the plan

**The font is the small part. Code that treats a byte as a character is
the large one.** Decoding UTF-8 inside `ugfx_draw_string()` and
`ugfx_text_width()` fixes the functions everyone calls first, and leaves
three kinds of code that would still measure, step and cut a string one
BYTE at a time -- each drawing `é` (C3 A9) as the two Latin-1 glyphs
`Ã©`:

- **hand-rolled measuring loops** -- dozens of files call
  `ugfx_char_advance(s[i])` themselves (proportional wrap in
  `ui/utextflow.c`, `uui_markdown`, `uui_menubar`, `uui_table`,
  `uui_fileview`, `wm_render.c`, Paint's text tool, w16's GDI) rather
  than going through `ui/ugfx_text.c`. `ugfx_text_next()` /
  `ugfx_text_prev()` exist for stepping by character and nothing calls
  them;
- **three edit cores with byte cursors** -- `ui/uui_edit.c` (every text
  field, through `uui_textbox` and `utext`), `ui/utext.c` (Notepad,
  `uui_textview`, `/bin/edit`: a monospace grid where one byte is one
  cell) and `kernel/lib/klineedit.c` (the shell, both rings): Left is
  `cursor - 1`, Backspace erases one byte, a masked field draws one `*`
  per byte;
- **the terminal's cell**, `struct uvterm_cell { char ch; ... }`, one
  byte per column.

**And the ORDER bites.** Text arrives from four places -- the keyboard,
the disk, the network and clipboard, and programs. The moment drawing
decodes UTF-8, every Latin-1 byte still on disk or still coming from a
layout is an invalid sequence. A plan that switches drawing first shows
`�` for every `å` already on the machine until the conversion runs; a
plan that converts first stores UTF-8 that the old drawing shows as
`Ã¥`. Hence the transition rule below, which makes any order safe.

## What real systems do

- **Plan 9** invented UTF-8 for itself (1992) and switched everything on
  one day: strings are UTF-8, a decoded character is a `Rune`, and the
  libraries step with `chartorune()`. One flag day was possible because
  one group owned every program.
- **Linux** keeps the kernel out of it: a file name is bytes, compared
  bytewise, except where a disk format says otherwise (VFAT, exFAT and
  NTFS convert UTF-16 names through an `iocharset`/`utf8` mount option).
  Distributions moved their locales from ISO 8859-x to UTF-8 (Red Hat 8,
  2002, through Debian by 2007) and left old names to `convmv`. The
  console decodes UTF-8 in Unicode keyboard mode (`kbd_mode -u`) and
  draws from a font of at most 512 glyphs.
- **Windows NT** is UTF-16 inside (1993) with code pages ("ANSI") at the
  edges; since 1903 a program can make UTF-8 its ANSI code page by
  manifest -- the platform working its way back to UTF-8 at the edges.
- **macOS** takes UTF-8 at its APIs; HFS+ stored names decomposed (NFD)
  and APFS compares them normalisation-insensitively.
- **Toolkits** (Pango with fontconfig, Qt, DirectWrite) cache glyphs per
  (face, size, glyph) on demand and fall back through a list of faces
  when the chosen one lacks a character; a character nothing covers is
  drawn as an empty box ("tofu").
- **Editors** (VS Code, Kate, Notepad++) read a file as UTF-8 and fall
  back to Windows-1252 or Latin-1 when it is not valid, keeping the bytes
  they did not edit.

**SaunaOS follows Linux and Plan 9**: UTF-8 in every `char *`, names as
bytes in the kernel, decoding at the edges where text is drawn or
edited. It copies the toolkits' glyph cache and fallback chain. It
deliberately differs from Linux in converting the old names ONCE at the
update rather than leaving `convmv` to the user -- everything on this
disk is Latin-1 by construction, so the conversion is knowable, which it
never was on a Linux machine with decades of mixed files.

## What exists, measured (2026-10-28)

- **The session font** is rasterised by `/bin/fontd` (ring 3, sandboxed)
  into shm objects `font.N` that every client maps read-only
  (`map_fontd_font()` in `ui/ugfx.c`): 191 cells of coverage, a one-byte
  advance each and a 191 x 191 kern table, indexed through
  `font_ttf_slot()` (`api/font_ttf.h`). `glyph_index()` takes an
  `unsigned char`, so nothing above 0xFF can be named. The kernel's baked
  copy (`WIN_REQ_FONT`) is the fallback when fontd is absent.
- **A per-codepoint UTF-8 pipeline already exists, three times over**:
  `ui/uglyph.c` (Character Map, the font samples) decodes UTF-8 and
  rasterises any glyph of a font file through `media/ttf.c`; the browser's
  `utils/webcontent/ns_font.c` walks UTF-8 with its own advance and missing-
  glyph box; `base/uunicode.h` encodes and decodes. Each has its own
  baseline and kerning model, and uglyph's cache (then a linear scan of
  384 entries, a malloc per miss) was sized for a character map, not for
  every label on the desktop.
- **Edges that already speak UTF-8**: exFAT names (UTF-16 on disk,
  `exf_utf8_to16()`), VNC cut text (converted to Latin-1 for the
  clipboard today), w16's clipboard (Windows-1252 at its edge), SMB
  (which sniffed: UTF-8 only when a name needed it -- UTF-8 always since
  step 3). **So mojibake exists
  today**: an exFAT stick's file named `é` arrives as C3 A9 and the File
  Manager draws it as `Ã©`.
- **Edges that did not** (fixed in steps 2 and 3): FAT32 long names
  turned anything past ASCII into `?` and refused to create one; keyboard layouts are bytes
  (`parse_value()` refuses above 0xFF, dead-key tables are `uint8_t`,
  `tools/gen/gen_kbs.py` emits only Latin-1); the kernel's key path is
  `emit(uint16_t)`.
- **The clipboard is untagged bytes in two encodings**: Character Map
  copies Latin-1 when the text fits and UTF-8 when it does not
  (`docs/decisions.md`); VNC assumes UTF-8.
- **Width**: the key event is already an `int` (`WIN_EV_KEY`'s `a`), and
  the special keys were moved into the Private Use Area precisely so a
  codepoint could share the stream (`api/keyboard.h`). Dead keys,
  though, are layout SYMBOLS from 0x100 (`KB_SYM_DEAD_BASE`), which is
  exactly where codepoints past Latin-1 start.
- **Fonts shipped**: DejaVu Sans Mono and Liberation Sans/Serif -- Latin
  Extended, Greek, Cyrillic, box drawing, arrows. Nothing covers CJK.

## Decided (2026-10-28, the maintainer)

- **UTF-8 in every string**; the kernel and filesystems keep names as
  bytes; decode where text is drawn or edited.
- **This document first, then step 1**; each later step asked for.
- **Latin-1 already on disk is converted ONCE, at the update** -- the
  `convmv` shape, logged -- not decoded with a fallback for ever.
- **The four open questions, answered the same day**: an invalid byte is
  drawn as its LATIN-1 letter; step 3 converts the contents of `/etc` AND
  of text files under `/home` (`.txt`, `.md`, `.conf`, `.desktop`,
  `.ini`; never w16's drives); NO CJK font for now -- boxes (one ships
  since 2026-11-19); the static
  check on byte loops FAILS THE BUILD.

## Decided here, and why

1. **A decoded character is a `uint32_t`, and only transiently.** No
   string type, no UTF-32 buffers: a caller steps with
   `ugfx_text_next()`/`ugfx_text_prev()` over its `char *`. Plan 9's
   shape.
2. **An invalid byte is ONE character, drawn as its Latin-1 glyph.** Decoding never fails: a byte that does not
   start a valid sequence is a character of its own, the cursor steps
   over it whole, and it is drawn as the Latin-1 character with that
   value. That is the transition rule: old Latin-1 text keeps drawing
   correctly before the conversion, and a stray Latin-1 name on an old
   SMB share or FAT stick afterwards reads as itself rather than `�`. No
   byte is rewritten unless the person edits that span.
3. **Glyphs come from three places, in order.** The shared atlas stays
   the fast path for its 191 characters -- nothing about it changes. Any
   other character comes from a per-process glyph cache rasterised from
   the session face's own `.ttf` (`media/ttf.c`, the face name already in
   the atlas header), keyed (face, size, character), hashed rather than
   scanned, bounded in bytes with least-recently-used eviction. A
   character the face lacks falls back to DejaVu Sans Mono (the widest
   coverage shipped), and one nothing has is drawn as an outlined box the
   width of the advance. uglyph and the browser move onto the same cache,
   so there is one text model, not three.
4. **Metrics**: a cached glyph's advance is the font's (`hmtx`), rounded
   to a pixel as the atlas's are, but not capped at its one byte. Kerning stays the atlas's
   table for its own pairs and is skipped across a cached glyph in step 1
   -- written down, because it is visible on Greek and Cyrillic pairs.
5. **Every `ugfx` string function takes UTF-8**, and character-level
   calls take a codepoint (`ugfx_cp_advance(uint32_t)`,
   `ugfx_draw_cp()`). The hand-rolled loops are converted in step 1 and
   **a static check fails the build on a new one** -- the repo's usual
   ratchet (`tools/check_*.py`, a named waiver) -- because a loop added
   later reintroduces `Ã©` silently.
6. **A grid cell holds a codepoint and a width.** `uvterm_cell` grows
   from three bytes to a 32-bit character plus colours; `utext` keeps a
   byte buffer and computes columns by decoding. An East Asian Wide
   character takes two cells (`wcwidth()`'s rule, from Unicode's
   `EastAsianWidth.txt`, generated by a tool into a table -- the
   licence is already in `data/licenses/unicode.txt`).
7. **Editing steps by character.** `uui_edit` moves with
   `ugfx_text_next/prev`, Backspace erases the previous character's
   bytes, a typed key's codepoint is inserted as its UTF-8 encoding, a
   masked field draws one `*` per character. `klineedit` the same, in
   both rings.
8. **The clipboard is UTF-8, always**, from step 1. Character Map's
   "Latin-1 when it fits" rule retires; VNC and w16 already convert at
   their own edges.
9. **File names stay bytes; length is a BYTE budget.** TFS3's 255 is 255
   bytes (ext4's rule), so a name in Greek holds about half as many
   letters. FAT32 long names become UTF-16 <-> UTF-8 with exFAT's
   converters (moved to a shared helper); SMB sends UTF-8 always.
10. **The kernel console keeps its baked font** -- the boot font must
    exist before any process does, as Linux's VT font does. It decodes
    UTF-8 and draws a character outside its set as `?`.

## The steps

### Step 1 -- drawing and editing in ring 3 (the GUI)

- BUILT: `ugfx`: every string function decodes UTF-8 (`base/uutf8.h`,
  `ugfx_text_decode()`); the glyph cache (`ui/ugfx_glyph.c`: hashed,
  512 KiB, LRU), the fallback face and the missing-glyph box;
  `ugfx_cp_advance()`/`ugfx_draw_cp()`. A font with its own 0x7F-0x9F
  cells -- w16's -- is a CODE-PAGE font and stays one byte per character.
- BUILT: the hand-rolled measuring loops converted, and
  `tools/checks/check_text_loops.py` (preflight) keeps them converted.
- BUILT: `uui_edit` (every text field, `uui_textbox`, `utext`) steps,
  erases and inserts by character; `utext`'s columns by decoding and
  `base/uwcwidth.h` (generated by `tools/gen/gen_wcwidth.py` from Python's
  Unicode data -- `EastAsianWidth.txt` is not on the host); typed keys
  inserted as UTF-8; a masked field one star per character.
- BUILT: the clipboard UTF-8 (`uclip_set_text()` re-encodes a stray
  byte as its Latin-1 letter); Character Map copies UTF-8; the Terminal
  converts a paste to Latin-1 at its edge until step 2.
- NOT DONE: uglyph and the browser onto the shared cache. They do not
  fit it cleanly: the cache is keyed by a SESSION-style font (its file,
  em size, baseline and cell, with a fallback chain), while uglyph draws
  a face the CALLER chose -- the Character Map must see that a face
  LACKS a character, which a fallback would hide -- at any size, cropped
  to its ink and centred in a box; and `utils/webcontent/ns_font.c` measures
  from metrics and draws through uglyph. What they share is the
  hash-and-LRU core: `base/ulru.h` since 2026-11-02, under both caches,
  with uglyph bounded in bytes rather than its old 384-entry scan -- the
  core shared, not the glyphs.
- **Not in step 1**: the terminal and the shell's line editor, keyboard
  layouts past Latin-1, any filesystem, the conversion, the kernel. With
  the transition rule, Latin-1 still arriving from all of those keeps
  drawing correctly.

**Visible result**: a UTF-8 file from anywhere -- Polish, Greek,
Russian, box drawing -- opens in Notepad and shows its letters; an exFAT
stick's non-ASCII names stop being mojibake; Character Map's characters
paste as themselves into any field.

### Step 2 -- the terminal, the shell, and typing past Latin-1

- BUILT: one decoder for both rings, `api/kutf8.h` (header-only;
  `base/uutf8.h` is it under ring-3 names), with a byte-at-a-time
  `kutf8_stream` for a stream that arrives in pieces, and the case pairs
  and "is a letter" a line editor and a layout need (ASCII, Latin-1,
  Latin Extended, Greek, Cyrillic -- not Unicode's full tables).
- BUILT: `uvterm` cells hold a codepoint and a width (`UVTERM_WIDE`, then
  a `UVTERM_CONT` cell); the decoder's pending bytes live in `struct
  uvterm` beside the ANSI state, so a sequence split across two reads
  draws once (`tools/hostchecks/uitest/uvterm_uitest.c`). A row draws in runs at the cell
  pitch, a glyph not exactly a cell wide on its own; selection copies
  UTF-8 and a word includes letters past ASCII; the OSC title is cut
  between characters; the find bar matches characters. A cell is eight
  bytes now (three before), which is what scrollback costs.
- BUILT: `klineedit` by character in both rings -- Left/Right, Backspace,
  Delete, Ctrl-T (a rotation, since the two characters' lengths differ),
  word motion (a letter past ASCII is a word character), Alt-U/L/C (a
  case change can change a character's length); `uline_paint()` and Tab's
  listing count columns by character and width. `termkey_feed()`
  assembles a UTF-8 sequence into ONE key, a broken one giving its lead
  back as its Latin-1 letter with the byte re-fed (`termkey_refeed()`),
  and `termkey_encode()` emits UTF-8. The kernel shell reads keys through
  the same decoder; Ctrl-R's pattern is UTF-8.
- BUILT: layouts emit codepoints. Dead-key symbols sit past U+10FFFF
  (`KB_SYM_DEAD_BASE` 0x110000), the tables and compose output are 32
  bits, Caps Lock pairs letters past Latin-1 (XKB's ALPHABETIC), and the
  kernel's key path and the TTY queue carry 32 bits; the TTY encodes a
  typed character as UTF-8 (Linux's Unicode keyboard mode) and its
  canonical-mode erase takes a whole character (Linux's IUTF8).
  `gen_kbs.py` emits any codepoint and five more dead keys (breve, dot
  above, double acute, caron, ogonek), checked against the kernel's fixed
  accent table. **Estonian, Latvian, Polish and Romanian ship**: 25
  layouts. The on-screen keyboard labels and types them.
- BUILT: a pty master's write goes to the line discipline as bytes, not
  through `tty_input()` -- which takes a KEY and, once a key could be a
  codepoint, encoded the UTF-8 the Terminal had already sent a second
  time. Found by the typing checks, not by reading.
- BUILT, pulled forward from step 4: the kernel console decodes UTF-8
  onto its Latin-1 font, `?` past it, one decoder for every writer and
  allocation-free (decision 10).
- BUILT: w16 maps a typed codepoint past Latin-1 to its Windows-1252
  byte (the euro sign, S-caron, OE) and types nothing for one without
  (`ucharset_cp1252_byte()`).
- NOT NEEDED: `ls` and `ps` pad no name -- a name is their last column.
- NOT DONE: the kernel's own `gfx_draw_string()` (ring-0 GUI text) still
  draws bytes; nothing reaches it with UTF-8 today. Since 2026-11-18 a
  combining mark joins its letter's cell in the GUI terminal (a grapheme
  cluster, `uvterm.c`'s `join_prev()`); the kernel console still gives it
  a cell of its own.

### Step 3 -- the disk

**`utf8migrate` was REMOVED on 2026-11-25** with the other one-time
migrations: every machine that needed the conversion had run it, and
nobody else runs SaunaOS (`docs/decisions/build.md`, "No migration code
for a machine nobody runs"). What follows is what it did.

- BUILT: **the conversion, once, at the first boot after the update** --
  `/bin/utf8migrate`, a one-shot service (`data/etc/services.d/utf8migrate`,
  `Restart=no` + `Ready=notify`, `Before=` every other service by name,
  since a service held at a barrier does not hold the ones `After=` it).
  It walks every writable TFS3 mount and renames each name that is not
  valid UTF-8 (a stray byte read as its Latin-1 letter; a clash takes
  ` (1)` from `ufileop_unique_name()`, which is what a copy does -- this
  plan said ` (2)`, the code's rule won), converts the contents of every
  file under `/etc` and of `/home`'s `.txt` `.md` `.conf` `.desktop`
  `.ini` (a temporary beside it, `fsync`, then the replacing rename;
  mode kept, times new -- there is no call to set them), logs each change
  and skip to `/var/log/utf8migrate.log` and a summary to the kernel log,
  and writes `/var/lib/utf8migrate`. `--root DIR` and `--dry-run` for a
  disk attached later. convmv's shape with its default turned round. An
  image `seed_disk.py` formats is marked as it is made -- nothing on it
  is Latin-1, and the walk cost every fresh test image its first seconds.
- BUILT: what it leaves alone, each logged: **w16's drives, names AS WELL
  AS contents** -- the decision named contents; names are left too,
  because w16 hands a program its file names as bytes, so a renamed file
  would vanish from the program that uses it (its edge converting names
  to Windows-1252 is on the roadmap); a file with a NUL (binary); a file
  with more than one link; a name whose UTF-8 passes 255 bytes; any
  mount that is not a
  writable TFS3 volume. The kernel's own boot-time reads of `/etc` came
  before the service, so a converted setting it caches applies at the
  next boot.
- BUILT: FAT32 long names through UTF-16 both ways -- read with surrogate
  pairs (unpaired: U+FFFD), created from UTF-8 (invalid refused, as
  exFAT), the alias Windows writes (`Käse.txt` is `K_SE~1.TXT`); the set
  read whole (20 entries), a name past 63 bytes of UTF-8 reported by its
  8.3 name. Case folds ASCII only. The converters moved from exFAT into
  `api/kutf8.h` (`kutf8_to_utf16le()`, `kutf8_from_utf16le()`, beside
  `kutf8_valid()` and `kutf8_from_latin1()`); exFAT, FAT32, SMB and
  `fs_ident`'s labels use them. exFAT's output is byte-identical for valid
  UTF-8; an overlong or surrogate sequence it used to accept is refused.
- BUILT: SMB sends UTF-8 -> UTF-16 and returns UTF-16 -> UTF-8, always; a
  stray byte goes out as its Latin-1 letter.
- BUILT, found on the way: the host's TFS3 writer (`tools/build/tfs3_writer.py`,
  every seeded image, `todisk.py`) encoded host names as Latin-1, so a
  UTF-8 name in `data/` would have landed on every image as Latin-1; it
  carries the host's bytes now. init cut an `After=`/`Before=` list at 64
  bytes, silently (now 256, and logged when full).
- NOT DONE: w16's names at its edge; a FAT short name's code page.

### Step 4 -- the rest

- VNC's Extended Clipboard (UTF-8 both ways), `ps --tree`'s box drawing,
  the roadmap's remaining UTF-8 items. (The kernel console's decode came
  forward into step 2, which is what first sent it UTF-8.)
- BUILT 2026-10-30: **the Extended Clipboard** (pseudo-encoding
  0xC0A1E5CE, TigerVNC's and noVNC's) in `remoted`: Caps on SetEncodings,
  a change announced as Notify (else Provide, else the Latin-1 form), a
  viewer's Notify answered with Request, Provide inflated through
  `uinflate`'s new `UINFLATE_ZLIB_OPEN` (a stream that stops at a sync
  flush, as TigerVNC writes it). A viewer without it keeps Latin-1.
- BUILT 2026-10-30: **the console draws line drawing.** U+2500's light
  lines and rounded corners and U+2580's blocks and shades take the
  Latin-1 font's unused C1 slots (0x80-0x9F) and are drawn as rectangles
  (`vga.c`, "line drawing"); text mode's hardware font is CP437, so there
  the slot becomes its CP437 code. Double and heavy lines stay `?`.
- BUILT 2026-10-30: **`ps --tree` draws `├──`/`└──`/`│`**, `--ascii` the
  old `pstree -A` shape.

## Testing

Each step's checks go red on the build before it (the positive control):

- **A corpus**, `data/tests/utf8/`: Polish, Greek, Cyrillic, box drawing,
  a CJK line (tofu until 2026-11-19, glyphs since), an invalid byte, and
  a Latin-1 file.
- **Drawing**: Notepad opened on the corpus, compared by PIXELS against
  uglyph rendering the same text (an independent path); the Latin-1 file
  still shows `å` (the transition rule's control).
- **Editing**: one Right moves past `ż`, one Backspace removes both of its
  bytes (checked through the saved file, not the screen), a masked field
  of `żż` shows two stars.
- **The static check** red on a planted byte loop.
- **Step 2**: a sequence split across two pty reads draws once
  (`tools/hostchecks/uitest/uvterm_uitest.c`); a folder `Kesä` lists in four cells and `cd
  Kesä` typed on the Finnish layout lands there; Polish, Romanian and an
  Estonian dead key type `ą` `ș` `š` into the Terminal (`cat`) and into
  Notepad (saved bytes) -- `uterm_test.py --only utf8`,
  `notepad_client_test.py --only utf8`, all red on the step-1 build.
- **Step 3**: `/tests/utf8migrate_test` (usertest) -- a fixture of raw
  Latin-1 names and contents through `--root`, every outcome by bytes,
  then the marker run and a `--force` run changing nothing;
  `tools/tests/sweep/utf8migrate_boot_test.py` -- a copy of disk.img seeded from the
  host, converted by the boot's own service, read back on the host, a
  second boot logging "nothing to do"; `fat32_test.py` -- mtools writes
  `Käse.txt` and a CJK name for the guest and lists the guest's copies;
  `smb_hostcheck.py` -- the names both ways, a stray Latin-1 byte too.

## Non-goals, written down

Right-to-left text and bidirectional layout; shaping (Arabic joining,
Indic scripts); normalisation of what is STORED (names compare bytewise,
Linux's rule, not macOS's -- a decomposed name is only DRAWN composed,
since 2026-11-18's grapheme clusters, docs/decisions/gui-drawing.md); input
methods; translations. **A CJK font** was not shipped at first
(DejaVu and Liberation have no CJK, and Noto Sans CJK is tens of
megabytes a weight); since 2026-11-19 Noto Sans CJK Regular ships as an
optional component and a fallback face (docs/decisions/gui-drawing.md, "Chinese,
Japanese and Korean from one Noto Sans CJK collection").

## Answered (2026-10-28)

The four questions this document closed with are answered under
"Decided": Latin-1 for an invalid byte (`�` was the alternative -- GTK's
and most terminals' answer, which makes a wrongly encoded file obvious
but shows old text as `�` until the conversion); `/etc` and `/home`'s
text files converted (`/etc` only, and names only, were the
alternatives); no CJK font (an opt-in Noto Sans CJK download was the
alternative, and stays possible); the byte-loop check fails the build.

## The case against

**"Latin-1 is enough."** It stopped being enough on 2026-10-28, twice
over: Latvia and Romania are regions you can pick but layouts you cannot
type, and an exFAT stick or an SMB share already hands SaunaOS UTF-8
names that it draws as mojibake. Every month of Latin-1 adds content the
conversion has to handle.

**"It is too wide."** It is wide rather than deep -- most of step 1 is
replacing one loop shape with another -- and the static check is what
keeps a wide change from leaking back.

# `tools/hostchecks/` -- Host checks

One entry per tool in `tools/hostchecks/`: what it does, why it exists, and the traps it
encodes. The index of every folder is `docs/tools.md`; `tools/t which NAME` finds a tool.

Run by `tools/runners/hostchecks.py` (`tools/t host`), all in parallel;
the ones whose `RUNNER` says `gate` also in every preflight (`--gate`),
the rest in the sweep. Each stays a standalone script with its own
`--positive-control`, built through `tools/lib/hostcheck.py`.

- **`cxx_headers_hostcheck.py`** (gate) -- every header the SDK ships
  outside libc (the toolkit's `base/ net/ media/ ui/`, `rt/sys.h`, and the
  kernel headers they reach -- `stage_sdk.py`'s own set, not a list) is
  usable from C++. **Two checks, because a compile sees only one of the
  two faults**: a header with no `extern "C"` compiles as C++ silently and
  fails the LINK. So LINKAGE comes from gcc's `-aux-info` (each
  non-static declaration, by line, must sit inside the `#ifdef
  __cplusplus` block, and no `#include` inside it), and SYNTAX from the
  host g++ compiling each header on its own as C++17 with `-Wall`. Under
  half a second. **Every compile runs in an EMPTY directory with absolute
  `-I` paths**: a quoted `#include` read from stdin searches the working
  directory first, which once let the repo's own copy shadow the positive
  control's broken one and the control passed. `--positive-control`
  checks a copy of `ui/uapp.h` without its block and one of
  `base/uchan_page.h` with a field named `class`; both must FAIL.
  libc's headers are `cross_gxx_test.py`'s, against the cross compiler.
- **`uitest_hostcheck.py`** (gate) -- THE HOST WIDGET HARNESS
  (`docs/design/gui-unittest-design.md`, stage 1): every
  `tools/hostchecks/uitest/*_uitest.c`, each a widget tree drawn into
  memory and driven BY NAME through the real router
  (`tools/lib/uitest/uitest.h`: `uitest_window`, `uitest_click`,
  `uitest_wheel`, `uitest_key`, `uitest_settle`, `uitest_pixel`), reporting
  through `base/utest.h`. About two seconds for the lot once built.
  `--positive-control` breaks the toolkit in each way its `CONTROLS` table
  lists, several side by side; with case names, only the ways that cover one.
  **It builds the REAL toolkit**: every `.c` in `userland/libs/{base,net,
  media,ui}/` and the `kernel/lib` sources ring 3 shares (read from the
  Makefile's `$(BUILD)/userland/shared/NAME.o` list), against tolibc's
  headers as the guest compiles them, into `build/hostui/` -- seconds from
  cold, and after that only what a source or an included header changed
  (`gcc -MMD`; `check_deps.py` leaves this tree alone, make does not own
  it). **ccache goes in front of gcc when it is installed**, as in the
  Makefile: a preflight's `make clean` takes `build/hostui/` with it, and
  the cold rebuild is then cache lookups (measured 8.1 s -> 1.3 s). **What is stubbed is the platform**: the `sys_*` calls, in
  `tools/lib/uitest/uitest_sys.c` -- one process, one thread, a clock that
  moves only when the harness does (a second before every press, so two
  clicks are a double click only by `uitest_double_click_in`), settings
  only as a case declares them, files under `build/hostui/root/` (the
  tree's fonts, `.ui` files and `data/usr/share`, and no `/etc`). The text
  is Liberation Sans at 14 px through the toolkit's own `ttf.c`
  (`ugfx_font_adopt()`), so no host font is involved. A widget reaching an
  unstubbed call fails to LINK, naming it.

  **Three traps, each refused rather than left to corrupt quietly.** The C
  library underneath is glibc while the toolkit was compiled against
  TOLIBC's headers, so a glibc call taking a struct the two lay out
  differently (`stat`, `readdir`, `struct tm`, locale) is handed the wrong
  layout: a binary IMPORTING one of `ABI_UNSAFE` from glibc is refused, and
  the fix is tolibc's own source in `LIBC_OWN` (stat, time, tz, locale,
  access, and pwd/grp, whose glibc versions read the HOST's `/etc/passwd`
  through NSS, never the case's own fixture) or a stub in tolibc's layout
  (opendir). The list also names the path calls (`open`, `access`, `unlink`, `rename`, ...): tolibc's `O_*`
  are `SYS_O_*`'s numbers, not Linux's, and glibc never puts a path under
  the root, so the host's own files would answer. A raw `syscall` instruction in the
  binary would run a LINUX syscall by SaunaOS's number, so the linked text
  is disassembled and one is refused (ugfx.c's font request goes through
  rt's `sys_win_request()` for this reason). And **one executable has one
  `stat`**: `uitest_host.c`, the half compiled against the host's headers,
  reaches the kernel by `syscall(2)` for EVERY file call, or it would call
  tolibc's `stat` with a glibc struct (and tolibc's `mkdir` straight back
  into `sys_mkdir()`).

  The cases are the in-guest widget tests that moved down (`sbar`,
  `droprows`, `focusring`, `table_tree`, `table_columns`, `typeahead`,
  `scalerec`, `sizefield`, `newpassword`, `transfers`, `wrap`, `uibuilder`, `ucrt`,
  `uvterm`), `button_corners` (a plain and an outlined button's corner
  pixel is the ground: rounded at the theme's control radius),
  `caption` (a title bar's buttons in every style at three heights: in order,
  centred, quiet at rest, close red only when hot, each look's title readable),
  `slider` (every stop named: each name under its stop and inside the
  widget, the note under the stop it is about, a click on a name picking it),
  `roundlook` (a slider's round thumb, a latched toolbar
  button's corners, the one
  soft selection, a picture's cut corners, and a playlist row chosen before
  the list had a size in view),
  `tree_expander` (a tree's chevron in near-text ink, its hover chip as a
  pixel, a double-click toggling a row and `no_dbl_toggle` keeping it),
  `pictures` (a grid in sections: its cells, keys and headings; one a click opens, and tall cells a notch scrolls by one
  row, a field's leading icon moving its text and its clicks alike, a tree's
  picture tiles),
  `iconcache` (the icon cache growing past 96 with its first pointer
  unmoved, 300 missing names kept to a pool of 64, a deferred miss
  counted and then installed), `desk` (`uui_fileview`'s desktop mode: icons
  placed, dragged alone and as a set, dropped on a folder and an app, a band,
  the keys, rename, a smaller screen and back -- and every pixel an input
  changes inside the damage the view reported), `hiddendim` (a shown dot-file faded in the file view -- Details' fade,
  Icons' washed art beside an untouched twin -- and
  `ugfx_blit_alpha_faded()`'s pixels) and
  `scroll`, `scroll_test.py`'s four rules over six widgets
  with the thumb read from pixels; `treebar` (a sidebar's floating bar, the
  same bar flush in its own strip on a theme that draws it, and an arrow
  drawn pressed while held); `ustyle_edit`, `orderlist` and
  `themeedit_app` (a theme's part taken apart and written again, the
  reorderable list, and the Theme Editor's Parts page on them); `fpsmeter` (the frame-rate readout's
  pictures a second over two half seconds, a stall and a silent program
  as its slowest frame, the graph's length, the pill inside its size). `--positive-control` rebuilds the
  archive with each `CONTROLS` edit on a copy and requires exactly its
  named cases red and the rest green -- red by a check, never by a control
  that does not build -- and an ordinary run refuses a control whose code
  has moved (uui_sbar's bottom-counted offset
  reddens `sbar` and `scroll`; uui_grid's unflipped thumb `scroll`; a
  square plain button `button_corners`; `uschema_origin()` blind to the
  person's file `confedit_app`; the tree's muted chevron, no hover chip,
  or no double-click toggle `tree_expander`, the last `confedit_app` too).
  **WHOLE APPS, TOO (stage 2)**: a case whose first line is
  `// uitest-app: DIR` builds that app's sources with `main` renamed and
  drives its REAL main through `tools/lib/uitest/uitest_app.h` --
  `uitest_app_start`, `_click(name)` from the window's widget map
  (`_has_widget(name)` asks without failing, for a hidden page),
  `_rclick_at`, `_double_click_at`, `_key`, `_type`, `_resize`, `_tick`, `_settle`, `_pixel` of the
  presented frame, `_close`. `uitest_app.c` is a stand-in compositor
  serving the app's real `base/uchan.h` channel over the stubs' shared
  memory; the app runs on its own stack and the test runs only while it
  PARKS (a futex wait), so every frame read is settled. A present costs a
  frame's time on the clock, or an animation never ends. The app's log is
  kept (`uitest_log_find`), `sys_getrandom` is fixed, a second thread is
  refused (tolibc's `pthread.c` is linked), and POPUP/DIALOG/NOTICE are
  refused, so popups draw in the window -- but a second WINDOW is granted to a
  case that asks (`uitest_app_dialogs(1)`), `uitest_app_window(slot)` turning the
  input and the pixels to it, `_argb` its frame with the alpha, `_damage` what the
  last present named, `_asked(type)` the requests made, `_event` any event of the
  protocol's. **Settings and facts are the
  case's to declare**: `uitest_setting()` answers a GET by name,
  `uitest_kernel_setting()` also lists it in the kernel registry's COUNT
  and INFO (an INT refused outside its range), `uitest_fact()` a scalar
  fact by `<provider>.<field>`, `uitest_mount()` a mounted volume, and
  `uitest_file()` writes any guest file
  -- a declaration in `/etc/settings.d/<ns>.conf` (the tree's
  `/usr/share/settings` is left out, so no setting exists unless a case
  declares one), a person's `~/.config`. **`/etc`
  and `/home` are each case's own** (`root/private.<pid>/`, removed at the
  next run), since the cases run in parallel over one root; the file
  generation moves on every write, so a cache keyed on it (uconf) sees a
  file the app wrote. Cases: `calculator_app` (its keys, then the History
  panel, Scientific, Programmer, its file and a sum longer than the display), `calc_engine` (the
  Calculator's sum with no window: what each key leaves, the scientific
  ones too, then 400 000
  random keys, none of which may make a sum that is not one), `calc_prog`
  (Programmer mode's sum: sums written once in C, pasted as text and worked
  out by gcc too; 200 000 random ones in every word size against a second
  evaluator; the history file's line; 400 000 random keys, each `=` read
  back to the same answer),
  `wordview` (the word in three bases and 64 bits: what a click or Space
  asks for, and `uword_format()` against C's printf),
  `alphawin` (a second window that is see-through, repaints a part and takes part
  in file drags, the desktop's view in it: every frame against a whole repaint,
  all 32 bits; the drag slot is clipboardd's page, made by the case),
  `prefswidth` (the shared Options window: its widest row, stacked under its
  name, ends inside the card beside a scroll bar),
  `fileview_band` (the details view's selection rectangle: begun off a row's
  icon and name as from empty space, a carry begun on them, a click a click
  anywhere, Ctrl adding to what is chosen),
  `mdline` (a Markdown line in several faces: one baseline for plain, bold,
  italic and code, and an accented letter itself in each),
  `toolbar_slide` (a view switch's accent capsule on its way: one direction, one
  width, 200 ms, turned round where it is, and the end a strip that never moved),
  `tree_menu` (the row a tree's right-click menu is about: lit with the
  pointer in the menu, dark after Esc, a pick, a click elsewhere or another menu),
  `shortforms` (`UUI_ITEM()`, `uui_button_set()`, text in another font,
  centred or right-aligned, `uui_ask()`: each against the long form it
  replaces, the font put back, and nothing drawn past a box narrower than its ".." mark),
  `hello_app` (uapp's defaults on the smallest app: the size, the ground
  under it, who may skip that, a label nobody initialised, and the logged
  reason for a window that did not open),
  `mines_app`, `confedit_app` (the Configuration Editor over a declared
  registry: From for each of its four answers, an edit read back from BOTH
  files' bytes, a refused value keeping the dialog, Reset, both panes
  past their rows, Find, a double-click on a branch, the right-click
  menus and a row of each run), `procmon_app` (Process Monitor with the
  case playing the kernel: `uitest_pmon_put()` writes events into the
  program's monitor ring as `kernel/proc/pmon.c` lays them out and
  `uitest_euid = 0` stands for privd's elevated spawn -- the chips'
  counts, a row's process named by the spawn, fork or exec before it,
  Include and Exclude from a cell's menu, a pill removed, Ctrl+A in the
  filter editor's field, Find not leaking its keys to the focused
  widget, Pause, and 12 000 events through an 8 MiB history with the
  oldest dropped; red with the store keeping everything, and with the
  find field sharing the focus ring's keys), and four for the C++ layer: `counterxx_app`,
  `widgetsxx_app` (the value widgets' `on_change`, input only),
  `notesxx_app` (menus, bound shortcuts, timers on the harness's clock, a
  busy bar, tabbed pages) and `throwxx_app` (a throwing `on_click`
  reaches `main()`; its fixture is `uitest/throwxx/`). Each is a C++ app
  over `docs/design/uixx-design.md`'s headers, whose `.cpp` is built with the HOST g++ against
  glibc and libstdc++ (tolibc's headers cannot sit under libstdc++'s;
  the kernel's go `-idirafter`, since abi/ has its own `errno.h`) and
  linked with g++, its argument-less `main` called from a C-linkage shim.
  The toolkit is built with the guest's `-fno-asynchronous-unwind-tables`,
  so a C++ exception unwinding into it terminates here as it does there.
  A control may edit an APP's source (`APP_OVERRIDE`). **The `newapp`
  case is GENERATED each run**: `tools/dev/newapp.py`'s `--menu` template
  written into `build/hostui/newapp/` (its app, its `.ui`, its host test)
  and checked as a new app must be -- `check_control_states` on it, its
  GUI tool compiled with a `RUNNER` header -- then run like any case, so
  the generator's output cannot rot unseen; an `uitest-app:` directory
  and a `.ui` the tree lacks resolve there.
  `--keep DIR` writes `uitest_keep()` frames as PPMs; names run a subset;
  `--list`. Needs gcc and objdump, and g++ for a C++ app.
- **`smb_hostcheck.py`** -- the SMB client's protocol
  (names UTF-8 both ways since UTF-8 step 3: a CJK name, and a stray
  Latin-1 byte reaching its file as its letter; red on the sniffing
  converter before it)
  (`userland/dynlib/usmb*.c`, `ucrypto_mbedtls.c`) built with the host's
  gcc against the in-tree mbedTLS, driven against `samba_server.py` for
  every dialect (2.0.2 to 3.1.1, signing mandatory) and the refusals
  (wrong password, no share, encryption required, guest against required
  signing), with 1 MiB reads where large MTU allows them (2.0.2 must stay
  at 64 KiB). Bytes are compared with what the fixture wrote. The
  positive control breaks the 3.x signing-key labels and must go red.
  `ondemand_sweep.py` runs it when the image exists.
- **`uimg_hostcheck.py`** -- the same `userland/libs/media/uimg_jpeg.c` and
  `uimg_jpeg_enc.c`, compiled with the host gcc and run against ~370
  Pillow-generated images (four patterns x five sizes x three
  subsamplings x three qualities, each BOTH sequential and PROGRESSIVE,
  plus grayscale, restart markers and all eight Exif orientations),
  every pixel compared against libjpeg's. **It exists because a guest
  test can only carry the vectors somebody committed**, and a JPEG
  decoder's bugs live in the combinations. It is how the chroma
  upsampler was found to be visibly wrong: replication needed a
  tolerance of 70 to pass, and the triangle filter libjpeg uses brought
  the worst case to 3.

  **`--against REV` is the check for a speed-up that must change no
  pixel**: ~130 files (every subsampling sequential and progressive at
  sizes up to 641x359, grayscale, restart markers, the eight
  orientations, and any `--file`) through this tree's decoder and REV's,
  byte for byte. A control has to CHANGE OUTPUT to prove anything: the
  colour constants split around 65536 are exact over the whole input
  range, so moving R's 26345 by one alters no pixel at all; G's -18734
  by one changes 56 of the 65536 (Cb, Cr) pairs and reddens 55 files.
  `/tests/uimg_bench FILE [REPS]` times a decode on the machine itself,
  with the first touch of a fresh buffer the image's size beside it.

  **`--positive-control`** removes the successive-approximation
  correction bit -- the one place a progressive decode ADJUSTS a
  coefficient rather than assigning it, and the bug that leaves a
  plausible, slightly wrong picture. Every judged progressive check must
  go red and every baseline one stay green. The `gradient` pattern is
  excluded from that verdict, and the reason is about the FIXTURE: a
  smooth ramp quantises to almost no nonzero AC coefficients, so the
  sabotaged line is never reached and five of them decode identically
  without it. Judging them would make the control's bar a measurement of
  how flat the test images are.

  **The ENCODER is checked in two ways, because they fail differently.**
  Our decode of the file we wrote against libjpeg's decode of the same
  bytes, at the decoder's own tolerance of 3 -- two independent decoders
  reading one bitstream must agree to a rounding step. And how much the
  file LOST against how much libjpeg loses encoding the same image at
  the same quality, which is a COMPARISON rather than a threshold on
  purpose: 4:2:0 at q85 moves a 3-pixel checkerboard by 180 levels and
  that is the format working as designed, so an absolute bar loose
  enough to pass it would pass real damage too.

  `--file` checks a real photograph; `--tolerance` tightens the bar. Not
  in any gate: it needs Pillow, and `/tests/uimg_test` is the version
  that runs in the guest.
- **`uimg_codec_hostcheck.py`** -- the QOI and PNG codecs, BOTH WAYS,
  against Pillow and Python's `zlib`; the BMP and GIF decoders over
  files Pillow and **ImageMagick** wrote (it needs `magick`).

  **BMP and GIF:** every header version (OS/2 1.x and 2.x, Windows 3,
  V2-V5), 1/4/8/16/24/32 bits, RLE8, bit masks; for GIF interlacing,
  local colour tables, frames at offsets and all three disposals, every
  frame of an animation compared through the codec's iterator, delays
  and the loop count included. What neither tool writes -- RLE4, a V4
  header, an RLE delta, top-down -- is built by hand with its expected
  pixels beside it. **The oracle is chosen per file**: Pillow where it
  reads the variant; for ARGB4444/1555 a reading of the masks written in
  the script, because Pillow refuses 4444 and drops 1555's alpha bit and
  ImageMagick widens 4 bits to a white of 240. 565/555 allow 1 against
  Pillow, which rounds a 5-bit channel down where the decoder repeats
  its bits. GIF frames compare transparent pixels as equal whatever
  their colour (Pillow keeps the palette entry's). Disposal is not under
  the positive control, but breaking disposal 2 or 3 was seen to redden
  the animation checks.

  **Encoding:** `uimg_qoi.c` and `uimg_png.c` compiled with the host gcc,
  run over eight images chosen for what they do to each format (a flat
  fill for QOI's runs, a gradient for its luma chunks, noise that no
  chunk helps, a UI-shaped image, one with alpha, a 1x1 and a 1x300),
  and every file opened again by **Pillow** -- with each PNG also
  inflated by Python's `zlib` and unfiltered by hand, so three
  implementations that share no code with ours read what we wrote.

  **A foreign decoder is the whole point.** An encoder tested against
  this repo's own decoder passes whenever the two share a mistake, and
  the two mistakes an image encoder actually makes are exactly that
  shape: a QOI index table updated on the wrong chunk, or a Huffman code
  packed least-significant-bit-first. Both produce a file that
  round-trips perfectly here and that nothing else can open.

  **Decoding:** the same argument in reverse -- files PILLOW wrote,
  read by us, compared exactly (PNG is lossless, so there is no
  tolerance to hide behind). Every colour type including palette, each
  row filter forced in turn, and sizes whose stride is not round. A
  corrupted chunk must be `-EINVAL`, never a picture.

  **Every depth and Adam7 come from a writer IN THE SCRIPT**
  (`write_png_any`), because Pillow writes neither Adam7 nor 16-bit
  truecolour -- and silently ignores `interlace=1`, which once made a
  check pass on a file that was never interlaced. Each colour type at
  each legal depth, plain and Adam7, at 13x11, 3x2 and 1x1 (the last two
  have EMPTY passes), rows cycling all five filters, with tRNS on
  palette, grey and truecolour. The expected pixels are the spec's rules
  applied to the samples written; Pillow cross-checks the WRITER on every
  file it reads faithfully -- not 16-bit grey, which it clips, nor a
  grey or truecolour tRNS key off 8 bits, which it compares after
  converting the samples and so never matches. Shown red by unpacking
  sub-byte samples least-significant first and by moving one Adam7 pass.

  `--positive-control` carries TWO sabotages in two files -- an
  unreversed Huffman code in the compressor, and the Paeth predictor
  dropped from unfiltering -- and requires encode AND decode to go red
  while QOI stays green. One sabotage reddened only half the harness,
  which meant the other half was untested. `--keep DIR` leaves the
  files to look at. Not in any gate: it needs Pillow, and
  `/tests/uimg_test` is the round-trip that runs in the guest.
- **`uvid_hostcheck.py`** -- `userland/libs/media/uvid*.c` (MPEG-1 video, the
  MPEG program stream) and `usnd_mp2.c` (Layer II), compiled with the
  host gcc and compared with FFmpeg's decode: ten encodes covering the
  quantiser ends, I-only, no-B and 60-frame GOPs, big motion, custom
  matrices, a size that is not a multiple of 16, skipped macroblocks and
  the rate-distortion search; seven MP2 encodes across rates and modes;
  then one muxed file's sound, pictures and four exact seeks. **Video is
  judged by PSNR, not equality** -- MPEG-1 defines a decoder by IDCT
  accuracy, and no frame matches FFmpeg bit for bit -- **and the bar was
  set by `--positive-control`, not by eye**: at 40 dB a half-pel
  rounding bias passed every case; the clean decoder's worst frame is
  ~60 dB and the biased one's ~49, so the default is 55. Also runs the
  decoder's own table self-test (every VLC table a prefix code). In
  `ondemand_sweep.py`; needs gcc and ffmpeg.
- **`indeo3_hostcheck.py`** -- `userland/libs/media/uvid_indeo3.c`
  (Indeo Video 3), with uvid's AVI demuxer before it and the 4:1:0 draw
  path after it, compiled with the host gcc. **Bit-exact, not PSNR**:
  Indeo 3 has no transform, so a correct decoder matches FFmpeg sample
  for sample, and every frame is compared by its timestamp against
  `ffmpeg -fps_mode passthrough -f framemd5` (a mismatch names the first
  differing sample); a null frame, which FFmpeg skips, must repeat the
  previous picture. Seeks are compared the same way three times over:
  with the file's own index; with `idx1` renamed `JUNK`, so the reader
  walks `movi` and asks the codec which frames are keyframes; and, for
  key seeks, with an `idx1` that flags no keyframe, which must land where
  the flagged index does rather than back at the first frame.
  **THE FILES STAY LOCAL** -- the IV32 AVIs of DK's
  "Multimedia Science" CD, read with `bsdtar` from `--iso` (default
  `$SAUNAOS_INDEO3_ISO`, else `~/CodingProjects/saunaos-other/DKMMSCIE.iso`)
  or `--dir`; without them that half SAYS it is skipped. Always: a
  synthesised stream (every escape, modes 0 and 10, intra and inter, a
  NULL copy, a motion vector) must decode whole, and decode to the same
  pictures again with every ALT QUANT pair moved (modes 0 and 10 take a
  cell's own table; the pairs are modes 1 and 4's), and truncated and
  corrupted frames after a valid prefix go through the codec under ASan
  and UBSan. Also `uvid_frame_draw()` against FFmpeg's RGB by PSNR (a
  measured 40 dB; 4:1:0 read as 4:2:0 is 10). Prints the decode speed.
  `--positive-control` changes the intra requantisation's rounding (the
  comparison must go red) and drops a dyad index check (the fuzz must go
  red). About a minute for all 42 files; `--files N` for fewer. Not in
  the gate (the files are local); needs gcc and ffmpeg.
- **`usnd_hostcheck.py`** -- the same `userland/libs/media/usnd_mp3.c`, compiled
  with the host gcc and run against eight lame-encoded files (CBR and
  VBR, mono/stereo/joint stereo, 32 to 320 kbps), every sample compared
  against ffmpeg's decode. Same split as `uimg_hostcheck.py` and for the
  same reason: a guest test carries the vectors somebody committed, and
  a decoder's bugs live in the combinations. **The source it encodes
  carries deliberate clicks**, because a transient is what makes an
  encoder emit SHORT BLOCKS -- three IMDCTs, subblock gains and the
  reorder, which a tone-only fixture leaves entirely untested.

  Two things it taught, both about the harness rather than the decoder.
  **The tolerance was 10 000x too loose**: it was set to 0.02 by eye,
  and `--positive-control` then showed a deliberately broken decoder
  passing two of eight checks under it. Measured agreement is ~1.6e-6
  (one LSB in 32768, which is all ISO/IEC 11172-4 requires -- a
  compliant decoder is defined by error bound, not bit-equality), so the
  default is 1e-3. And **the lag is not always a whole frame**: a file
  with a LAME/Xing tag makes ffmpeg drop the encoder delay, 1105 samples
  rather than a multiple of 1152, so a frame-stepped alignment reported
  the shipped song as badly broken. It searches every sample now.

  `--positive-control` builds the decoder with two Huffman tables
  swapped and REQUIRES every check to go red -- shaped to defeat the
  structural check on purpose, since swapping two codewords of equal
  length leaves the code complete and prefix-free. The MP3 comparison is
  in s32 against ffmpeg's `s32le` since the sound path widened, and
  agrees to ~1.3e-7.

  **And `usnd_flac.c`, EXACTLY**: a lossless decoder has no error bound
  to hide in, so every sample must equal Xiph's `flac -d` after the s32
  output is shifted back to the file's depth. Fourteen encodes shaped by
  what the format can do -- 8, 12, 16, 20, 24 and 32 bits (12 and 20
  through WAVE_FORMAT_EXTENSIBLE, the only way `flac` takes them),
  levels 0 to 8 with exhaustive search, blocks of 192 and 32768, ffmpeg's
  encoder as well as Xiph's, wasted bits, a silence and a noise burst --
  and `flac -a` was used to confirm the fixtures really hold CONSTANT,
  VERBATIM, FIXED and LPC subframes and all four channel assignments.
  Seeks are checked against the straight decode, with and without a seek
  table. Its positive control drops the Rice zig-zag and every FLAC
  check must go red. Not in any gate: it needs `lame`, `ffmpeg` and
  `flac`.
- **`midi_hostcheck.py`** -- the MIDI codec, the SoundFont parser and
  the synth (`userland/libs/media/usnd_mid.c`, `usnd_sf2.c`, `usnd_synth.c`)
  compiled with the host gcc, playing `first-boot.mid` and a GM tour
  through a bank and compared against **FluidSynth**, which shares no
  code with them. **It compares SHAPE, not samples**: two correct
  SoundFont synths never agree sample for sample, so it checks the
  loudness envelope (20 ms windows, correlated), that the level ratio
  per section is CONSTANT (a wrong attenuation or velocity curve makes
  it wander), and each tour instrument's pitch (autocorrelation, half a
  semitone) and brightness. Each tour segment starts with All Sound
  Off, so a window holds one instrument rather than a long pad's tail
  under the next attack. Then it FUZZES both parsers under ASan/UBSan
  -- mutated songs, and banks mutated where the indices are.

  **Run it with `--sf2` on a real bank too**, not only the built-in one:
  the shipped bank uses no modulators, so every modulator bug is
  invisible to it. Against GeneralUser GS it found the missing
  modulator lists, the 0.4 dB attenuation unit and the convex
  modulation-envelope attack, each confirmed by the fix and then by
  breaking it again. Positive controls that turned it red: a root key
  off by a semitone, the attenuation generator ignored, note-offs
  ignored, velocity-to-filter-envelope modulators dropped.
  `--render SONG OUT.wav` just renders, for listening. Needs `gcc`;
  the oracle half needs `fluidsynth` (skipped, loudly, without it).
  Run by `ondemand_sweep.py`.
- **`udatadir_hostcheck.py`** -- `base/udatadir`, where a program's
  data is written and found: `$XDG_DATA_HOME`, else `$HOME/.local/share`,
  else `/home/user/.local/share`; a lookup tries the person's folder, then
  each `$XDG_DATA_DIRS` entry in order, skipping a relative one; prepare
  makes the folders above the file and not the file. Its positive
  control -- a lookup that skips the person's folder -- fails the order
  checks. In every preflight.
- **`retro_mains_hostcheck.py`** -- Retro Launcher's one-entry-per-game rule
  (`apps/apps/retrolauncher/mains.c`), over folders written out in the check
  as they are on real disks: which program is the game, and which folders are
  separate programs. `--positive-control` breaks each part of the rule in a copy, and
  every break must turn a folder red. In every preflight.
- **`gameinfo_hostcheck.py`** -- `gameinfo`'s reading of LaunchBox's database
  and a game found by its folder's name (`utils/gameinfo/build.c`,
  `common/gameinfo.c`), under the sanitizers: what is kept of a small one, the
  same file wherever the 4 KB pieces end, names (a Microsoft program's among
  them) and searches, damaged kept files. `--zip Metadata.zip` tries 43 real folders' names on the real one.
  `--positive-control` breaks each rule, each red. In every preflight.
- **`retro_dos_hostcheck.py`** -- Retro Launcher's words for a DOS
  program's last run (`apps/apps/retrolauncher/dos.c`), against sentences
  written out in the check: the panel's video line names each graphics
  mode in order and says Text only when none was set, the second line the
  sound and each memory's peak, the tile's short form the best card and the
  main sound; a .COM, .BAT and .BAS are DOS by name with their own icons, a
  bare `.bas` is no program. Its positive control -- the tile naming the
  worst card -- fails. In every preflight.
- **`ucolour_hostcheck.py`** -- `lib/ucolour`'s HSV and HSL conversions
  against Python's `colorsys`, over a 17-step RGB grid and random
  colours: to_hsv within 0.2 degrees and 0.002, keeping the caller's hue
  for a grey and saturation for black; from_hsv to the byte and back to
  the same colour exactly; HSL within a percent. Its positive control --
  a hue sector from the wrong channels -- fails thousands of colours. In
  `ondemand_sweep.py`.
- **`uwallpaper_hostcheck.py`** -- `base/uwallpaper.h`, which of a
  wallpaper's sizes a screen gets: the stock size set against sixteen
  screens from 640x480 to 5120x2880 and portrait, each answer written
  out by the rule (closest shape, then the smallest that covers, else
  the largest), and the folder reader on a real directory -- a copy
  named `1920x1080 (copy).jpg`, `0x0.jpg`, a `.bmp` and a directory
  named like a size are not sizes, nor is `02560x1440.jpg`; an entry
  with no positive size is never picked; and no folder or a stem with a
  slash answers none. Its positive control -- a pick that ignores the shape --
  fails five screens. In `hostchecks.py` and `ondemand_sweep.py`.
- **`uwinview_hostcheck.py`** -- `base/uwinview.h`, the window list toywm
  publishes for the desktop shell's taskbar, its shared-memory calls over
  POSIX shm: rows read back as written; a longer list goes into the next
  generation, the old one released reads no more and a failed read leaves
  the reader's copy as it was; a view mid-rewrite is never read, and is once
  it commits; a count past the object's rows is refused and a title with no
  end terminated. Its positive control -- a reader that ignores an odd `seq`
  -- fails the mid-rewrite check. Needs only gcc. In `hostchecks.py`.
- **`winfnt_hostcheck.py FOLDER|FILE...`** -- `lib/winfnt`, the reader of
  Windows' bitmap fonts (.FON/.FNT) that w16 draws a program's text with,
  against FreeType's own winfnt driver compiled on the host: every raster
  font in every file given, every character 32..255, advance and bitmap
  bit for bit. The fonts are the maintainer's own Windows 3.11 ones, never
  in this repo, so it takes their folder as an argument and is in
  `ondemand_sweep.py`'s exclusions for that reason. Needs FreeType's
  headers (`pkg-config freetype2`). Its positive control -- a glyph's
  bits read right to left -- fails nearly every glyph.
- **`upixel_hostcheck.py`** -- `lib/upixel` and `lib/upixundo` compiled
  on the host against a reference in Python: every brush size and both
  shapes stamped and stroked off every edge (the disc computed in floats,
  not the C's doubled integers), seeded random fills at tolerance 0 and
  above it (a breadth-first search decides the region), every dirty rect
  covering what changed, and histories of strokes, fills and a
  size-changing step that undo to the first picture and redo to the
  last, with a small byte limit dropping the oldest steps; ONE history
  over two pictures and custom steps undoing step by step to each state
  before; and source-over (`upix_over`, `upix_over_at`) within an
  alpha-scaled tolerance of a floating-point Porter-Duff; brush strokes
  (`upix_stroke_*`) run forward and back over themselves against a float
  reference, for over, multiply and erase at any hardness, the chisel
  tip's exact cover, and the spray staying in its disc and repeating
  for one seed; two or three overlapping contours, some wound backwards,
  filled as one shape (`upix_mask_fill_rule()`) against the winding
  number under NONZERO and EVEN-ODD -- shown red by a nonzero span that
  ends where the winding goes from 1 to 2. Its positive control -- a fill that never seeds the row
  below, a source-over that forgets to scale the picture below, a
  stroke blending onto what it already painted, and a Subtract that adds
  -- reddens the fills, the composites, the strokes and the selections.
  Selections: rectangles, wand picks and lassos with New/Add/Subtract
  against a set reference, invert, the cut-out copy, Delete and
  keep-outside. Gradients: every shape's position against floats, the
  fill within a step and inside its mask, dithering unbiased. In
  `ondemand_sweep.py`.
- **`ora_hostcheck.py`** -- `lib/uora` (OpenRaster, Paint's layered
  save) and `lib/uzip` compiled on the HOST against Python's zipfile,
  ElementTree and Pillow, BOTH ways: what the C writer makes must have a
  STORED `mimetype` first, a `stack.xml` that parses with the layers top
  first, their names (XML specials and Latin-1), opacities and
  visibility, each layer's PNG pixel-exact, `mergedimage.png` and a
  thumbnail within 256; a Krita-shaped file from Python -- a CROPPED
  layer at an offset, a nested group, entities -- must read bottom first
  on the full canvas; a wrong mimetype and a missing PNG are refused.
  `--positive-control` leaves the stack top first and `&` unescaped.
  Needs Pillow. In `ondemand_sweep.py`.
- **`archive_hostcheck.py`** -- `base/uzip` and `base/utar` compiled on
  the HOST, under ASan and UBSan, against Python's zipfile, tarfile and
  gzip, BOTH ways: what the C writers make at every level (and `.tar`,
  `.tar.gz`, with a ustar-prefixed name and one only a GNU long-name
  member holds) must read back byte for byte with its modes and dates,
  `testzip()` clean, and the levels must actually differ on real prose
  (store > fast > normal >= best); what Python writes (zip stored and
  deflated, GNU and pax tar, `.tar.gz`, a lone `.gz`) must list at its
  sizes and extract byte for byte, from stdin too. A member of Python's
  zip is replaced, and one packed with LZMA, one whose sizes follow its
  data and the archive's comment must stay; four gzip members in one file
  are read as one; a wrong header checksum is refused.
  `--positive-control` breaks the tar checksum and the zip CRC: exactly
  the six writer checks redden. In `ondemand_sweep.py`.
- **`deflate_hostcheck.py`** -- `base/uinflate.c`'s compressor on hundreds
  of seeded inputs (noise, runs, prose, matches at every distance, counts
  that need codes past 15 bits) at sizes either side of a match's, a
  block's and the window's edge, every level and wrapper: Python's zlib
  and our own decoder must both give the bytes back, under ASan and
  UBSan. And the SIZE: noise may not grow, prose must come within 5% of
  zlib's level 6. A failure names its seed. `--positive-control` runs
  twice -- a code let past 15 bits, the dynamic code never picked.
- **`filemanager_harness_hostcheck.py`** -- `filemanager_test.py`'s own
  wait and toolbar logic, on the host against a scripted console and a
  click-recording QMP stand-in: a toolbar item the app did not report
  records a failed check and clicks nothing (it once raised `KeyError`
  out of the suite); a report split across two serial sweeps parses
  whole; a wait whose predicate never holds returns None rather than
  the layout it rejected; a state the app already reported answers
  a later wait after a grace period, since the app dedupes its whole
  report block and repeats nothing; that cached answer is OFF once a
  newer report has begun, so a frame whose tail has not arrived cannot
  let the previous one answer for a state the app has left; the same
  frame STAYS ineligible across the waits that follow, since a wait
  timing out changes nothing about the app; and a respawned window
  inherits none of the old one's geometry. Seconds, no guest.
- **`exfat_hostcheck.py`** -- SaunaOS's exFAT judged by the HOST: a
  stick formatted by `mkfs.exfat` and one the guest formats itself
  (`mkfs -t exfat`), each written by the guest (a directory, a file several
  clusters long, a non-ASCII name, a rename, a delete, a truncate,
  `foldrename_test`'s renames by case, 2000 of `fstorture run`'s random
  operations), then
  `fsck.exfat -n` on each image and a reader written in Python from the
  specification -- no code shared with the kernel -- that must find the
  same files byte for byte, and every name's hash right for the volume's
  own up-case table. Controls that turned it red: a hash without
  up-casing and a set checksum one byte short (fsck named both). Needs
  exfatprogs. automountd is stopped once it has mounted the host-made
  stick, so the test's own mount is the only one writing to it. In
  `ondemand_sweep.py`.
- **`mediaparse_hostcheck.py`** -- the kernel's removable-media parsers
  against a hostile stick: the real `kernel/fs/fat32*.c`, `exfat*.c`,
  `iso9660.c`, `fs_ident.c` and `kernel/drivers/partition.c`, compiled on
  the host under ASan + UBSan beside `tools/hostchecks/mediafuzz/` -- a
  shim for the kernel services they call (`media_shim.c`: a kmalloc that
  refuses past 64 MiB, a block layer answering 1/0 over a SPARSE disk) and
  a driver that probes, mounts, lists, stats and reads everything, then
  writes, checks or shrinks as an input asks. Its input is a sparse image
  (`mediafuzz.c`'s header), so a 260 MiB FAT32 is 25 KiB. Seeds come from
  the host's mkfs.fat + mtools, xorriso, sfdisk and the kernel's own
  exFAT format, and each must MOUNT AND LIST (a parser refusing
  everything passes every hostile case); then one crafted image per
  finding of the 2026-11-12 audit, each with what it broke (a loop, a
  guarded write, an allocation, a mount that must be refused); then
  seeded mutations. Besides the sanitizers it holds the contract: a
  listed name is one path component, usage is no more than the volume.
  `--positive-control` drops the directory walk's bound, the NTFS
  walk's 64-bit compare and the GPT entry-size check -- their cases go
  red. `--fuzz SECONDS` is libFuzzer (clang) over the same harness, by
  hand; its first 10 minutes found nothing the reviewers had not. Use
  `-jobs`, never `-fork` (it crashed inside libFuzzer). Needs
  `host_mkfs`; in `preflight.sh`.
- **`ec_hostcheck.py`** -- `kernel/acpi/ec_proto.c`, the embedded
  controller's RD_EC/WR_EC/QR_EC, against a simulated EC that takes each
  byte some status reads later and counts PROTOCOL VIOLATIONS (a byte
  written over one not yet taken, a data read with nothing there): all
  256 bytes round-tripped, events in order then 0, a stale output byte
  read away, an EC slower than the 1 ms spin answered through naps, a
  hung one failing within the bound. QEMU has no EC, so this and the ASUS
  are what run it. `--positive-control` drops the wait before each data
  byte and the stale-byte flush. Gate, ~2 s.
- **`uacpi_hostcheck.py`** (gate) -- the vendored uACPI
  (`kernel/third_party/uacpi/upstream/`) against upstream's own test
  suite: its `tests/run_tests.py`, every ASL case compiled with `iasl`
  and run by upstream's host runner, then its API tests. The runner is
  built here with gcc under ASan + UBSan (no CMake). It tests the
  interpreter, not SaunaOS's glue -- that is the kernel suite `uacpi` --
  so it is what says a patch or a re-vendor broke nothing.
  `--positive-control` makes a copy's AddOp subtract. A SKIP without
  `iasl` (`pacman -S acpica`, `apt install acpica-tools`). ~30 s.
  Builds with upstream's CMake defaults, `UACPI_KERNEL_INITIALIZATION`
  among them: the runner's fake I/O space is allocated in that hook. Prints
  each failed case by name.
- **`usbdesc_hostcheck.py`** -- `kernel/lib/usb_audio_parse.c` and
  `kernel/lib/scsi.c`'s READ CAPACITY parse against a hostile USB device,
  on the host under ASan + UBSan (`mediafuzz/descfuzz.c`). Each parser's
  ACCEPTED answer is held to what its caller assumes -- a stream with a
  format whose subslot is 2-4 (the bind divides by it), a capacity whose
  sector count fits 64 bits -- since the sanitizers cannot see a divide
  that happens in the driver after the parse returned. Crafted replies
  per finding, a plain one-format stream that must be ACCEPTED (a parse
  refusing everything passes every hostile case), then mutations.
  `--positive-control` lets the parse take a default it did not store
  and keep a stream with no format, and drops the capacity bound. In
  `preflight.sh`.
- **`settings_harness_hostcheck.py`** -- `settings_test.py`'s own
  geometry and waits, on the host against a scripted console: a sidebar
  row is aimed at where it IS rather than where it would be unscrolled
  (the row dump is taken once, at the top, and the last rows are
  reported below the WINDOW, where a click hits the taskbar and
  minimizes the app); the scroll offset is read from the newest report
  and waited for, since it is logged only on a change; a page is
  confirmed open by its own report before anything reads its controls;
  and a control counts as reachable only when its WHOLE rect is inside
  the scroll view, because the clip is at the viewport edge and a
  straddling control is half routable. Seconds, no guest.
- **`regex_hostcheck.py`** -- compiles `userland/tests/regex_cases.h`
  twice, once against the real `userland/libs/libc/regex.c` and once against
  the host's glibc `<regex.h>`, and compares. Then random patterns, basic
  and extended, over ASCII and not, go through both for three seconds
  (`--fuzz SECONDS`, 0 for none), close to a million of them, the groups
  compared as well where glibc's own answer is one to go by.

  **It catches what a self-test structurally cannot: an expected value
  that is simply wrong.** `/tests/regex_test` asserts that the engine
  agrees with spans written by the same person at the same time; glibc
  shares no code, no author and no assumptions. On the first run it
  confirmed 71 of 74 cases and isolated exactly three deliberate
  divergences (`\t` as a tab, a stricter unmatched `)`, no
  back-references), each of which is listed with its reason in
  `KNOWN_DIVERGENCES` -- an unexplained one fails the run. Same idea as
  `uimg_hostcheck.py` against libjpeg.

  ON DEMAND: it needs a host gcc and glibc, and the gate must not start
  requiring either.
- **`glob_hostcheck.py`** -- tolibc's `fnmatch()` and `glob()`
  (`userland/libs/libc/fnmatch.c`, `glob.c`) against glibc's: one case
  table compiled twice, the glob half walking a scratch tree both builds
  read alike, compared line by line. In the gate. The one divergence,
  in `KNOWN_DIVERGENCES` with its reason: glibc in a UTF-8 locale lets
  `??` match the two bytes of one character as well as `?` the
  character; ours counts a character once.

- **`libc_fmt_hostcheck.py`** -- tolibc's `printf` float and integer
  conversions, `sscanf` and `strtod`/`strtof`/`strtold` against glibc's, byte for
  byte and bit for bit: `kernel/lib/kfmt.c`, `userland/libs/libc/printf_float.c`,
  `scanf.c` and `strtod.c` built with the host gcc beside a driver that
  makes each call twice. Compared: the output and return value, the `%n`
  count, the parsed value's bits, `endptr` and `errno`. A fixed table
  (every flag/width/precision of `f F e E g G a A` over edge values, in
  double and `L` long double; `t`/`j`/`z`/`%n`; strtod/strtof boundary
  strings; scansets), then a seeded random sample (`--random N`,
  default 400,000 doubles: a third as many long doubles, half as many
  parse inputs) that includes the EXACT midpoints between adjacent
  doubles and floats -- the inputs a correctly rounded parser has to
  break as ties. `strtold` (2026-11-11) gets x87's own edges, an eighth
  as many printed long doubles, and one in sixteen of them as the exact
  midpoint to its neighbour, printed through `_Float128`'s
  `strfromf128()` (a long double midpoint has 65 bits). ~2.4 million
  comparisons, about thirty seconds.

  **It was red before the fix: 1,129,399 of 2,218,472 disagreed**
  (2026-11-10, the old scale-by-ten digits and multiply-and-add
  strtod). `--positive-control` breaks the tie rule in printf AND in
  strtod (both of strtod's stepping loops: either alone is undone by
  the other) and requires printf, strtod and strtold to go red.

  **Two traps in building it.** Compiled against glibc's headers,
  tolibc's `sscanf` definition takes glibc's asm label
  (`__isoc99_sscanf`) and would REPLACE glibc's in the driver -- so the
  objects are renamed after compiling (`objcopy --redefine-sym`, both
  spellings), not with `-D`. And one difference is glibc's, counted
  apart rather than failed: `%#g` whose rounding carries into a new
  power of ten prints `1.e+02` where C says `1.0e+02`
  (`docs/design/libc-design.md`). Needs gcc, objcopy and nm.
- **`hid_parse_hostcheck.py`** -- `kernel/lib/hid_parse.c` against HID
  report descriptors CAPTURED off real devices, on the host. Run by
  `ondemand_sweep.py`; needs gcc and nothing else.

  **The fixtures are captured, not invented**: a Logitech G305
  receiver's mouse and keyboard interfaces (read with
  GET_DESCRIPTOR(0x22) at bind time) and QEMU's usb-mouse and usb-kbd --
  and one INVENTED, for the LED layout no capture has (a report ID,
  usages listed one by one, padding before them).
  A descriptor written by whoever wrote the parser proves only that the
  two agree with each other.

  **Why the host rather than a guest.** The parser decides where a
  device's buttons and axes sit inside its reports, and its failure is
  not a missing feature but a pointer flying across somebody's screen,
  with a person as the only oracle. The descriptors are small and
  fixed, so the whole question can be asked on the host -- which is
  also the only way to cover a device nobody here can plug in.

  It asserts the derived layout field by field (offsets written out by
  hand from the decoded descriptor), that a keyboard's keycodes are an
  ARRAY rather than a bitmap, a round trip through a synthesised report
  including a NEGATIVE axis delta, and that every malformed input --
  truncated, empty, garbage, an impossible report size -- is REFUSED
  rather than turned into a plausible-looking layout. The refusals
  matter most: a refusal sends the driver back to the boot protocol,
  and a plausible-looking layout is the one that gets used.
- **`desklet_draw_hostcheck.py`** -- the desklet host's `dk_draw.c`, which
  works out again only the rect where a desklet's content changed, with the
  host gcc under ASan and UBSan over stand-ins for the toolkit: after each
  seeded step (content, look, outline, scale, size, strip, hover) the frame
  must be byte for byte the one a new desklet draws, and a content-only step
  must not paint the ground again. Prints a hash of every frame, so two
  versions of the file can be compared. `--positive-control
  reach|black|outline|strip|ground`, each must fail. Needs only gcc.
- **`icon_place_hostcheck.py`** -- compiles `userland/libs/base/icon_place.c`,
  the cells of a hand-arranged desktop's icons, and holds it to a model of the
  rules written in Python: 400 seeded desktops, each filled and then dragged
  about, every cell compared after every step. Saved cells kept, the others
  into the first free ones, a cell this screen does not have shown inside it
  with the saved one kept, a drop and a set's drop, no two icons in one cell,
  and `col,row` read back with damage refused. `--positive-control
  [home|set|clamp]` breaks one rule each.
- **`uregion_hostcheck.py`** -- compiles `userland/libs/base/uregion.c`, the
  rect-list region the compositor clips each window to once the opaque
  windows above it are subtracted, with the host gcc, and replays every
  operation on a Python pixel set: the rects must be disjoint, EXACTLY
  the bitmap when nothing overflowed, and a SUPERSET of it when the
  32-rect bound was hit (a clip may err large, never small). Seeded
  random sequences plus the shape the compositor actually cuts -- a
  stack of equal windows with rounded-corner holes. Also `uregion_diff()`,
  which uapp measures a present's damage with: every changed pixel
  covered, at most `max` disjoint bands, none for equal buffers, tight
  when nothing was folded. `--positive-control subtract` drops the band
  below a cut, `--positive-control diff` stops a band widening right;
  each must fail. Needs only gcc.
- **`urgn_hostcheck.py`** -- compiles `userland/libs/base/urgn.c`, the growable
  region w16's GDI regions and DC clips are, under ASan and UBSan, and
  replays seeded random set-rects, adds, cuts, unions, intersections,
  subtractions, xors and offsets on four registers (an operand may be the
  destination) on Python pixel sets: the rects must be disjoint and
  EXACTLY the bitmap -- no cap, unlike `uregion` -- with bbox, area,
  containment, overlap and equality agreeing; forty one-row spans must
  coalesce to one rect, a five-step staircase to five. `--positive-control
  cut` drops the strip below a hole, `--positive-control coalesce` merges
  rects that share only part of an edge; each must fail. Needs only gcc.
  In `ondemand_sweep.py` (`urgn_host`).
- **`utween_hostcheck.py`** -- compiles `userland/libs/base/utween.c`, the
  desktop's one easing tween, with the host gcc and checks the
  PROPERTIES a motion must have rather than an oracle (there is no
  reference easing library, and the curve's exact shape is a taste): it
  starts at `from` and lands EXACTLY on `to`, never moves back, covers
  more than half the distance in the first half of the time (ease-out),
  goes inactive exactly at the end, and a retarget mid-flight continues
  from the value at that instant without a jump. Possible on the host
  because the tween takes its clock as an argument. Its first run caught
  a rounding overshoot (100 -> 0 visited -1 for a frame) before any
  guest had drawn with it. `--positive-control` compiles a LINEAR curve
  and must fail on the ease-out check. Needs only gcc.
- **`menuconfig_hostcheck.py`** -- `make menuconfig` on a COPY of
  build.conf: the model (groups and help cover every option, a local
  save writes only build.local.conf, `S` changes exactly the changed
  lines and keeps every comment) and the real curses UI in a
  pseudo-terminal, driven by terminfo's own key sequences -- `ESC [ B`
  is not xterm's Down with the keypad on, and reads as Esc, which quits.
  Also: a profile read on top with the local file ignored, the publish
  rule (build.conf alone or `release`), loading and writing a profile
  (into a scratch `configs/`), the module check on the build's objects,
  the boot-word table and its toggles, and the picker in the pty.
  `--positive-control` makes the local save write build.conf; red.
- **`bisect_hostcheck.py`** -- `bisect_build.py` on a toy repository: a steady
  failure pinned on its commit past one that does not build (skipped,
  never judged), the worktree removed and unregistered, a range where
  nothing fails refused, and a 1-in-3 flake pinned with `--runs 3`.
  `--positive-control` bisects the flake with one run per commit; red.
- **`failure_bundle_hostcheck.py`** -- `failure_bundle.py` against a fake
  console and QMP: every file written and the index naming the check, a
  second failure taking nothing, a guest command that comes back cut
  short ending the ring-3 part while QMP still runs, `off` being off.
  `--positive-control` sends the commands with no deadline, which the
  fake guest refuses; red.
- **`quiet_screenshot_hostcheck.py`** -- `QMPSession.screenshot()`'s
  settled dump against a fake guest and clock: after a `gui sync` with
  nothing presented since, one dump and no wait; a click whose frame
  lands after the call is the frame kept; an act after a sync ends what it
  promised; a present during the dump is not kept on the compositor's
  word; with a lease or no console two equal dumps decide; presents that
  change no pixel settle on the pixels; a screen that never stops gives up
  within its budget; `gui_debug._READS` tells a read from an act.
  `--positive-control` makes `GuestClock.act()` a no-op, so the frame
  before the click is kept; red.
- **`fsdeps_cache_hostcheck.py`** -- gui_regress's input cache hashes what
  a tool read, not when or where it was made: a stamped file gzipped at two
  times or with two commit ids hashes the same (`/install/kernel.bin` is the
  kernel gzipped) while a gzip file with no stamp keeps its raw bytes, two
  files differing only in the commit id hash the same, and `build/`'s top
  and a scratch home under `build/hostui/root/` are no host input while a
  deeper `build/` folder and `tools/` are. A file a tool rewrote and read
  back is stored as it is after the run, and why a tool runs is named in
  one line and between two passes. `--positive-control` hashes gzip
  without decompressing, keeps a stamp array's padding, records every
  listing and stores with the run's own Hasher: five checks red.
- **`snapshot_hostcheck.py`** (gate) -- a suite or gate runs in a copy of the
  checkout (`tools/lib/snapshot.py`), on a small git repository of its own:
  an edit made meanwhile does not reach it, its exit code and SIGTERM
  travel, a second run is refused, a killed run's copy is swept, and a
  gate's copy is offered for publishing for the commit it passed on alone.
  `--positive-control` makes every commit look the same, and must fail.
- **`tree_lock_hostcheck.py`** -- the test lock's PreToolUse hook refuses
  every way a source file changes while a test reads the tree, and
  nothing else. Holds the lock, feeds `tree_lock.py hook` 19 tool calls
  -- the Edit tool, `sed -i`, `perl -pi`, a redirection, `tee`, a heredoc
  `open()`, `make`, `git stash` refused; reading, scratch files, `docs/`,
  `tools/`, `build/`, `2>&1` allowed -- and compares the verdicts. Exists
  because a `sed -i` went through during a preflight on 2026-11-04: the
  hook judged only Edit/Write and `make`/`git`. `--positive-control`
  asks without holding the lock, so the refusals come back allowed and
  the run fails. In the gate.
- **`caret_hostcheck.py`** -- compiles `userland/libs/ui/uui_caret.c`, the
  one blink every text caret shares, and drives it the way the
  compositor's loop does: park until the caret's deadline or the next
  clock tick, paint the clock's frame (which asks `uui_caret_visible()`
  with the clip elsewhere, so the field's pixels do not change), then
  ask the caret. With the clock at every 5 ms of its second, on time
  and waking 30 ms late, it asserts what the field SHOWS: on in even
  half-periods, off in odd ones, for the whole blink; solid at the end;
  one repaint asked per phase; `uui_caret_blink_on()` (w16's DOS cursor,
  solid when it is 0) answering the setting; and a field that loses focus stops the
  asking within a phase. `--positive-control` restores the logic that
  took any `visible()` call for the phase's repaint -- frozen at 26 of
  200 alignments when 30 ms late -- and must fail. Needs only gcc.
- **`ucrt_hostcheck.py`** -- compiles `userland/libs/ui/ucrt.c`, the CRT
  effect, with the host gcc and the tree's `-ffreestanding`, and checks
  every pass against a plain integer model of it written in Python: the
  2x2 average, the box blur, the glow, the screen blend, the mask, the
  row x column gain and the bilinear warp, within 1 per channel (the
  screen's 255 + glow rounding to 256 is clamped before the gain, not
  after). The curve's geometry is read from the code's own map, so this
  checks the sampling, not the float maths that places it --
  `crt_test.py` clicks through the curve for that. Odd sizes are in the
  set because the glow pads its half image to even ones.
  `--positive-control` drops the padding row's copy between blur passes
  and must fail; `--bench` prints ms per preset at 640x480 and 1440x1080.
  **`--against REV` is the check for a speed-up that must change no
  pixel**: the same cases plus sizes up to 1440x1080, through this
  tree's `ucrt.c` and REV's (`git show`), compared byte for byte, map
  included. The model's +-1 tolerance cannot see a one-unit slip; this
  can. On the machine itself, `/tests/ucrt_bench [W H [FRAMES]]` times
  each preset per pass (glow, compose, warp) into a plain buffer, and
  DOOM's FPS line carries the same split.
  (`/tests/uglyph_bench [PASSES]` is its sibling for `ui/uglyph.h`: a
  page of text in three faces at three sizes, first pass vs a repaint --
  a repaint as slow as the first pass is a cache that cannot hold the
  page. `/tests/widget_bench [FILE.theme]` times the common controls, and
  a list, a table and a menu with their rows, in a theme.)
  **BENCH WITH THE TREE'S FLAGS**: `-ffreestanding` implies
  `-fno-builtin`, so a small `memcpy()` that the host inlines is a call
  in the tree -- a vector load written that way made the effect twice as
  SLOW on the ASUS while a plain host build showed it 3x faster.
- **`usolid_hostcheck.py`** -- `usolid_slice()`, the Desktop cube's
  damage, on the cube, the pyramid and the ball, with the host gcc. After
  four cuts each solid must be closed and wound one way. Every directed
  edge needs its reverse, matched by position, which a missing cap, a cap
  wound backwards, or faces meeting a rounding apart would all break.
  Each cut must sit at its depth as it is made, and the cap must show the
  interior rows. `--positive-control` breaks each of those in turn and
  requires the finding aimed at it. In `ondemand_sweep.py`.
- **`teapot_hostcheck.py`** -- compiles Shapes' teapot mesh
  (`userland/apps/demos/gfxdemo/teapot.c`) and `ugfx_tri3d()` (`userland/libs/ui/ugfx_tex.c`)
  with the host gcc. The mesh is judged against a FLOAT evaluation of
  the control points parsed out of teapot.c itself (every vertex within
  0.002 units), and its normals by where the teapot's SHAPE says they
  must face -- body away from the axis, lid top up, bottom down --
  rather than by a second copy of the same cross product. It also holds
  teapot.h's winding claim (a face toward the eye has a positive
  screen-space area, the sign Shapes culls by). The rasteriser: two
  PIERCING triangles give the same pixels in either order through a
  depth buffer (bar the crossing line, where depths tie) and different
  ones without it -- which is the control that the scene overlaps at
  all -- and a Gouraud triangle carries its corners' shades.
  `--positive-control` breaks the mirror's winding fix-up, teapot.h's
  triangle winding and the depth test ONE AT A TIME, and requires the
  finding aimed at each -- the winding check reads the triangles through
  `teapot_cell_tris()` itself, so it tests the header rather than a copy
  of it. Needs only gcc.
- **`des_hostcheck.py`** -- `userland/libs/base/udes.c` against `openssl enc
  -des-ecb` (OpenSSL 3 keeps DES in its legacy provider, which the tool
  loads), 300 random key/block pairs plus FIPS 81's worked example, each
  also decrypted back. DES is here for VNC's password check only, where
  a wrong cipher is indistinguishable from a wrong password.
  `--positive-control` breaks the key schedule's shift table in a copy
  -- a fault a round trip alone would pass, since a wrong schedule is
  still a permutation.
- **`uexpr_hostcheck.py`** -- `userland/libs/base/uexpr.c`, the sums Start's
  search and the Calculator answer, against Python evaluating the same
  text: known cases (precedence, a right-grouping `^`, `-2^2`, what a `%`
  is a percent of, the decimals a double holds, and texts that must not
  count as a sum -- a bare number, `1/0`, `a-b`), the Calculator's question
  (functions, constants and `!` in degrees and radians, why a sum has no
  answer, the previous one at full precision), then 5000 random expressions. `--positive-control` drops the precedence
  of `*` and `/` in a copy.
- **`tosh_hostcheck.py`** (gate) -- the shell's scripts against dash's.
  Both are built here, tosh's `userland/libs/base/tosh*.c` under
  AddressSanitizer and UBSan over a small `<rt/sys.h>`
  (`tools/hostchecks/tosh/`), dash from the vendored sources and the tables
  the image's build generated; every case of
  `userland/tests/toshscript.cases` runs in both and must give one output
  and one status. Then two seconds of damaged scripts through tosh's
  reader (`--fuzz SECONDS`). `-k NAME` runs the cases with that in their
  name, and `--keep DIR` leaves both shells there, which is how a script
  from elsewhere is tried: the same command under each. It takes 5 s.
  `--positive-control` breaks ten rules, one a copy; each must go red.
  **It says nothing of this kernel's spawn, fork and signals**:
  `/tests/toshscript_test` runs the same file on the image.
- **`scripttools_hostcheck.py`** (gate) -- `sed`, `expr`, `od`, `grep`,
  `tput`, `diff`, `cmp` and `patch` against GNU's. Each is built here from `userland/utils/` over
  tolibc's regex, under AddressSanitizer and UBSan, and every script of
  `userland/tests/scripttools.cases` runs with ours on the PATH and again
  with the host's: both must give the output and the status the file has. A
  name starting `own:` has no such oracle. Then random `sed` scripts through
  both seds for three seconds, some twelve thousand (`--fuzz SECONDS`).
  `--record` writes GNU's answers into the file after a new case, `-k NAME`
  runs the cases with that in their name, and `--keep DIR` leaves the tools
  there, which is how somebody else's script is tried with them.
  `--positive-control` breaks a rule at a time in a copy; each must go red.
  **`/tests/scripttools_test` runs the same file on the image**, which has no
  GNU to ask.
- **`diffpatch_hostcheck.py`** (gate) -- `diff` and `patch` on random files,
  some four thousand in four seconds on every core (`--seconds`, `--seed`),
  with `scripttools_hostcheck.py`'s builds. A diff must have as few changed
  lines as GNU's `diff --minimal` and make the new file in GNU's `patch` --
  not the same text, for among equal lines several answers are right. A patch
  put into a file edited since must leave GNU's file, rejects, messages and
  status; the two places GNU runs two lines together at a missing newline are
  allowed for by name. `--positive-control` breaks a rule at a time and stops
  at the first failure.
- **`tz_hostcheck.py`** -- every city in `data/etc/timezones`, worked out by
  `userland/libs/libc/tz_rules.c`, against this machine's tzdata (Python's
  zoneinfo): each change of its clock for nine years ahead, and `mktime()`'s
  reading of a wall clock around the next few, an hour shown twice both ways.
  Red with nothing changed here means a government changed its rule and
  tzdata was updated: correct the city's row, or add a rule. An older tzdata
  than the rows were checked against is a SKIP. `--positive-control` reads
  the southern summer as the north's in a copy. In every preflight.
- **`heap_hostcheck.py`** -- builds `kernel/lib/heap_core.c` (malloc for
  both rings) with the host gcc and fuzzes it: millions of seeded
  `kmalloc`/`krealloc`/`kfree` steps over a few thousand live,
  pattern-filled blocks, plain and with `heap debug` on, checking every
  byte, alignment, `kmalloc_size()`, and `heap_validate()` (the
  size-class free lists against the block list) every 20 000 steps.
  Then ring 3's slab front end (`userland/libs/libc/malloc.c`) over the same
  heap: that fuzz through `malloc`/`calloc`/`realloc`/`free`, and four
  threads freeing each other's blocks. `--netsurf PAGE` preloads the same allocator into the host's NetSurf
  and times a layout against glibc's -- the measurement that found the
  old first-fit walk quadratic. Every kernel-heap fuzz runs over three
  sources of memory (`HEAP_RETURNS`): a break that only grows, with other
  people's pieces in between; the kernel's side, where a region a free
  empties goes back (`munmap`, so one given back while still in use
  crashes) and after freeing everything at most the kept cushion may still
  be mapped; and ring 3's mix of the two. Half the blocks come from
  `kzalloc()` and must be zero throughout, and a heap with only scraps free
  must not take a region for every request.
  `--positive-control` builds broken copies -- the first bins bug (a
  merge unlinking a block never listed), a region given back with a
  live block in it, scraps counted as the cushion of kept regions, and
  each of the four places that move the mark
  `kzalloc()` trusts -- and passes only if each is caught. In
  `ondemand_sweep.py` as `heap_host`.
- **`hash_hostcheck.py`** -- compiles `/lib/libhash.so`'s two algorithms
  (`userland/dynlib/uhash.c` plus `kernel/lib/kcrc.c`) with the host gcc
  and judges them against Python's `hashlib` and `zlib`. ~2,150 vectors:
  every size from 0 to 129, the powers-of-two boundaries, and forty
  random sizes, each fed through in seven different chunk sizes so a
  block boundary lands INSIDE an `update()` call rather than between
  two.

  **The oracle is in the standard library**, so unlike the other
  hostchecks here this needs nothing but gcc -- no Pillow, no ffmpeg.

  `--positive-control` edits a COPY of each source (one wrong rotate in
  the SHA-256 round, one wrong polynomial bit in the CRC) and requires
  the sweep to go red; the originals are never touched, which is what
  keeps the control out of shipped code. Measured: 2,137 of 2,150
  vectors disagree under it.

  ON DEMAND: it needs a host gcc, and the gate must not start requiring
  one.
- **`divti3_hostcheck.py`** -- compiles `userland/libs/libc/divti3.c` with
  the host gcc and judges the 128-bit division helpers against Python's
  arbitrary-precision integers. 17,022 vectors: every pairing of
  sixteen edge values (the 32-, 64- and 127-bit boundaries, powers of
  two, all-ones) and then 4,000 random pairs whose two widths are drawn
  INDEPENDENTLY, so `a/b` spans "both small", "both large" and "one of
  each" -- which is what decides whether the 64-bit fast path or the
  shift-subtract loop runs.

  **The oracle is arbitrary precision**, so it is the answer by
  construction rather than by a second implementation agreeing. Needs
  nothing but gcc.

  **One case is excluded and the exclusion is the interesting part.**
  `INT128_MIN / -1` has no representable quotient, so C leaves it
  undefined; Python's mathematically-correct `+2^127` would fail a
  correct implementation. libgcc returns `INT128_MIN` there and so does
  `divti3.c` -- confirmed against the host's libgcc rather than assumed.
  Divide-by-zero is not covered either: it raises #DE by design, which
  a process expecting to keep running cannot probe.

  `--positive-control` breaks the 64-bit fast path in a COPY and
  requires the sweep to go red. It is deliberately the FAST PATH rather
  than the loop, so the control also proves the sweep reaches small
  operands at all -- a sweep of large random values alone would never
  enter that branch. Measured: 2,332 of 17,022 disagree under it.

  ON DEMAND: it needs a host gcc, and the gate must not start requiring
  one.
- **`browser_hostcheck.py`** -- NetSurf's layout on SaunaOS against the
  SAME pinned source built on the host (`docs/design/browser-design.md`,
  stage 1). Every page in `data/tests/web/` (`/tests/web` on the image)
  is opened and redrawn by the headless `monkey` front end on both
  sides, and the title, the laid-out extent and every PLOT line of the
  redraw must be identical. monkey measures text at a fixed width per
  character, so no font enters it: a difference is the PORT's.
  On demand (`ondemand_sweep.py`'s `browser_host`), and a skip without
  the host build. **Status lines are not compared** -- their count is
  timing -- and the guest is PACED with sleeps in one dash script
  (`--load-s`, `--redraw-s`), because the debug console cannot feed a
  running program's stdin; a page that did not finish is reported as
  "not loaded within N s", never as a layout difference. Shown red by
  breaking Windows-1252's euro in libparserutils' table. The host side
  runs under `LC_ALL=C`: an inherited comma-decimal `LC_NUMERIC` writes
  a path's "WIDTH 1,000000", which `svg.html` was the first page to
  print. `nsmonkey` names a local file's type with `ufileurl_mime()`, the
  table `/bin/webcontent` uses -- SaunaOS has no `/etc/mime.types`, and
  monkey's built-in fallback knows no `.svg`.

  **`--js`** runs both engines with NetSurf's `--enable_javascript=1`
  (each monkey is off by default, as upstream's is): `script.html` is the
  page whose drawing depends on it, so a difference there is the Duktape
  port's -- tolibc's maths and clock, the `-nostdinc` build
  (`ondemand_sweep.py`'s `browser_host_js`). The flag goes BEFORE the
  guest's `--weak-entropy`: NetSurf's option parser takes the word after
  a bare `--flag` as its value. `fileref.html` is skipped in both modes:
  it names the guest's own `file:///tests/web/bands.png`.

  **`--scheme http` or `https`** has the GUEST read the same pages from
  `web_server.py` (https with a test CA put in its `/etc/ssl/certs`)
  while the host still reads files: layout does not depend on how the
  bytes arrived, so a difference is the fetcher's. `net.html` exists for
  this mode -- every older page arrives in ONE chunk with no separate
  resource, and dropping a byte per chunk turned none of them red;
  dropping every other chunk turns `net.html`'s extent red. https gets
  12 s to load by default (three handshakes under TCG), and a page whose
  `Done` came only DURING the redraw counts as not loaded -- it used to
  read as a two-line plot difference. `HOST_LACKS` names the pages the
  host cannot judge (`photos.html`: it is built without libpng and
  libjpeg), each with its reason.
- **`components_hostcheck.py`** -- the optional components' build half
  against fixture trees it makes: the shipped definitions pass; each
  fault the check exists for is reported (a missing path, a path in two
  components, a bad `Needs=`, a hand-written `Size=`, a GPL-built
  program in an MIT component, half a `Built=if-present` one); the
  staged `Size=`/`Files=` count a carved-out file (`/tests/nsmonkey`) to
  its owner; and `update_server.py`'s manifest tags each line with its
  `component=`, none in the base or `/etc`. `--positive-control` leaves
  each fault out and must fail. Python only; a `gate` check.
- **`umd_hostcheck.py`** -- compiles `userland/libs/base/umd.c` with the host
  gcc and renders every `docs/commands/*.md` page through it at 40, 80
  and 132 columns, plus the three field lookups (`umd_title`,
  `umd_field`, `umd_section_para`). No guest, no Pillow, no oracle
  beyond the pages themselves.

  **What it asserts is invariants, not an expected rendering.** A
  golden file for 109 pages would have to be regenerated every time
  anyone edits prose, and nobody would read the diff. Instead: the
  output is pure ASCII; every line fits the requested width unless it
  was COPIED verbatim rather than wrapped (a code block, or one word
  longer than the screen -- neither of which a wrapper may break);
  `**` does not survive into wrapped prose; the Synopsis block --
  the text `check_docs.py` already pins to the program's `cmd_usage()`
  -- comes out intact; and the lead paragraph of every Description has
  BALANCED backticks.

  **Comparison is on letters and digits only.** The renderer changes
  punctuation on purpose (backticks and asterisks go, an em dash
  becomes `--`), so comparing raw text would report every one of those
  as a wrapping failure.

  It found five real bugs the day it was written -- a paragraph's line
  break not being fed as whitespace, so the last word of one line and
  the first of the next were joined; unwrapped headings; a table of
  empty headers read as a rule row, which made the first DATA row the
  header for every row after it; a code block re-opened per line; and a
  cell splitting at a `\|` inside its own code span. It also found the
  SIX PAGES whose Description opened with a fragment of a table cell,
  unclosed backtick and all, since the day they were written.

  `--positive-control` renders every page with the wrap disabled and
  requires the width check to fail. Measured: 667 violations.

  ON DEMAND: it needs a host gcc, and the gate must not start requiring
  one.
- **`term_scheme_hostcheck.py`** -- reads every
  `data/usr/share/terminal/*.scheme` on the HOST and reports what each
  colour will actually be once the Terminal has loaded it. No guest, no
  compiler, a fraction of a second.

  **What it is for is the PERMUTATION.** A scheme file is written in
  ANSI order -- black, red, green, yellow, blue, magenta, cyan, white,
  then the eight bright forms -- which is the order every published
  palette is published in, so one can be copied in without being
  rearranged by hand. A cell in the emulator holds an `enum vga_color`,
  where blue is 1 and red is 4. `userland/apps/apps/terminal/term_conf.c` permutes
  between them through the kernel parser's own `ansi_color()`.

  That step is the part nobody can check by looking, and it has already
  been wrong once: `Foreground=`/`Background=` name a `Color<N>` like
  everything else in the file, and taking one as a VGA slot put
  Solarized Dark's foreground on light red. It rendered, it looked like
  a colour scheme, and it was not the one in the file.

  So the ANSI table is written out here a SECOND TIME rather than parsed
  out of `ansi.c` -- an oracle that read the table it is checking would
  agree with it by construction. If `ansi.c`'s table changes this must
  fail and be corrected by hand; that is the point of the copy. It also
  refuses a file with a missing or malformed key, an index outside
  0..15, or a default pair whose two colours are equal (which parses
  perfectly and draws invisible text).

  `--positive-control` additionally fails any scheme the permutation
  actually MOVES, and reports how many -- two, the Solarized pair, being
  the only shipped schemes whose default pair is not already at 0 and 7.
  A control that reddens nothing has measured nothing, so it exits
  non-zero when none moved. Named by `ondemand_sweep.py`.
- **`ugfx_fill_hostcheck.py`** -- compiles the real
  `userland/libs/ui/ugfx_fill.c` with the host gcc, records the alpha each
  pixel is given through a stub `ugfx_blend_pixel()`, and compares the
  coverage of circles, an ellipse and polygons against Pillow drawing
  the same shapes at 64x and box-reducing -- the convention both sides
  share is ugfx.h's (an integer point is a pixel's centre). Asserts the
  footprint (inside full, outside empty), a GRADED edge, and per-pixel
  and mean error within tolerances set from measurement. **The oracle's
  resolution matters**: at 16x, Pillow's fills including their boundary
  grew every shape by half a sample, a systematic +8 per edge pixel that
  looked like this file's error. `--positive-control` rounds the alphas
  to 0/255 (an aliased fill) and must go red. In `ondemand_sweep.py`.
  The sub-pixel `ugfx_fill_polygon_fx()` and `ugfx_fill_annulus_fx()` (a
  clock's hands and ring) are held to the same oracle.
- **`ugfx_pix_hostcheck.py`** -- compiles `userland/libs/ui/ugfx_pix.c` (the
  C reference), `ugfx_pix_sse2.c` and `ugfx_blur.c` with the host gcc
  and requires every SIMD op to produce the SAME BYTES as C: mix and
  blend exhaustively over every channel triple, the box passes and the
  2x resample on random pictures of every small size and radius (past
  r = 128 the SIMD tier falls back to C), and `ugfx_blur_rect()` end to
  end with each tier selected; `fill` and `to_screen` (the framebuffer
  copy, streamed where aligned) at every alignment. "Within one" fails, because a tier's
  +-1 is a seam on screen and a blur cache that misses after a switch.
  `--positive-control` drops the box average's carry and the /255's +1
  and must go red in both groups; `--bench` prints ns/pixel per tier.
  About a second; in `preflight.sh`.
- **`uwmf_hostcheck.py`** -- `userland/libs/media/uwmf.c`, the Windows metafile
  record decoder w16's PlayMetaFile and its OLE pictures draw through,
  compiled with the host gcc under ASan and UBSan. A metafile built by a
  writer in the tool -- MS-WMF's record layouts, arguments last first,
  sharing no code with the decoder -- must decode to exactly the records
  written (function, words in GDI's order, colours, ROPs, object slots,
  points and polygon counts, text and ExtTextOut's advances, a DIB's
  length, a font's face), bare and behind a placeable header; then
  thousands of mutated and truncated copies, which must decode, end or be
  refused and never read past the bytes. `--positive-control` drops the
  Polygon record's point-count bound (the fuzz goes red) and keeps the
  file's argument order (the comparison goes red). In
  `ondemand_sweep.py`; w16 is a side project and in no gate.
- **`w16_hostcheck.py`** -- w16's NE parser (`userland/utils/w16/ne.c`,
  `ne_info.c`) compiled with the host gcc under ASan and UBSan. For every
  sample in `userland/utils/w16/samples/`, `w16 --info`'s lines must EQUAL
  `gen_ne.py --dump`'s (import names aside) -- two independent readers;
  hello's imports must resolve to their names; and thousands of mutated
  and truncated copies go through the parser, every relocation, entry,
  module name and segment byte, which must parse or be refused and never
  read outside the image -- and every RESOURCE, its bytes and lookups by
  number and name (also through an RT_NAMETABLE, which `dialog.exe`
  carries: NUMBERBOX is dialog 100). `--positive-control` drops the segment bound
  (the fuzz must go red, a heap-buffer-overflow) and reads relocation
  sites from the wrong word (the comparison must go red); dropping the
  resource bound alone also goes red (checked with `mutate.py`). In
  `ondemand_sweep.py`; w16 is a side project and in no gate.
- **`dos16_hostcheck.py`** -- w16's DOS machine headless
  (`docs/design/dos-design.md`): `cpu16.c` in real mode, `mz.c`, `dos16.c`,
  `bios16.c`, `pc16.c`, `kbd16.c`, `dosfs16.c`, `fcb16.c`, `vga16.c`, `vgacard16.c`, `command16.c`, `conline16.c`, `mouse16.c`, `dma16.c`, `sb16.c`, `audio16.c`, `dosdpmi16.c`, `dpmi16.c`, `xms16.c`, `ems16.c`, `dosmach16.c`, `vbe16.c`, `snap16.c`, `dossnap16.c`, `cdrom16.c`, `pci16.c`, `voodoo16.c`, `voodoo16_raster.c` and `voodoo16_tmu.c` (video memory over POSIX shm in the shim; with libmedia's `uopl.c` and the vendored Nuked-OPL3 it compiles, `uadpcm.c`, and `umidi.c` over the SoundFont synth through `midi_hostcheck.py`'s `rt/sys.h` shim) with
  `tools/w16/dos16_check.c`, under ASan and UBSan. A CD-ROM DRIVE TAKES NO WRITES: `tools/w16/dos/cdro.asm`
  over a writable folder as `--cd` and `--d` (every write call 05h or FFh, a read still read, the folder
  as it was; four controls). INT 21h 5Ah: `tools/w16/dos/tmpfile.asm` (a `\` added, 8 hex digits, a
  taken name tries the next, a volume label refused; three controls). TRANSLATED CODE STAYS IN ITS
  BLOCK: `tools/w16/dos/devloop.asm`, Mode X's window stored to and loaded from in hot loops -- the
  interpreter's sum, each access called out inside its block per `--jit-stats` -- and gpmjit's CLI and
  STI never called out (two controls). `--d DIR` is labelled by DIR's name. THE CD-ROM DRIVE: `tools/w16/dos/cdtest.asm`
  against discs it makes (xorriso's ISO as raw MODE1/2352 sectors, ffmpeg's tracks): an `.iso` alone,
  one BINARY file with a PREGAP, and a file a track as WAVE, FLAC, Ogg and MP3 (libmedia's decoders
  built in) -- MSCDEX's drive, version, table of contents and label (READ LONG and 1505h), track 2's
  441 Hz played, paused, resumed and stopped, and a snapshot restored mid-track sample for sample; four
  controls (a cooked read keeping the header, a PREGAP taking no time, the music at the mixer's rate, a
  snapshot forgetting it). SNAPSHOTS: `tools/w16/dos/snaptest.asm` (a file
  read and one written through handles, an EMS page, a VESA bank, the speaker and an OPL3 note) saved
  at 1500 ms and restored in a new process, over itself 3000 ms in, and over a later state of itself,
  each compared with the whole run frame for frame, millisecond of sound for millisecond, SNAP.OUT and
  a hash of the whole arena (`--digest`), one saved with a picture asked for and not yet drawn;
  `dpmitest` restored in protected mode -- seven controls (a picture's old pointer kept, a file
  reopened at its start, video memory not restored, the OPL3 restarting silent, a zero page keeping
  what was there, the shells lost, a DPMI client's interrupt hook lost), each red; `nestdpmi` saved
  with its copy nested over it and restored (a control: the chain restored without its upward links). Real mode's unit cases
  (a hundred names looked up in a folder read it once, and a file made, renamed or deleted since is seen at the next;
  `findlist`'s walk of a folder reads it once too, `--listings`;
  a segment is a paragraph, a word at FFFFh faults, far transfers, INT
  through the vector table and a hooked vector chaining on, the BOP, A20,
  HLT as idle and a hardware interrupt waking it, protected mode's C4 C4
  still undefined); each sample's MZ header as `mz` prints it against a
  Python reading of the bytes; `hello.com`, `helloexe.exe one two`,
  `keys.com` and `tools/w16/dos/`'s `memtest`, `keytest` (its own INT 9
  and 1Ch chained, a typed line, a waited key, 18 idle ticks), `timertest`
  (the PIT at 1000 Hz under its own INT 8, about 500 emulated ms),
  `sshold` (two stacks swapped by three forms of an SS load under 4000 interrupts, none between SS and SP),
  `autospd` (Auto's speed, counted in 16-bit work: unmoved by a "386?"
  test, a 486's after a second of 32-bit code, slow again in a child),
  `synctest` (IRQ 0 synced to the retrace, Tyrian 2000's way: one a frame
  from the control word's edge, taken at a brief unmask), `necheck` (an NE
  marked for OS/2 runs its DOS stub), `pestub`, `pestd` and `pestmsg`
  (a PE whose stub is a program of its own runs it; a short stub in
  MSVC's shape, and one with a linker's "cannot be run in DOS mode",
  stay refused), `loadtest` (real mode's single-step
  trap counted across an INT 21h and a POPF clearing TF, SGDT, INT 13h
  for no drive, a 55h child PSP ended back on the parent's stack, the
  timer's interrupt taken while spinning at a segment's offset 0),
  `int13test` (drive A:'s disk BIOS over a 1.44 MB image the check makes,
  `--floppy`: the type, 08h's geometry and INT 1Eh's table, the first and
  last sector by cylinder, head and sector, a write refused write-protected,
  a sector past the track not found, the equipment word's floppy and
  IOCTL 4408h's removable A:) and
  `filetest` (JFT handles, a dup sharing the position, find, a name
  padded with spaces opened and found, delete, and a deleted name still
  not found with the volume-label bit among its attributes; 71A0h's "no
  long names", 5Bh and 6Ch's actions, 68h, a find through `/`, `C:\NUL.TXT`
  the NUL device, 02h and 09h landing in a file made handle 1), `nestdpmi` (a DPMI client running a copy of itself
  that switches too, nested: its selector gone at its end, the parent's
  kept, and the parent's real-mode callback the copy reaches run as the
  parent -- 0204h finds the parent's INT 61h), `findlist` (a find's names
  in the folder's own readdir order, three files made B, C, A),
  `romfont` (F000:FA6E the 8x8 font 1130h hands out) and
  `fonttest` (`run --probe` in text mode prints `text COLSxROWS cell H`
  and the pixels: 1112h's 80x50, a glyph from 1100h and one written into
  plane 2, 8-dot cells, the 512-character maps) run
  to their end with keys typed by scan code and the screen read back as
  text, the clock's milliseconds and idle share asserted, and a program
  calling a missing function stopping with its name at the program's own
  INT; the screen's pixels against `vgafont16.c` (a glyph, the ninth dot,
  blinking, the cursor); the VGA a mode a run (`tools/w16/dos/gfxtest.asm`:
  13h, 12h's latches and write modes, mode X, CGA mode 4, 40 columns), each
  picture probed pixel by pixel (`run --probe "x,y;..."`, and `--ppm FILE`
  to look at one); the picture Retro Launcher keeps of a program (`tools/w16/dos/pictest.asm`,
  the screens a game goes through; `run --picture FILE` prints and writes the choice for any program); VESA a case a run (`tools/w16/dos/vbetest.asm`: the
  controller and mode blocks, banks 0-4, the scan line and display start, the rows the CRTC
  shows, WinFuncPtr, 16/24/32 bits, the 8-bit DAC, 102h, the linear bit) and from
  protected mode (`vbelfb.asm`: the frame buffer through DPMI 0800h, the
  copied protected-mode interface's display start, bank and palette); THE TSENG ET4000 (`et4k16.c`,
  `--video et4000`): `et4ktest.asm` a case a run -- detected as VDDSVGA.386 detects it, an unknown BIOS
  mode ignored, 38h's banks with a read bank apart from the write bank, the memory unchained (write mode
  1's latch copy, write mode 0's map mask), one store routine translated with the window closed then run
  both ways (`cpu16.h`'s live slot), CRTC 33h's display start, 13h from the same memory, 12h's
  planes a bank at a time and shown from the second, and the VGA card not taken for one -- and, locally, Windows 3.11 set up for "Super VGA (1024x768, 256 colors)" reaching
  Program Manager and a window dragged bank to bank, pixel for pixel; THE MOUSE UNDER WINDOWS 3.11
  (`mouse16.c`): `mousewin.asm` plays WIN386 -- 1605h's instance data put back puts the mouse back, 1607h's
  callout moves it and calls the handler, 1606h ends it -- and, locally (`wfw_mouse()`), `vmmouse.asm` in
  DOS boxes full screen, started in a window, two at once, and one drawing nothing to a window and back,
  each beside Microsoft's own MOUSE.COM: the same position, presses, handler calls and cursor, and Windows'
  arrow under a free pointer; A MODE SET INTERRUPTED (`bios16.c`): `modenest.asm` runs another DOS box's
  INT 10h in the middle of one, and its port writes stay the same; WHAT A CHILD INHERITS (`dos16.c`):
  `inherit.asm` -- EXEC and 55h leave out handles opened with mode 80h, 26h does not; and, locally
  (`wfw_screen()`), Windows' desktop whole after a full-screen DOS box on the ET4000; THE 3D CARD (`voodoo16.c`,
  `pci16.c`; `--manager nodpmi --3d voodoo`): `voodoo.asm` -- no DPMI host under `nodpmi`, the PCI BIOS
  and the card by its IDs, BAR0 through the BIOS and through CF8h/CFCh, sized and put back, initEnable
  gating fbiInit, the DAC's answer, fastfill, the LFB in 16 and 32 bits (a byte into a pixel, a dword across two), swaps immediate and two at the
  retrace, both still pending a third of the way down the frame though the render thread did one early (counted), a fill behind a waiting swap queued until it is done (status busy), FSTP into a register and a register hot under the JIT, 8,000 stores streamed into the LFB by a translated loop and read back (counted by `--jit-stats` as done in the block), plain writes then status polled until idle (a sleeping render thread woken for the poll, a hang a failure after 120 s) -- its text translated and interpreted,
  its picture's pixels with the card's output on, a recording begun from a snapshot replaying to the
  whole run's last picture, and "NO CARD" without one; and ITS DRAWING
  pixel by pixel (`dos16_check voodoo`, `tools/w16/voodoo_cases.c`, the chip driven by its registers
  with no DOS machine, each pixel against a value worked out beside it): coverage by the pixel-centre
  rule, clipping, Gouraud and the SST-1's colour wrap, the float registers, depth, blending, dither,
  fog, chroma key, and the TMU's point, bilinear, perspective, mipmap, combine, palette, NCC and
  configuration texel, big triangles' rows split between two threads leaving the same frame
  buffer as one, and each mode `voodoo16_modes.h` compiles a span for drawing random triangles as
  the generic span does (some whose row stays at the texture's corner while the mipmap level falls), each part with a control that breaks it; `voodoo.asm` again with `--3d-thread`,
  the card drawing on its own threads as the window does; `pmdos.asm`, a 16-bit DPMI client
  as Borland's RTM is one (a copy of itself left resident, the "MS-DOS" extension, DOS calls with selectors,
  both DTAs, 0400h's processor, INT 10h's palette with ES a selector, a file read into a mode X plane, #NP
  on a data load, a far CALL and a RETF); `cputest.asm` as a 486 and as a 386, translated and interpreted
  (1687h's processor, EFLAGS' AC through PUSHFD/POPFD, the 486's instructions or a 386's named stop);
  `latchtest.asm` (the display start taken as the retrace begins, the panning as it ends, and a picture
  inside the retrace the frame before); `pmloop.asm`, translated and interpreted alike (a 16-bit client's
  INT 21h hook chaining on to the host's stub by a far JMP, as Borland's RTM's does, asked 4201h four
  thousand times through a far CALL with the PIT latched after each -- the stubs' BOPs must run inside
  blocks (`jit16.c`'s `host_stub()`) -- then a selector's base moved by 0007h and read through in a hot
  loop; three controls: the BOP not counted, the BOP left to the dispatcher, the selector memo kept
  across a descriptor change); `pmidle.asm`, Windows' KERNEL idle call (INT 2Fh 1689h) for ever from a
  program's own protected mode, most of 2 s idle translated and interpreted and 1688h busy (two controls:
  the call unheeded, any INT 2Fh taken for it); and
  3000 mutated copies of each sample through
  the parser, loader and 8 emulated ms with no drive to touch. Under our
  COMMAND.COM (`run --shell`, a `.BAT`, or a folder: a prompt there):
  `exectest` (EXEC, 4Dh answered once, the child's memory freed, standard
  output redirected into a child, a missing program's error 2), `batch.bat`
  (`%1`, SHIFT, SET and `%VAR%`, IF ERRORLEVEL/EXIST/==, a GOTO loop, FOR,
  CALL, `>`, `>>`, `<` and a pipe through `upcase`), a prompt session (MD,
  CD, COPY CON, REN, COPY, DIR /B, DEL *.* asked, PROMPT, RD, Ctrl+C), a
  nested shell's own environment, Ctrl+C and Ctrl+Break in a batch's
  program; DOSKEY's keys and history, the template keys in COPY CON, KEYB
  with the check's own made Finnish table, DIR's orders, attributes, `/S`,
  `/P` and `DIRCMD`, a second drive (C:'s `DDRIVE`) keeping its own
  folder, and INT 2Eh (`tools/w16/dos/int2e.asm`) setting the master
  environment and running a program. `tools/w16/dos/fcbtest.asm` covers
  the FCB calls (29h's parse, records in order, at random and in blocks
  read back through a handle, a copied FCB, finds, wildcard rename and
  delete of two files), TRUENAME, 59h after a find, 69h, 26h and a
  handle find in capitals. `tools/w16/dos/mousetest.asm` covers the mouse
  on a timeline of host input (`run --mouse "MS at X Y W H;MS move DX DY;MS
  btn B;MS wheel N"`): an INT 33h handler on IRQ 12 through the slave PIC, 03h/05h/0Bh,
  the PS/2 BIOS's packets, the picture spanning a narrowed range, 04h
  clamped, and the cursor in the snapshot (`run --cell R,C` for its text
  cell; mode 13h's arrow probed pixel by pixel); the WheelAPI and double
  speed (its W tail), and 0Ah's hardware cursor (its H tail, `run --shape`
  for the cursor's scan lines). `tools/w16/dos/ps2aux.asm` covers the PS/2
  mouse at the 8042's auxiliary port: INT 11h's pointing-device bit, INT 15h
  C0h's table, the mouse's replies through D4h with 64h's bit 5, its packets
  to a program's own IRQ 12 handler, none while A7h has the port off; and
  `mousedemo.com p` (the sample through INT 15h C2h) hearing an unlocked
  pointer's move as one count a pixel, down as across, and a hundred moves
  in one millisecond arriving whole at the mouse's sample rate. The sound: the shipped
  sample `sbdemo.com` a part a run, its output written out (`run --wav
  FILE`, 48 kHz stereo, every emulated millisecond) and measured -- the
  PC speaker's 1000 Hz, 8-bit DMA's 441 Hz through a single block and
  auto-init blocks ended by DAh, 16-bit stereo's 882 Hz for its 200 ms,
  the OPL3's A440, ADPCM's 4-, 2.6- and 2-bit triangles to their exact
  peaks, MIDI through the MPU-401 and the DSP played by `toy-gm.sf2`'s
  flute (`run --sf2 FILE`, after the MPU-401's acknowledgements), two
  BELs as one beep -- by pitch, length and peak; and its card part: DSP
  4.05, the mixer, BLASTER, an OPL3 found by its timer, 1000 port reads
  taking at least a millisecond, and nothing played; and
  `tools/w16/dos/pwmtest.asm`, pulse-width sound on the speaker
  (RealSound's way: counter 2 in mode 0 re-armed from a 16 kHz interrupt),
  coming out as the 504 Hz square its widths make once the carrier is
  averaged away. `tools/w16/dos/dpmitest.asm` covers the DPMI host and
  XMS: a 386's FLAGS, the free user vectors, an XMS block copied to and
  back and locked, the switch as a 32-bit client, SGDT and SIDT, a descriptor, INT 21h
  reflected and its results back, 0300h, IRQ 0 in protected mode, INT 1Ch
  routed up and chained down, IRQ 0 coming up while a 0301h call waits
  in real mode, a callback, a divide error caught and stepped over, an
  expand-down segment (read above its limit, its E bit through 000Bh
  and LAR, a read below it a #GP caught and stepped over), DOS and
  linear memory, a freed selector popped as null, selector 40h over
  the BIOS data area, the virtual interrupt flag, IRQ 1 in protected mode
  reading port 60h and chained down to the BIOS's (two grey Downs typed,
  two keys buffered), a tick reflected down to real mode resuming the
  code it stopped with that code's own FLAGS (its handler set CF before
  chaining), and the raw switches
  (`run --trace` logs every DOS, BIOS and DPMI call, a DOS call's answer
  on a `->` line under it and a find's entry on a `found` line; `--cycles`,
  `--no-jit` as w16's, `--no-wait-skip` running every pass of a translated
  wait loop instead of passing its time idle; `--jit-stats` adds the instructions most often
  called out and the ones blocks most often end before; a `--keys`
  script WAITS ON THE SCREEN IT NEEDS rather than a guessed time --
  `{until X,Y=RRGGBB}` or `!=` holds it until the picture's pixel is, or
  stops being, that colour, `{at X,Y}` and `{bN}` move and click the mouse
  within it, and one that never held says so at the end; Ultima VII's
  menu, name screen and Journey Onward are driven that way). The machine a program's settings
  make (stage 5; `run --card NAME`, `--gus` for a Gravis Ultrasound beside it, `--gus-files DIR` to make its
  instrument files in DIR and mount them, `--mem MB`, `--manager emm386|noems|himem|nodpmi`, `--cpu 386|486`,
  `--video vga|et4000`, `--3d none|voodoo`, `--3d-thread` to draw on the card's own threads as the window does,
  `--trace-3d N` for the 3D card's first N accesses, `--record-3d FILE` to save every write to it
  for `dos16_check voodoo-replay FILE [--split] [--generic]` -- a bare chip replaying them, a hash of every
  picture swapped and of the last, and the cost a pixel, so a faster rasteriser is proven against
  the last one's pictures, then the share of pixels drawn by a span compiled for their mode and the
  modes that missed (`--generic`: none compiled, every mode listed -- each a line for
  `voodoo16_modes.h`); a snapshot restored while recording writes the card's state first, so a
  recording may begin there (the end of a run prints the card's frames, triangles, pixels and cycles a pixel) --
  `--last` for the
  last-run record's lines): `tools/w16/dos/cardtest.asm` on each sound card
  (BLASTER, the DSP's version, OPL2 against OPL3 by the status bits, the
  MPU-401, the mixer's registers), `tools/w16/dos/gustest.asm` on the Ultrasound (found, its memory and
  read-back; a ramped tone; a 16-bit loop sent by DMA, panned left; the timer's, DMA's and voice's interrupts;
  a snapshot sounding on sample for sample; the 190 instrument files' headers and envelopes, not made twice,
  and a C:\ULTRASND of the user's own winning), `tools/w16/dos/emstest.asm` (EMS found
  both ways, pages mapped and remapped through the E000h frame, 50h, 57h in
  and out, names, 58h, a reallocation, XMS 08h within a 4 MB cap and less
  what EMS holds, EMS off), `tools/w16/dos/v86test.asm` under each memory
  manager (PSP:2 kept through 4Ah; SMSW, IOPL and CR0 as MS-DOS 6.22 gave
  them on the reference VM with EMM386 and with HIMEM alone; LGDT taken
  under HIMEM, and under EMM386 stopping with its advice), `tools/w16/dos/emmref.asm`'s "Run with HIMEM
  only" offer (the record's `refused emm386` for a refusal, a wrapper's child, the LGDT stop and
  Windows' start-up broadcast, `B`, also typed at a prompt with its line kept; none for a program using
  EMS, one quitting after 6 s, or under NOEMS and HIMEM only), MOUNT at the
  prompt, HELP paged at the console and not into a file, and the record's `exit` and `used` lines. The program's own protected mode under HIMEM alone (cpu16.c's `gpm`),
  translated and then interpreted, each run to the same screen: `tools/w16/dos/unreal.asm` (Ultima
  VII's unreal mode -- a 4 GiB FS kept across real-mode loads in a translated loop, bytes above 1 MB
  read back through XMS 0Bh, a 2 MB limit, a 64 KiB overrun raising INT 0Dh once,
  an undefined opcode raising INT 6) and
  `tools/w16/dos/rawpm.asm` (a raw switch: its GDT, LDT, IDT and TSS, 32-bit code, a 286 and a 386
  gate, a #GP with its error code, IRQ 0 through its IDT while it HLTs) and `tools/w16/dos/gpmjit.asm`
  (its hot loops translated: DS and a far CALL's CS reloaded after the program moved their entries,
  a far CALL into code rewritten after it was translated (the far site's dropped block), one through an LDT
  switched and then cut short (the far site asks the table loaded now),
  a CLI and an STI in the 32-bit loop, PUSHFD's IOPL, single-step traps, a trap after a called-out
  MOV SS), `tools/w16/dos/v86mon.asm` (rings and V86 mode under a monitor of its own: ring 3's #GPs on
  ring 0's stack, a call gate's parameters, RETF and IRET outward nulling a ring-0 DS, V86 mode's
  INT 21h, CLI, STI, PUSHF, POPF and IRET trapped and emulated, IRQ 0 reflected into the BIOS, the I/O
  bitmap, IOPL 3's gates; the JIT kept out), and `tools/w16/dos/waitloop.asm`
  (Tomb Raider's frame-limiter shape waiting 2 s, most of it idle translated, in the same emulated
  time as interpreted; loops changing memory, carrying a register and moving an address register run
  every pass); `filetest` also deletes each
  file a find gives (none skipped), matches `A*.`, opens `A1.`, removes a folder, sets the verify
  flag and reads 36h's figures. With
  `~/CodingProjects/saunaos-other` here (local only; a SKIPPED line
  otherwise) MS-DOS 6.22's own TREE `/F /A`, DEBUG (load, edit, write),
  EXPAND (CALC.EX_ against the reference's CALC.EXE), QBasic's File Open
  and EDIT's File menu opened by a click run from the reference VM's
  `C:\DOS` (mtools); Open Watcom's DOS/4GW (`openwatcom/`, `SAUNAOS_OW`)
  runs a C program twice from a batch file; and DOOM 1.9's DOS executable
  (`doom-dos/game/`, `SAUNAOS_DOOM_DOS`) starts a new game from the
  keyboard -- its picture through the JIT equal to the interpreter's, byte
  for byte, most of its instructions translated -- and quits to ENDOOM; Open Watcom's DOS/32A and
  PMODE/W run a C program on the DPMI host under EMM386 and by their own switch under HIMEM
  alone, and DOOM rebound to each by their own SB.EXE and PMWBIND.EXE (run as DOS programs) starts
  a new game; Tyrian 2.1 (`tyrian/game/tyrian21`
  and the `tyrian.cfg` its own setup wrote, `SAUNAOS_TYRIAN`) is loaded by RTM and plays its demo, its
  16-bit code's picture through the JIT the interpreter's byte for byte, at least half its instructions translated, and Tyrian 2000 (`tyrian/game/tyrian2000`, the same `tyrian.cfg`) gets past its logo to its demo 30 s in, and its `SETUP.EXE` opened by itself draws its menu. `--positive-control` breaks a thing
  per check in copies (`sel << 3`, no
  relocations, flags not reaching the IRET's frame, the ninth dot blank,
  the relocation table unbounded, INT 9 with no EOI, the PIT at twice its
  rate, the 8042 loading its next byte at once, an NE marked for OS/2 taken for Windows', a control word raising no IRQ 0, an unmasked IRQ waiting for the
  slice's end, a dup that opens the file afresh, a child's end ending the machine,
  a child's memory kept, no inherited handles, a pipe's reader on the
  console, GOTO finding no label, no history, a drive forgetting its
  folder, no dead-key composition, INT 2Eh's SET in the caller's copy,
  Ctrl+Break unseen, DIR ignoring `/O`, a part record's tail not zeroed,
  29h's keep bits ignored, 59h saying nothing, a find in the disk's case,
  IRQ 12 never reaching the slave PIC, the BIOS's IRQ 12 taking no packet from the 8042, an unlocked
  pointer's PS/2 counts made from INT 33h's mickeys, the mouse's
  byte without 64h's bit 5, A7h holding nothing back, no ID for F2h, no pointing device in the
  equipment word, no INT 15h C0h, the picture spanning the virtual
  screen rather than the range, a PS/2 packet's y counting down, the text
  cursor never drawn, the arrow ignoring its screen mask, a speaker never
  high, DMA ignoring its page, a block raising no interrupt, auto-init
  ending after one block, 16-bit samples read unsigned, an OPL timer that
  never expires, an OPL hearing no writes, port I/O taking no time, a
  port read seeing its slice's start, the SB Pro's master volume not the
  SB16's, a pulse width read at the present instead of over its frame,
  ADPCM without Creative's half step, 2.6 bits' third code misread, the
  reference byte played, MIDI's running status forgotten, a real-time byte
  breaking a message, the MPU-401's data port or the DSP's UART mode
  sending nothing, UART mode's reset acknowledged, BEL silent, the wheel
  never reaching a handler, double speed never doubling or doubling the
  mickeys, the hardware cursor drawn the software way),
  each going red on its own check. Needs gcc and nasm. In
  `ondemand_sweep.py`, as w16's other checks.
  FAST: the normal run takes its checks as sections side by side, each on
  its own copy of the samples; `--positive-control` builds the machine
  once into ASan objects, recompiles only the file a control edits and
  relinks, and runs only the section its key names, the controls side by
  side -- minutes, where they took hours (429f7d393).
- **`uadpcm_hostcheck.py`** -- `userland/libs/media/uadpcm.c`, the MS and IMA
  ADPCM block decoder w16's waveOut plays a program's compressed sounds
  through, against ffmpeg -- EXACTLY: both are integer algorithms with one
  right answer, so every sample must equal ffmpeg's `adpcm_ms` and
  `adpcm_ima_wav` decode. ffmpeg also encodes the vectors from PCM the
  script makes (a sweep, a chord, noise, a square after silence; mono and
  stereo at 11025, 22050 and 44100 Hz; blocks of 256 to 2048 bytes).
  `--positive-control` breaks MS's adaptation table and IMA's step (each
  goes red). Needs gcc and ffmpeg; SKIPPED without ffmpeg. In
  `ondemand_sweep.py`.
- **`usnd_sink_hostcheck.py`** -- usnd's mixer (`usnd_mix.c`) and direct
  device sink (`usnd_sink_dev.c`), as they are, against a simulated 16-bit
  card: chunks converted `SND_CONVERT_LEAD` ahead of the one playing, on a
  virtual clock, so what a program with no sound daemon writes too late is
  not heard and every run is the same run. Every frame once and in order:
  the first sound, one shorter than a pass, a later one begun at 12 phases
  of the card's chunk, a source pushed in 20 ms lumps on a cold card and a
  warm one, a short one before a rate change; a stop is silent within
  75 ms, and a card that refuses to start is not asked on every pass.
  `--positive-control` breaks eight things, one each (all red). Needs gcc; under a second.
- **`wm_rawin_hostcheck.py`** -- the compositor's own input queues
  (`toywm/wm_rawin.c`), the real file under a model of `wm.c`'s frame: keys
  and button edges come out in the order they went in, each edge where it
  happened, the pointer never past an edge still waiting, and the queues
  empty. Five named cases (a click then a word, a word then a click...) and
  20,000 random streams cut into random frames, since a guest cannot be made
  to have a slow frame on demand. `--positive-control` breaks three things,
  one each (all red). Needs gcc; under a second.
- **`cpu16_hostcheck.py`** -- w16's 16-bit CPU interpreter
  (`userland/utils/w16/cpu16.c`) against THE HOST'S OWN CPU, and its JIT
  (`jit16*.c`) against the interpreter. THE JIT'S MODES, `32 jit` and
  `32 jit seq`, run each 32-bit case twice more over the same memory --
  interpreted, and translated from its first instruction -- the second
  as sequences of 2-6 instructions whose flags are all defined (shifts
  by CL left out: whether their flags are defined depends on CL when
  they RUN), so the lazy flags carried between them must come out
  exactly. Each case takes one of three segment shapes (base-pointer
  segments with a data limit the operands reach; a flat selector over an
  arena that ends where they do; an in-arena segment with the code in
  the data's reach, so a store may rewrite the running block). A case
  the interpreter faults on must fault the same at the same instruction,
  with the same registers at the fault and the same memory -- and the
  same x87 image, pointers included; the sequences mix in ESC
  instructions and FWAIT on a random FPU state. The fuzz
  runs again translated, each segment ending at a PROT_NONE page (ASan
  cannot see into generated code). `32 jit` first runs a translated
  loop polling a byte only the tick sets, which must end, then a
  translated loop storing into and loading from two open device windows
  (DOS's planar VGA, a 3D card), every access due at its device and a
  dword one call (the second window's load a call-out, the interpreter's own access), and the same loop with the windows closed reaching memory, then a translated loop pushing
  and storing above an expand-down segment's limit and a load below it,
  which must fault at that instruction. Three sequence modes run once
  more in a build that believes the host has no LAHF in 64-bit mode.
  `16 jit` and `16 jit seq` do
  the same in a 16-BIT code segment (a Win16 or RTM program's): the cases
  gain near calls and returns, segment loads followed by an ES operand,
  MOV from a segment register, ES overrides and loops whose block
  branches back to its own start; every segment is inside an arena (a
  data limit the operands reach; a 64 KiB segment by a linear base with
  a register near 64 KiB, so an address wraps; the code inside the
  data's reach); SP sometimes starts at 0-5 and ESP's high word is set;
  a quarter of the cases end the code segment's 64 KiB. Both kinds also
  compare the INSTRUCTION COUNT, which a DOS program's clock is made of,
  and every JIT mode gains DS and FLAGS loaded through the stack (a POPF
  of IOPL, CLI) against the interpreter alone. `16 jit real` and `16 jit
  seq real` run the 16-bit cases in REAL MODE (paragraphs for segments,
  in an arena past 1 MiB + 64 KiB, so blocks load segments themselves)
  and start with `jit_real_test()`: segment loads, far calls and returns,
  INT n and IRET, POPF under V86, CLI and STI, a BOP stub, a store into
  CS and TF set every 16th pass, against the interpreter.
  `16 jit` and `32 jit` each start with CHAINED BLOCKS against the
  interpreter, in odd-sized slices (`jit_chain_test()`): a loop whose blocks reach each
  other by CALL, JMP, RET (the jump cache) and a Jcc, with IN and OUT
  inside blocks (the IN's value made from the instruction count, and
  every port access's count compared), a store rewriting a chained-to
  block on some passes, and the JIT flushed from inside some OUTs. It must also have chained, jumped through the cache and dropped
  a block. Then SELF-MODIFYING OPERANDS (`jit_smc_test()`): a loop
  patching MOV, ADD, 83 and shift/SHLD immediates, displacements (one
  wrapping at 64 KiB) and a moffs into a routine it calls 300 times; the
  routine must be dropped once, then run translated with its fields read
  as it runs. `32 jit` then moves a RET through an unrolled loop of eight
  pieces, putting the opcode back after each call (`jit_patch_test()`,
  Heretic's column drawer): few drops, mostly translated, and the stores
  beside the loop running on in their block; `16 jit` runs PUSH, PUSHF,
  CALL, RET, POP and POPF in 16-bit code on a stack whose B bit is set,
  ESP past 64 KiB (`jit_bigss_test()`); 16-bit protected mode's far
  CALL (direct and through memory), JMP, RETF, RETF n, IRET, INT n
  delivered and answered, INT n into a 32-bit segment, LAR and LSL, with a thunk reached through
  memory and by IRET declined exactly once each, on a 16-bit and a big
  SS (`jit_pmfar_test()`); INT n from 16-bit code into a 32-bit segment
  with DS outside the arena, which only a 32-bit block compiles in
  (`jit_int32_test()`); and a MOV whose immediate is on the next page
  of the block's, rewritten by the loop (`jit_cross_test()`); protected
  mode's segment loads -- MOV, POP, LES and LDS, DS toggling between two
  selectors, a register reloaded after its descriptor was freed, a dword
  POP ES still called out, a not-present one refused and faulting where
  the interpreter's does -- with CLI, STI, POPF, ENTER and POP r/m, on a
  16-bit and a big SS (`jit_pmsreg_test()`); and in `32 jit`, INT n from
  32-bit code into a 32-bit handler going on in translated code, ES loads,
  a DS load the block leaves after, ENTER, POP r/m and a POPFD with IOPL
  set (`jit_pm32_test()`), and loads and a switch's jump through tables in
  CS (`jit_cs32_test()`). The
  translated fuzz runs them again under ASan, its random code's port I/O
  flushing from inside call-outs too.
  JIT controls: a limit check and the arena's bound 64 bytes
  late, a store into translated code missed, ADC losing its carry, SAHF's
  flags not kept, INC claiming CF, a call-out running on past a fault, the dispatcher running
  past the tick, a device window left unasked, only the first of two asked
  (translated, or interpreted); and for 16-bit code an
  address not wrapping at 64 KiB, a push moving ESP's high word, a
  called-out segment load unseen by the rest of the block, a segment's
  limit 64 bytes late, a looping block counting no instruction, a block
  ending at 64 KiB leaving IP at 10000h; a rewritten opcode compiled in,
  a guard that never leaves, a store into a code line running on over a
  block's bytes or where a dropped block is being learnt, every such store
  leaving, a push on a big SS moving from SP, and 16-bit code on a big SS
  left to the interpreter; a far transfer's new SP not stored, a
  declined one keeping what it pushed, a declined far CALL tried again
  before the interpreter takes it, an INT n into a 32-bit segment going
  on into its block, a store on the next page missing a
  block that reaches into it; a segment load taken in a block leaving
  c->jseg as it was, the same-selector shortcut keeping a register whose
  descriptor went, a load that faults running on, ENTER allocating
  nothing, a 32-bit block running on after DS changed under it, real
  mode's own forms translated in 32-bit code; a dropped block's chained jumps
  never pointed back, a port called out from a block seeing the count
  the block started at; a rewritten immediate or displacement compiled
  in while its stores keep the block, a based displacement losing its
  base, an 83's imm8 zero-extended, a dropped block's lines left
  unmarked; and for the x87, a wrong FIP or FDP, the state not
  entered again after a call-out, a pending exception run past. Its driver,
  `tools/w16/cpu16_check.c`, puts 16-bit code, data and stack segments in
  the process's LDT (`modify_ldt`, Wine's route), and runs each random
  instruction in the interpreter and natively, entered from 64-bit mode
  by a far call (built `-no-pie`: the return address and the saved stack
  are 32-bit). Registers, flags (each instruction's UNDEFINED flags
  masked) and both segments' bytes must match, over three seeds of 200k
  cases; then random bytes run as code under ASan/UBSan must fault or
  finish and never reach host memory. THE 386 TOO: the registers go in
  and out as 32 bits (high words random), and every family runs under
  the 66 prefix (dwords) and the 67 prefix (32-bit addresses, SIB with a
  scale), with a GS override, plus the 386's 0F set (near jcc, setcc,
  movzx/movsx, bt*, shld/shrd on registers and memory, bsf/bsr, imul r,rm,
  push gs), and PUSHF popped into a register. ALL OF IT
  AGAIN IN 32-BIT SEGMENTS (the D and B bits a Win386 program's flat
  code runs with; the driver's third argument `32`): the code and stack
  descriptors are 32-bit in the LDT and in w16's table, the prologue and
  epilogue are re-encoded for them, and the generator emits 66 and 67
  where a case wants the 16-bit size. TWO HOST
  TRAPS, both found on the i7-11700 (the Ryzen hid them): no register
  survives compatibility mode (R8-R15 and the high halves are undefined
  after it, so the driver reloads from memory), and a test that leaves
  DF set runs glibc's `rep stosb` memset backwards -- the driver `cld`s.
  A host whose FNSAVE no longer stores FCS/FDS (CPUID 7 EBX bit 13) or
  keeps FDP/FOP only for an exception (bit 6) has those fields left out
  of the x87 comparison, and the driver says so. Far transfers, segment loads and
  interrupts are not in the oracle's set. A quarter of the cases are the
  x87 (`cpu16_x87.c`): one random ESC instruction in every register and
  memory form on a random FPU state (float's and double's edges, zeros,
  denormals, infinities, NaNs, empty registers, every rounding and
  precision control, unmasked exceptions), compared as both FNSAVE
  images, the instruction and operand pointers included -- the native
  run FRSTORs before the far call and FNSAVEs after, neither of which
  waits. `--positive-control` breaks
  ADC's carry-in and SAR's sign, a SIB byte's scale and a 66-prefixed push,
  FLDENV's turning of the registers for a
  new TOP and the x87's stores (the oracle goes red each time -- a broken
  address the CPU then faults on ends the driver, which counts as red) and `mem()`'s limit
  check (the fuzz goes red); in 32-bit mode, CS's D bit ignored and a
  B-bit stack that still moves SP. Half the fuzz runs in 32-bit segments,
  with a FLAT selector (a linear base, a 4 GiB limit) over a small arena:
  only the arena bound keeps its wrap modulo 2^32 in, and ASan watches
  it. A host without `modify_ldt` prints SKIPPED,
  never PASS. In `ondemand_sweep.py`.
  FAST: the normal run's modes and seeds side by side; the controls built
  from shared objects with the edited file recompiled, side by side
  (429f7d393).
- **`uemojidata_hostcheck.py`** (gate) -- the emoji list
  (`base/uemojidata.c`): the shipped `data/usr/share/unicode/emoji` parsed
  by the tree's C and by the script's own reading, entry for entry and
  group for group (a sequence whole, U+FE0F where the file says), and a
  people emoji's five skin tones made from its template; name searches
  with the case changed and a search for the emoji itself, toned or not;
  and the recents value a whole emoji at a time -- a pick to the front, a
  duplicate dropped, cut at 16 and at the settings ABI's 63 bytes, decoded
  back with a family whole and an unknown character skipped.
  `--positive-control` makes the search case sensitive, keeps duplicates
  and leaves a tone slot empty; each must go RED.
- **`otl_hostcheck.py`** (gate) -- OpenType layout in `ttf.c`: GPOS pair
  kerning (`ttf_pair_kern_units()`) and GSUB ligatures (`ttf_ligate()`)
  against oracles in the same files the C never reads for the same
  answer. The Liberation faces carry their kerning twice, so every
  Latin/Greek/Cyrillic pair (~105,000 a face) must kern through GPOS as
  the old `kern` table says; Twemoji names each sequence glyph after its
  code points (`post`), so all ~2,270 named sequences in emoji-test.txt
  must ligate to their own glyph, and `tools/lib/otl.py` must agree; and,
  when the host has HarfBuzz's headers, every same-script pair of Noto
  Sans (class-pair, format 2 lookups) and Liberation Sans must kern as
  HarfBuzz shapes it -- measured as the pair's whole offset, since
  HarfBuzz splits an old `kern` value over both glyphs. `--positive-control`
  swaps a class pair's classes and matches a ligature one position early;
  each must go RED. About seven seconds.
- **`completion_hostcheck.py`** (gate) -- Tab completion's shell
  syntax (`kernel/lib/completion.c`) against a fake in-memory filesystem:
  with `shell_syntax` the word under the cursor is read through `\`,
  '...' and "...", ends at a blank or `;&|()<>`, a word after an operator
  is a command and one after `<`/`>` a file; the insert is quoted in the
  quoting open at the cursor and a complete quoted word is closed. Without
  it (the rescue shell) nothing is quoted, as before. `--positive-control`
  drops the insert's quoting and, separately, operators as word ends;
  each must go RED. About a second.
- **`grapheme_hostcheck.py`** (gate) -- grapheme clusters
  (`kernel/lib/kgrapheme.c`) against PERL's `\X`, an independent UAX #29:
  every emoji-test.txt sequence between letters, letters with marks in
  three scripts, regional-indicator runs, Hangul, a Prepend and 3,000
  random strings over every class split the same both FORWARD
  (`kgrapheme_next()`) and BACK (`kgrapheme_prev()`), plus
  `kgrapheme_backspace()`'s cases. The inputs leave out CR (`\r\n` is two
  characters here, deliberately) and Indic conjunct linkers (GB9c is not
  applied); a tab stands in for a line break. `--positive-control` drops
  the indicator pairing and GB11's ZWJ join; each must go RED.
- **`trace_view_hostcheck.py`** (gate) -- `tools/dev/trace_view.py`
  against a synthetic kernel trace dump a host-built C driver writes with
  the tree's own `abi/ktrace_abi.h` and `kernel/lib/ktrace_fmt.c`: two
  cores, three threads, switches each way, a syscall that parks, an
  interrupt, a fault, a lock wait and an event id the table does not
  know. `--text` must print the C formatter's lines exactly (two
  decoders held to each other through the dump's own event table); the
  JSON must have a track per CPU and exactly the slices the switches
  imply; `--stats` counts; another version or magic is refused.
  `--positive-control` swaps two record fields in the header, makes a
  slice ignore whom a switch hands the core to, and changes the C side's
  state letter; each must go RED.
- **`emoji_hostcheck.py`** (gate) -- colour emoji: `ttf.c`'s COLR v0
  compositing (`ttf_render_color_glyph()`, layers of outlines filled from
  CPAL) against FreeType's own COLR render of the same Twemoji glyphs,
  thirty emoji at 16, 24 and 40 px -- mean difference under 4/255, under
  2% of pixels off by more than 48 (0.3-0.6/255 measured) -- and
  `base/uemoji.h`'s six presentation cases (U+2B50 emoji, U+2605 text,
  U+FE0F and U+FE0E deciding). `--positive-control` reads CPAL's bytes in
  the wrong order and stacks the layers in reverse; each must go RED.
  Needs `pkg-config freetype2`; SKIPPED without it.
- **`cff_hostcheck.py`** (gate) -- CFF outlines (`media/ttf_cff.c`, Type 2
  charstrings) and `.ttc` members (`ttf_open_index()`), compiled with the
  tree's `ttf.c` under ASan and UBSan. `tools/lib/cffgen.py` writes a
  name-keyed font from Liberation Sans, a CID-keyed one (two font DICTs,
  FDSelect format 3) from Liberation Serif, and a collection of the two;
  every glyph at 12, 24 and 48 px must match FreeType's render of the same
  bytes (mean under 4/255, under 2% of pixels past 48) and ttf.c's render
  of the TrueType glyph it came from (worst glyph under 2/255; 0.46
  measured). Thirteen synthetic glyphs each run one operator the converted
  ones never write (the flexes, hh/vv/hv/vh curves, rcurveline,
  rlinecurve, 16.16 operands, cntrmask), named in the output. Also: the
  blue zones from CFF outlines equal glyf's, face counts and an index past
  the end refused, and 1,500 seeded mutations of each font drawn under the
  sanitizers. With Noto Sans CJK on the host, two members of that real
  collection too (skipped, not failed, without it). `--positive-control`
  breaks hvcurveto's alternation, the subroutine bias, FDSelect, the
  member offset, the cubic flattening and the width before rmoveto, and
  lets an INDEX item leave the table with `rd_u8()` unchecked (either alone
  still keeps every read in the file); each must go RED. About 25 seconds.
  Needs `pkg-config freetype2`; SKIPPED without it.
- **`ttf_hint_hostcheck.py`** (gate) -- the light autohinter
  (`userland/libs/media/ttf_hint.c`) against FreeType's light autohinter,
  and `ttf_glyph_extent()` against the ink. Over the shipped faces at
  8-24 px and twenty letters on every blue zone, the topmost and
  bottommost rows with real ink must be FreeType light's in at least 90%
  of cases at the top and 95% at the bottom (95-100% measured; about 75%
  unhinted); every printable Latin-1 character must keep its ink inside
  the rows `ttf_glyph_extent()` reports, which fontd's atlas sizes its
  cell from. `--positive-control` turns hinting off, leaves the x-height
  unrounded and measures the extent unhinted, and each must go RED. The
  FreeType half needs `pkg-config freetype2` and says SKIPPED without it.
- **`ugfx_text_hostcheck.py`** -- compiles the real
  `userland/libs/ui/ugfx_text.c` and `userland/libs/ui/uui_textbox.c` with the
  host gcc against a SYNTHETIC proportional face and sweeps ~4,400
  checks over it. The face is deliberately hostile -- `i` and `l` are
  3px where `W` and `M` are 20 -- so a surviving `* char_w` is off by
  6x rather than by a rounding error, and kerning is non-zero on real
  pairs (`AV`, `To`) because a measurement that ignores it agrees with
  drawing only when no such pair appears.

  Three things, and the second is the one that matters. The
  MEASUREMENT against a Python oracle that shares no code with it.
  The ROUND TRIP: the x at which the widget DRAWS character `i` must
  hit-test back to `i`, for every character at every caret position --
  which is what catches `draw()` and `index_at_x()` drifting apart, the
  failure that put a click on a different glyph than the pointer. And
  the WINDOW: the caret stays inside the field, the value never scrolls
  further than it must, and nothing is drawn past the inner edge.

  **Every case is BYTES** since UTF-8 step 1 (`docs/design/utf8-design.md`):
  Polish, Greek, Cyrillic, box drawing, CJK, a Latin-1 word and broken
  sequences, decoded by an oracle written from RFC 3629 -- so every
  index must be a character boundary, and `ugfx_text_next/prev` are
  swept at each one. It also drives `uui_edit` through a textbox and
  reads the BUFFER back: Right over a whole `ż`, Backspace and Delete
  taking both its bytes, a typed U+017C inserted as C5 BC, a masked `żż`
  as two stars. `--positive-control-bytes` puts back byte-at-a-time
  decoding and stepping and must go red.

  `--positive-control` restores the cell arithmetic and requires the
  suite to go RED (569 of 4,407 do). **That control did not fire the
  first time it was written**, and for the reason this repo keeps
  writing down: it wrote the modified copy to `tmp/uui_textbox.c` while
  the driver includes `ui/uui_textbox.c`, so the bug never reached the
  compiler and a green run meant nothing. It writes to `tmp/ui/` and
  puts that `-I` first now, and asserts the edit changed something. In
  `ondemand_sweep.py`.
- **`utext_hostcheck.py`** -- also checks the EDIT HISTORY
  (`ui/uui_undo.c`: a word, a Backspace run, a replacement and a paste
  are one step each, clean is a position, a full history forgets its
  oldest steps), that the line-number gutter takes its share of the
  box in the hit test, that `show_ws`'s labels take their cells (the
  caret, a click and a wrap, and the wrap index rebuilt when the mode or
  the tab width changes), and a double click's word and a triple click's
  line, from the character UNDER the point. It compiles `userland/libs/ui/utext.c` with the
  host gcc, beside a NAIVE implementation of the same wrap rule written
  out longhand in the driver, and requires the two to agree over a
  corpus: this repository's own Markdown, a 4,000-line synthetic
  document, a 60 KB paragraph with no newline in it at all, and
  `data/pci.ids` when it is there.

  **It exists because the editor's wrap is now ACCELERATED.** utext used
  to rescan the document from character 0 on every draw, every metric
  and every click; it keeps a sparse checkpoint table now (`struct
  utext_wrap`) so that a 1.6 MB file costs a screenful of work per frame
  instead of a documentful. An accelerator is exactly the code that is
  right on the corpus somebody tried and wrong on the one they did not,
  and its failure is a caret one character out -- invisible in a
  screenshot, obvious against an oracle.

  **The load-bearing check is a ROUND TRIP.** The point at which the
  oracle says character `i` is drawn must hit-test back to `i`, for
  every character on the screen, at five scroll positions from the top
  of the document to the bottom -- so lookups that start from a
  checkpoint deep in the file are exercised, not just the first screen.
  That is what catches `draw()` and `index_at_point()` drifting apart.
  It also checks the total line count at several widths, that
  `utext_scroll_top`/`_bottom` reach the actual ends, that a selection
  reports its TRUE length when the caller's buffer is too small for it,
  that a paste drops `\r`, and that `utext_putc` REFUSES at capacity
  rather than dropping the oldest character.

  It found a pre-existing off-by-one the hour it was written:
  `index_at_point()` tested "have we reached the target cell" BEFORE
  applying a pending wrap, while `draw()` applies it first, so clicking
  the first character of a wrapped continuation line placed the caret
  one character late -- on every wrapped line, and only there.

  `--positive-control` moves one checkpoint in the index by three
  characters and requires the round trip to go red.

  ON DEMAND: it needs a host gcc, and the gate must not start requiring
  one.
- **`uwinsetup_hostcheck.py`** -- `userland/libs/base/uwinsetup.c`, the engine
  behind `w16 --install` (with `ufatimg.c` and `umsexpand.c` under it),
  compiled on the host under ASan + UBSan. Synthetic disks from
  `gen_win3_disks.py` in all four forms (one folder, a folder per disk,
  floppy images, a mix) must install EXACTLY that generator's own table of
  files, folders and bytes -- decoys absent, no `.part` left; INI files kept
  or replaced as asked, each with Setup's `[fonts]`, `[boot]`,
  `[boot.description]` and `[keyboard]` lines and unchanged by a second
  run; a missing file planned as missing and the install
  stopping on it; a folder with no SETUP.INF refused. With
  `~/CodingProjects/saunaos-other` here (local only): from the English folder
  and from its eight floppy images, every file must land where Express
  Setup put it on the reference VM (`win311-vm/win311.img`, read with
  mtools) and match libmspack's expansion, and the INI lines Setup wrote
  must match the reference's (`REF_INI_SKIP` names the few that depend on
  the network or Setup's own run); the Finnish set must plan with
  nothing missing. Then mutated SETUP.INFs and damaged compressed files.
  `--positive-control` sends `0:system` sections to WINDOWS (placement goes
  red) and unbounds a field (UBSan goes red). In `preflight.sh`.
- **`ufatimg_hostcheck.py`** -- `userland/libs/base/ufatimg.c`, FAT12/FAT16 disk
  images read from memory (setup floppies as files), compiled on the host
  under ASan + UBSan against MTOOLS as the second reader: a 1.44 MB floppy,
  a 1.68 MB DMF one and a FAT16 volume it formats, with files of 0-513 and
  300,000 bytes, a directory two deep, a deleted and a long-named file --
  label, listings and bytes must agree. With `~/CodingProjects/saunaos-other`
  here (local only), the eight Windows for Workgroups 3.11 floppies must
  hold exactly the install set's 568 files. Then truncated and mutated
  images, each in a buffer exactly its size. `--positive-control` swaps
  FAT12's nibbles (bytes go wrong) and stops checking a cluster against
  the image's end (ASan goes red). In `preflight.sh`.
- **`ucue_hostcheck.py`** -- `userland/libs/base/ucue.c` (a CD's `.cue`
  sheet) and `uiso.c`'s raw images, compiled on the host under ASan + UBSan:
  sheets as programs write them (one BINARY file with INDEX 00 and 01, a
  file a track as WAVE and MP3, PREGAP and POSTGAP, bare and quoted names,
  CRLF, a name in another case than the folder's) parsed track for track,
  sheets refused or trimmed (no TRACK, out of order, no INDEX 01, a strange
  mode); `ucue_data_file()`; `uiso` seeing xorriso's ISO, the same as raw
  MODE1 and MODE2 form 1, and its `.cue`, as one label, a damaged raw one as
  none; then 3,000 mutated sheets. `--positive-control` reads INDEX 01 as
  INDEX 00, stops looking for a closing quote, and takes MODE2's data at
  MODE1's offset. Needs xorriso. In `preflight.sh`.
- **`umsexpand_hostcheck.py`** -- `userland/libs/base/umsexpand.c`, the SZDD and
  KWAJ expander w16's Windows installer runs over setup disks, compiled on
  the host under ASan + UBSan. Round trips: `mscompress.py` writes SZDD and
  KWAJ methods 0-3 (method 3 in each of its code-length encodings) of
  empty, tiny, random, repetitive and >64 KiB data, and the bytes and name
  must come back. Real disks: when `~/CodingProjects/saunaos-other/win311`
  is there (`SAUNAOS_W311` moves it; local only, Microsoft's files), every
  compressed file of the English and Finnish Windows for Workgroups 3.11
  sets must expand byte for byte to libmspack's output -- 1,141 files;
  skipped, saying so, anywhere else. Then thousands of truncated and
  mutated copies, each in a buffer exactly its size. `--positive-control`
  gives MATCHLEN2 32 symbols (round trips and real disks go red; the
  tables then overrun the scratch, which ASan names) and drops the LZSS
  reader's check that a match's two bytes are there (the fuzz goes red).
  In `preflight.sh`.
- **`uhlp_hostcheck.py`** -- `userland/libs/base/uhlp.c`, the Windows Help file
  reader, compiled on the host under ASan + UBSan against files WRITTEN by
  `hlpgen.py`, so the answer is known and no Microsoft data is needed. It
  checks the container (a directory tree of several levels, a compressed
  multi-block |TOPIC, the phrase table, |FONT, |SYSTEM's records), every
  context ID finding its own topic, the browse sequence, keywords, each
  topic's text against the model, links by kind, macros, a two-row table
  being ONE table (it was one per row until this check found it),
  `uhlp_hash` against an independent Python hash and `uhlp_id_for_hash`
  hashing back to its input -- then opens the same files with bytes
  flipped, ranges zeroed, sizes set to 0xFFFFFFFF and the end cut off
  (the reader parses untrusted input: a fuzz of 30,000 mutated files came
  back clean). `--fuzz N --seed S` sizes it; `--positive-control` runs a
  wrong hash multiplier (the lookups must fail), a picture's size counted
  from before its hotspot count, a record clamped to its block (the
  spanning variant must fail), the non-scrolling region's bounds compared
  with the wrong number, a window's name read from 3.0's offset, and a
  bounds check that always agrees (the fuzz must crash). Every model check
  also runs on a SPANNING file, whose records straddle block boundaries as
  Microsoft's compiler writes them; Contents has a non-scrolling region and
  the window an asymmetric colour, so a COLORREF read unswapped shows.
  In `preflight.sh`.
- **`uwmf_draw_hostcheck.py`** -- `userland/libs/ui/uwmf_draw.c`, a 16-bit
  metafile played into a box (Help Viewer's WMF pictures), compiled on the
  host with the real `media/uwmf.c` under it and STUBS of ugfx and `lib/uimg`
  that print each call. Eight metafiles written in Python, each with the
  calls it must cause worked out from MS-WMF: a window with an origin, an
  extent's shrink, a placeable header's bounds, SaveDC/RestoreDC, null and
  solid pens and brushes, COLORREF to RGB, text on its baseline in the
  mapped font size with the caller's font put back, and a 24-bit and an
  8-bit (short palette) DIB whose bits the BMP made of them must point at.
  `--positive-control`: the window's origin ignored, a DIB's palette
  forgotten. In `preflight.sh`.
- **`ubinmap_hostcheck.py`** -- the Hex Viewer's structure decoders
  (`userland/libs/base/ubinmap*.c`) and its inspector maths
  (`userland/libs/base/ubyteval.c`) on the host under ASan + UBSan, against
  files it BUILDS: an ELF64 and a big-endian ELF32, a PWAD, a TrueType
  table directory, an MBR, a GPT with UTF-16 names, FAT16 and FAT32 boot
  sectors, a QOI and a BMP, each with its exact format line and nodes
  (label, value, offset, length), the paths a status bar shows, and the
  tinted runs (disjoint; where two overlap the later wins). Then the
  hostile half: counts of 2^31 and 2^32, offsets that wrap, a negative
  WAD header, an entry size of 0, a WAD of 100000 lumps (the node cap
  must hold), and every prefix plus 3000 random flips of each file. The
  driver's reader holds EXACTLY the file and fails the run if a decoder
  ever asks it for a byte past the end -- the decoder must have refused
  first -- and every node must lie inside the file. The inspector rows are
  checked in both byte orders (the shortest float text, NaN, infinity,
  UTF-8 and the ways a sequence is not one, a value that needs more bytes
  than remain), with typed offsets, hex patterns and the copy texts.
  `--positive-control` runs eight breaks (a bounds check that always
  agrees, a range not clipped, a field read from the wrong offset, the
  WAD directory trusted past the file, the tint winner inverted, a
  section name read past .shstrtab, an integer's sign lost, the node cap
  gone); each must go red. In `preflight.sh`.
- **`uhlpmac_hostcheck.py`** -- `userland/libs/base/uhlpmac.c`, the WinHelp macro
  language (what a help file runs: its buttons, jumps, marks), on the host
  under ASan + UBSan. A table of 46 macro texts and the events each must
  cause (jumps and pop-ups by id, number, hash and keyword; commands;
  buttons; marks; `IfThen`, `IfThenElse`, `Not`, nesting; the short forms;
  every string quoting), REJECTION (a syntax error runs none of it, not
  even the macros before it), the depth limits (a macro run from a string
  from a string ... stops and says so; `A(A(A(...` is refused), what is
  known and not done saying why (`ExecProgram` is refused on purpose) --
  then the corpus mutated and fuzzed. `--fuzz N --seed S`;
  `--positive-control` runs the else branch for a true condition (the table
  must fail) and an unterminated string read past its end (the fuzz must
  crash). In `preflight.sh`.
- **`linux_shim_hostcheck.py`** (gate) -- SaunaOS's programs as native Linux
  processes (`docs/design/linux-port-design.md`): `make linux linux-tests`,
  then the `/tests` programs that ask what a program asks of a kernel
  (files, threads, channels, signals, libc), and `w16` under `linux/host/`'s
  headless desktop, judged by its exit line and its pixels. Each runs over a
  root of its own, which is a session of its own. `linux/tests/shim_test.c`
  adds what those cannot ask: where a path leads with the host's files in
  reach, whose a shared name is, a join racing a thread's start; and
  `orphan` kills the desktop under a program. **`EXPECTED` names the
  checks Linux cannot pass, by their words, and one that passes is an error
  too**; `MAY` is for one that turns on the host filesystem's listing order.
  `--keep DIR` leaves logs and frames; `--programs` prints what `linux/linux.mk`
  builds for it. `--positive-control` patches a copy of the shim five ways,
  one of them a syscall nobody answers, which must stop the BUILD by name.

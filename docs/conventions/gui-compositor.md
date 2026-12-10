# GUI: the compositor and the window manager

Windows and their buffers, the window protocol, input routing, overlays, damage, the cursor and the display.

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

- **A TITLE-BAR BUTTON IS A DISC, AND EVERY GLYPH CENTRES ON THE SAME
  PIXEL AS IT.** Adwaita's shape, chosen because a circle has no corners
  to alias at 18px. Four things, three of which were bugs first:
  - **THE CLOSE BUTTON IS GREY UNTIL HOVERED**, then red. Red marks the
    destructive action at the moment you are about to take it, not on
    every title bar all session -- where Windows, GNOME and KDE all
    ended up. The colour is DERIVED (`uui_state_bg()` shifting the
    button's own base), so nothing is hand-picked.
  - **A FILLED CIRCLE NEEDS AN ANTI-ALIASED OUTLINE OVER IT.** The
    midpoint rasteriser leaves a one-pixel spur at each cardinal point;
    at this size that does not read as a rough circle, it reads as a
    COG. Stroking the same radius with `GEOM_AA` in the same colour
    removes them.
  - **A DISC CENTRES ON A PIXEL AND A RECTANGLE CENTRES ON A SPAN**, and
    those agree only when the span is even. Placing a glyph at
    `(size - w) / 2` put it half a pixel left of its disc at 18px, and
    `(size - t) / 2` with a 1px stroke put the minimize bar a whole row
    high at EVERY size. Draw from `cx - h` to `cx + h` inclusive --
    always odd, always centred, at any font.
  - **HAIRLINE STROKES AT THIS SIZE.** A 2px wall around a 6px square
    leaves a 2px hole and stops reading as an outline; Adwaita, Plasma
    and Segoe MDL2 are all 1px here.

- **A HELD BUTTON FREEZES THE HOVERED WINDOW: no leave, no enter, until
  the release** (`wm_update_content_hover()`). Wayland's implicit grab.
  A leave reaches a client as a move to (-1,-1) with NO button held,
  and an app tracking a drag in `on_motion` reads that as the release
  -- so the WM sending one on the first held move killed every
  app-level drag (the Image Viewer's pan never moved) while widget
  drags, which the router grabs, still worked. A test of a drag must
  park the pointer outside what it compares: the cursor sprite alone
  makes two frames differ.

- **A WINDOW HAS THREE BUFFERS, AND A CLIENT DRAWS ONLY INTO ONE THE
  COMPOSITOR HAS RELEASED** (`WIN_EV_BUF_RELEASE`). A present names the
  new front; the compositor reads it on its OWN cadence -- the taskbar
  clock forces a repaint every second -- so a client that drew into a
  buffer the compositor might still be reading put a frame halfway
  through on screen, and an app that clears its surface first flashed
  its background. That was the File Manager's flicker, twice: on every
  selection with one buffer, and while scrolling with two (the client
  repainted the old front while a preempted composite was still reading
  it). Wayland's attach/commit plus `wl_buffer.release`. Six things:
  - **BOTH BUFFERS STAY MAPPED, IN BOTH PROCESSES.** Each is a named shm
    object the CLIENT creates (`WIN_BUF_NAME_FMT`: pid, slot, buffer)
    and grants to the compositor, which maps it once and re-opens the
    name only when a present carries a higher generation (a resize
    replaced the object). Remapping per present would cost a page-table
    edit and a TLB flush per frame in two address spaces, on the hot
    path; mapping both once makes a flip a number in a message.
  - **THE MEMORY IS THE CLIENT'S, SO THE CLIENT CLAMPS.** The kernel
    used to refuse an oversized window because it was doing the
    allocating; `uapp` bounds the size where the allocation is now
    (`clamp_to_screen()`: the screen, under `WIN_CLIENT_MAX_W/H`). Nothing is contiguous any more -- the
    frames behind an shm object are whatever the allocator has.
  - **A FAILED SECOND BUFFER IS A SINGLE-BUFFERED WINDOW, NOT A REFUSED
    ONE.** It then tears exactly as every window did before, which is
    strictly better than not opening. `front` stays 0 and the flip is a
    no-op, so no caller needs a special case.
  - **THE FLIP IS THE CLIENT'S, AND THE FRAME NAMES ITSELF**: a present
    says which buffer, which object (its generation) and how big, so the
    compositor adopts the geometry of what it is about to show. There is
    no second record of a buffer's size anywhere (`base/uwmchan.h`).
  - **A BUFFER COMES BACK ONLY WHEN THE COMPOSITOR SAYS SO.** It sends
    `WIN_EV_BUF_RELEASE` for the old front as it handles the present
    that replaces it -- a single-threaded compositor has no composite in
    flight then. `ui/uapp_surface.c`'s `surf_back()` picks the back buffer when
    a FRAME STARTS, not at present time (when the old front is always
    still busy), so with prompt releases two buffers alternate and the
    third is made only under contention; with none free the frame stays
    dirty until a release wakes the loop, and a release lost to an
    overflowed queue is taken back after 250 ms rather than freezing the
    window. `tools/tests/gui/half_frame_test.py` measures it.
  - **THE INVARIANT IS TESTED AS MEMORY, NOT AS A FLICKER.** Catching a
    torn frame means sampling fast enough to land inside one redraw --
    timing-dependent, and a check that passes more often the faster the
    machine gets. `winshare`'s "a present flips the buffer" KTEST writes
    a marker into the back buffer and asserts the compositor's front
    view cannot see it until the present.

- **THE SCREEN BOUNDS A WINDOW'S BUFFER; `WIN_CLIENT_MAX_W/H` IS ONLY
  THE CEILING, AND IT TRACKS THE DISPLAY'S.** `ui/uapp.c`'s
  `clamp_to_screen()` limits every buffer -- toplevel, dialog, popup,
  resize -- to the current mode, asked through `QUERY_DISPLAY` on each
  call. Fresh rather than cached because the WM resizes a maximized
  window BEFORE it forwards `WIN_EV_SCREEN`, so a cached size would
  still be the old screen's. This is xdg-shell's `configure_bounds`:
  Windows' default is the desktop's size too (`SM_CXMAXTRACK`), and
  neither KWin nor Mutter has a fixed cap. `WIN_CLIENT_MAX_W/H`
  (`abi/win_proto.h`) bites only when the display cannot be asked, and
  must equal `DISPLAY_MAX_W/H` (`kernel/drivers/display/display.c`): a
  cap below the screen breaks maximize and the resize grip SILENTLY --
  full-size chrome around a stale buffer, nothing logged. It was
  1920x1080 until 2026-10-04 for a contiguity reason that had gone on
  2026-09-08 (buffers are shm objects), and a 2560x1440 desktop hit it.
  `tools/tests/sweep/hires_test.py` is the check, and it needs an ISO built with
  `KCMDLINE="video=..."` because at the default mode every assertion in
  it passes vacuously.

- **A WINDOW HAS ROUNDED CORNERS UNLESS IT IS MAXIMIZED, AND THE CORNER
  IS BLENDED OVER WHAT IS REALLY BENEATH.** `wm_render.c` saves the
  pixels under each corner before a window paints and blends them back
  afterwards by the arc's coverage (`corners_save()` /
  `corners_round()`), so the edge is anti-aliased against the wallpaper
  or the window below rather than a guessed colour. It works because
  the compositor repaints everything under the damage box back to
  front (`docs/decisions.md`); nothing else knows a corner is
  transparent, and nothing needs to. **The radius is the Windows corner
  group's** (`utheme_radius(UTHEME_R_WINDOW)`, 8 px at Small; Square
  makes it 0 and nothing is saved), and **a maximized window is
  square** -- Plasma's and Windows 11's rule both. **Hit testing stays
  rectangular**: a click in a corner belongs to the window. Two
  consequences for tests: a pixel sampled at a window's outermost
  corner is backdrop now, so sample inward; and a test that COUNTS
  colours in a content rect sees the backdrop's in the bottom corners.
  **THE MAXIMIZE BUTTON SHOWS A RESTORE GLYPH WHILE MAXIMIZED** (two
  overlapping squares), and **A DOUBLE-CLICK ON THE TITLE BAR TOGGLES
  MAXIMIZE** -- `wm_input.c` names the window by its client ids rather
  than its index, which `bring_to_front()` moves, and uses the desktop
  icons' threshold. Both route through `wm_toggle_maximize()`, so a
  fixed-size window refuses all three the same way.

- **"MAXIMIZED" STOPS AT THE TASKBAR AND KEEPS THE TITLE BAR; FULLSCREEN
  IS A FLAG BESIDE THE STATE, AND `window_has_chrome()` IS THE ONE PLACE
  IT MEANS "NO CHROME".** `wm_toggle_maximize()` and
  `wm_set_fullscreen()` (`userland/apps/system/toywm/wm_input.c`) share the shape: the
  client is PROPOSED the new content size (the configure/ack the resize
  grip uses, Wayland's `xdg_toplevel.configure`) and `wm_client.c`
  adopts w/h on the next present. Fullscreen is `win->fullscreen`, not
  a fourth `enum window_state`, so every `state ==` test stays true and
  `fs_prev` says where leaving lands. A window that has ADOPTED the
  screen's size (`wm_top_covers_screen()`) hides the wallpaper, the
  taskbar and everything under it -- and the taskbar takes no clicks --
  but until the adoption the desktop is still drawn under the old
  buffer. A client asks with `uapp_set_fullscreen()`
  (`WIN_REQ_FULLSCREEN`), honoured whatever its flags -- a fixed-size
  client then draws its own picture into the screen-sized buffer, as w16
  fits a Win16 game's 640 x 480 there; the window menu offers it only
  for a resizable window, and **Alt+Space reaches that menu in fullscreen**, which has
  no title bar and hides the taskbar. Never persisted (`wm_geometry_save()` stores the saved rect).
  See `docs/design/scanout-design.md`.

- **A FULLSCREEN CLIENT MAY BE LEASED THE DISPLAY'S OWN SCANOUTS, AND
  WHILE IT HOLDS THEM THE COMPOSITOR DRAWS NOTHING.**
  `WIN_REQ_FB_LEASE` (`kernel/proc/win_surface.c`) maps the grant's
  three buffers into the client at `WIN_FB_VADDR` and lets it
  `WIN_REQ_FB_PRESENT` for itself -- a KMS lease, never an import of
  the client's scattered write-back buffer (`docs/design/scanout-design.md`).
  `wm_scanout.c` decides once per frame: topmost, fullscreen, adopted,
  `WIN_HINT_SCANOUT` (`UAPP_SCANOUT`: the app draws WRITE-ONLY -- the
  buffers are write-combining, and a widget that blends reads them),
  no popup, no overlay, hardware cursor active. **Three traps.** The
  compositor must not present under a lease (`wm_render_frame()`
  returns first) or its frame overwrites the client's. Ending a lease
  must `ugfx_screen_forget()` -- the lessee's flips moved the rotation
  and the buffers hold its frames, so the next present is a whole
  screen. **And a lease ends in TWO PHASES**: the display comes back at
  once, the ex-lessee's pages come off only after its next present from
  its own buffer (`wm_scanout_client_presented()` -> `WIN_REQ_FB_LEASE`
  with `b = 1`), because a game is mid-frame into them when the lease
  ends -- the immediate unmap killed DOOM with a page fault at
  `WIN_FB_VADDR`. A dying address space is forgotten before a page of
  it is freed (`win_surface_space_gone()` in `release_process_state()`),
  so the deferred unmap never writes freed tables.

- **WHAT PROGRAM A CLIENT IS COMES FROM ITS SPAWN PATH, AND THE
  COMPOSITOR ASKS THE KERNEL FOR IT** -- `QUERY_PROCPATH`, one record
  per live process, interned to an int by `wm_client.c`'s
  `identity_for_pid()`. It is the grouping key for the taskbar and the
  match for single instance, and both fail SILENTLY when it is wrong: a
  wrong merge puts two programs on one button, a wrong match makes an
  app exit without drawing. A path the kernel derives cannot be
  misdeclared, which is the property neither `app_id` nor a `.desktop`
  entry has. -1 (no path) matches nothing, which is the safe direction.

- **A POPUP IS A SURFACE OF ITS CLIENT, PLACED BY THE COMPOSITOR, AND A
  PRESS OUTSIDE THE CLIENT'S SURFACES DISMISSES IT.** `WIN_REQ_POPUP`
  (`abi/win_proto.h`) opens a second window of the same client, anchored
  to a rect of its parent in the PARENT's content coordinates, with the
  side it prefers; the compositor flips/slides/clamps it against the work
  area and replies with where it landed, in the same coordinates. No
  chrome, no taskbar button, no saved geometry; the parent keeps the
  active title bar and Alt+F4, the popup gets the keys. **THE GRAB IS
  OPT-IN (`WIN_POPUP_GRAB`)**: for a GRABBING popup a press inside one of
  the client's popups or inside its own window's content is delivered and
  a press anywhere else closes every popup of that client with
  `WIN_EV_POPUP_DONE` and is consumed -- while a popup WITHOUT the flag
  routes input as though it were not there, which is what a TOOLTIP is.
  `docs/decisions.md` has the comparison with `xdg_popup` and Win32 and
  the six calls. Six things to know when touching it:
  - **A GRABBING POPUP'S KEYS GO TO THE POPUP'S SLOT, NOT ITS PARENT'S**,
    so anything routing a popup's events home must route EVERY type, not
    just the pointer. A dropdown in the file chooser -- a dialog window
    with its own router -- seeked with keys delivered to the MAIN
    window's widgets until `uapp` recorded which window each popup hangs
    off.
  - **COORDINATES STAY THE PARENT'S; ONLY THE DRAWING MOVES.** A widget
    keeps its popup rect in the window's content coordinates (the reply)
    and draws with the level's origin SUBTRACTED into the surface
    `uui_popup_surface()` hands back; uapp adds the offset back to any
    pointer event that arrives on the popup slot. Hit-testing,
    `describe` and every test rect are therefore untouched. Do not
    convert rects to popup-local anywhere else -- two coordinate spaces
    in one widget is how a click lands one row off.
  - **A LEAVE CARRIES NO POSITION.** The compositor's "the pointer left
    you" is a move to (-1,-1) in the surface's own coordinates; for a
    popup, translated, that is a REAL point one pixel above-left of it
    (Notepad's menu bar, so every submenu hover switched menus). uapp
    drops a popup's out-of-bounds move, as `wl_pointer.leave` has no
    coordinates. Keep it that way.
  - **EVERY PATH THAT SHORTENS A MENU CHAIN GOES THROUGH `set_depth()`**
    (`uui_menubar.c`). A level may own a surface, and writing `depth--`
    leaves the compositor showing a menu nothing hit-tests any more.
  - **AN EVENT FOR A SLOT NOT IN USE IS STALE AND IS DROPPED** -- the
    client closed the popup while the press was in flight. Read as the
    toplevel's it lands, with raw coordinates, on whatever is at that
    point in the window.
  - **A POPUP IS A ROW IN `windows[]`, NOT A `wm_overlay`**, so it
    inherits the blit, the damage, the ping and the dead-client sweep,
    and `gui windows --json` lists it (`popup: true`, `parent: <slot>`).
    The four `window_content_*()` accessors are the one place "no
    chrome" lives; `wm_focus_index()` is "the focused toplevel" and is
    what every "frontmost" test in the WM now asks. `uui_popup.h` is the
    seam a second widget (the dropdown, the tooltip) plugs into; a
    refusal there means "draw it in the window", and every widget must
    keep that path.

- **THERE IS A SYSTEM CLIPBOARD, IT IS A RING-3 SERVICE
  (`/bin/clipboardd`, `media/uclip.h`), IT HOLDS FILES OR TEXT, AND A
  PASTE COSTS NO SYSCALL.** Apps use `userland/libs/media/uclip.h` rather than
  touching the page themselves, because two callers that pack the
  payload differently do not interoperate -- which is the one thing a
  clipboard exists to do -- and because the page is under a seqlock.

  Eight things to know. **IT IS NOT IN THE KERNEL, and it used to be**
  (`SYS_WIN_CLIP`, now a dead number): the daemon creates a named
  shared-memory page and owns its LIFETIME, and clients read and write
  it directly, so a paste is a memcpy rather than a syscall
  (`docs/decisions.md` has why the kernel was the wrong home and why
  the compositor was too). **A COPY IS A COPY, NOT A PROMISE** -- the
  opposite of an X11 selection and of Wayland's `wl_data_source`, and
  it is why closing the app you copied from does not lose the clipboard
  here. **THE KIND IS DECLARED, NEVER SNIFFED**: `uclip_kind()` answers
  FILES or TEXT and `uclip_text()` returns NULL for anything that is not
  text, which is what stops a path being pasted into a document as a
  line. **A CUT MOVES NOTHING UNTIL THE PASTE** (`UCLIP_CUT`), as in
  Explorer and Dolphin, and **it is SPENT by that paste**; a cut of TEXT
  is refused outright, so an editor's Cut copies and deletes its own
  selection. **A COPY THAT CANNOT BE MADE IS REFUSED**, never truncated
  -- there is no size limit since 2026-11-28 (a large copy goes in an
  object clipboardd makes), so that means no memory or no service: half
  a cut set pasted is files silently left behind, and half a paragraph
  is worse than none -- say so to the person, since silence is the one
  outcome a Copy must never have. **EVERY LOAD IS PAIRED WITH
  `uclip_free()`**: a snapshot holds its payload out of line, a copy or
  a mapping of the object, and a mapping kept keeps the object's memory
  alive after clipboardd lets it go. A `struct uclip` starts zeroed
  (static or `= {0}`), since `uclip_load()` releases what it held. **THERE IS NO BROADCAST any
  more** -- `WIN_EV_CLIPBOARD` is gone, because a client can read the
  serial out of shared memory for free; `uapp` polls it and
  `uapp_desc.on_clipboard` still fires. And **the keys are the APP's,
  not the WM's**: `Ctrl+C` is INTR in a terminal, so a compositor that
  routed it globally would take that away -- which is why Notepad binds
  `Ctrl+C/X/V`, the Terminal binds `Ctrl+Shift+V`, and every text field
  gets them from the edit core (next entry).

  **HOLD A `struct uclip` STATICALLY.** It is a snapshot with the
  payload in it, far past the ring-3 frame budget; a local is a build
  warning rather than a crash, which is the only reason the struct is
  allowed to stay that shape.

- **A CLIENT MAY ASK FOR A RESIZE CURSOR NOW:
  `WIN_CURSOR_RESIZE_H`/`_RESIZE_V`.** They were the frame's alone --
  `abi/win_proto.h` said so -- until a client had a divider of its own to
  drag, which is exactly why Wayland's `cursor-shape-v1` exposes
  `col-resize`/`ew-resize` to clients. The shapes were already on disk in
  every cursor theme (`data/cursors/*/resize-h`), so this cost two
  defines and a `switch` arm in `wm_render.c`'s `client_cursor_at()`.
  **The compositor still wins wherever the two overlap**: a window edge
  is geometry it owns, and `resolve_cursor_kind()` asks the frame first.
  A test reads the resolved shape from `gui state --json`'s
  `cursor.shape` (`DebugConsole.cursor_shape()`) rather than trying to
  recognise a 15x21 sprite in a screenshot.

- **A CLICK THAT MISSES THE WINDOW LANDS ON WHATEVER IS BEHIND IT, AND
  AT THE BOTTOM OF THE SCREEN THAT IS THE TASKBAR.** The taskbar's
  button for the focused window MINIMIZES it, and a minimized client
  draws nothing -- so it reports nothing, and every later assertion
  reads the state it had before the miss. That is the worst shape a
  harness bug can take: it is silent, it arrives late, and it reads as
  the app ignoring input rather than as a click that went somewhere
  else. A tool driving a window should REFUSE a point outside the
  content area rather than send it, naming the coordinate
  (`settings_test.py`'s `click()`).

- **UNDER A WM OVERLAY, NO WINDOW IS HOVERED.** `wm_update_content_hover()`
  asks `wm_overlay_under()` first: a point on an open context menu, Start
  menu, tray panel or on-screen keyboard (their `contains` op, else their
  `rect`; the modal confirm dialog covers everything) sends the window
  beneath the "pointer left" move instead of the position -- a row lit up
  UNDER a menu was the window hovering what it could not show. A new
  overlay needs a `rect` or a `contains`, or it hides nothing.

- **The GUI stack has names -- use them.** **TWP** (Toy Window Protocol,
  `abi/win_proto.h`) is the client<->server contract; **TWS** (Toy Window
  Server, `userland/apps/system/toywm/wm_client.c`, with `kernel/proc/win_role.c`
  holding the role it runs under) implements it; **Toykit** (`userland/libs/ui/`) is the client toolkit an app
  programs against -- roughly Wayland, its compositor, and GTK. Three
  names rather than one because the protocol is meant to outlive this
  server. Symbol prefixes are unchanged and stay that way (`uui_`,
  `ugfx_`, `uapp_`, `WIN_REQ_*`); a toolkit's name and its prefix need
  not match. See `docs/decisions.md`.

  **How a TWP message is CARRIED is not the protocol.** A client's
  window requests ride `uchan` to the compositor and never enter the
  kernel; what is left on `SYS_WIN_REQUEST` is the role, the framebuffer
  and the font. The `win_transport` registry that used to abstract this
  was deleted in stage 6c, having only ever had the one implementation.
  Two things still follow. The `gui` debug commands are protocol messages
  (`WIN_REQ_DEBUG_CMD`/`WIN_EV_DEBUG_OUT`), so `debug_console.c` does
  NOT call into `userland/apps/system/toywm/` -- add a new `gui` subcommand as
  one row of `wm_debug.c`'s `DEBUG_CMDS` table, with its help line (that
  table IS `gui help`), its handler in the `wm_debug_*.c` file for its
  concern, and write its output through the `struct
  dbg_out` sink, **never `klog_write()`** (a stray klog call still
  reaches the serial port, so it silently vanishes from the reply). And
  the seam has exactly ONE implementation, which by this repo's own
  unreachable-path rule means it is UNVALIDATED -- see
  `docs/decisions.md` before leaning on it.

  **`tools/lib/vm.py --vga vmware` is how you reach the modesetting driver
  at all** -- the default `std` adapter has neither modesetting nor a
  cursor plane, same shape as `--cpu max` for SMEP/SMAP. The hardware
  cursor is switched off on the only driver that has one (`vmsvga`'s
  `g_cursor_enabled = 0`, because a hw cursor over a relative PS/2 mouse
  makes the pointer jump), so it is unreachable on every configuration
  this OS boots.

- **`ugfx` has a SCREEN surface now, and it is the compositor's**
  (`struct ugfx_screen`). `ugfx_screen_init()` takes ring 1's
  framebuffer grant and allocates a matching back buffer from sbrk;
  `ugfx_screen_present()` copies out only the damaged box and publishes
  it. Three rules ride with it. **Never read the mapped framebuffer** --
  it is write-combining, where a read is a full uncached round trip, so
  a compositor composites in the back buffer and copies OUT. **Present
  is required, not advisory** (a driver may declare
  `DISPLAY_CAP_NEEDS_FLUSH`). And **there is no free**: the back buffer
  and the verify scratch come from sbrk, which only grows, so a screen
  is initialised once per process and `ugfx_verify_release()`
  deliberately keeps its memory. The surface also gained a **clip rect
  and a damage box** shared with ordinary window surfaces -- same
  contract as the kernel's, including that a non-positive w/h is an
  EMPTY clip rather than an absent one.

- **The registered compositor can be GRANTED the real framebuffer**
  (`WIN_REQ_FB_MAP` / `WIN_REQ_FB_PRESENT`, owned by
  `kernel/proc/win_surface.c`). Writable and WRITE-COMBINING at
  `WIN_FB_VADDR`, refused to anyone but the compositor, and revoked
  wherever the role is cleared -- one place, so deregistration, a kill
  and a fault are the same path. Two things to know. **The memory
  type must reach the USER PTE** (`vmm_map_user_page_type()`,
  `VMM_MT_WC`): the kernel's identity map and the compositor's mapping
  are separate PTEs, and `paging_set_write_combining()` only touches
  the former, so without this a ring-3 compositor gets a CACHED
  framebuffer -- the bug class TCG cannot show you. And **present is
  required, not advisory**: `vmsvga` declares `DISPLAY_CAP_NEEDS_FLUSH`,
  where written pixels are invisible until the driver is told. See
  `docs/decisions.md`.

- **A WINDOW'S APPLICATION IDENTITY IS THE KERNEL'S, not the app's.**
  What a window's application IS comes from the full path its owning
  process was spawned from (`scheduler_exec_path()`), interned by the
  kernel into `struct window.app_identity`. **Do not key anything on
  `uapp_desc.app_id`** -- that is a DISPLAY NAME now, and two apps
  declaring the same one used to raise each other's windows (a
  single-instance app told "your twin is up" exits without ever drawing,
  so the symptom is an app that does not start) and merge into one
  taskbar button. No runtime check can catch that, because two copies of
  one program are supposed to match. `WIN_REQ_ACTIVATE` therefore takes
  the PROGRAM from a fact the asker cannot influence, and the `app_id`
  only under it -- which app of that program, so one binary's side
  windows are not its twin; with no `app_id`, the program alone. The
  compositor receives an opaque NUMBER rather than the path, because
  `win_request_msg.text` is 32 bytes and a path is 64 -- shipping it
  would truncate and re-create the collision. See `docs/decisions.md`.

- **ASKING SEVERAL WINDOWS TO CLOSE IS `close_batch.h`, HELD BY
  `open_seq`.** The Leave page and "Close all N windows" (the window menu
  and a grouped button's list, offered only when the app has more than
  one listed window) share one tracker: record every window FIRST, then
  ask each through `wm_request_close()` -- an ask can close a kernel-space
  window at once and renumber `windows[]` -- and poll which have gone
  against a 5 s deadline. **Each window is asked ONCE**
  (`close_batch_ask()` skips an entry already asked): a second Close all
  joining a waiting batch must not re-send WIN_EV_CLOSE to a window
  already asking to save. The first ask always starts the wait; after
  that only an ask of someone restarts it. Once it is over the batch
  resets, so a later Close all asks again, a window whose prompt is
  still open included. A batch asks QUIETLY
  (`wm_request_close_quiet()`): it raises nothing and moves no focus.
  What is still open then is the CALLER's to present: the Leave page
  lists it ("a dialog is open" when a WM-visible modal is why), Close
  all puts a notice card up (`crash_notice_stayed()`: Show it, Force
  Quit) that leaves by itself once those windows close; Show it, on
  either, unminimizes and raises the window. A third batch close uses
  the same tracker.

- **A CLOSE WHILE AN APP IS ASKING SOMETHING IS IGNORED, AND A SINGLE
  CLOSE BRINGS A MODAL FORWARD** -- Windows' shape. A single close
  (`wm_request_close()`: the X, Alt+F4, the window menu, a double-click
  on the title-bar icon, the taskbar) of
  a window with a WM-VISIBLE MODAL dialog first brings it forward
  (`wm_bring_forward()`: unminimized, reachable, raised with the dialog).
  A prompt drawn INSIDE a window is invisible to the WM, so the client
  asks: when uapp refuses a close with a question open in the window it
  sends `WIN_REQ_ACTIVATE_OWN` (one-way), and the WM brings it forward
  -- only for a single close it sent that window in the last few
  seconds, once, or while the client already has the focus (moving it
  among its own windows: `uapp_window_activate()`, w16's ShowWindow and
  SetActiveWindow), so no client in the background raises itself. The CLIENT ignores the
  close: an app that asks on close starts `on_close` with `if
  (uapp_question_open(a)) return 0;` (a modal window of its own, or an
  open `uui_dialog` anywhere in its widgets or layout). An app with no
  `on_close` closes, EXCEPT while a `uui_dialog` is open in the window
  ("File already exists", "Disable device"), which uapp refuses for it;
  a separate chooser window guards no data. **ONE EXCEPTION:** Notepad
  turns a close under a TAB's prompt (or the Save As that prompt opened)
  into the window's close, writing its session once that tab is gone,
  so the answer carries the close on; a Cancel or a failed save gives
  the held close up with it. Batch closes -- Close all, the Leave page,
  End Task (dialogs asked before their owners) -- are quiet (the rule
  above). Wayland's
  `xdg_toplevel.close` is the same contract: a request, the client's to
  answer.

- **A MAIN WINDOW AND A DIALOG WINDOW ARE ONE KIND OF TOPLEVEL --
  A FRAME OR INPUT PATH IS WRITTEN ONCE, IN `ui/uapp_window.c`.**
  `struct uapp_top` is what both are: the router, the focus ring, the
  dirty flag, the cursor and an ops table (tell, key). `top_paint()` and
  `top_key()`/`top_press()`/`top_motion()`/`top_release()`/`top_wheel()`
  serve both; what only the main window has -- `on_draw`, the button
  group, drag and drop, `on_press` -- is wrapped AROUND them in
  `uapp.c`, never copied beside them. A second copy is how a dialog's
  dropdown went unshown (0572ecce). uapp's files share
  `ui/uapp_internal.h`, all of it HIDDEN visibility, so `libui.so`
  exports only the `uapp_*` API (`docs/design/uapp-design.md`, "Where it lives
  now").

- **A CLIENT IS TOLD FOCUS BY `wm_focus_sync()`, NEVER BY A MUTATION
  ASSUMING THE LAST SLOT.** It compares `wm_focus_index()`'s window, by
  `open_seq`, against the one last told and sends the loss and the gain;
  it runs after a raise or a close, before a key is routed, and once a
  frame, so a minimize, a restore or a new window needs no send of its
  own. The per-site sends it replaced told a minimized window it had
  focus and told no one about a minimize. **Minimize and restore go
  through `wm_window_minimize()`/`wm_window_unminimize()`**: `min_prev`
  remembers maximized (Windows' `WPF_RESTORETOMAXIMIZED`; EWMH keeps
  HIDDEN beside MAXIMIZED), and `wm_window_maximized()` is the
  restore-to state the layout refit and the saved geometry read. Keys go
  to a popup only when it GRABS and hangs off the focused window.
  `tools/tests/gui/focus_state_test.py`.

- **A WINDOW HELD ACROSS FRAMES IS A `struct wm_ref`, NEVER AN INDEX.**
  `windows[]` holds pointers in activation order and its INDICES move:
  `close_window()` compacts it and `bring_to_front()` rotates one to the
  end. A bare index kept past either names a DIFFERENT window -- the
  window menu's Close closed another app, a raise handed the shortcut
  inhibitor to whichever window took the focused slot. A ref
  (`wm_internal.h`) holds the window's `open_seq` and resolves through
  `wm_ref_get()`/`wm_ref_idx()`, NULL/-1 once it has closed; it is a
  struct so `windows[ref]` does not compile. The input captures (drag,
  resize, press, armed title button, hovers, the DnD target) are refs;
  a few long-lived targets hold `open_seq` directly and resolve it
  through `wm_window_by_seq()`. A `struct window *` stays one window
  while it is open (each is its own allocation, freed at the next loop
  iteration). `tools/tests/gui/window_identity_test.py`.

- **ALT+TAB ENDS ON ALT'S RELEASE, AND THAT RELEASE STILL REACHES THE
  CLIENT.** `userland/apps/system/toywm/wm_switcher.c`: Tab with Alt held steps it
  (before the overlays, as Super+Space does, so the next Tab is not
  eaten by its own key op); `KEY_ALT`'s up edge commits. The client
  under it saw Alt go down, so it is sent the up too -- DOOM strafes on
  a held Alt. Thumbnails come from `wm_thumb.h`, the cache peek uses;
  a new card of window pictures holds `struct wm_thumb`s and joins
  `wm_thumb_presented()`'s fan-out. The card draws only after a 100 ms
  tap delay, so a quick Alt+Tab swaps without a flash. **A test sends
  Tab as `gui key 0x09 alt`** -- a bare `9` is the character.
  `gui switcher --json`; `tools/tests/gui/switcher_test.py`.

- **A SNAPPED WINDOW'S `saved_*` IS ITS OWN RECT, TAKEN ONCE, AND FROM
  `wm_window_heading_size()`.** `struct window.snap` is the zone
  (`userland/apps/system/toywm/wm_snap.h`, sixths of the work area); `saved_*` keeps the
  rect from before the FIRST snap or maximize, so zone to zone, zone to
  maximized and back all restore the window's own size -- maximize and
  fullscreen leave `saved_*` alone when `snap` is set. A client adopts a
  proposed size only with its next present, so its `w`/`h` lag a
  restore: take a restore rect through `wm_window_heading_size()` (the
  last proposal while unadopted), or a snapped window dragged off its
  zone and straight onto the top edge keeps the half. Resizing by hand
  clears `snap`; a work-area change re-lays every snapped window
  (`wm_snap_relayout()`). `tools/tests/gui/snap_test.py`.

- **EVERY CARD IN THE CORNER IS A NOTIFICATION, AND GOES THROUGH
  `wm_notify_note()` FIRST.** `userland/apps/system/toywm/crash_notice.c` draws the
  cards; a new kind sets `app`, `urgency` and `transient` on its `struct
  notice` and lets `push()` ask `wm_notify_note()` (`wm_notify.h`), which
  keeps it in the bell's history, applies Do Not Disturb and the app's own
  setting, and says whether the card may show. `push()` returning 0 is a
  real outcome: a caller that mutates `g_n[0]` after it must check it. An
  answered or dismissed card forgets its history row; a timed-out one
  keeps it. A program sends through `ui/unotify.h` (`WIN_REQ_NOTIFY`),
  never `WIN_REQ_NOTICE`, which stays for the file and remote cards.
  `tools/tests/gui/notify_test.py`.

- **A WINDOW'S PLACEMENT IS SAVED WHEN A CHANGE ENDS, AND A RESTORED
  STATE WAITS FOR THE CLIENT'S HINTS.** `userland/apps/system/toywm/wm_geometry.c`
  writes `~/.config/windows.conf` at a drag's and a resize's end, on a snap
  or maximize, and at close -- never per frame -- and skips an unchanged
  line. A client's size at a resize's end is its last PROPOSAL
  (`wm_geometry_save_size()`), not the `w`/`h` it has not adopted. A
  line's `,max` / `,snap:<zone>` is applied through `geom_state` once
  the window is `resizable` -- a client says so in `WIN_REQ_HINTS`,
  after the create that restored it, so applying at create alone
  maximizes nothing. `tools/tests/gui/window_geometry_test.py`.

- **The WM has a SLOW-FRAME WATCHDOG** (`userland/apps/system/toywm/wm_watchdog.c`): it
  times each `wm_run()` iteration by phase and logs anything over a
  threshold (150ms by default). The design point worth preserving: it
  measures only the work AFTER the frame's `hlt`, so a SILENT watchdog
  during a visible freeze is a real answer -- the loop was not running,
  i.e. the stall is below us (host scheduling, the display backend, an
  emulator's fsync) -- rather than a missing measurement. `gui watchdog
  [<ms>|off]` tunes it and reports the fired/peak counters, which matter
  as much as the threshold: "no SLOW FRAME lines" is only evidence of a
  fast WM if it was armed. The attribution trap: `wmwd_phase()` names
  the phase ABOUT TO START, so the interval it closes belongs to the
  PREVIOUS one.

- **A CRASH IS TOLD FROM `QUERY_CRASH`, NEVER INFERRED FROM A WINDOW
  VANISHING** -- a clean exit vanishes too. `userland/apps/system/toywm/crash_notice.c`
  polls the kernel's ring of this boot's last eight ring-3 crashes and
  tells each `seq` once: "<App> closed unexpectedly" with Details (the
  dialog, `/bin/wm/apps/crashreports --report <path>`) and Reopen (desktop
  apps only; a daemon is init's to restart). Three things. **The notice
  is a PASSIVE overlay** (`wm_overlay.h`'s `passive`): it takes clicks on
  its cards and nothing else and is not "a menu is open", so it never
  eats the next desktop click. **A restarted toywm reads the ring at
  startup**, and a toywm crash under a minute old is "The desktop
  restarted after a problem". **When the compositor DIES the kernel
  holds its last frame** (`win_surface_hold_frame()`, dimmed, with a
  card) until a new one registers or `VGA_HOLD_S` passes, then falls back
  to the console. Only a CRASH holds (a fault or a core-dumping signal);
  a clean exit or a `SIGTERM` gets the console back at once. `gui state`
  reports the newest card and its button rects as `notice`;
  `tools/tests/gui/crashtest_test.py` drives all of it.

- **THE KERNEL CONSOLE STOPS PRESENTING WHILE A COMPOSITOR OWNS THE
  SCREEN, AND KEEPS BUFFERING.** `vga_present()` returns early when
  `win_server_any()`; the console still draws into its own back buffer,
  and `vga_resume()` repaints on the way out. Linux's `KD_GRAPHICS`, and
  for the same reason -- a program's output must not paint over a
  graphical session. Without it ANY ring-3 process writing to fd 1 blits
  the whole text console over the desktop, which is not the writer's
  fault: `dmesg` covered 100% of the screen and DOOM's startup banner was
  how it was noticed. Three things. **`vga_present_force()` is the
  override, and a PANIC is its caller** -- guarding the routine path
  alone would have made every panic under a running desktop invisible,
  which is the opposite of what a panic report is for. A RING-3 crash is
  NOT a caller: the fault handler forces only when the fault is
  unrecoverable, or every app crash would flash the console. **Default-safe**:
  a new routine caller gets the check without knowing it exists, and the
  two that mean to override say so. And **the console is not stopped from
  DRAWING**, only from publishing -- the back buffer is kernel-owned and
  nobody is looking at it, so the cost is nothing and the text survives
  to be repainted. `tools/tests/sweep/console_bleed_test.py`.

- **The cursor's shapes are DATA FILES, and a theme is a directory.**
  `/usr/share/cursors/<theme>/<shape>` (`CURSOR_SHAPE_COUNT` names in
  `cursor_theme.c`'s `g_names[]`), generated by `tools/gen/gen_cursors.py`
  and loaded by `userland/apps/system/toywm/cursor_theme.c`. The FORMAT -- `struct
  cursor_shape`, the parser, decoding an image, the pixel query -- is
  `userland/libs/media/ucursor.c`, shared with System Settings' gallery, which
  draws a theme without being the compositor; the WM keeps the live
  theme, the settings and its own file reads. Two registered settings
  pick the theme and the size. Five things to know. **A shape is MASKS
  or an IMAGE** (Xcursor's split): masks carry COVERAGE, coloured by the
  compositor, so one set serves a light theme and a dark one; an image
  shape names straight-alpha QOI files (`image=`, `scale125=` ..
  `scale175=`, `image2=`, `image3=`, one per size) whose colours are the
  theme's own, and the loader decodes ONLY the one the size setting times
  `display.scale` wants -- the exact set, else the nearest whole one -- so
  a size change reloads the theme. **An in-between file is the 1x size
  times its percent ROUNDED HALF UP** (`ucursor_scaled()`, and
  `gen_cursors.py`'s `scaled()` -- Python's own `round()` is banker's and
  would make files the loader refuses); **a shape's drawn extent and
  hotspot are `cursor_shape_geom()`'s, never `w * cursor_theme_scale()`.** **`hand`, `move`, `not-allowed`, `crosshair`, `grab` and `grabbing` fall back to
  the theme's ARROW**, not to a built-in: they have none, and an arrow
  is what showed there before they existed. **The built-in shapes are the floor**: a
  missing or malformed file costs its own shape, not the pointer --
  which also means **a theme that loads NOTHING still draws a perfect
  pointer**, so never test this by checking that a cursor is on screen
  (the first version shipped loading 0 of 6 and looked right).
  **Scaling is integer nearest-neighbour** where there is no rendering
  for the size, and the size is its own setting, not derived from
  `font.size`. And **every SHIPPED theme is an image theme** (Classic
  and Classic bold since 2026-10-01; the default is Graphite,
  `CURSOR_THEME_DEFAULT`), painted over ONE geometry in
  `tools/gen/gen_cursors.py` -- the masks are the format's and the
  built-ins', no longer any set's. See `docs/decisions.md`.

- **A CLIENT NAMES ITS POINTER SHAPE, AND THE COMPOSITOR CLAMPS IT TO
  THE CONTENT AREA.** `WIN_REQ_CURSOR` (`abi/win_proto.h`) carries a
  `WIN_CURSOR_*` -- `DEFAULT`, `TEXT`, `WAIT`, the two resize shapes,
  `HAND` (a link: `uui_markdown`'s `cursor` op), `MOVE` or
  `NOT_ALLOWED` -- and the kernel forwards
  it to the compositor as `WIN_EV_CLIENT_CURSOR`. That split is Wayland's
  `cursor-shape-v1` and Win32's `WM_SETCURSOR`/`SetCursor`; a client here
  could not paint a pointer anyway, since it draws into its own buffer
  and the sprite is composited above every window. Six things.
  **Set on MOTION, not once at startup**, because a window is not
  uniformly one thing -- an editor's document wants the I-beam and its
  toolbar does not (X11's per-window `XDefineCursor` is why xterm shows
  an I-beam over its own scrollbar). **The list a CLIENT may name is
  SHORTER than the theme's**: no resize shapes, because the frame is the
  compositor's and a client naming `resize-h` would be claiming an edge
  it does not own -- `WIN_CURSOR_*` and `enum wm_cursor_kind` are
  deliberately two lists. **The clamp is the safety property**: a client
  is a process that answers a motion event some frames later, and a
  wedged one never answers at all, so `client_cursor_at()`
  (`wm_render.c`) honours the named shape ONLY inside that window's
  content area, only for the TOPMOST window at the point, and never
  under the taskbar or an open popup -- which bounds a stale answer to
  "wrong inside one window until the pointer crosses a boundary" instead
  of an I-beam stranded over the desktop. **The VALUE rides the event**,
  unlike thin `WIN_EV_CLIENT_TITLE`: it is one int, `WIN_REQ_WINDOW_INFO`
  has no return slot left, and a round trip would sit between the
  pointer entering a field and the shape changing. **The shape can move
  while the mouse does not**, so `wm.c` asks `wm_cursor_shape_changed()`
  beside `mouse_moved` -- a comparison against what was last drawn, not
  a dirty flag somebody has to remember to set. And **a widget declares
  it, an app only fills the gaps**: `uui_widget_ops.cursor` (NULL means
  `DEFAULT`) is what `uui_textbox`/`uui_textview` use, the router asks
  the deepest widget under the pointer on every motion, and
  `uapp_set_cursor()` is the escape hatch for a surface that is not a
  widget -- Notepad's document, the Terminal's grid (named ONCE at open,
  since the whole grid is text). `tools/tests/sweep/cursor_ibeam_test.py`.

- **THE BUSY POINTER HAS TWO SOURCES, AND ONLY ONE OF THEM IS THE APP.**
  A client brackets work that is slow ON PURPOSE with
  `uapp_busy_begin()`/`uapp_busy_end()` -- the toolkit remembers what to
  restore, so "back to what?" is not a question every app answers
  differently -- and the request must go out BEFORE the caller blocks,
  which it does, because it is a syscall and the compositor reads its
  own queue. It DOES NOT NEST. Notepad's load/save and Image Viewer's
  decode are the callers. **The other source is the compositor**, which
  raises `WAIT` for a window that stopped answering pings and lets it
  OUTRANK whatever that window last named -- a wedged client cannot name
  a shape, because naming one needs the event loop that is wedged, so
  this is the case only the compositor can report. The two are
  distinguishable and a test must keep them apart: `/tests/hangclient`
  has a `b` key that is busy AND alive for exactly that reason.

- **MOUSE MOTION IS A STATE, NOT A BACKLOG, AND A FULL EVENT QUEUE SHEDS
  INPUT BEFORE A NOTIFICATION.** `win_input_push()` -- the compositor's
  kernel queue, the only one there is since stage 8 -- merges a move
  into the NEWEST queued move when the buttons match, so motion never
  holds more than one of the 32 slots (a client's motion is deduped by
  the compositor before it is written, `client_last_mx`) --
  Windows keeps one `WM_MOUSEMOVE` per queue and X compresses
  `MotionNotify` for the same reason. When the queue still overflows,
  the oldest INPUT event goes (raw or delivered: keys, buttons, wheel),
  and only with no input queued the oldest of all. The trap that made
  it: `WIN_EV_SCREEN` sat in the compositor's queue behind a real mouse
  moving through one 300 ms frame, was the oldest event when the 33rd
  move arrived, and was shed -- the kernel then scanned 1280x1024 while
  the desktop kept painting 1366x768, which read as a broken panel
  fitter (a cut right edge, a band of stale boot text flipping between
  three scanouts). `guictl compositor` shows the drop count; a
  notification lost to it is otherwise invisible. Only the newest slot
  merges, and never into a button EDGE, whose position is where the
  driver reported it (`mouse_try_get_button_edge()`); the WM replays each
  edge a frame at a time with that position and the modifiers held then
  (`wm_rawin_pointer_mods()`), and does not park while one is queued.

- **EVERY CLIENT IS PINGED ON A CADENCE, not just one being closed.**
  `WM_PING_INTERVAL_DEFAULT` (2s) beside the existing
  `WM_PING_TIMEOUT_DEFAULT` (3s), both in `wm_internal.h`, both with a
  `gui` test lever (`pingtimeout`, `pinginterval`). Before this,
  `wm_client_ping()` had exactly ONE caller -- `wm_client_send_close()`
  -- so `(Not Responding)` could only ever appear during a close
  attempt, which is the one moment a hang is least surprising. Three
  things. **The interval is measured from the last ASK**, using
  `ping_sent_tick`, which outlives the serial a pong clears; worst-case
  detection is interval + timeout, because a window is only asked once
  the previous answer has landed. **A hung window nobody is closing
  still raises NO dialog** -- `check_liveness()` gates that on
  `close_asked_tick`, and a modal appearing on its own over a window the
  user never touched would be worse than the hang. And **the cost is one
  wakeup per client per interval**, since a ping is an event and an
  event wakes a client blocked in `sys_wait_event()`.

- **The cursor's drawn extent is DERIVED, not a constant.**
  `cursor_rect()` (`userland/apps/system/toywm/wm_render.c`) is the one place that
  answers "what box does the pointer occupy", and the save/restore pair
  and the damage rect both ask it. A theme's size, its hotspot and the
  size setting all move that box, so a fixed `CURSOR_BOX_SIZE` could not
  survive themes -- and the two consumers disagreeing is the
  stale-sprite bug this file's comments record paying for twice. The
  previous box is STORED rather than recomputed, because the shape under
  the old position may not be the shape there now.

- **THE POINTER RIDES THE HARDWARE CURSOR PLANE WHEN THE DRIVER HAS
  ONE, AND THE HANDOVER IS PER SHAPE** -- `userland/apps/system/toywm/wm_hwcursor.c`
  over `WIN_REQ_FB_CURSOR` (compositor-gated, beside the framebuffer
  grant): the WM defines the theme's shape as a 64x64 ARGB sprite on
  shape changes -- from `cursor_shape_argb()`, the one answer the
  software sprite draws too, so a mask theme and an image theme reach
  the plane alike -- the KERNEL moves the plane from `win_input.c` on every
  pointer event (zero syscalls per motion), and QEMU renders it as the
  real host pointer -- which is what makes leaving the window seamless
  under `-vga virtio`. A shape the plane cannot hold
  (`cursor_size=huge` past 64px, a built-in resize/text/wait shape,
  no plane on this driver) falls back to the software sprite, and the
  sprite's save-under/damage bookkeeping stands down by the same
  per-shape answer (`wm_hwcursor_sync()`). **A hardware cursor is
  INVISIBLE to `screendump`** -- a test asserting its pixels appear is
  asserting it failed (`tools/tests/sweep/virtio_gpu_test.py`'s oracle: a pure
  pointer move repaints NOTHING). The plane belongs to the ROLE and is
  hidden wherever the compositor role dies. See `docs/decisions.md`.

- **A compositor's view of a dead window stays MAPPED, by its own
  reference**: the compositor's mapping holds the window's shm object,
  and `WIN_REQ_UNMAP_WINDOW` releases it -- Wayland's `wl_buffer.release`.
  The invariant: a slot the compositor may still blit is never a HOLE. A
  compositor is a PROCESS: it learns a window died from a queued event
  and may blit the slot once more before it drains that, and a hole
  there is a page fault, i.e. the desktop dying (which is exactly what
  Force Quit once did). The poison page that used to fill the slot went
  with the derived window address (2310d8d67). **The trap that outlived
  it: `vmm_map_user_page_type()` does NOT invalidate the TLB when it
  replaces a PRESENT entry** -- unmap first, or a reader sees the old
  frame. See `docs/decisions/gui-compositor.md`, "A dead window's pixels
  are kept alive by whoever is reading them".

- **A ring-3 compositor delivers events by WRITING THEM, not by calling
  the kernel.** `wm_client.c` writes a `struct win_event` into the
  client's channel ring (`uchan_server_send()`, the inbox in
  `base/uchan_page.h`) and wakes it through the ring's own futex word;
  no syscall names another process's queue any more. `WIN_REQ_EVENT_
  PUSH` is retired; `WIN_REQ_EVENT_STATS` reports the compositor's OWN
  kernel queue. Access control did not weaken, it moved: a client's
  inbox is a page only the compositor was granted, so "a client cannot
  synthesise input into another" holds by construction.

- **A CLIENT'S EVENTS ARRIVE ON ITS OWN RING, THE KERNEL QUEUE IS THE
  COMPOSITOR'S ALONE, AND A STATE THE INBOX CANNOT TAKE IS RE-SENT.**
  Stage 8 of `docs/design/winserver-ring3-design.md`. Linux keeps evdev in the
  kernel and gives every Wayland client a socket the compositor writes;
  Windows keeps a per-thread message queue IN the kernel, which is what
  SaunaOS had. Now: `win_input.c` is the one queue and it serves the one
  process holding the compositor role -- `SYS_WAIT_EVENT`/`SYS_POLL_
  EVENT`/`SYS_WAIT_READY` answer -EPERM to anyone else -- and Toykit
  parks on its inbox's futex (`uchan_client_wait()`) with no kernel
  queue behind it. Four things to know. **A single writer cannot evict**:
  the compositor's ring writer can never touch what the client has not
  read, so the kernel's shed-oldest-input trick is impossible there.
  Input the inbox cannot take is DROPPED and counted (`ev_dropped` on
  the window, one `wm:` line per client); a STATE -- close, resize,
  focus, font, screen, a popup's dismissal -- is remembered as a bit on
  the window (`ev_pending`) and sent by `wm_client_flush_pending()`
  next frame with the state as it is THEN, which is
  `xdg_surface.configure`'s "latest wins"; a buffer RELEASE is owed the
  same way (`ev_release`, cleared if that buffer is presented again).
  **A ping the inbox refused was never asked**: no serial is left
  outstanding, so `ping_blocked_tick` records since when it has been
  refused, and an inbox full for a whole ping timeout marks the client
  not responding exactly as an unanswered ping does
  (`forcequit_test.py`'s full-inbox phase). **A
  dead compositor is noticed, not announced**: the kernel no longer
  asks clients to close; a client that waits out `UAPP_WAIT_MS` with
  nothing arriving asks `uchan_client_server_alive()` -- the beacon's
  live pid against the one its ring was granted to -- and closes itself,
  as a Wayland client sees its socket close. And **`uapp_post()` never
  enters the kernel**: a worker appends to a private queue and kicks
  the inbox word (`uchan_client_kick()`, an atomic add because two
  writers bump it). `WIN_EV_FONT`/`WIN_EV_SCREEN` reach the compositor
  on its queue and it forwards them, DRM-hotplug-uevent style.
  **The channel pump is bounded** (`WM_CHAN_DRAIN_MAX`), as the event
  pump is; what is left keeps the loop from parking. **A dead client the
  scan's `gone` array cannot hold keeps its ring** and is reported by the
  next scan (`chan_test`). **A buffer is re-mapped before the old mapping
  goes** (`map_buf()`): a refused replacement of the buffer on screen
  keeps the last good frame (`bad_present_test.py`).

- **A ring-3 process can own a real window** (`userland/apps/system/toywm/wm_client.c` +
  `kernel/proc/win_role.c`, protocol in
  `kernel/include/abi/win_proto.h`). Two rules matter before touching
  it. **Every client operation is a typed MESSAGE carried by the one
  `SYS_WIN_REQUEST` syscall, never a syscall of its own** -- that is
  what keeps the boundary a protocol; see `docs/decisions.md`. And
  **the split is no longer memory vs. presentation**: `wm_client.c` owns
  the whole window -- the list, its buffers, chrome, z-order and input
  routing -- and `win_role.c` owns the compositor ROLE, the
  framebuffer, the font and the compositor's input queue. They met at a registered
  `struct win_server_ops` until stage 6c deleted it. **A client draws with
  `userland/libs/ui/ugfx.c`**, not with syscalls -- there is no drawing
  syscall and there shouldn't be, since only the framebuffer is
  privileged, not drawing. The one thing a client can't produce for
  itself is the font, which `WIN_REQ_FONT` maps READ-ONLY out of the
  kernel's own tables rather than copying (one instance in memory, and
  client text can't drift from the desktop's when `font.size` changes).
  Two widgets have no kernel-side ancestor and were written here first:
  **`uui_menubar`** (submenus nested to any depth -- a menu is const
  arrays pointing at each other, which is still the right shape now that
  ring 3 HAS `malloc`: a declared tree needs no teardown and cannot
  leak; per-item checked/disabled state is ASKED FOR through an
  `item_flags` hook rather than stored in the tree) and
  **`uui_statusbar`**. Three things to know: **the menu bar opens on
  PRESS**, the one deliberate bend in the commit-on-release rule (the
  item still commits on release -- see `docs/decisions.md`); **a popup
  is a SURFACE of its own now** (the entry below; the bounds rect the app
  passes in is the in-window fallback when no surface is granted); and
  **there are no
  Alt+letter mnemonics yet** -- possible since Alt reaches a window as
  a bit rather than an ESC prefix; `KEY_F10` focuses the bar.
  **A file needed by both the kernel and a client is COMPILED TWICE,
  never copied** (`build/userland/shared/`): the two builds use
  different code models so the objects can't be shared, but the source
  can. Only freestanding files qualify.

- **There is no limit on open windows** -- `windows[]` is a grown-on-
  demand block (`wm_windows_reserve()`), not a fixed array. Two rules
  follow from it MOVING when it grows: never hold a `struct window *`
  across anything that can open a window, and index rather than cache.
  `WM_WINDOWS_INITIAL` is a starting capacity, not a limit.

- **Super/Win toggles the Start menu, and Alt+F4 closes a window** --
  both are WM shortcuts consumed before keys reach the focused window,
  so a full-screen app cannot swallow either. `KEY_SUPER` comes from the
  0xE0-prefixed 0x5B/0x5C scancodes; left and right send the same code.

- **A window may be dragged off the left/right/bottom edges and UNDER
  the taskbar**, keeping 8 character-widths of title bar grabbable and
  never above the top edge (every other edge is recoverable by dragging
  the title bar; the title bar cannot recover itself). A window that
  ends up unreachable anyway is pulled back by `wm_ensure_reachable()`
  when its taskbar button is clicked -- this desktop has no
  Alt+Space/Win+arrow escape, so that button is the only handle such a
  window has.

- **The window manager lives in `userland/apps/system/toywm/`** -- the core event
  loop/input/render split (`wm.c`/`wm_input.c`/`wm_render.c`, sharing
  state through `wm_internal.h`'s `extern`s) plus the pieces that grew
  their own files as they appeared: `desktop.c`, `start_menu.c`,
  `context_menu.c`, `confirm_dialog.c`, `wm_tray.c`,
  `cursor_theme.c`, `wm_client.c`. Split by concern for readability --
  it's still one tightly-coupled event loop, not decoupled components.

- **THERE IS ONE KIND OF WINDOW SERVER, AND `win_server_any()` IS HOW
  YOU ASK FOR IT.** It means "a ring-3 compositor holds the role", which
  is what `win_server_request()` gates on and what `vga.c` means by "is
  anything else painting the screen". There used to be a second kind, a
  registered ring-0 presentation layer, with a narrower
  `win_server_active()` beside it; that layer and that predicate were
  deleted in stage 6c (`docs/design/winserver-ring3-design.md`). **The pair is
  worth remembering as a shape rather than as an API**: two KTESTs
  guarded themselves with the narrow one so they would SKIP while the
  desktop was up, and quietly stopped skipping the moment the desktop
  became a process. A predicate named for what used to be the only
  implementation is worth re-reading whenever that stops being true.

- **THE DESKTOP IS A RING-3 PROCESS.** `/bin/wm/system/toywm` is
  `userland/apps/system/toywm/` compiled as a ring-3 program, spawned and waited on by
  `kernel/shell/gui3.c`; `gui` starts it. It claims the compositor role, takes
  the framebuffer grant, loads the font, composites, opens client
  windows and answers the `gui` debug console. There is exactly ONE
  window manager, and `kernel/shell/` holds no GUI at all: the shell, the
  editor, the demo, and `gui3.c`.

- **Killing the desktop is survivable, and that is the milestone's exit
  criterion**: killing it at the shell (`ps` for the `toywm` pid, then
  `kill <pid>`) revokes the framebuffer grant, ASKS each client window
  to close (never destroys it -- that would fault a client mid-draw),
  restores the text console and leaves the kernel running; `spawn
  /bin/wm/system/toywm` starts a new one. **`kill` and `spawn` are shell
  commands for exactly this reason.** `gui kill` cannot end the desktop
  (it is dispatched from inside the WM's own loop and `scheduler_kill()`
  refuses the CURRENT process), and `run` cannot start one (the legacy
  loader is not a scheduled process, so its `win_request()` is refused).
  `compositor_death_test.py` asserts the whole cycle.

- **Four things a ring-0 component loses the moment it becomes a
  process:** (1) **`hlt` is PRIVILEGED** -- `sys_yield()` replaces it
  (and busy-waits, see the roadmap). (2) **The font is not free**:
  anything drawing in ring 3 must call `ugfx_font_init()`, which every
  window client gets inside `uapp_run()` and the WM has to ask for
  itself -- without it `ugfx_char_h()` is 0 and every font-derived
  measurement silently collapses (chrome becomes a sliver, icon labels
  vanish while their boxes still draw). It must happen BEFORE any
  geometry is computed from it. (3) **Nobody polls the hardware any
  more** -- `kernel/proc/win_input.c` polls and pushes `WIN_EV_RAW_*`
  from `scheduler_idle()`, and starts the mouse, staying silent while a
  ring-0 layer is registered so it cannot steal that WM's keys. (4) **A
  single `!g_ops` guard refused everything** -- a window server is now
  either a ring-0 layer or a registered compositor.

## A WINDOW'S GEOMETRY IS REMEMBERED PER APP, KEYED BY `wm_app_key()` -- NEVER `app_identity`

`userland/apps/system/toywm/wm_geometry.c` saves position and size in
`~/.config/windows.conf` and applies them at create time, for kernel-space
apps and ring-3 clients alike. The key is `wm_app_key()`: the program's
path, and its sub-id when one executable runs several programs
(`/bin/w16:w16-hello`); a line under the bare declared `app_id` is
still read. Default on; an app opts out with `RememberGeometry=false`
in its `.desktop` entry.

**A DIALOG OR POPUP HAS NO SLOT.** It carries its OWNER's key, so
`geom_key()` answers nothing for one: given the key, a restore put the
owner's size on it (w16's second top-level windows opened at their main
window's size on every run but the first) and a drag-end save wrote its
rect over the owner's line (eb86db77).

**`app_identity` is a per-boot spawn-order index** (`win_server.c`), so
it is not a persistence key however much it looks like one -- "identity
3" is a different app after a reboot. `app_id` is the app's own stable
string.

**Saving belongs where a change ENDS, never per frame** -- five call
sites write x/y/w/h and a drag writes them every frame (the convention
"A WINDOW'S PLACEMENT IS SAVED WHEN A CHANGE ENDS" has the points).

**A client's size is a request, AND A CLIENT MAY SAY NO.** It owns its
buffer, so a restore asks via `wm_client_send_resize()` and the client
answers; the WM must not assign `win->w` for a client window at all.
Assigning it as well as asking is a bug with a delayed fuse: a
FIXED-SIZE app declines (Toykit refuses a `WIN_EV_RESIZE` unless the app
declared `WIN_HINT_RESIZABLE`), and the frame then sits at a size the
client never adopted -- a small window painted into the corner of a big
one, with nothing able to correct it, since the present that would carry
the truth matches the `client_w/h` the restore never touched. The frame
follows the PRESENT, for an accepted resize and a refused one alike.

**A declining client still has to answer**, by presenting: the WM has
already been told a size, and a present carries the buffer's own
dimensions. Ignoring the event leaves the same stale frame.

**Which means one wrong size is otherwise permanent**, because the file
is rewritten from the frame on every close. A `gui resize` on a
fixed-size app, or a font change moving its natural size, would reopen
it that way for ever.

## `-vga virtio` IS A REAL DISPLAY DRIVER, and nothing else boots it

`virtio-gpu` (`kernel/drivers/virtio/virtio_gpu.c` plus
`kernel/drivers/display/display_virtio.c`) claims the display ahead of
vesafb and programs its own mode, so `video=<W>x<H>` is honoured there.
Three things follow that are easy to get wrong.

**It NEEDS_FLUSH, and it means it.** The framebuffer is ordinary guest
RAM that the device reads on command -- pixels written and never
published are invisible. The kernel's own drawing goes through
`gfx_present()`; a ring-3 compositor's goes through
`win_surface_present()` (`WIN_REQ_FB_PRESENT`). Before this driver every
adapter here scanned memory continuously, so that path was never
actually load-bearing and a compositor that skipped it looked fine.

**Its mode is set at PROBE, not at runtime.** It does not advertise
`DISPLAY_CAP_MODESET`: changing mode later frees the framebuffer that
`gfx.c` caches a pointer to and that the compositor has mapped. See
`docs/decisions.md`.

**Test it with `tools/tests/sweep/virtio_gpu_test.py`.** Every other GUI tool and
`make test` launch `-vga std`, so the driver's KTESTs skip everywhere
else -- that tool is what supplies the hardware, and it runs
`ktest virtio-gpu` inside the guest as well as reading pixels from
outside. Its pixel-format oracle is a second boot on `-vga std`,
because "something is on screen" passes on a black screen and a
red/blue check passes on a format that rotates channels.

**A hardware cursor is invisible to `screendump`** -- QEMU hands a
device-composited cursor to the display client out of band, exactly as
real scanout hardware does. Do not write a pixel assertion for one.

- **COLOURS COME FROM THE THEME, SIZES FROM ITS METRICS -- neither is
  hardcoded.** `userland/libs/ui/utheme.{h,c}` is one live `struct utheme`:
  colour ROLES read through `utheme_current()` (the `UTHEME_*` macros are
  now accessors into it, so existing sites are theme-driven for free), and
  METRICS (`utheme_pad/gap/indicator/control_h`) are functions of the font
  so chrome scales with `font.size`. A new colour is a role, not a fresh
  `ugfx_rgb()`; a control's default size is a metric, not a literal. The
  split (palette vs metrics) is Qt's QPalette vs QStyle -- see
  `docs/decisions.md`. A dark mode / accent is a `utheme_set()` swap.
  **A widget's DEFAULT colour is `UUI_COLOR_UNSET`, resolved against a
  role at draw time -- never a copy of the role's current value.** The
  greys are a ladder; a widget that had copied a rung as a literal fell
  off it the first time the ground moved (labels drew as lighter boxes,
  the menu bar vanished into the page).

- **A WINDOW ANIMATES AS A GHOST, AND THE STATE CHANGE THAT STARTS IT
  CALLS `wm_anim_*()` FIRST, THEN CHANGES THE STATE.** A window opening,
  closing, minimizing or coming back is drawn by `userland/apps/system/toywm/wm_anim.c`
  as a SNAPSHOT of its chrome and content, blitted scaled and faded
  along a 150 ms tween while the live window is hidden
  (`wm_anim_hides()`) or already gone. The snapshot is taken from the
  window as it IS, so every site that minimizes, restores or destroys
  a window calls the starter before it changes `state` or unmaps the
  buffers -- `on_window_destroyed()` calls `wm_anim_close()` before its
  `unmap_client_window()`, and a new site that changes a window's state
  does the same. The first present of a new toplevel starts the open
  animation, not window creation: a ghost is a snapshot of what arrived.
  Ghosts damage their old and new rects every frame through
  `wm_damage_window_rect()`, the WM loop waits `WM_ANIM_FRAME_MS` while
  one is in flight, and `gui state --json` reports `anims` so
  `DebugConsole.settle()` waits them out -- a frame compared while one
  runs is a frame of a ghost. `desktop.animations` turns all of it off.

- **ANYTHING THE WM ANIMATES ASKS FOR ITS NEXT FRAME FROM THE LOOP,
  PACED, NEVER FROM ITS OWN DRAW.** Setting `redraw_pending` while
  drawing makes the loop's next wait 0, so the WM renders back to back
  for the whole animation and its clients get no CPU. The taskbar's
  button glide did exactly that: a floating panel deflates when a window
  maximizes, and the app's new-size frame waited out the 150 ms glide --
  ~180 ms against ~30 ms with animations off, on the ASUS. The shape is
  a `*_wait_ms()` the loop's wait is capped by and a `*_step()` after
  the wait that damages once the frame is due (`taskbar_glide_step()`,
  `wm_anim_step()`). `animation_test.py`'s glide-pacing check times it
  through `gui state`'s `maximize_ms`.

- **AN EFFECT THAT PAINTS SOMETHING OTHER THAN ITS LERPED RECT MUST
  DAMAGE THE WHOLE TRAVEL.** The genie fills a tube from the window's
  top edge to the taskbar button; `shatter` strings staggered tiles
  between the two. In both cases the rect `wm_anim_step()` computes
  covers only part of what is drawn, so `damage_ghost()` special-cases
  them -- and the failure is not subtle: shatter's first version damaged
  the shrinking union and left **15,500 stale pixels** starting at the
  window's own top-left, because the last tiles to leave were still
  sitting there. `animation_test.py`'s "nothing stale once it has
  settled" is the check that catches it, by comparing the settled screen
  against a forced full repaint.

- **AN EFFECT'S OWN OPTIONS ARE A DESCRIPTOR, THE WAY A SCREENSAVER'S
  ARE.** `/usr/wm/effects/<name>.effect` declares what an effect lets
  you change and `~/.config/effects/<name>.conf` holds the values -- the same
  format, the same parser (`usaver_load_files()`) and the same reason as
  `/usr/wm/savers`: an option belongs to ONE effect, and a flat setting
  in `/etc/settings.d` cannot say so. `shatter`'s piece count would
  otherwise sit in Appearance -> Effects being asked about while Scale
  is selected, and every effect added later would leave another orphan
  row. System Settings synthesises the rows for whichever owner the page
  carries (`owner_kind()`), so a second effect with options needs no
  edit there. **An effect with no descriptor has no options**, which is
  a state and not an error -- it is every effect but `shatter`.

- **AN EFFECT'S OPTIONS OPEN IN A DIALOG; A SAVER'S STAY ON ITS PAGE.**
  `Settings...` sits under the effect dropdown and opens a modal owned
  window (`uapp_window_open()`, `UAPP_WIN_MODAL`) carrying the same
  slots the page would have drawn -- `emit_slot()` builds a control for
  either surface, so there is one switch and not two. The button
  appears only where the selected owner declares options; an effect
  without a descriptor gets none rather than a dialog that opens empty.
  **The saver keeps its options inline** and that is not an
  inconsistency: its page carries Test, and a window over it would
  cover what Test is previewing. `owner_uses_dialog()` is where that
  decision lives. Set the dialog's `log_prefix`, or a test has to guess
  pixels at a window the toolkit would otherwise describe for free.

- **ONE `g_saver` SERVES WHICHEVER PAGE HAS AN OWNER, so a page without
  one must CLEAR it.** It held the last page's options otherwise, and
  Appearance -> Effects offered a Settings... button reporting the
  SCREENSAVER's three options and opening nothing. The inverse is just
  as wrong: a dropdown whose staged name is momentarily empty must NOT
  clear, or moving the saver dropdown away and back loses its options.
  `open_group()` logs `settings: owner <kind> <name> opts <n>` so which
  of the two happened is a fact rather than a symptom.

- **AND THE STAGGER IS WHAT TELLS TWO PIECEWISE MOTIONS APART.** Shatter
  pours with a 35% row stagger, so the window empties from the edge
  nearest the taskbar; it explodes with 8%, because a burst whose bottom
  row leaves a third of a second before its top row reads as a window
  PEELING rather than breaking. The kick is bounded
  (`SHATTER_KICK_PCT`) precisely so the damage margin can be.

- **A WINDOW IS DRAWN ONLY IN ITS VISIBLE REGION, AND OPAQUE IS WHAT THE
  COMPOSITOR CAN PROVE.** `render_scene()` (`userland/apps/system/toywm/wm_render.c`)
  cuts each window's rect-plus-shadow to the damage box and subtracts
  `window_opaque_rects()` of every window above: the rect less its
  rounded corner squares, less a glass title bar, and NOTHING for a
  see-through window, a popup or a fullscreen one. Three rules for
  whoever touches it. **A new way for a window to show what is beneath
  it must make `window_opaque_rects()` say so**, or the window under it
  is culled and the see-through pixels show last frame. **A new reason
  `draw_one_window()` skips a window goes in `window_shown()`**, which
  the occluder walk shares -- an undrawn window must hide nothing.
  **Anything that reads beneath itself across its rect** (a blur, a
  saved backdrop, an `on_draw()` with side effects) is drawn in ONE pass
  under the damage box, never once per region rect. `gui damage verify
  on`'s reference render culls nothing, so a wrong cull is a reported
  miss; `gui compositor --json` counts windows drawn and culled;
  `tools/tests/gui/occlusion_test.py` is the check (`docs/decisions/gui-compositor.md`, "A
  window is drawn only where it can be seen").

- **A COMPOSITOR DRAW READS THE FRAME'S CLOCK, `wm_frame_ns()`, NEVER
  `sys_monotonic_ns()`.** `wm_render_frame()` pins one instant in
  libui (`uui_anim_frame_begin()`), so every render of a frame is the
  same picture, and releases it after, so an event or a debug query
  between frames reads the real clock. A libui widget the WM hosts
  reads it through `uui_anim_now_ns()` (the caret, `uui_sbar`,
  `uui_scrollanim`) -- a new time-driven widget does too. A draw that
  reads the clock itself makes `render_scene()` disagree with itself
  mid-animation, and `gui damage verify on` reports that as missed
  damage. The check: `gui damage verify skew <ms>` (0..100, cleared by
  `verify off`) takes the reference render that much later, so a draw
  on the clock differs on every animated frame (`glass_test.py` runs
  skewed; `docs/decisions/gui-drawing.md`, "Drawing reads one clock per frame").

- **A PRESENT CARRIES ITS DAMAGE, AND UAPP MEASURES IT.** `struct
  win_damage` rides the present's `text` field (`abi/win_proto.h`);
  `WIN_DAMAGE_LIST` unset -- any zeroed message -- means the whole
  surface. uapp row-compares the new buffer with the last presented one
  (`uregion_diff()`) rather than trusting a declaration, because the
  toolkit repaints the whole buffer and keeps no invalidation record.
  **A client that sets `WIN_DAMAGE_LIST` promises nothing outside the
  rects changed** -- the compositor keeps its last composite there, and a
  list naming nothing on screen draws NO frame (`redraw_pending` with no
  damage would be a full repaint). **EVERY PRESENT THE COMPOSITOR DROPS
  sets `client_damage_all`**, so the next one repaints the whole content:
  the client already took the dropped frame as the one on screen.

- **A WINDOW'S DAMAGE IS ITS OUTER RECT -- THE FRAME PLUS ITS SHADOW --
  AND `wm_damage_window_rect()` IS HOW IT IS DAMAGED.** The compositor
  paints a drop shadow outside every toplevel and popup
  (`userland/apps/system/toywm/wm_shadow.c`), so a damage call that names a window's
  own `x, y, w, h` leaves the shadow behind when the window moves,
  closes, or changes focus (the focused shadow is larger). Every site
  that damages a window rect goes through `wm_damage_window_rect()`,
  which pads by `wm_shadow_margin()`; `window_intersects_damage()` tests
  the padded rect too. A rect that is NOT a window's -- a title bar
  alone, a drag outline, the taskbar strip -- keeps `wm_damage_rect()`.
  The WM's own menus and flyouts cast the popup shadow and pad their
  damage the same way; a Toykit popup window gets both from
  `render_scene()`. `tools/tests/manual/damage_sweep.py` is the check, and its
  positive control -- `gui damage shrink 4` before a drag -- is the proof
  the check can see a miss. FOCUS IS PART OF THIS TOO: the focused
  window's shadow is larger, so `compute_window_damage()` damages both
  windows whenever the focused identity changes between frames, however
  focus moved (a raise, a minimize of the top window, a close).

- **A SCROLL GLIDES AS A DISPLACEMENT OF THE DRAWN CONTENT, NEVER OF THE
  POSITION -- AND A WIDGET ARMS IT, THE HELPER DOES NOT GUESS.**
  `ui/uui_scrollanim.h`: the widget's `top`/`offset`/`scroll_offset`
  jumps exactly as before, so every reader, hit-test and test tool sees
  the same numbers; only the draw adds `disp` to its content y for
  ~150 ms (`UUI_SCROLL_MS`), eased by `base/utween.h`, and folds the same
  `disp` into a PIXEL-unit scrollbar so the thumb moves with the rows.
  Three calls: `arm()` in the wheel, trough-page and key paths;
  `cancel()` in a thumb drag (the thumb follows the cursor 1:1,
  gui-guidelines rule 2) and on a data reload; `sync(pos_px)` at the top
  of draw. Arming is explicit because a change that is not the user's
  (a reload that shortens a list, a resize that re-clamps) must not
  glide -- it reads as the content lurching on its own. The widget
  draws the rows the displacement uncovers (`uui_scrollanim_extra_rows`)
  under `ugfx_clip_intersect()` of its own rect, so a displaced row
  cannot paint over a header or a neighbour, and hit-tests subtract
  `anim.disp` so a click mid-glide lands on what is on screen. Frames
  come from `uui_anim_request()` (`ui/uui_anim.h`): uapp's pump waits
  one frame instead of its long park while one is pending, so a process
  wakes per frame only while something moves. `desktop.smooth_scroll`
  turns it off; the helper reads the setting at each `arm()`, one
  syscall a notch. `utext` gates the whole thing behind `animate`,
  because `/bin/edit` draws once per keystroke and a displaced frame
  there would sit until the next key.

- **AN APP LOGS THROUGH `ulog()`/`ulogf()`, not a hand-rolled `logf_`.**
  `userland/libs/base/ulog.h` -- `ulog(s)` for a pre-formatted line, `ulogf(fmt,
  ...)` for a formatted one. Two calls on purpose: `--gc-sections` drops
  whichever an app doesn't use, so a lean app calling only `ulog()` never
  links `vsnprintf`. Diagnostics go to stderr, which the kernel routes to
  its log and a QMP test's console.

- **THE TOOLKIT OWNS THE KEYBOARD FOCUS RING: set `uapp_desc.focus`.**
  uapp click-updates it on a press and routes keys through it (Tab moves
  focus, other keys reach the focused widget) before `on_key` -- like it
  routes the mouse through `widgets`. A SEPARATE list from `widgets` (tab
  order isn't z-order; a focusable uses cut-down `_focus_ops`). Don't
  hand-roll `uui_focus_click`/`uui_focus_key` in `on_press`/`on_key`;
  `on_key` still fires so an app can re-read a widget the ring changed.

- **A FIELD THE APP FEEDS KEYS TO (`uui_findbar`) IS OUTSIDE THE RING, SO
  WHILE IT HAS THE KEYS THE RING HOLDS NO FOCUS.** The ring gets every
  key before `on_key`, so with a widget still focused a word typed into
  Find also reaches it -- Process Monitor's Enter opened the filter
  editor the ring had focused, and every letter fed the table's
  type-ahead. Opening the bar does `uui_focus_set(&ring, -1)`; a press
  elsewhere, or Tab into the ring, lets the field go
  (`userland/apps/system/procmon/procmon.c`, `find_has_keys()`).

- **A WIDGET DESCRIBES ITSELF, AND THE LAYOUT LOG HAS ONE VOCABULARY:
  `<prefix>: layout <name>[.<part>] [i [j]] x y w h`.** An app names a
  widget with `uui_item.name` and calls `uapp_log_layout(a, prefix)`
  from `on_draw`; the walk emits every named widget's `bounds` and then
  whatever its `describe` op adds -- a menu's `title i`, `popup l`,
  `item l i` and `open`; a strip's `slot i`, `new` and `selected`; an
  image's `picture`; a file view's `selected` (`ui/uui_describe.h`).
  Containers are entered, so a widget inside a scroll view reports like
  any other. **A widget that a test needs to drive gains a `describe`
  op, never a per-app logger**: the seven hand-rolled loggers this
  replaced each spelled the same menu rects in their own words
  (`menutitle`, `title`, `layout item`), so nothing written for one
  tool served the next. An app with hand-drawn chrome that still owns
  a real widget reports it with `uapp_log_widget()` (Minesweeper's menu
  bar); what it draws itself -- a board, a caret cell, a canvas -- it
  still logs through `uapp_logf_layout()`, which is the same gate and
  the same per-frame dedupe. `.name` sits AFTER `main_size` so a
  positional initialiser is unchanged; an unnamed item is left out of
  the log, which is how a label stays quiet.

- **AN IMAGE IS DECODED IN RING 3, AND `media/uimg.h`'s CODEC TABLE IS THE
  EXTENSION POINT.** `uimg_load(path, &im)` gives a `struct uimg` of
  0x00RRGGBB pixels -- exactly what `ugfx_blit()` takes -- and
  `uimg_free()` releases it. **Do NOT add an image parser to the
  kernel**: this is the one place SaunaOS deliberately does NOT copy its
  own font-parsing decision, because the console needs glyphs before any
  process exists and nothing in ring 0 needs a picture (Linux's only
  in-kernel image is an uncompressed PPM; Windows' codecs are user-mode
  WIC; a Wayland compositor is handed pixels). A second format is a
  `struct uimg_codec` row in `uimg.c` plus a file beside it -- never an
  `if (jpeg) ... else if (png)`. **Errors are negative errnos and the two
  are not interchangeable**: `-ENOTSUP` is a valid file this build
  refuses (progressive JPEG, CMYK, 12-bit), `-EINVAL` is a broken one,
  and `uimg_last_error()` carries the sentence. Formats are identified by
  PROBING magic bytes, not by extension.

- **AN IMAGE IS ALSO ENCODED IN RING 3, AND THE TWO FORMATS ARE FOR
  DIFFERENT THINGS.** `uimg_encode()` / `uimg_save()` are the other half
  of the codec table, and a row now carries an `encode` slot beside its
  `decode`. Two formats, and the pair is the point rather than variety:
  **`qoi` is what SaunaOS can open again** (the Image Viewer decodes it,
  it is lossless, and on flat UI content it beats PNG), and **`png` is
  what LEAVES the machine** -- a host, a browser, a bug report. Nothing
  here decodes PNG, so its row has `decode = NULL` and `uimg_decode()`
  answers `-ENOTSUP` with a sentence saying this build writes the format
  and cannot read it, which is a different answer from a corrupt file
  and the reason that error code exists.

  **THE FORMAT IS NAMED, NEVER GUESSED FROM THE PIXELS**; `uimg_save()`
  takes it from the path's extension because that is what a person
  typing a filename means, and an unknown extension is refused rather
  than defaulted.

  **AND THE ENCODERS ARE CHECKED BY A FOREIGN DECODER, NEVER BY OURS**
  (`tools/hostchecks/uimg_codec_hostcheck.py`, Pillow plus Python's `zlib`). An
  encoder tested against this repo's own decoder passes whenever the two
  share a mistake, and the two mistakes an image encoder actually makes
  are exactly that shape: a QOI index table updated on the wrong chunk,
  or a Huffman code packed least-significant-bit-first. Both produce a
  file that round-trips perfectly here and that nothing else can open.

- **PNG IS READ AND WRITTEN NOW, AND COMPRESSION IS A LIBRARY:
  `base/uinflate.h`.** DEFLATE both directions, with the zlib and gzip
  wrappers. It is a library rather than something private to the PNG
  codec because it has TWO real callers -- the codec, and `/bin/wget`
  inflating a gzip `Content-Encoding` -- which is the bar this project
  sets for factoring anything out.

  **The input is one contiguous buffer and the output is a callback**,
  and that asymmetry is the design. A decompressor that can suspend
  anywhere is a state machine with a dozen resume points whose bugs only
  appear on an input split at an awkward byte; consuming from one buffer
  keeps it a straight loop. The cost is that a caller holds the
  COMPRESSED input -- which PNG already did, and which for an HTTP body
  is the size gzip bought you.

  **RING 3 ONLY, and that is not an oversight.** Linux carries
  `lib/zlib_inflate/` in the kernel, but to unpack its own kernel and
  initrd; SaunaOS compresses neither, so there is no ring-0 caller to
  compile twice for.

  **The decoder reads every PNG** -- each colour type at each depth the
  spec allows it (1/2/4/8/16), tRNS, and Adam7 interlacing. A 16-bit
  sample is cut to its high byte (the decoded image is 8 bits a
  channel), but a 16-bit tRNS key is matched on all sixteen.
  `tools/hostchecks/uimg_codec_hostcheck.py` checks every depth and both interlace
  methods against files written by its own small PNG writer, which
  Pillow cross-checks wherever Pillow itself is right.

- **THE COMPOSITOR COPIES PIXELS AND THE CLIENT ENCODES THEM:
  `WIN_REQ_SCREENSHOT`, `media/ushot.h`.** A program asking for a capture
  creates a shared-memory object, grants it, and names a rectangle; the
  compositor copies its back buffer into it and answers with the rect it
  actually took. Nothing about files, formats or paths crosses the
  protocol -- which is what lets `/bin/screenshot` be an ordinary
  program with no window, usable over `telnet` on a machine whose screen
  nobody is watching, and is how `tools/dev/remote.py screenshot` reaches
  the bare-metal laptop at all.

  This is `wlr-screencopy-v1`'s shape, and KWin's `ScreenShot2` (an fd
  rather than a name). It is deliberately NOT X11's, where any client
  reads the root window -- there is no permission model here to enforce,
  but the SHAPE is what makes adding one later a change in one function
  rather than in the protocol.

  Four things that fail silently if forgotten. **The capture RENDERS A
  FRAME FIRST**, because a request arrives mid-pump and anything that
  changed this iteration is not in the back buffer yet. **The alpha byte
  is forced OPAQUE**: a compositor surface is `0x00RRGGBB` and a
  `struct uimg` means `0xAARRGGBB`, so a straight copy is an image every
  alpha-aware consumer reads as fully transparent (it shipped as a black
  preview). **A scanout lease is refused with `-EBUSY`** rather than
  answered with the stale frame behind a fullscreen game. And
  **`WIN_SHOT_NO_SELF` leaves the ASKING client's windows out** for that
  one frame, so a screenshot tool is not in its own screenshot -- the
  window visibly goes away and comes back, which is what GNOME
  Screenshot and Spectacle look like.

- **A SHARED SCREEN FOLLOWS THE COMPOSITOR'S DAMAGE: `WIN_SHOT_DAMAGE`,
  `WIN_EV_CAST`, `WIN_SHOT_CURSOR`.** A remote desktop session captures
  only what toywm repainted since its last capture, into a screen-sized
  MIRROR (not the tight rectangle a screenshot gets), and waits for
  `WIN_EV_CAST` instead of polling. Four things this rests on. **The
  damage capture does NOT render first**, unlike a screenshot: a frame
  with no reported damage is a full repaint, so rendering per capture
  repainted the whole screen at the viewer's rate -- the caster is told
  from inside the frame that drew the change, so the back buffer already
  holds it. **Every frame reports its damage to the casters**
  (`wm_screenshot_frame_damage()` at the end of `wm_render_frame()`, the
  whole screen for a full frame), and a new render path must too.
  **Pointer moves are damage only for a caster that asked for the pointer
  drawn in**, and they are found from the pointer's own box, never
  `prev_cursor_box_*`, which is zero while the hardware plane shows the
  pointer (the ASUS sent no updates at all until that was fixed). **The
  cursor image lands at the start of the shared buffer** -- the mirror's
  top rows -- so `ushot_cursor()` keeps those pixels aside.

- **A CLIENT'S MESSAGE WAITS FOR ROOM; NOTHING IS DROPPED BEHIND A BURST
  (`uchan_send_wait()`).** A client's ring holds `UCHAN_SLOTS` messages,
  and a window's widget map is one per named widget -- so a page with
  more named widgets than that lost the PRESENT queued behind them: a
  window that opened and never drew, and only under no logging (the
  log calls slowed the client enough for the compositor to drain). uapp
  now waits up to `WMCHAN_SEND_WAIT_MS` for room, as Xlib blocks on a
  full output buffer and a Wayland client waits on its socket. **A new
  burst of messages from a client goes through the waiting send**, never
  bare `uchan_send()` with its -1 ignored.

- **A uchan SERVICE NAME HAS NO DOT, AND RECORDS OF ANY SIZE RIDE
  `base/ubulk.h`.** A client finds its server again by the part of its
  ring's name before the first dot, so `wv.24` looked for a beacon `wv`
  and took its live server for dead; `uchan_server_open()` and
  `uchan_client_open()` refuse a dot now. What a 64-byte slot cannot
  carry -- a URL, a title, a response body -- goes through `ubulk`: a
  byte ring each way beside the client's uchan ring, uchan only ringing
  the doorbell. Wayland's shape (a small message, the payload in shared
  memory); the web view and `/bin/webnet` are its users.

- **A PAGE DRAWN IN ANOTHER PROCESS IS A `uui_webview`, AND ITS LINKS ARE
  REPORTED, NOT DERIVED.** The content process sends its link boxes and
  addresses (`WV_LINKS`), and the widget's `describe` logs them as
  `<name>.link i x y w h` and `<name>.href.i URL`, with `<name>.pid`,
  `.stopped`, `.url` and, when stopped, the bar's `.reload`/`.report`.
  A test clicks by those -- the same rule as every widget's layout log.
  A document an app makes (Help, the release notes) is served over the
  `app:` scheme as `uui_webview_markdown_page()`, with `uui_markdown`
  kept as the fallback for a build without the engine.

- **A REMOTE DESKTOP REQUEST IS THE ONE NOTICE THAT ANSWERS:
  `WIN_NOTICE_REMOTE`.** Every other card acts in the compositor; this
  one sends `WIN_EV_REMOTE_ANSWER` back to the asker, which is waiting.
  Three rules. **Only `/bin/remoted` may ask** (`wm_pid_exec_is()`, the
  spawn path), because "let this address use your screen?" is exactly
  the card a hostile program would forge. **It stands at the TOP RIGHT,
  apart from the stack above the taskbar**, and is not kept by hovering:
  unanswered is denied at `WIN_REMOTE_ASK_S`, and the card says so with a
  countdown. **It goes when the asker does** -- checked against
  `QUERY_REMOTESESS`, so a viewer that hung up takes its question with it.

- **A PICKER ASKS WHAT IT WOULD GET BEFORE IT ASKS FOR IT:
  `WIN_SHOT_WINDOW_AT` + `WIN_SHOT_PROBE`.** Pointing at a window to
  capture it needs the window's rectangle on every pointer move, so
  there is a mode that resolves a rect from a POINT and a flag that
  answers it while copying nothing -- no render, no buffer, no capacity
  check. Rendering a frame per mouse motion to find out what is under
  the cursor would be a full repaint per motion.

  **The choice is made over a FROZEN capture, not the live screen.** The
  app takes the full-screen shot first, goes fullscreen showing it, and
  crops in memory when you click -- so a window is captured as it was
  when you pressed the button, not as it is when you finally reach it.
  Spectacle and GNOME's shell both work this way.

  **The outline is TWO rings, accent inside dark.** One ring is
  invisible against a window whose own chrome is that colour, which on
  this theme is every focused title bar -- the same reason
  `ugfx_draw_string_shadowed()` exists. And the overlay REDRAWS ONLY
  WHEN THE TARGET CHANGES: a repaint there is a full-screen blit, and
  one per pointer move over the same window is a megabyte of memcpy for
  an identical picture.

- **THE POINTER IS EXCLUDED BY DEFAULT, AND IT IS SUBTLE IN BOTH
  DIRECTIONS.** `WIN_SHOT_POINTER` asks for it; without it a capture has
  none, matching X11, Windows' PrintScreen and GNOME's default. What
  makes it more than a flag is that the back buffer's state depends on
  the machine: with a SOFTWARE cursor the sprite is already in the
  buffer, so "no pointer" means UNDRAWING it (from the compositor's own
  saved backing pixels, exactly); on a HARDWARE cursor plane it is not
  there at all, so "with pointer" means drawing it. Neither is the
  caller's to get right, which is why the flag is on the request and
  both halves live in `wm_render.c`.

- **MP3 IS THE CODEC TABLE'S SECOND ROW, AND ITS TABLES CARRY THEIR OWN
  PROOF**

  `userland/libs/media/usnd_mp3.c` is MPEG-1 Layer III, written here rather than
  vendored -- the same call `uimg_jpeg.c` made against libjpeg. Adding it
  was a file and a row in `usnd.c`'s `g_codecs[]`, which is what that
  table exists for.

  Three things to know before editing it. **The data is separate from the
  logic** (`usnd_mp3_tables.h`), because only three tables have no
  generating formula -- the Huffman codes, the 512-tap synthesis window
  and the scalefactor band edges. Everything else a decoder needs IS
  derivable and is derived at runtime; adding a table for something
  computable is the wrong instinct here. **`usnd_mp3_selftest()` proves
  the Huffman tables structurally** -- every one a complete prefix code,
  Kraft sum exactly 1 over exactly `dim*dim` pairs, no audio required --
  and it exists because a hand-written table failed it during
  development, which is how that approach was abandoned. And **it
  REFUSES rather than guesses**: Layer I/II, MPEG-2/2.5, free-format and
  intensity stereo are `-ENOTSUP`, the same distinction the JPEG decoder
  draws on a progressive image.

  Verify a change with `tools/hostchecks/usnd_hostcheck.py` (against ffmpeg, with a
  `--positive-control` that must go red), never by listening. Measured
  agreement is ~1.6e-6 -- one LSB in 32768 -- so a real break is never
  subtle.

- **MIDI IS THE CODEC TABLE'S THIRD ROW: A SCORE RENDERED THROUGH A
  SOUNDFONT, ON A FIXED BLOCK GRID**

  Three files, split by concern: `usnd_mid.c` (the Standard MIDI File
  parser and sequencer, and the codec row), `usnd_synth.c` (a GM
  synthesiser -- voices, envelopes, LFOs, filter, modulators) and
  `usnd_sf2.c` (the SoundFont 2 parser, which flattens presets x
  instruments into regions). The bank is `/usr/share/soundfonts/`: any
  `.sf2` there outranks the built-in `toy-gm.sf2`
  (`tools/gen/gen_sf2.py`), which stays as the fallback.

  What bites. **The synth's output must not depend on how the CALLER
  chunks its reads**: control blocks sit on a fixed 64-frame grid of
  song time, and a seek re-aligns it (`usynth_align()`), or a seek
  cannot land where continuous playback would have -- `midi_test`
  seeks OFF the grid on purpose, because a seek to a multiple of 64
  passes without the fix. **The per-sample path is integer**: under
  TCG every SSE instruction is a softfloat call, and the float version
  dropped out on a real bank. **Every controller reaches sound through
  the region's MODULATORS** -- velocity, CC7/10/11, the wheel, the bend
  are the SF2 defaults merged with the bank's, never a side path that
  a bank's own modulator could not override. **The attenuation
  generator counts 0.4 dB a unit** (FluidSynth's and the EMU8000's
  reading, which real banks are voiced against), and **the modulation
  envelope's attack is convex**. **`usnd_load_info()` does not load the
  bank** (`info_only`), so selecting a file in the Player never waits
  on 30 MB.

  Verify with `tools/hostchecks/midi_hostcheck.py` -- the shipped bank AND a real
  one (`--sf2`) against FluidSynth, plus a sanitizer fuzz of both
  parsers -- and `/tests/midi_test`, whose byte-built sine bank makes
  every pitch and onset exact.

- **AUDIO IS DECODED AND MIXED IN RING 3, AND `media/usnd.h` HAS THREE
  SEAMS.** The kernel gives out ONE exclusive PCM stream and never mixes,
  so formats, rate conversion and playing several sounds at once are all
  this library's -- the same call `uimg.h` makes about images, and what
  ALSA's dmix, PulseAudio, PipeWire and Windows' audio engine all do.
  The seams: a **codec table** (`probe/open/read/seek/close`: WAV, MP3
  and MIDI, each a file and a row), a **sink** (`usnd_sink.h`, where mixed samples
  go -- the exclusive device today, a sound daemon as a second row), and
  **voices** (an eight-voice per-process mixer; with a daemon it becomes
  the app's submix). **A CODEC NEVER RESAMPLES** -- it reports its file's
  native rate and yields s16 frames in it, and the library converts once,
  where every real system puts that stage. **Nothing in the public
  header names the ring, `hw_pos` or `SND_*`**, which is the whole reason
  a daemon can arrive without touching an app. **No hardware is not an
  error**: `usnd_init()` returning -ENODEV (no card) or -EBUSY (another
  process holds the stream) is ordinary, and an app that wants sound if
  it can get it ignores the result and plays into silence -- the default
  boot has no AC97 at all. Errors follow `uimg.h`'s split, `-ENOTSUP`
  for a good file this build refuses (a float WAV) against `-EINVAL` for
  a broken one, with the sentence in `usnd_last_error()`. **Long
  playback is a WORKER THREAD's**, not an `on_tick`'s: a missed refill is
  audible and the ring is only 341 ms deep.

- **TWO WIDGETS OWN MEMORY, AND BOTH MUST BE RELEASED: `uui_image` and
  `uui_markdown`.** The image borrows the `struct uimg` (the app decodes
  and owns that) but owns the SCALED copy it caches, so an app that
  re-points one
  at image after image without `uui_image_release()` leaks a screen's
  worth of pixels each time. A `preview` (`uui_image_set_preview()`) is
  borrowed the same way, and a worker scaling the full picture for
  `uui_image_adopt_sharp()` READS it, so nothing may free or re-point the
  picture until that job is back -- Image Viewer's `g_sharp` holds a
  finished decode and a rotation until then. The cache is the reason the widget exists at
  all rather than three lines of `ugfx_blit()` per app: resampling a
  screen-sized picture costs tens of milliseconds and a repaint happens
  on every damage event. **Set `max_w`/`max_h` on any viewer of arbitrary
  files** -- natural size is the image's own, and `uui_layout` OVERFLOWS
  rather than shrinking, so a 4000px photograph otherwise asks for a
  4000px window and gets one.

  `uui_markdown` owns three FONT ARENAS -- two heading sizes and a
  monospace face, about 200 KB -- released by `uui_markdown_free()`. An
  app that keeps one view for its lifetime never needs to call it; one
  that creates and drops views does, and nothing will tell it so.

- **A WIDGET BORROWS ITS TEXT, SO THERE IS NO SET-CALL PER UPDATE.**
  `uui_label` and `uui_statusbar` hold a `const char *` into the app's
  own buffer and never copy it, so once `uui_label_init()` or a pane's
  `.text` points at `g_status`, rewriting that buffer IS the update --
  `snprintf(g_status, sizeof g_status, ...)` and nothing else. Calling
  `uui_label_set_text()` again afterwards re-assigns the same pointer
  and does nothing. The trap is the inverse, and it is silent: a buffer that
  goes out of scope, or one reused for a second widget, leaves the
  widget reading freed or wrong memory with no call to blame it on.
  Same rule as `uui_image`'s `struct uimg` and `uui_dialog`'s rows.

- **A MARKDOWN DOCUMENT IS A WIDGET, AND IT DOES NOT PARSE ANYTHING.**
  `uui_markdown` draws; `base/umd.h` decides what Markdown MEANS --
  `umd_classify()` for blocks and `umd_inline_walk()` for `code`,
  **bold** and links. That split is the point: `/bin/doc` renders the
  same pages to a TERMINAL through umd's other half, and a second parser
  in the widget would be two subtly different ideas of what `**` means
  in documents nobody would think to check both ways. Four things to
  know. **It scrolls in PIXELS, not lines**, because a heading, a rule
  and a code block are not the same height -- that is the difference
  between it and `utext`, where every row is one character cell. **The
  caller owns the text**; the widget keeps a pointer and re-walks it
  every frame, so "update the preview" is handing it the buffer again
  and there is no parsed tree to keep in sync with an edit. **One walk
  measures AND draws**, because two would be two ideas of how tall a
  heading is and the scrollbar would disagree with the page. And **a
  font that fails to load is not an error** -- it falls back to the
  session bold face, so a machine with no fonts on disk still renders a
  readable document.

- **A LINK IN A MARKDOWN PAGE IS A CODE SPAN THE APP NAMES.** The pages
  write `ping`, never a Markdown link to the page's file -- the same text reads right in a
  terminal through `/bin/doc` -- so `uui_markdown_set_links()` takes a
  predicate and the widget makes every inline-code word it accepts a
  link: accent ink, underlined, no code tint. Where each was drawn is
  recorded AS IT IS DRAWN, so a link scrolled out of view cannot be
  clicked and nothing re-derives the wrap. A press arms, a release on
  the same link commits, and the app reads it with
  `uui_markdown_take_link()` from `on_widget`. Help's predicate is "names
  another page": the page's own name is not a link.

- **ALT+ARROW BELONGS TO THE WINDOW, NOT THE FOCUSED WIDGET.** It is
  Back/Forward in every browser, file manager and help viewer, so a
  focused widget that uses bare arrows (`uui_tree`) returns 0 for them
  with Alt held and the key reaches the app's `on_key`. The focus ring
  delivers keys BEFORE `on_key`, which is why the widget has to decline.

- **A PATH BAR AND A PLACES LIST NAVIGATE NOTHING: THEY PARK A PATH.**
  `uui_pathbar` (a breadcrumb that turns into a text field) and
  `uui_places` (named folders, then every mount with its free space) are
  shared by the File Manager and `uui_filedialog`. A click or an Enter
  parks the path for `uui_pathbar_take()`/`uui_places_take()`; the APP
  decides whether it exists, goes there, and calls
  `uui_pathbar_set_path()`/`uui_places_select_path()` with where it
  actually is. A typed path the app refuses leaves the field up with the
  text in it. Read the taken path from `on_widget` whatever the reason --
  a hover reaches there too, and only a click parks anything.

- **A TOOLBAR BUTTON MAY CARRY A WORD AND A CHEVRON, AND THE APP OPENS
  THE MENU.** `uui_toolbar_item` has `label`, `flags` and `accel` after
  `code`; `-Wextra` warns on a positional initialiser that leaves any of
  them out, so every one names all six. `UUI_TB_MENU` draws
  a chevron (the app opens a popup under `uui_toolbar_item_rect()` when
  the code commits), `UUI_TB_END` packs that item and the rest against
  the right edge, and `compact` (on the toolbar) sizes a strip that
  lives inside a status bar.

- **A TOOLBAR THAT CAN RUN OUT OF ROOM SETS `overflow`, AND WHAT DOES
  NOT FIT FOLDS INTO ITS MENU FROM THE END.** QToolBar's extension
  button, Windows 11's "See more": with `overflow = 1` the trailing
  items the width cannot hold leave the strip for a `uui_menubar`
  opened as a context menu under one more button (`t->more`, "See
  more" unless the app relabels it). The rows are the items' labels (or
  tips) and `accel`s, ticked and greyed by the SAME `item_flags`, and a
  row commits its code exactly as the button would -- a `UUI_TB_MENU`
  item's popup, anchored at its folded zero-width rect, opens under
  More. So ORDER THE ARRAY
  BY WHAT MAY FOLD FIRST -- it is last -- and set the window's
  `min_w` from `uui_toolbar_shown()` so the items that must stay, do
  (Shapes measures it in `on_size`, with its readout at its widest). A
  folded item's rect has zero width; a `UUI_TB_TEXT` readout never folds into the menu, so keep it
  ahead of what can. In a layout, give the strip `UUI_FILL_W`:
  `natural_size` still asks for every item.
- **A CONTROL PLACED ON A BAR TAKES THE BAR'S HEIGHT, NOT ITS OWN; AND A
  NEW OR REDESIGNED APP IS CHECKED FOR OVERFLOW BEFORE IT SHIPS.** A
  dropdown's, field's or spinbox's natural height is a FORM ROW's,
  taller than a toolbar: Disk Mark centred its two dropdowns on the
  bar at that height and both stuck out of its top and bottom edges,
  with every test green, until it was seen on hardware (fixed by
  placing them on Stop's `uui_toolbar_item_rect()`, 75758eb0). So a
  control an app places by hand on a bar, card or row is sized FROM
  that container -- a button's rect, the row's height -- and never
  centred at its natural size, which only looks right while it happens
  to fit. **The check**, for every app built or redesigned: each named
  widget's rect (`gui widgets`, `uapp_log_layout`) is either wholly
  inside the container it is drawn on or clear of it, never part-way
  over an edge -- and a screenshot of each bar is looked at at the
  real machine's font size, where a taller font is what turns "fits"
  into "overflows".

- **A DETAILS VIEW DROPS COLUMNS FROM THE END, AND A COLUMN'S INDEX IS
  ITS SORT KEY.** `uui_fileview`'s columns are Name, Size, Modified,
  Type; a pane too narrow for all four shows fewer by lowering
  `col_count`, never by removing one from the middle, so every index --
  which is what `uui_fileview_set_sort()` and the header click store --
  keeps its meaning. `uui_table` sorts by a hidden column all the same.
  A row's icon comes from `uui_table_set_icon()`, a cache lookup at text
  height (`base/ufiletype.h` names the type and the icon).

- **A DIALOG IS A CARD, AND ITS DANGEROUS ANSWER IS RED.** `uui_dialog`
  dims the window, draws a rounded, shadowed card, and styles its
  buttons: `UUI_DLG_PRIMARY` in the accent, `UUI_DLG_DANGER` in red,
  plain otherwise -- and with no button styled, the DEFAULT one is drawn
  primary. `uui_dialog_set_picture()` puts what the question is about
  beside it (a thumbnail, a type icon) and `uui_dialog_set_note()` a
  tinted consequence line under the rows; both are cleared by every
  open, so set them after it. A text field is the dialog's BODY (focus
  it with `uui_dialog_focus()`): Return still commits the default.

- **A NAME IS EDITED WHERE IT IS, AND THE APP DOES THE RENAME.**
  `uui_fileview_begin_rename()` turns the selected item's name into a
  field over its label or name cell, the part before the extension
  selected; Enter or a click elsewhere parks the new name for
  `uui_fileview_take_rename()`, Esc drops it. The row is found by NAME
  each frame, so a reload under the edit keeps it on the right file,
  and a navigation ends it. An app routes EVERY key to the pane while
  `uui_fileview_renaming()` -- F2, Delete and Ctrl+C are text editing
  in there -- and finishes the edit on a press anywhere outside it
  (`uui_fileview_finish_rename()`), since a press on another widget
  never reaches the pane.

- **A POPUP ASKED TO CLOSE IS DESTROYED, NOT JUST FORGOTTEN.** A
  `WIN_EV_CLOSE` on a popup's slot is answered with `WIN_REQ_DESTROY`
  before the owner hears `done`; releasing the buffers alone left the
  compositor holding a window nobody drew, and it raised "not
  responding" over the app -- a box that then took the next click.
  `WIN_EV_POPUP_DONE` needs no destroy: the compositor already swept it.

- **THE WALLPAPER IS A REGISTERED SETTING, AND ITS VALUE IS A NAME.**
  `desktop.wallpaper` (a filename stem under `/usr/share/wallpapers`, or
  `none`) and `desktop.wallpaper.mode` (`fill`/`fit`), DECLARED by
  `/etc/settings.d/desktop.wallpaper*` -- a file says what the setting
  is, the ring-3 desktop owns the behaviour and notices through the
  generation counter. So `config set
  desktop.wallpaper dusk` works from any shell, System Settings gets a
  row for free. An unknown name is STORED, not refused -- the desktop
  logs why nothing appeared and shows its plain colour, the same as a
  bogus cursor theme. **A name, not a path**, the same rule `fontface` and cursor
  themes follow; a picture elsewhere on the disk has to be copied into
  the directory first, and Image Viewer says so rather than failing
  quietly. **A GUI test that measures ink over the desktop must turn it
  off first** (`config set desktop.wallpaper none`): both the cursor and
  font tools count pixels differing from a FLAT background, and a
  wallpaper saturates them -- establish the precondition, do not weaken
  the assertion.

- **THE TASKBAR'S THICKNESS IS A REGISTERED SETTING:
  `desktop.taskbar.height`, in PIXELS AT 100%, 24..96, default 48**
  (`display.scale` multiplies it, `read_height()`). DECLARED
  by `/etc/settings.d/desktop.taskbar.height` as an `int`, beside the
  Start button and the wallpaper in `/etc/desktop.conf`, so
  System Settings shows it as a spinbox with no app edit. A pixel count
  rather than small/medium/large because that is XFCE's "Row size
  (pixels)" and the number KDE stores for a panel (Windows 11 fixes 48,
  GNOME exposes nothing). **The default is a CONSTANT, not a font
  formula**: the registry answers from ring 0 and the strip is drawn in
  ring 3, and the two tiers' fonts do not share a line height -- a
  formula gave 36 on one side and 40 on the other. **`taskbar_h` is no
  longer `WM_TITLEBAR_H`**: a panel and a title bar are separate
  measurements on every desktop, and the title bar stays font-derived.
  The WM adopts a change on `taskbar_poll_config()`'s generation poll
  and relays through `wm_layout_changed()` -- the walk
  `wm_screen_changed()` already made (icon grid, maximized windows, the
  clamp, the overlays), factored out so a height change and a mode
  change cannot re-derive the usable area differently. **It is the
  BAR's thickness; `taskbar_h` is the BAND**, which is the bar plus
  `TASKBAR_FLOAT_GAP` while the panel floats -- size things from
  `taskbar_bar_h()`, reserve space with `taskbar_h`. A button's icon is
  half the bar (24 at the default, Windows 11's) and a tray icon two
  thirds of it (32), CAPPED at `TASKBAR_ICON_MAX` and that plus 4,
  because the masters are 64px and a 96px strip would otherwise
  upscale. And **a button's
  natural width includes the icon column** (`win_btn_w()`), since
  `make_label()` subtracts it -- "untitled" once drew as "un" until it
  did. `tools/tests/sweep/taskbar_test.py` sets,
  reads back and unsets it, before its overflow section fills the
  process table.

- **THE START BUTTON'S APPEARANCE IS A REGISTERED SETTING:
  `desktop.start.button` = `text` | `icon` | `both`.** DECLARED by
  `/etc/settings.d/desktop.start.button`, sharing `/etc/desktop.conf`
  with the wallpaper -- which is what makes
  it `desktop.`-namespaced, since a namespace is the registered name of
  the FILE. Three choices rather than a boolean because that is XFCE's
  Whisker Menu verbatim (Icon / Title / Icon and title) and KDE's
  launcher option, and because a boolean cannot say `both`, which is
  what Windows 95 through 7 shipped. **The default is `icon`** (since
  2026-09-29, with the taskbar redesign); **it was `text` until
  2026-09-07 and `both` between**, so that a machine with nothing written
  looked as it had before the setting existed; the cost of moving it is
  that the button's width is derived from what is in it and every window
  button starts to the right of it, so the whole strip shifts under every
  pixel-based GUI check at once. **The mark is `/usr/share/icons/start.qoi`**,
  a name like any other icon (`START_ICON`), drawn by
  `tools/gen/gen_icons.py`; it is deliberately NOT an app pictogram, since
  the button opens a menu of all of them. **`start_mark()` in
  `wm_render.c` is the ONE decision about whether a mark is shown** --
  the width, the drawing and `gui taskbar --json` all ask it, because a
  width that says "icon" while the drawing falls back to "text" is a
  narrow button with a clipped word in it, and that is exactly what
  missing artwork would produce if the three decided separately. **A
  tool that changes it must set it back**, since `make iso` re-seeds
  `disk.img` by sync and a written setting outlives the run.

- **AN OVERLAY IS A ROW IN A TABLE, AND THE TABLE DRIVES DRAWING,
  CLICKS AND HOVER -- `userland/apps/system/toywm/wm_overlay.h`.** The Start menu, the
  context menu, the calendar, the two tray flyouts, the file picker
  and the confirm dialog are seven rows in modality order; drawing
  walks it BACKWARDS, so the row that gets the first click is painted
  last and lands on top. **The hover op is the reason it exists.** An overlay
  supplies `hover_at(mx, my)` returning an OPAQUE TOKEN for whichever
  control the pointer is over, plus `damage()`; the core compares the
  token against the last one and damages on a change, which is the
  whole mechanism and used to be written out four different ways.
  Three things to know. **Forgetting to join the table is LOUD**, and
  that is why the table carries `draw` and `handle_click` as well: an
  overlay left out of it never appears and cannot be clicked, where a
  hover-only registry would still fail the silent way. **A hover
  derived from `(mx, my)` inside a draw is INVISIBLE, not slow** -- a
  mouse move alone takes the compositor's cursor-only path, so such a
  highlight is painted only when something else asks for a frame, which
  on an idle desktop is the clock, once a second; the volume flyout
  shipped that way for a day and the context menu had been that way
  since it was written. And **nothing re-hovers while the primary
  button is down**, stated once in the core rather than guarded per
  overlay, so a dragged slider or an armed button keeps its highlight.
  **A ROW'S `handle_click` AND `hover_at` RUN WHETHER OR NOT IT IS OPEN**
  -- a closed tray popup opens from its own click op -- so a second row
  for one popup (the layout list's `loginlayout`, above `login`) gates
  both on its own condition, or the plain code runs high in the table
  and takes clicks meant for rows below it (it took Quick Settings'
  Back, 2026-11-26).
  **AN OPEN OVERLAY OWNS THE KEYBOARD, THROUGH THE TABLE'S `key` OP**,
  offered in the same modality order as a click -- an xdg_popup's grab,
  and Windows' menu loop. **It consumes only what it acts on**: a key
  held with Ctrl/Alt/Super falls straight through, or a global shortcut
  would stop working whenever a popup happened to be open. The op is
  asked in `wm.c` AFTER the Super gesture and BEFORE `wm_shortcut_fire()`
  and any routing to a window.
  **A DISMISSABLE OVERLAY DECLARES `close`, AND AN OPEN PATH CALLS
  `wm_overlay_close_others(keep)` RATHER THAN NAMING ITS PEERS** --
  which is what makes the popups mutually exclusive, and what the
  hand-written version got wrong: the Super key closed two of the four
  it should have, so opening the Start menu over a volume or brightness
  flyout left the flyout drawn underneath it. A MODAL row leaves `close`
  NULL (the confirm dialog, the file picker), so another popup opening
  cannot dismiss it. **And a popup is placed by `wm_popup_place()`**,
  one clamp for the four that each had their own: `WM_POPUP_MARGIN`
  from the left and right edges and from the taskbar, never above the
  top. Adopting it moved the calendar and a taskbar-anchored context
  menu up 4 px (their gap was 0) and pulled the tray flyouts' right
  edge in by 4 (it was 8).
- **BOTH TRAY FLYOUTS ARE ONE FILE: `userland/apps/system/toywm/tray_slider_popup.c`.**
  A tray flyout that is a slider over a registered setting -- a panel
  anchored above its tray item, a `uui_scale` with an icon cell left and
  a "NN%" caption right, the debounced write, the drag, the wheel, and
  the overlay row's open/close/damage -- is written once, and
  `volume_popup.c` and `brightness_popup.c` sit on it. They were the
  same file twice: the same 250 ms debounce, the same `update_press`
  drag, the same wheel scoping, the same geometry-is-the-one-answer
  rule, each fixed separately or not at all. Two things to know. **The
  OWNER keeps what is only its own** -- volume's mute toggle and device
  rows, brightness's `unavailable` sentence -- below the slider row,
  starting at the geometry's `below_y`, and it keeps its own
  `*_geometry()`. And **the shared half owes the write, not the
  owner**: `tray_slider_set_level()` takes a `commit_now` flag for the
  paths that must not wait out the debounce (a release, a mute).
- **THE TRAY HAS A VOLUME FLYOUT, AND THE PANEL OWNS IT TOO --
  `userland/apps/system/toywm/volume_popup.c`.** A speaker icon left of the clock opens
  a panel with a level slider, a mute toggle and the output devices;
  the WHEEL over the icon moves the level by 5 without opening
  anything. That is Windows 11's flyout, Plasma's audio applet and
  GNOME's quick settings, wheel included. The slider row, the debounce
  and the drag are `tray_slider_popup.c`'s, shared with the brightness
  flyout; what follows is what this file still owns or still decides.
  Six things to know.
  **It knows nothing about audio**: it reads and writes `system.volume`
  and `system.audio_device` over `SYS_SETTING`, and its device rows ARE
  that setting's CHOICE list -- so a card plugged in after boot appears
  as a row with no code here learning what a card is. **The write is
  DEBOUNCED** (~250 ms after the last movement, and immediately on
  release), because a setting write validates, applies AND persists --
  one `/etc` write per call, so a dragged slider without it is a
  hundred of them. **MUTE IS A LEVEL OF ZERO**, not a second piece of
  state: the registry holds one number, and the pre-mute level is
  remembered in the popup, so unmuting works within a session and a
  reboot while muted comes back at zero. **The wheel is SCOPED to the
  tray item and the open panel** -- taken anywhere else it would eat
  every scroll in every app, which is the half `volume_test.py` asserts
  negatively. **The slider is dragged through
  `volume_update_press()`**, called every tick like the dialogs', since
  a control that only sees the button-down edge cannot follow the
  pointer. And **`volume_geometry()` is the one answer** drawing,
  hit-testing and `gui volume --json` all ask.
- **THE SCREEN CAN CHANGE MODE AT RUNTIME, `screen_set_mode()` IS THE
  ONE PLACE THAT DOES IT, AND THE GRANT NEVER SHRINKS.** `config set
  resolution 1600x900`, or the Resolution dropdown under Display in
  System Settings, runs `kernel/core/screen.c` in the one safe order:
  the driver's `set_mode`, write-combining re-applied, `gfx_remode()`,
  `vga_reflow()`, the pointer's bounds, `win_surface_remode()`, and last
  a `WIN_EV_SCREEN` broadcast. Five things to know. **Every QEMU adapter
  advertises `DISPLAY_CAP_MODESET` now** -- bochs ADOPTS GRUB's mode
  instead of declining (so `-vga std` has a modesetting driver on every
  boot), vmsvga and virtio-gpu set modes as they always could -- and the
  Intel driver lists the panel's native mode and every ladder entry
  smaller than it, shown through the panel fitter with the native timing
  kept (a smaller mode is the same stride scanned w x h). **Native is
  the PANEL's, read off the transcoder, not GRUB's buffer** -- a UEFI GOP
  lights 1920x1080 timing for an 800x600 buffer on the ASUS -- so on gen8
  a mode larger than the buffers replaces all three scanouts with RAM
  ones at the panel's size (i915's shape: GRUB's buffer is a boot
  console, not a ceiling), and puts the old ones back if the mode fails.
  **The setting is an ENUM whose choices are the driver's mode list**
  (`display_ladder_mode()` filtered by what the adapter accepts), so
  nothing offers a mode the adapter will refuse; an unlisted one is
  refused before anything is touched, and every driver's refusal leaves
  the old mode running. **The compositor is a process that may be
  mid-blit when the mode changes**, so `win_surface.c` keeps a
  HIGH-WATER MARK: every framebuffer slot stays mapped up to the largest
  extent it ever had, the tail past the real buffers pointing at one
  writable scratch frame -- the same rule as `comp_span` for a client
  window. A shrink therefore never opens a hole, and a stale blit is
  garbage the next unconditional frame repaints. **The compositor
  re-maps on `WIN_EV_SCREEN`** (`ugfx_screen_remode()`, then
  `wm_screen_changed()`: the icon grid, the pointer, every window's
  position, maximized windows re-proposed at the new size, the overlays
  closed, then `wm_render_reset()`); clients need nothing, their windows
  are resized through `WIN_EV_RESIZE` as ever. And **a stored resolution
  is applied at the config stage of boot**, after the console and before
  init starts the desktop, so an installed machine no longer needs
  `video=` on the GRUB line; one the driver refuses is logged and the
  boot mode kept. `modeset_test.py` measures the change at the DEVICE:
  a QMP screendump's own size must match what the desktop believes.
- **A MODE SMALLER THAN THE PANEL IS PLACED BY `system.scaling`, A
  SETTING ON EVERY MACHINE, AND THE FITTER'S SIZE REGISTER IS THE ARMING
  WRITE.** `aspect` (the largest same-shape rectangle, centred; the
  default, i915's eDP default), `full` (stretched) or `center`
  (unscaled), a dropdown under Display > Screen beside Resolution, with
  the registry's sentence on a display without `DISPLAY_CAP_SCALING`.
  The policy lives in the display layer (`display_scaling()`), so a
  driver's `set_mode` reads it and the boot-time resolution is placed
  the way the user chose; `set_scaling` re-places the current mode.
  `intel_display_fit_window()` is the pure window maths, exact on the
  limiting axis and KTESTed. **The trap that cost three flashes**: the
  Intel fitter's `PF_WIN_SZ` is the arming write, DSPSURF-style, so the
  order is `PF_CTL`, `PF_WIN_POS`, `PF_WIN_SZ` (i915's `ilk_pfit_enable`)
  -- written control-last, every register read back as asked and the
  source sat unscaled at the top-left, position included. **The second
  trap, a skewed screen**: the window must EQUAL the pipe's active area,
  `panel = 2 * position + size` on each axis (i915's
  `intel_pch_pfit_check_dst_window`), so the size rounds UP to even and
  the position is exactly half the border, odd if it must be -- rounding
  both to even left 1366x768 centred two pixels short (2*276+1366) and
  the fitter walked every line out of step, while 1600x900 centred
  satisfied the rule by luck. A KTEST holds the invariant over every
  ladder mode and policy.
- **A PRESENT FLIPS ON A DISPLAY WITH THREE SCANOUTS, THE FLIP NEVER
  WAITS, AND THE COMPOSITOR REPAINTS BY BUFFER AGE.** `DISPLAY_CAP_FLIP`
  (`display.h`) means a driver has `scanout_count` buffers of the
  surface's geometry, can ask for any of them to be scanned from the
  next vblank (`flip`), and can say which is being scanned right now
  (`scanout_live`); the Intel driver (`DSPSURF`/`DSPSURFLIVE`) and
  virtio-gpu (`SET_SCANOUT`) both do. `WIN_REQ_FB_MAP` maps EVERY
  scanout, buffer i at `WIN_FB_VADDR + i * WIN_FB_BUFFER_STRIDE`, and
  returns the count in `mods` and the BACK index in `window`;
  `WIN_REQ_FB_PRESENT` flips to the buffer the compositor drew and
  returns the next back index. Five things to know. **THREE BUFFERS,
  BECAUSE THE FLIP NEVER WAITS** (mailbox mode, what DWM does): a flip
  asked for before the previous one landed simply replaces it, so a
  present runs with no wait inside a syscall -- and the buffer handed
  back is the one that is neither the live scanout nor the one just
  asked for, which only a third buffer can always be. Two buffers with
  no wait hand back the LIVE buffer, and drawing into it tore worse
  than no flip at all (measured by eye on the laptop, the day it was
  built that way). **The buffer handed back is SEVERAL FRAMES OLD**, so
  `ugfx_screen_present()` numbers its presents, remembers when each
  buffer was last painted, and copies the union of every frame's damage
  since -- Wayland's `buffer_age` -- from a small ring, and the whole
  screen into a buffer never painted or older than the ring. **A driver
  with fewer than three scanouts is treated as having one**;
  `win_surface.c` refuses the two-buffer case for the reason above.
  **Revoking the grant flips back to buffer 0**, the one `gfx.c` draws
  the console into; the console knows nothing about flips. And **`gui
  fb --json` reports buffers, the back index and how many presents
  flipped** -- a display reporting three buffers whose index never
  changes is a flip that is not happening, which no screenshot can
  see. On `-vga std` and vmsvga the count is 1 and nothing changes.
- **A TRAY ITEM'S VISIBILITY IS A SETTING, `desktop.tray_<item>` =
  `auto` | `always` | `never`, AND `auto` ASKS THE HARDWARE.**
  `tray_want_shown(key, hardware_present)` in `userland/apps/system/toywm/wm_tray.c`
  is the one place that policy is resolved, so a new tray item needs no
  new code for it -- that is Windows 11's Taskbar > System tray icons
  and Plasma's per-item panel control. Three things bite.
  **HIDING KEEPS THE SLOT** (`tray_set_hidden()`, never
  `tray_unregister()`): a slot index IS the item's left-to-right
  position, so freeing it lets an item that comes back reorder its
  neighbours. **RESOLVE IT ON THE SETTINGS GENERATION, NEVER PER
  FRAME** -- `tray_want_shown()` is a `sys_setting()` GET whose kernel
  getter reads `/etc/desktop.conf`, so a per-frame call is a whole-file
  disk read at frame rate; hang it off the owner's existing generation
  poll. And **A GUI TOOL THAT DRIVES A HARDWARE-GATED ITEM MUST PIN IT
  TO `always`** and put the setting back afterwards: every tool here
  runs under QEMU, where no adapter has a backlight, so on `auto` the
  sun is not in the tray at all -- and a setting left behind changes the
  taskbar geometry every later tool measures.
- **THE TRAY HAS A NETWORK ITEM, IT READS `QUERY_NETDEV` AND netd's
  PHASES, AND ITS ACTIONS ARE `netctl`'s -- `userland/apps/system/toywm/network_popup.c`.**
  A state-shaped icon left of the speaker opens a card: interface,
  address, netmask, gateway, link, traffic; its switch and Renew run
  `/bin/netctl` as a child, and it writes nothing itself. Windows 11, GNOME and Plasma all
  keep the address one CLICK away rather than in the strip, and the
  panel width is the taskbar's. Four things to know.
  **`link_known` IS THREE-VALUED AND A DRIVER THAT CANNOT ANSWER IS NOT
  ONE REPORTING "DOWN"** (`abi/query_abi.h`) -- the e1000 in a default
  QEMU guest is exactly that case, so "connected" is decided by the
  ADDRESS and never by the link flag. **WHETHER A CARD IS STILL ASKING IS
  netd's TO SAY**: it pushes each card's phase to a `NETCTL_WATCH`
  client's inbox (`net/unetctl.h`), and the item reads it rather than
  guessing from the address -- never by a status call, because netd
  blocks for seconds inside a DHCP exchange. **CONNECTED NEEDS A LINK
  NOT KNOWN TO BE DOWN AND AN ADDRESS netd IS NOT STILL ASKING
  ABOUT** -- a card keeps its address with the cable out ("Cable
  unplugged") and through a switch-on ("Connecting"). The icon moves
  only for the first 30 s of asking (`tray_set_anim()`). **THE DEVICE IS POLLED ON A CADENCE, THE
  VISIBILITY ON THE SETTINGS GENERATION**, and the two cannot share a
  clock: there is no netdev generation in the ABI (the read is a
  memcpy with no I/O, so a 1 Hz read is affordable), while
  `tray_want_shown()` reads `/etc/desktop.conf` and must not. And
  **STATE IS CARRIED BY SHAPE, NEVER COLOUR** -- a tray icon is blitted
  TINTED to the panel's ink, so a red "disconnected" does not exist;
  there is one icon file per state.
- **A TRAY ICON MOVES ONLY WHILE SOMETHING IS UNDER WAY, AND STOPS BY
  ITSELF -- `tray_set_anim()` in `userland/apps/system/toywm/wm_tray.h`.** An item is
  given frames (icon names, like any icon), an interval and a STILL
  frame for `desktop.animations = off`; only the item's own box is
  redrawn, and only when its frame changes, so a moving icon costs a
  few small repaints a second rather than the strip. The OWNER bounds
  it: the network item moves for the first 30 s of asking and then
  stills, because an icon animating for an hour says "busy" about a
  machine that has given up -- Windows' "Identifying" ends the same
  way. A new moving item names its bound in the same place it starts
  the animation.
- **THE TRAY SAYS WHEN SOMEBODY IS ON THIS MACHINE OVER THE NETWORK, AND
  THE KERNEL DERIVES THAT -- `userland/apps/system/toywm/remote_popup.c`.**
  `desktop.tray.remote` = `auto` | `always` | `never`, where `auto` means
  "while a remote session is open": krfb's shape, and the reason the item
  exists at all is that the owner must never have to guess whether
  somebody else is acting on their machine. The flyout lists the last ten
  records from `QUERY_REMOTELOG` and can neither start nor stop a
  session.

  **A SESSION IS REMOTE WHEN THE PROCESS THAT CREATED IT WAS SERVING A
  CONNECTION**, asked at `scheduler_make_session_leader()` -- the one
  place a session is born -- and asked of EVERY descriptor, not fd 0:
  telnetd dup2s a pty onto 0/1/2 around the spawn and keeps its socket
  elsewhere. The peer travels with the session, so a command, a spawn
  and a transfer all carry the address without anybody passing it down.
  **`SYS_REMOTE_LOG` is for the two things the kernel cannot see** -- the
  command line as typed (a builtin spawns nothing) and which file a
  transfer moved -- and the kernel decides whether to keep the record,
  stamping the SESSION's peer rather than the caller's claim.
- **THE TRAY HAS A BRIGHTNESS FLYOUT, HIDDEN BY DEFAULT WHERE THERE IS
  NO BACKLIGHT -- `userland/apps/system/toywm/brightness_popup.c`.** A sun icon left
  of the speaker opens one slider; the wheel over the icon steps it by
  5. It is the volume flyout's twin -- literally, since both are
  `tray_slider_popup.c` now: the same debounced write, the same
  `update_press` drag, the same one geometry function behind drawing,
  hit-testing and `gui brightness --json` -- and it talks to nothing
  but `system.brightness` over `SYS_SETTING`. Three things to know.
  **It is REGISTERED whether or not the display has a backlight and
  then hidden in its slot**, so `desktop.tray.brightness = always`
  brings it back on a machine that has none -- which is how
  `brightness_test.py` covers the flyout in QEMU at all. When it IS
  shown without a backlight the panel shows the registry's
  `unavailable` sentence over a disabled track rather than inventing
  its own reason, which is what `setting_abi.h` asks of every client.
  **When unavailable it WRITES NOTHING** -- the slider and the wheel leave the
  level alone, and the test asserts that against `config get`, since
  a build that skipped the check would push a value the registry
  refuses and show a level the hardware never took. **The wheel stays
  consumed over the icon even then**: the notch was aimed at this
  control, and letting it fall through to a window would scroll
  something the user was not looking at.
- **THE CLOCK IS ALWAYS THE RIGHTMOST TRAY ITEM, whatever slot it
  holds.** It takes slot 0 and the strip is walked from the highest slot
  down, so before this the first item registered after it landed between
  the clock and the screen edge -- the one position no desktop puts a
  tray icon in. **A tray item may be an ICON now**
  (`tray_register_icon()`), sized from `taskbar_icon_size()` and drawn
  from the same right-to-left walk; an icon with no file draws NOTHING
  rather than the letter tile an app icon falls back to, which would
  read as a control the panel invented. `tray_item_rect()` gives any
  item's box from that same walk, so a click cannot be told a different
  position from the one it was drawn at.
- **`uui_menubar_key()` ALWAYS WRITES `*out_code`, AND -1 IS THE ONLY
  "NOTHING COMMITTED" VALUE** -- the same one `uui_menubar_release()`
  returns, so the mouse path and the keyboard path mean the same thing by
  the same value. A caller never initialises it and never picks a
  sentinel. It used to be "left alone otherwise", and six apps then
  chose two conventions: `mines` and `terminal` used -1, while `files`,
  `imgview`, `player` and `notepad` used 0 -- which is only safe while no
  command has id 0, and **all four had numbered their command enums from
  1** with nothing recording that they had to. A command numbered 0 would
  have worked with the mouse and silently done nothing from the keyboard.
- **SHARE THE PART THAT DOES NOT DIFFER, NOT A LOOP WHOSE DIFFERENCES
  BECOME CALLBACKS.** `userland/libs/base/uline.h` states it: the line editor's
  PAINT is shared by `tosh` and `dash`, and the read loop deliberately is
  not, because each front end genuinely differs there and sharing it
  would cost a callback per difference. Measured 2026-09-17 with
  `tools/tests/sweep/dup_scan.py`, two candidates met the "second real caller" bar on
  the letter and were declined on this rule: `lspci`/`lsusb` share 21
  lines of bounded-line file reader whose only variable is one
  `handle_line()` callback, and `imgview`/`player` share ~46 lines of the
  same media-browser shape while differing in decode-versus-play. Total
  duplication is small enough that neither pays: 71 duplicated lines
  across 27 GUI files, 75 across 88 `/bin` programs.
- **A TRAY ITEM HAS NO HOVER STATE, AND LIGHTS UP ONLY WHILE IT IS
  HELD.** The item's box gets a rounded fill in `uui_state_bg(panel,
  UUI_STATE_PRESSED)` for exactly as long as the left button is down on
  it: nothing on hover, and nothing latched afterwards -- a popup the
  press opened does NOT keep its item lit. That is the macOS menu-bar
  rule, not Windows 11's or Plasma's, both of which also highlight on
  hover; `docs/decisions.md` has why. Three mechanical things.
  `tray_update_press()` runs every wm_run() tick, not on the button-down
  edge, because the pill has to go out on a release or a drag off the
  item and neither is an edge. It asks the SAME right-to-left walk that
  draws the strip (`tray_walk()`), so a press cannot light an item a
  click would miss. And a TEXT item's glyph cells are painted opaque, so
  the pressed clock's `ugfx_draw_string_clipped()` must be given the
  PILL's colour as its background, or it punches the strip's colour back
  through its own fill.
- **THE ROUNDED RECT IS `uui_fill_round_rect()`, ONE RASTERISER**
  (`userland/libs/ui/uui_primitives.h`), and **its arcs BLEND against what is
  already on the surface** -- so the caller must have painted under the
  rect in this same pass, or the corner darkens a little every frame.
  `UUI_CAPSULE` is half the short axis, and any larger radius clamps to
  it. It lived inside `uui_scrollbar.c` until the tray's pressed pill
  became its second real caller; `UUI_SB_CAPSULE` is now an alias.
- **ugfx's FILLS ARE ANTI-ALIASED, AND A MESH MUST NOT USE THEM.**
  `ugfx_fill_circle()`, `_ellipse()` and `_polygon()` blend their edges
  by coverage for every caller (`ugfx_fill.c`, sixteen sub-scanlines,
  checked against Pillow by `tools/hostchecks/ugfx_fill_hostcheck.py`); the
  footprint is the aliased fill's, so swapping one for the other moves
  nothing but the edge. Faces that share an edge -- Shapes, the teapot --
  fill through `uui_canvas`/`geom_fill_*`, whose pixel-centre rule meets
  exactly; two anti-aliased faces leave a seam. Do not hand-roll a
  coverage loop in a widget: the transport's first version did, and the
  library is now the one rasteriser.

- **A MEDIA TRANSPORT IS `uui_transport`** -- previous, play/pause,
  next, clicked like buttons (armed on press, committed on release over
  the same part) and taken with `uui_transport_take()`. Its parts are
  REPORTED (`<name>.prev/.play/.next`), so a test clicks what was laid
  out. The Audio Player and the Image Viewer's slideshow pill both use
  it; the pill's background is painted in `on_draw` so the widget lands
  on top of it.

- **A DATE OR A NUMBER SHOWN TO A PERSON GOES THROUGH `base/udate.h` OR
  `base/unum.h`, never a hand-written `%04u-%02u` or `%u.%u`.**
  `udate_format()` writes the LC_TIME locale's spelling (and ISO in "C",
  so a program that never opted in prints what it always did);
  `unum_localize()` rewrites a C-formatted number with the LC_NUMERIC
  locale's decimal mark, and groups its digits only when asked
  (`UNUM_GROUP`) -- a size in a column is never grouped. **Only the FIRST
  number in the string is touched, so never pass it an IPv4 address.**
  A column holding a date is sized for the widest region's ("12/31/2026
  12:59 PM"), not for ISO's. GUI apps are already in the system's locale:
  `uapp` calls `setlocale(LC_ALL, "")` at open and again on the
  forwarded `WIN_EV_SETTING`.

- **A SYSTEM SETTINGS PAGE'S EXTRAS ARE FOUND BY THE SETTING IT CARRIES**
  -- the screensaver's Test, Date & time's live clock and Change...
  (`set_clock.c`), Region & formats' preview -- never by the page's
  title, which `/etc/settings.d` can rename. `settings <qualified name>`
  opens on the page carrying that setting, for the same reason.
  **Setting the clock is an ACTION, not a staged setting**: Change...
  writes at once and is unavailable while `system.ntp` is on, as
  `timedatectl set-time` refuses.

- **THE TRAY CLOCK OPENS A CALENDAR, AND THE PANEL OWNS IT --
  `userland/apps/system/toywm/calendar_popup.c`, not an app.** Clicking the clock opens
  a month grid anchored above it, today in the theme's ACCENT, `<` / `>`
  to page months, the title to snap back to today; clicking the clock
  again closes it. That is where Windows 11, GNOME Shell, Plasma's
  digital-clock applet and XFCE's clock plugin all put it -- a glance at
  the date costs no process spawn, no title bar and no taskbar button.
  Five things to know. **The days are not clickable**, deliberately:
  nothing stores events, and a selection highlight that does nothing
  reads as a broken control. **The panel is SIX week rows tall whatever
  the month needs**, or paging would move `<` and `>` out from under the
  cursor. **A dismissing click on the TASKBAR falls through and one
  anywhere else does not** -- the Start button acts on the same click
  that closed the popup (Windows and Plasma both), while a click on the
  desktop or a window is swallowed like any menu's. The clock itself is
  the third case, swallowed, which is what makes the second click a
  toggle rather than a reopen. **Its rect comes from
  `tray_clock_rect()`** (`wm_tray.h`), the same right-to-left walk that
  DRAWS the tray, because an app-registered tray item moves the clock
  and a hit-test phrased as "the right end of the strip" would then open
  the popup from the wrong control. And **`calendar_geometry()` is the
  one answer** the drawing, the hit-testing and `gui calendar --json`
  all ask -- the rule `gui taskbar` was rewritten for after reporting
  centres eight pixels off the real ones. A CLOSED popup reports TODAY's
  month, because that is what opening it now would show.

- **THE CALENDAR'S WEEK -- ITS FIRST DAY AND ITS NUMBERS -- IS THE
  LOCALE'S.** `calendar_poll_config()` reads
  `nl_langinfo(_NL_TIME_FIRST_WEEKDAY)` and `_TOY_WEEK_NUMBERS`, which
  fold the region and its `locale.week.start`/`locale.week.numbers`
  overrides together (`userland/libs/libc/locale.c`); it never reads a
  setting itself. The WM is not a uapp, so **`wm_locale_sync()`
  (`wm_tray.c`) is what re-runs `tzset()` and `setlocale()`** when the
  settings generation moves -- the tray clock calls it each second. A
  week number belongs to the row's MONDAY (its second column on a Sunday
  week), ISO 8601's rule. **A tool that changes either setting must set
  it back.**

- **THE POPUP'S CLOCK CARD TICKS WITH THE TRAY CLOCK, AND ITS LINK OPENS
  SETTINGS BY A SETTING'S NAME.** The card shows seconds, so
  `tray_update_clock()` damages the open popup each second -- which is
  also why `calendar_test.py` compares the panel BELOW the card. "Date &
  time settings..." spawns `settings system.timezone`: System Settings
  opens on whichever page carries that setting, so a renamed page keeps
  the link.

- **AN ICON IS A NAME, IT IS CACHED, AND IT IS COMPOSITED.** A `.desktop`
  entry's `Icon=` is a NAME resolved to `/usr/share/icons/<name>.qoi`
  (freedesktop's rule, and the same filename-is-the-name convention
  `fontface` and cursor themes follow); a one-character value is the
  LETTER fallback instead, and a name whose file is missing falls back to
  it too -- Crash Test ships with no icon file so that path runs on every
  boot. **Ask `icon_get(name, size)`** (`userland/libs/media/icon_cache.h`),
  never `uimg_load()` at a draw site: it decodes and scales ONCE per
  (name, size), and a draw site that re-decoded would spend milliseconds
  per repaint producing last frame's pixels. **Blit with
  `ugfx_blit_alpha()`**: an icon is a rounded tile on transparency, and a
  plain `ugfx_blit()` writes the file's (0,0,0,0) corners as BLACK --
  which looks like a square icon rather than like a bug. Sizes come from
  ONE 64px master, box-filtered down; per-size art (freedesktop's
  `16x16/`, `48x48/`) is the fix if small icons ever look mushy, and it
  changes only the lookup.

- **AN ICON ON A PANEL IS SYMBOLIC: IT TAKES THE PANEL'S INK, NOT ITS
  OWN.** The tray blits through `ugfx_blit_tinted()` -- the art's alpha
  as coverage, the panel's `fg` as the colour -- which is what GTK's
  `-symbolic` icons and Windows' MDL2 glyphs are for. The reason is not
  tidiness: icon art carries ONE ink, and this desktop has a near-white
  toolbar and a near-black taskbar, so the same speaker glyph that reads
  correctly in a popup was toolbar ink on the taskbar at **a sixth of
  the contrast of the clock beside it** (measured: 93 against 596). One
  master serves both, tinted in one place and native in the other, which
  recolouring the art would not have achieved. Every tray item today is
  the shell's own indicator; an app-registered icon would have to say it
  is NOT symbolic, since a colourful logo tinted flat is worse than a
  dark one. **A tray icon is also sized by `tray_icon_size()`, not by
  `taskbar_icon_size()`** -- a tray icon IS the item, where a taskbar
  button's sits beside a label inside the button's padding, so the two
  want different sizes off the same font-derived height.

- **A WINDOW IS MATCHED TO ITS LAUNCHER BY `AppId=`.** The taskbar needs
  an icon for a window it did not launch, and a window only knows the
  `app_id` its client declared -- which is not always the Exec basename
  (Shapes runs `/bin/wm/demos/shapes` and calls itself `gfxdemo`). The
  entry's optional `AppId=` states the pairing, defaulting to the Exec
  basename. This is freedesktop's `StartupWMClass`, which exists for
  exactly this mismatch.

- **A WINDOW'S TITLE BAR CARRIES ITS APP ICON, AND `title_icon()` IS THE
  ONE ANSWER FOR BOTH DRAWING AND CLICKING.** The far-left square of
  every title bar is the app's icon -- Windows' system-menu icon,
  Plasma's and XFWM's window-menu button. The client never supplies one:
  it is resolved from the window's `app_id` through
  `wm_window_icon_name()` (in `wm.c`, not `wm_taskbar.c` -- the taskbar
  was merely the first asker), exactly as Wayland's
  `xdg_toplevel.set_app_id` leaves the artwork to the compositor.
  **`title_icon(idx, &x, &y, &size)` returns the decoded picture AND the
  rect together**, so an icon that fails to decode yields no rect either
  -- never a clickable square with nothing visible in it. `gui windows
  --json` reports that same rect, so a test asserts on the compositor's
  own geometry rather than re-deriving it. **Left-clicking it opens the
  window menu**, on PRESS (a menu is `docs/gui-guidelines.md`'s
  documented exception to commit-on-release) and anchored under the icon
  rather than at the cursor, through the SAME `wm_open_window_menu()`
  the right-click uses -- a second copy is where Close drifts back from
  asking the client to seizing it. **A DOUBLE-CLICK ON IT CLOSES THE
  WINDOW** (Windows' system-menu icon; KWin offers it as a decoration
  option), through `wm_request_close()`. The second press never reaches
  the icon's branch -- the menu the first opened is an overlay, and an
  overlay takes every outside press to dismiss itself -- so
  `sysmenu_double_click()` in `wm_input.c` runs BEFORE the overlays,
  matching the window by `open_seq` while that menu is still up.

- **TEXT ON A WALLPAPER IS `ugfx_draw_string_shadowed()`, NEVER A
  GUESSED `bg`.** Every `ugfx` text call blends a glyph's partial
  coverage against the `bg` the caller passes, which is right inside a
  widget and wrong over a wallpaper: the desktop's icon labels and its
  version watermark both passed the flat desktop blue, and every
  anti-aliased edge then carried a halo of a colour no longer on screen.
  **`UGFX_TRANSPARENT` as `bg`** blends against what is actually on the
  surface -- the one path that reads the surface back, so every other
  caller keeps the no-read-back contract. **The shadowed forms add
  legibility on top of that**, which transparency alone does not give:
  a wallpaper is a user-chosen photograph and no single ink works on all
  of them, so the string is drawn twice and the shadow's shade is
  DERIVED from the ink's luminance (the `ui_state_bg()` rule -- never
  hand-pick a contrast). Sampling the backdrop to choose an ink was
  considered and is worse: a gradient gives a different answer at each
  end of one string.

- **A KEY RELEASE IS `WIN_EV_KEY_UP`, AND THE FOUR MODIFIER KEYS ARE
  KEYS.** `WIN_EV_KEY` is a PRESS; a client that needs to know a key is
  HELD -- a game, a drag modifier, push-to-talk -- sets
  `uapp_desc.on_key_up`. A separate event type and a separate callback
  rather than a flag, so an app that has never heard of releases is
  unchanged (X11's `KeyRelease`, Wayland's `wl_keyboard.key` state,
  Windows' `WM_KEYUP`; press-only was this protocol's outlier). Five
  things to know. **A release cannot ride the console byte stream** --
  a terminal is bytes -- so while a compositor holds the keyboard EVERY
  key event goes to one ordered queue of edges instead
  (`keyboard_try_get_key()`): presses, releases, and both edges of the
  modifiers. **`KEY_SHIFT`/`KEY_CTRL`/`KEY_ALT`/`KEY_ALTGR`
  exist ONLY on that path** and are never pushed as bytes, or pressing
  Shift would put a character in front of every shell. **A release
  carries what the PRESS produced**, not what the key would produce now
  -- press W, press Shift, release W reports `'w'`, and the driver
  remembers per keycode with FIRST PRESS WINNING so autorepeat under a
  changed modifier cannot strand the original. **An unmatched release is
  legal and must be tolerated** -- the WM claims Super and Alt+F4 on the
  press and delivers the release anyway, the shape an X11 grab produces.
  And **`wm_rawin.c`'s key slot is a QUEUE now**: a dropped press is a
  keystroke the user repeats, a dropped release is a key held forever.
  Proven by `tools/tests/gui/keyup_test.py`, whose load-bearing check uses
  `QMPSession.key_down()` -- `send-key` presses and releases together
  and so cannot tell a real release path from a synthesised one.
- **A CHARACTER WITH Ctrl OR Alt HELD IS A SHORTCUT, NEVER TEXT; A GAME
  READS KEYS BY POSITION.** A window gets Ctrl+1 as `'1'` with
  `KEY_MOD_CTRL` and Alt+B as `'b'` with `KEY_MOD_ALT`
  (`api/keyboard.h`, "Ctrl and Alt"); Ctrl+letter is still its control
  code. uapp routes such a key past the widgets straight to `on_key`, a
  text widget declines it, and **an app that hands keys to an editor
  itself must check `uui_key_is_shortcut()` first** -- Notepad and the
  File Manager's rename do, or Ctrl+1 types a 1. A TERMINAL wants the
  old bytes: `tty_input()` and the GUI Terminal add the ESC prefix and
  drop Ctrl-with-a-character, and nothing else may. **A game sets
  `uapp_desc.on_phys_key`** for evdev keycodes (`abi/input_keys.h`),
  both edges, no repeats, alongside the translated keys; it gets no
  releases for keys held when focus leaves, so `on_focus(0)` releases
  them. `gui key` injects TRANSLATED keys only -- drive a physical-key
  client through QMP. See `docs/decisions.md`.
- **A SECONDARY CLICK IS THE CLIENT'S INSIDE ITS CONTENT AREA, AND THE
  WM'S EVERYWHERE ELSE.** A right-click on a window's own pixels is
  delivered as `WIN_EV_MOUSE_DOWN` with button bit `0x2`
  (`abi/win_proto.h`); the title bar, the border, the taskbar button and
  the app icon still open the window menu, and so does the desktop. That
  is the split Windows, X11 and Wayland all make -- a right-click in
  Notepad's text area opens Notepad's menu, not the system menu -- and
  SaunaOS used to be the outlier, seizing the button over the WHOLE
  window so that no ring-3 client could ever receive one. Three things
  to know. **The WM arms the press with the buttons that made it**
  (`content_pressed_btn` in `wm_internal.h`, a mask): a right-press armed and
  released on the LEFT button's bit would leave the client holding a
  `MOUSE_DOWN` with no `MOUSE_UP`, which is the same bug the left button
  already shipped once. **Toykit acts on `0x1` alone** -- a secondary
  press never arms a widget, moves the focus or commits a menu item, as
  in Qt and GTK -- while `uapp_desc.on_press` still receives every
  button, because only the app knows what a right-click means to it.
  And **the cost is real and was accepted**: the window menu is no
  longer reachable from the middle of an app's window, which is exactly
  the bargain every real desktop makes, and four other ways in remain.

- **A MOUSE DOWN NAMES THE BUTTON PRESSED, AN UP THE BUTTONS STILL HELD,
  AND A CHORD IS ONE PRESS -- THE WINDOW'S THAT HAS IT.** Every button
  pressed while another is held on a client -- left, right, middle, a
  thumb button, wherever the pointer is by then -- goes to THAT client
  and joins `content_pressed_btn` (`wm_press_join()`: X11's and
  Wayland's implicit grab), with none of the WM's own meaning for it.
  One coming up is a `MOUSE_UP` naming those still held; the last, or a
  client-started move taking the press over, is the `MOUSE_UP` with 0.
  The client tells WHICH came up from what it held before
  (`uapp.c`'s `note_buttons()`, Qt's `button()` beside `buttons()`) and
  routes by that, never by what is still held: the primary's release is
  the widgets' and `uapp_window_desc.on_release`'s, the secondary's the
  edit menu's or `on_button`'s. `uapp_desc.on_release` hears the press
  END -- once, at the last button's release, for a press the app was
  given -- so a stroke is not ended by a chord's other button;
  `UAPP_EVERY_RELEASE` (w16) hears each. A client keeping its own set
  (SDL's driver) ADDS a down's button and REPLACES the set on an up.
  Until 2026-11-17 the WM tracked one button, then a set that the middle
  and thumb buttons and a press on another window still broke; the
  toolkit routed by what was still held, which sent a right-held chord's
  LEFT release to the edit menu.

- **DOOM IS A VENDORED PORT, LINKED INTO ONE BINARY, AND ITS BACKEND IS
  NOT IN THE VENDORED DIRECTORY.** `userland/third_party/doom/upstream/` is doomgeneric
  byte for byte; `userland/third_party/doom/glue/dg_saunaos.c` is the five `DG_*` functions
  and is ours. It is an ordinary `uapp` client -- window, chrome,
  taskbar button, icon, single-instance -- with no Doom-shaped special
  case anywhere in the WM or the kernel. Five things to know.
  **GPL-2 in an MIT repo**: an aggregation, and Doom's `component.mk` (`EXTRA`, `NEEDS_PORT = doom`) links
  it into one binary so that nothing else can depend on it. **The
  vendored tree compiles with warnings OFF and the frame-size warning
  ON** -- the first are noise nobody is allowed to act on, the second is
  the Stack Clash guarantee. **`api/keyboard.h` and `doomkeys.h` cannot
  share a translation unit** (both define `KEY_F2`/`F3`/`F4`/`F10` with
  different values), so they meet through `dg_saunaos.h`, and keys cross
  it as evdev KEYCODES (`abi/input_keys.h`), which neither defines. **The IWAD is
  not in the repository** -- `tools/fetch/fetch_wad.py`, and the app says so in
  its own window when there is none, rather than showing black. And
  **what the port actually needed was measured**: key releases were
  required, while the image ceiling (0.72 MiB of 1) and the growable
  stack (it fits in four pages) were not. See `docs/decisions.md`.
- **DOOM'S SOUND IS THE REST OF THE PORT, NOT A REWRITE.** doomgeneric
  IS Chocolate Doom with the platform layer and sound removed -- 24
  files carry Simon Howard's copyright, and `sound_module_t`,
  `music_module_t` and the GENMIDI handling are all Chocolate Doom's
  design. So the music files were taken back from
  `chocolate-doom-2.1.0`, a tag chosen by MEASUREMENT rather than guess:
  there `memio.c` is byte-identical and `i_sound.h` differs only by the
  declarations doomgeneric appended, so the module structs match and
  `i_oplmusic.c` compiles against the headers already present. Later
  tags drift.

  **`FEATURE_SOUND` IS DEFINED ON THE COMPILER LINE, never in the
  vendored `doomfeatures.h`**, and the three things that flag then
  reaches for are answered from `userland/third_party/doom/glue/`: an empty
  `compat/SDL_mixer.h` (included and never used), a `compat/SDL.h` that
  maps byte swaps and a mutex/condition pair onto `__builtin_bswap` and
  pthreads, and `opl_saunaos.c` exporting `opl_sdl_driver` because
  `opl.c`'s driver list names that symbol unconditionally. Not one
  vendored byte changed. `-D__DJGPP__` would have suppressed two of the
  three and was refused -- it changes real behaviour in five other
  files.

  **THE OPL RENDER THREAD IS LOAD-BEARING, NOT AN OPTIMISATION.**
  `opl.c`'s `InitDriver` calls `OPL_Detect()`, which calls
  `OPL_Delay()`, which blocks on a callback that only fires from the
  render path. SDL's audio thread was already running by then; here
  nothing is, so without a thread turning the clock `I_InitMusic`
  deadlocks and the window sticks on the pre-WAD title with sound
  reported as up. It also keeps the tempo off Doom's frame rate: **the
  OPL clock is SAMPLES PRODUCED, never wall time.**

  **Effects map onto `usnd` voices and the backend does no mixing** --
  `s_sound.c` has already done the attenuation and the channel
  stealing and hands `I_StartSound` a volume and a separation, so
  `dg_sound.c` turns that pair into a stereo gain and stops. And the
  precache loop must use `W_CheckNumForName`: `S_Init` precaches over
  the whole of `S_sfx[]` including a nameless dummy entry, and
  `W_GetNumForName` calls `I_Error` on a miss, which kills the game
  before its window opens.

- **MINESWEEPER IS THE FIRST GAME, AND IT IS AN ORDINARY CLIENT**
  (`userland/apps/apps/mines/mines.c`, `/bin/wm/apps/mines`). It draws its own
  board rather than introducing a `uui_grid`: the board's drawing and
  rules are app-shaped, and a second grid game -- Sudoku, a memory game,
  a chess board -- is where that widget comes from. What its win shows
  IS generic, so it is shared: `uui_confetti` and `uui_toast`. Three
  things worth knowing. **Its numbers' palette is NOT the theme's**:
  1-8 keep Minesweeper's own colours, because those are CONTENT a
  player reads the board with rather than chrome, the same argument
  syntax highlighting makes; the window, panel, tiles and borders are
  all themed. The look is the classic one modernised (chosen from
  mockups, 2026-10-05): the face and the two counters stay, the bevel
  becomes a rounded tile lit along its top edge. **Every animation is a
  cell's START TIME** -- a dig schedules each cell it opens by its ring
  from the click, a loss each mine by its distance from the one hit --
  and the draw derives the rest from the clock, so nothing is stepped
  and `uui_anim_ms()` returning 0 (animations off) simply schedules
  nothing. And **flagging commits on PRESS**, the same documented
  exception a menu gets: a flag is instant in every implementation of
  this game, and it is undone by right-clicking again rather than by
  dragging off.
- **A DIRECTORY LISTING IS A WIDGET, `uui_fileview`, AND FOUR THINGS
  SHOULD BE DRAWING ONE.** Before it, three places listed a directory
  and every one was written from scratch: the WM's file picker
  (the WM's own, deleted 2026-09-14), Notepad's Open/Save dialog, and Image
  Viewer's sidebar -- all doing `sys_listdir()`, `dirsort()`, a
  synthetic `..` row and descend-on-activate. No real toolkit ships four
  (Windows has one `SysListView32`, Qt one `QFileSystemModel`, GTK one
  `GtkFileChooser`). **Image Viewer and Notepad are converted; the WM's
  file picker is NOT** (`docs/roadmap/roadmap.md` carries it) -- and it is the
  awkward one, since it is the compositor's rather than an app's.
  Seven things to know:
  - **It COMPOSES `uui_table`** rather than reimplementing rows,
    scrolling, the sorting header and keyboard motion. What it adds is
    what is specific to directories.
  - **The view owns its listing and grows it to the folder** --
    `base/ulistdir.h` pages `SYS_LISTDIR_AT` into a malloc'd array and the
    mark/dim bitmaps follow the rows; `uui_fileview_free()` returns it.
    A fixed array capped a folder at 256 and a status line said "(more)".
  - **Filtering is a CALLBACK, not an extension list**, because Image
    Viewer decides what an image is by probing MAGIC BYTES -- a `.dat`
    holding a JPEG is listed and a `.jpg` holding text is not.
  - **`..` and directories lead under EVERY sort, and the comparator
    pre-multiplies by the sort direction to do it** -- `uui_table`
    multiplies by `sort_dir` itself, so the two cancel and the groups
    hold while the rows inside them reverse.
  - **A MARK NAMES A ROW, so every reload clears the marks.** They are a
    bitmap sized in ROWS (the listing plus the synthetic `..`, which is
    the off-by-one). A caller acting on marks must SNAPSHOT the paths
    first -- the File Manager does, because a copy in progress moves
    `SYS_FS_GENERATION` and reloads the panes underneath itself.
  - **It is usable through the ops table OR directly**, the same
    arrangement `uui_listbox` and `uui_table` have, because the WM's
    file picker is a screen-absolute modal the toolkit router never
    sees.
  - **A thumbnail is a LOOKUP the app answers, never a decode the
    widget does.** `uui_fileview_set_thumb()`'s callback returns a
    ready image for a cell or NULL for the generic icon; the File
    Manager's cache decodes LAZILY on its tick, a couple of files per
    pass (`thumb_tick()`), keyed by path + mtime + size so a rewritten
    file re-decodes. Decoding in the draw path would freeze the window
    for as many full JPEG decodes as the folder has photos, which is
    why every desktop thumbnails asynchronously (see
    `docs/decisions.md`). Sniff before loading: `uimg_probe()` on 16
    header bytes, because most files are not images and
    `uimg_load()` reads the whole file.
  - **`uui_fileview_set_active_mark()` draws the active-pane border
    from INSIDE the widget's own draw** -- the File Manager drew it
    from `on_draw_over`, which runs after the router's overlay pass, so
    the accent outline painted straight across an open menu.
    `on_draw_over` is for what belongs ABOVE popups (the modal);
    anything that must sit under them has to be drawn in the widget
    pass. Dolphin's split view marks its active pane inside the view
    for the same reason.
  - **`UUI_FILEVIEW_ICONS` is the first NON-TABLE mode** (list and
    details are both column sets on `uui_table`; icons is LVS_ICON to
    their LVS_REPORT/LIST): the grid draws, hit-tests, scrolls and
    moves the keyboard itself, over `icon_grid.h`'s cell math and
    `icon_get()`'s `folder`/`file` artwork -- while the SELECTION, the
    marks and the sort order stay the TABLE's state, so every path
    accessor answers identically in all three modes and switching back
    finds the header sort untouched (see `docs/decisions.md`). Dragging
    EMPTY SPACE sweeps a rubber band (`rubberband.h`'s second caller,
    the one it was shaped for) whose selection IS the marks, applied by
    toggle-to-match on every motion -- so a click on empty space is
    "unmark everything" with no special case. A caller that reloads on
    a timer must skip while `uui_fileview_band_active()` says a sweep
    is in progress: a reload clears the very marks the band is choosing
    (the desktop's `desktop_drag_active()` rule).
- **THE FILE MANAGER IS A COMMANDER THAT OPENS AS AN EXPLORER**
  (`userland/apps/apps/files/files.c` plus `userland/apps/apps/files/`, `/bin/wm/apps/files`).
  It was built as a two-pane commander for a real reason: Explorer's two
  primary verbs are copy/paste and drag-onto-a-window, and this system
  had neither a clipboard nor drag-and-drop. Norton Commander's answer,
  kept by Midnight Commander, Total Commander and Krusader for forty
  years, needs neither: with two directories on screen the source is the
  active pane and the destination is the other one, so nothing is
  carried and nothing needs a carrier.

  **BOTH OF THOSE ARRIVED, so the argument for two panes as the DEFAULT
  went with them** -- there is a system clipboard (`media/uclip.h`) and
  drag-and-drop within and between windows. The commander layout is
  still here, still the better tool for moving things, and one toolbar
  click away; what changed (2026-09-14) is that a first run opens with
  ONE pane and the folder tree, which is Explorer's shape and Dolphin's
  and Nautilus's. Two panes reads as cluttered to somebody who has not
  asked for it, and the tree is how most people navigate.

  **`g_single`/`g_tree_on` DEFAULT TO 1 AND ARE PERSISTED**, so the
  compiled-in value decides a machine's first run only; after that
  `~/.config/files.conf` wins, which is what makes changing it safe. Ten
  things to know, the first being where
  they are: **the app is SIX translation units** -- `files.c` is the
  menus, the commands, input and `main()`; `userland/apps/apps/files/` holds the view,
  the job queue, the tree, the thumbnails and the modal, sharing state
  directly through `fm_internal.h`. Every `.c` in the program's
  directory is linked in (`component.mk`, docs/design/tree-design.md) -- so a
  stray `.c` dropped there is absorbed rather than failing to link, the
  trade a directory-per-program makes.
  Then:
  - **File operations run IN PROCESS, over `userland/libs/base/ufileop.h`**,
    which owns the copy loop and the tree walk and takes POLICY as
    callbacks. They were spawned `/bin/cp` and `/bin/rm` children; the
    three shell programs are front ends over the same engine now, which
    is what keeps "one implementation, testable as text at a prompt"
    true (`tools/tests/sweep/fileop_test.py`). What the change bought is what a
    child could never do: byte-level progress, a cancel, and asking
    anything at all when a destination exists. What it cost is that a
    bug in the copy loop faults the window instead of one child --
    stated rather than glossed. **The state is the CALLER'S** (`struct
    ufileop`, ~30 KB, file scope), the `ttf.h` arrangement, because a
    worker thread and the main thread must not share scratch.
  - **Operations run ONE AT A TIME on the worker, the rest WAITING**
    (`fm_jobs.c`): marked files are one operation, counted in bytes
    before it starts, shown in the Operations panel (`uui_transfers`)
    with its rate, time left and Pause; a copy, move or delete asked for
    meanwhile waits as a row. **A builder collects into the staging
    list, never into the running job's state**, which the worker is
    reading.
  - **Each pane carries its OWN path strip**, because one status line
    cannot say where two panes are, and the active one is drawn in the
    accent colour -- "which pane does F5 copy FROM" has to be answerable
    without asking.
  - **Each pane's directory is remembered in `~/.config/files.conf`**, the
    per-app config convention's second user after `desktop.conf`. An
    explicit command-line argument WINS and is not saved: it is a
    statement about that launch.
  - **The View menu is per-PANE for the mode and per-WINDOW for the
    shape.** Details/Icons set the ACTIVE pane's `uui_fileview` mode
    (two panes in two modes is normal in any commander that grew a
    thumbnail view); "Second pane" collapses to one full-width pane --
    Tab still swaps WHICH one that is, and F5/F6 still aim at the
    hidden pane's directory, which keeps existing; "Folder tree" adds a
    lazy `uui_tree` column on the left whose rows navigate the active
    pane, with only user-expanded directories ever listed. All four
    choices persist in `~/.config/files.conf`
    (`left_view`/`right_view`/`panes`/`tree`). The menu ticks its
    active options (`item_flags`), and a `uui_toolbar` under the bar
    presents Up/Refresh plus the four toggles through the same
    callback -- Up is greyed at the root.
  - **THE FIVE VERBS ARE ON THE TOOLBAR, and the bottom key row is
    gone.** Copy/Move/New folder/Rename/Delete were a row of buttons
    across the bottom -- Norton's function-key bar, which every
    commander since has kept -- and they moved up beside Up/Refresh
    because the same five commands were already in the File menu and on
    F5-F8, so the row was a THIRD copy costing a whole row of pane
    height. **The keys are untouched** and the status bar still names
    them, which is the half of the commander habit worth keeping; what
    went is the strip, not the bindings.
  - **A SECONDARY CLICK INSIDE A PANE OPENS A CONTEXT MENU**, and it
    SELECTS the row it was pointed at first -- Explorer's and Dolphin's
    rule, and here it is a safety property: a menu acting on a row other
    than the one under the pointer deletes the wrong file
    (`uui_fileview_select_at()` exists for exactly this, and never
    activates, so a second right-click cannot count as a double click).
    The menu is a second `uui_menubar` with no bar of its own, opened
    with `uui_menubar_open_at()`; a click on the chrome opens nothing.
  - **PROPERTIES IS A PROCESS, `/bin/wm/apps/properties`**, spawned with
    the path -- Explorer's and Dolphin's arrangement, and not a modal in
    this window for three reasons: a folder's total size is a RECURSIVE
    WALK no event loop should be doing, a Properties window you can
    leave open beside the listing is more useful than one that blocks
    it, and anything that can name a path can open one. It reports name,
    type (`"TXT file"`, Windows' wording, derived from the extension --
    there is no magic-number sniffing here), location, size, what opens
    it, both timestamps and the inode; a FOLDER gets a recursive count
    instead, walked a few directories per tick so the numbers climb
    while you watch. **The queue is fixed and a full one is REPORTED**
    ("at least 4.2 MB"), because a floor presented as a total is a wrong
    answer wearing a right answer's clothes. It is NOT single-instance:
    two files have two sets of properties, and comparing them is why you
    open the second. **Its facts are `media/ufileinfo.h` and its view is
    `uui_fileinfo`**, the widget the File Manager's details pane draws
    in its compact form, so the two cannot disagree: a hero (the picture
    on a stage tinted by it, else the type's icon; a folder's volume
    bar) over sections that open and close. **The window grows with
    its sections and the widget scrolls past the screen**; an app's own
    controls sit in a section's SLOT, placed where
    `uui_fileinfo_slot_rect()` says and hidden when it says 0. **Rename,
    permission bits and Opens with apply AT ONCE** with a status line,
    as rename in place does -- no OK/Apply; the SHA-256 is computed in
    slices per tick and compared with a pasted sum.
  - **Refresh is PER FOLDER: `SYS_FS_GENERATION` is the cheap gate,
    `SYS_FS_GENERATION_OF` decides.** One integer compare per tick, and
    only when the volume moved does each pane (and the tree, as a sum
    over its open folders) ask about the folder it SHOWS -- so a copy
    finishing in another process appears with nobody pressing anything,
    and a write elsewhere (the app's own config, its thumbnail cache)
    reloads nothing. **A pane samples its counter when it is LISTED**
    (`pane_listed()`), and after a write the app makes into a folder it
    is showing: that is what keeps it from reacting to itself. It used
    to adopt the volume-wide counter after every own write, which also
    swallowed another process's write landing in the same tick, and a
    `mkdir` in one pane left the other pane, showing the same folder,
    stale.
- **WHAT OPENS A FILE TYPE IS DECLARED BY THE APP THAT OPENS IT --
  AND THE USER'S CHOICE IN `~/.config/mimeapps.conf` OUTRANKS IT.**
  `Handles=.txt .md .conf` on the app's `.desktop` entry declares;
  `~/.config/mimeapps.conf` (`.jpg=imgview`, a desktop-entry name, a
  literal `/path`, or `-` for cleared) overrides -- freedesktop's
  declarations-vs-`mimeapps.list` split, resolved by
  `userland/libs/base/uopen.c` with NO daemon (Linux and KDE run none
  either; a service here would need query IPC the OS has not got, to
  answer a directory scan). `/bin/open` speaks the same resolver from
  a prompt and manages the override file (`-l`/`-s`), so a double
  click and `open x.txt` cannot disagree; a directory opens the File
  Manager; a DANGLING override falls through to the declarations
  rather than making a type unopenable. Extensions match whole and
  case-insensitively INCLUDING the dot (so `.md`
  does not claim `.mdx`). This is freedesktop's `mimeapps.list` shape
  with the MIME database left out, and leaving it out is the decision:
  a MIME registry is a second thing to seed and keep true, while this
  OS's one image decoder already identifies formats by sniffing. The
  cost is that an extension is a hint typed by a person. **A handler is
  spawned and NOT waited for** -- it is a launch, not an operation on
  files. **Notepad takes a path in `argv[1]`** because of this, and
  titles itself after it, which is also what lets a test tell "opened
  the file" from "opened a window".
- **A PROGRAM OR SCRIPT IS RUN THROUGH `base/ulaunch.h`, NEVER SPAWNED
  BY AN OPENER BY HAND.** Anything that starts a file a person picked
  asks `ulaunch_classify()` first (an ELF program or a `#!` script, by
  content and mode), honours `ulaunch_policy()` (the user's "Always do
  this", kept in `~/.config/mimeapps.conf`), and asks with `ui/uui_runask.h`
  -- or `/bin/wm/system/runask` when it has no window -- otherwise. An
  opener that spawned an executable itself would skip the execute-bit
  check the card exists to make, and a fourth answer to "what does a
  double-click run" would drift from the File Manager's, the desktop's
  and `open`'s. `uopen_spawn()` already does all of it.

- **A MOVE EVENT REACHES EVERY WIDGET AT EVERY DEPTH, AND A CLIPPED
  SUBTREE THE CURSOR HAS LEFT IS TOLD "NOWHERE".** `uui_router_motion()`
  walked ONE level of nested containers while press and wheel walked all
  of them, so nothing below two containers ever heard the pointer -- and
  a widget that never hears it simply never lights up, which reads as a
  missing feature rather than a routing bug. System Settings nests four
  deep, so every hover in it was dead, including a dropdown popup's
  rows. Three rules the fix encodes: every widget hears a move (unlike a
  press, which stops at the first taker), because more than one may need
  to CLEAR a highlight; a container with a `hit` clips its children, and
  a subtree the cursor is outside of gets a point no widget can contain
  rather than being skipped, or a row stays lit after the pointer has
  gone; and an OPEN OVERLAY OWNS THE POINTER OUTRIGHT -- it alone gets
  the real point, and everything else is told "nowhere" while it is
  open. That last rule hardened: the overlay used to merely come FIRST,
  with the walk still handing everyone the real point, so icons lit up
  under an open menu and the highlight showed past the popup's edge
  (every desktop's popup grab forbids exactly this). "Nowhere" rather
  than skipping the walk, so a highlight lit before the popup opened
  still clears. See `docs/decisions.md`.
- **AN OPEN POPUP TAKES THE KEY BEFORE THE FOCUS RING DOES, AND A
  KEY-DRIVEN CHANGE IS REPORTED LIKE A CLICK.**
  `uui_router_overlay_key()` is the keyboard's half of `overlay_active`
  -- what makes typing into a dropdown work in an app with no focus ring
  at all. And `uui_focus_key()` now tells the app through `on_widget`
  with `UUI_REASON_KEY`, by the same id a click reports (looked up
  through `uui_router_id_of()`, because ids belong to the router); Tab
  is excluded, having changed no value. Before this a focused control's
  keyboard change was silently dropped by System Settings' Apply.
- **TYPING IN A LIST SEEKS, AND A REPEATED LETTER CYCLES WHILE A PREFIX
  EXPIRES.** `userland/libs/ui/uui_seek.c` holds the search and BOTH
  `uui_listbox_key()` and `uui_table_key()` call it, so the dropdown
  popup, a standalone listbox, Task Manager and every `uui_fileview`
  gain it at once. Keys within `UUI_SEEK_WINDOW_MS` build a prefix
  ("h","e" -> Helsinki past Halifax); the same single letter again
  cycles to the next match and does NOT expire, because 'h' twice a
  minute apart should still reach the second h. It matches the string
  the user can SEE (the display name, "Los Angeles"), as a prefix, which
  is also why System Settings' "   (current)" suffix and
  `uui_fileview`'s trailing '/' on a directory do not interfere.
  A CLOSED dropdown takes letters too -- deliberately unlike the wheel,
  which it ignores, since a letter can only reach the control that has
  focus while the pointer merely passes over one.
- **A TABLE DECLARES WHICH COLUMN A LETTER MATCHES:
  `uui_table_set_seek_col()`.** GtkTreeView's `search-column`, and the
  reason it is not Win32's always-column-0 is that column 0 is the name
  in a file listing and the **PID** in Task Manager. It defaults to 0
  rather than to off: a table searching an unhelpful column says so the
  first time anyone types, while one that ignores letters fails
  silently. A negative column turns the search off. Two things to know.
  **The search walks VIEW positions, not app rows** -- a table's rows
  are pulled and sorted, so cycling in the data's order moves the
  selection somewhere the user is not looking, exactly the bug
  `uui_table_key()`'s arrows already avoid; `uui_table_source_row()`
  converts the answer back. And **`uui_table_set_rows()` must NOT reset
  the prefix**: Task Manager calls it on every refresh, so a resetting
  version drops the second letter of anything typed across a tick.
- **A WIDGET THAT TAKES KEYS STILL GETS NONE UNTIL THE APP ROUTES
  THEM.** `uapp_window.c`'s `top_key()` offers a key to `uapp_desc.focus` and then to
  `uapp_desc.on_key`; an app declaring NEITHER -- as Task Manager did
  from the day it was written -- reaches no widget's `key` op at all,
  and nothing says so. Its table's arrows, Home/End, paging and
  type-ahead were dead for months behind a suite that drives every
  check by mouse. Two ways to fix it and the choice is real: a
  `uapp_desc.focus` ring is the toolkit's own idiom and gives Tab
  between controls, and every widget that accepts focus draws an
  indicator now (see the entry below), so a Tab stop is visible;
  forwarding from `on_key` to the one widget that wants keys is what
  the File Manager does and what Task Manager now does, and is still
  the simpler answer for an app with exactly one key-taking widget. **The general check: when
  a widget gains a key handler, grep for the app's routing** -- the same
  shape as CLAUDE.md's rule about a slot that is present and read by
  nobody.
- **A FOCUS INDICATOR IS `uui_focus_ring()`, IN THE THEME'S ACCENT, AND
  THE WIDGET PASSES THE RECT.** Every widget that accepts keyboard focus
  draws one: a 1px ring in `UTHEME_ACCENT`, through the one helper in
  `uui_primitives.c`. Before it there were three geometries and a
  hover-derived tint between four widgets, and seven more that took keys
  and drew nothing at all -- so Tab moved an invisible cursor and the
  first thing typed went somewhere the user did not choose. Four things
  to know.

  **The ACCENT, not a wash of the control's own colour.** Focus and
  hover answer different questions -- "where will my typing go" against
  "what is under the pointer" -- and a shared visual vocabulary makes
  neither legible; `utheme.h` has named `accent` as the focus role since
  it was written. GTK, Qt and Windows all draw focus in the accent, and
  the File Manager had independently outlined its active pane in
  `UTHEME_ACCENT` already.

  **The CALLER passes the rect, because only the widget knows its own
  shape.** A list rings the focused ROW, a slider rings its thumb, a
  spinbox rings the whole control including its steppers (Up/Down are
  the spinbox's keys, not the field's). A ring the focus manager drew
  from `bounds` would be a 300px box round a table.

  **A ROW WIDGET FALLS BACK TO THE BOX** when the selection is scrolled
  out of view or there is none. An indicator that vanishes with the
  selection is the bug this exists to remove, and a widget can hold
  focus with nothing selected.

  **A SELECTION IS NOT AN INDICATOR**, which `uui_listbox` assumed for a
  long time in a comment: a selected row looks identical whether or not
  the list is the control answering the arrows, so two lists side by
  side say nothing about which one is listening.

  Tested at the widget level by `tools/hostchecks/uitest/focusring_uitest.c` (all eleven,
  off-screen, each asserted BOTH ways -- absent unfocused, present
  focused, since a one-sided check passes on a control that rings itself
  unconditionally) and on-screen by `uidemo_test.py`. **Its
  load-bearing checks are the ROW ones**: a ring round the box and a
  ring on the row both put accent pixels on the surface, and only the
  height tells them apart.

- **A SETTING WHOSE CHOICES ARE DATA NAMES THEM ITSELF:
  `choice_label`, or `choice_file` when the data IS a file.**
  `/etc/settings.d`'s `Choice.<value>=` lines cover a list a file's
  author can see; they cannot cover one that is COMPUTED (the keyboard
  layouts from a directory) without regenerating the file whenever the
  data changes. `choice_file` is the third form: the registry reads the
  named file's lines, first comma-separated field the value and last the
  label, and knows nothing else about them -- which is how the timezone
  dropdown survived the city database leaving ring 0.
  Three sources, most specific first: `/etc/settings.d`, then
  `choice_label`, then the value itself -- so a client draws the ABI's
  `label` unconditionally and never decides, and an installation can
  still rename one choice. The VALUE stays the identity: `losangeles` is
  what is typed, matched and stored, and nothing parses a display name
  back. See `docs/decisions.md`.

## `windows[]` IS ACTIVATION ORDER; WHAT IS ON TOP COMES FROM `wm_stacking()`.

Since Always on Top (`docs/decisions/gui-compositor.md`, "Always on Top is a
stacking layer"), the window table's last toplevel is the FOCUSED window
but not necessarily the topmost one. **A loop that asks "what is drawn
over what" or "what is under the pointer" walks `wm_stacking()`**
(`const int *z = wm_stacking(0); for (k = window_count - 1; ...) i =
z[k];`), and one that asks "which window is active" -- focus, the key
target, the taskbar, a screenshot's "focused window" -- keeps `windows[]`.
A new loop written the old way is wrong only while something is pinned,
which is why no test without a pinned window catches it.
`tools/tests/gui/above_test.py` pins one. **An owned dialog is the other
case** (2026-11-03): `wm_stacking()` puts each one straight over its
owner, so a click into the owner makes it the focused window -- last in
`windows[]` -- while its dialog stays drawn, and hit, above it.

## A GLOBAL SHORTCUT IS THE COMPOSITOR'S, AND SUPER IS NOW A MODIFIER.

Bindings are registry settings under the `shortcuts` namespace
(`userland/libs/base/ushortcut_actions.c` holds the action table, which the
compositor reads too). `userland/apps/system/toywm/wm_shortcut.c` matches every key
before routing, so **no app can shadow one** -- the same rule Alt+F4 has
always followed, and the reason a Wayland client cannot grab a key.

- **`KEY_SUPER` IS NO LONGER IN THE BYTE STREAM.** It is a modifier
  (`KEY_MOD_SUPER`) and reaches the compositor as a TRANSITION. "Super
  alone opens the Start menu" is the compositor's policy and fires on the
  RELEASE, only when nothing was pressed in between.
- **THE COMMAND IN THE ACTION TABLE MUST MATCH `data/wm/applications/`,
  AND NOTHING CHECKS IT AT BUILD TIME.** Two of the first four were
  wrong; the symptom is `pid -1` in the log and no window.
  `tools/tests/gui/shortcut_test.py` compares the lists.
- **Ctrl WITH A NON-LETTER ARRIVES AS THE KEY PLUS `KEY_MOD_CTRL`**
  (it used to be dropped by the driver). Ctrl+letter still folds to a
  control code before anyone sees it, which `keycombo_matches()` undoes
  -- do not re-derive that anywhere else.
- **A CONTROL THAT RECORDS A SHORTCUT MUST HOLD
  `uapp_inhibit_shortcuts()`** while it listens, or the compositor spends
  the very keys it is waiting for. It lapses on focus loss by design.

## DIAGNOSTICS ARE A NAMED REGISTRY: THE COMPOSITOR IS THE PROVIDER `gui`

The window manager's whole `gui` vocabulary -- `state`, `windows`,
`compositor`, `taskbar`, `probe`, the input verbs -- reaches it from
either ring: `gui <sub>` and `diag gui <sub>` at the serial console,
`/bin/guictl <sub>` from ring 3. Neither parses anything, so a
subcommand added to `userland/apps/system/toywm/wm_debug.c` works everywhere the day it
lands.

**THE ENDPOINT IS A NAME, NOT THE COMPOSITOR.** This was
`WIN_REQ_DEBUG_*` on the window protocol, hardwired to whoever held the
compositor role. It is `SYS_DIAG` over `abi/diag_abi.h` now, and the
kernel holds a table of named providers: a service CLAIMS a name, and
`diag` with no arguments lists what is registered. The compositor is one
provider called `gui`; a service with no window is reachable the same
way. See `docs/decisions.md`.

**A PROVIDER IS WOKEN THROUGH ITS WAKEWORD.** The old path posted a
window event, which only a windowing client has. Every process has a
wakeword (`futex_note_ready`), which is what makes this general. The
compositor still POLLS once per frame rather than waiting on an event,
and that is deliberate: a client presents every frame, the event queue
is 32 deep and sheds the oldest, so a busy client used to flood the
diagnostic out of the queue and the console timed out forever while the
desktop drew perfectly. Polling costs one refused request per frame and
cannot be starved.

Four things to know before touching that path.

**A RING-3 CALLER IS NEVER MADE TO WAIT IN THE KERNEL.** The kernel
posts the command and returns `DIAG_F_PENDING` immediately; the caller
polls with `DIAG_MORE`. The serial console keeps its `sti; hlt` wait
because it is NOT a scheduled process -- `api/scheduler.h` says a
blocking syscall "MUST go through" `scheduler_block_current()` rather
than waiting in place with interrupts on, and "that was tried". Handing
a process the console's wait faults inside `isr_common`, measured, on
the first run.

**THE CHANNEL IS ONE SLOT, AND THE SECOND CALLER IS REFUSED.** The reply
buffer and the pending command are single -- fine with one client, not
with two. A command arriving mid-drain gets `-EBUSY`; the claim is
per-pid and LAPSES after three seconds, because a client killed between
its command and its last chunk would otherwise hold the channel until
reboot.

**`flags` IS AN OUT-PARAMETER EXCEPT ON THE REPLY, AND THAT COST A
FEATURE.** `diag_request()` clears `msg->flags` at entry, which is right
for every path but `DIAG_REPLY`, where the provider is telling the
kernel what its answer IS -- so the incoming flags are read BEFORE the
clear. When that was got wrong, `DIAG_F_UNKNOWN` was dropped and `gui
nosuchthing` printed NOTHING, looking exactly like a command with no
output; `DIAG_F_MORE` went with it, setting "reply ready" on the FIRST
chunk of a multi-chunk answer -- a race that had not been lost only
because the compositor sends its chunks back to back without yielding.

**A NAME NOBODY HOLDS AND A WEDGED PROVIDER ARE DIFFERENT FACTS.** The
console says which, and lists what IS registered, because "no answer"
otherwise reads as "not running" and sends the reader looking in the
wrong place.

## DAMAGING A RECT DOES NOT ASK FOR A FRAME -- `WM_REDRAW()` TOO, AND ONLY WHEN SOMETHING CHANGED

`wm_damage_rect()` accumulates a rectangle and nothing else. It does not
schedule a repaint, and `wm.c`'s frame loop only calls
`wm_render_frame()` when `redraw_pending` is set -- a plain mouse move
otherwise takes the CURSOR-ONLY path, which moves the sprite and
repaints no scene at all.

So **anything that changes what the screen should show must ask for a
frame**, not merely damage. Damage says WHERE to repaint; the ask says
WHETHER to. **The ask is `WM_REDRAW()`, never `redraw_pending = 1`**
(since 2026-10-28): it records its file and line, and a frame that ends
with no damage -- a FULL-SCREEN repaint -- is charged to every site that
asked for it. `gui frames` lists them, worst first.

**AND ASK ONLY WHEN SOMETHING CHANGED.** An ask with nothing damaged is
a full-screen frame of nothing. The first audit (2026-10-28) found every
click inside an app costing two -- the press and the release asked
unconditionally though a client draws its own press -- plus a held title
bar asking every pass whether the window moved or not, and a drag
between windows asking every pass. A site that may change nothing asks
`if (wm_damage_pending())`, or compares before it writes; a state change
DAMAGES its own rects where it happens (focus changes damage both title
bars and the taskbar in `wm_focus_sync()`). After a change to the loop,
run `damage_sweep.py --random` and read `gui frames`: on a fresh guest
the first audit's walk ended at 1 full-screen frame in about 500.

**The failure is silent and looks like slowness, not breakage.** A
change that only damages appears on the next frame something ELSE asks
for -- and on an idle desktop that is the tray clock, once a second. The
Start menu's hover highlight sat like that: the cursor moved smoothly on
the cheap path while the highlight arrived up to a second later, which
reads as "laggy", not as "broken", and no settled screenshot can see it
because settling outlasts the clock.

**Verify it by counting frames, never by looking.** `gui state` reports
`scene repaints` -- `wm_render_frame()` calls, excluding the cursor-only
path -- so a test can ask "did that input repaint anything?" without
pixels. `tools/tests/gui/hover_test.py` is the guard, and it asserts BOTH
directions: eight hover changes must repaint, and eight moves over
nothing must not. Without the second half, a WM that repainted on every
move would pass.

**The regression to learn from**: e960ad3 moved every overlay's hover
into one table (`wm_overlay.c`) so that no popup could be forgotten --
and dropped the `redraw_pending = 1` the per-overlay code had carried,
while fixing this exact symptom on the volume flyout. `wm_overlay_hover()`
RETURNS whether the hover changed; the call site ignored it.


**AND THE INVERSE: `redraw_pending` WITHOUT DAMAGE IS A FULL REPAINT
ONLY IN A QUIET FRAME.** The full-screen fallback fires when the damage
box is EMPTY; a client presenting a frame (Shapes, every tick) has
already declared its rect in the same iteration, so the render is
clipped to that rect and a state change elsewhere is never painted --
or never un-painted, which is a close button stuck red on a window
nobody points at. It presented on every flipping display and under
KVM, where presents are frequent, and mostly not on `-vga std` under
TCG, where the race is usually lost. A state change that knows its
rect DAMAGES it (`wm_damage_rect()`) and sets the flag; the title-bar
buttons' hover and press do now (`damage_title_buttons()`), as the
tray and Start menu always did. `tools/tests/gui/hover_test.py`'s animating-
window check is the regression, and it discriminates on `--vga
virtio`. The audit of bare asks beside a possible client present is
`gui frames` (above).

## THE COMPOSITOR SLEEPS BETWEEN FRAMES, AND TWO THINGS MUST DEFEAT THE WAIT.

`wm.c`'s frame loop no longer calls `sys_yield()` -- that returned
immediately, so an idle desktop ran a full frame's polling every tick.
It waits on `sys_wait_ready()` now, with a deadline of whichever is
nearer: the earliest armed client timer (`wm_client_next_timer_due()`),
or `WM_IDLE_WAIT_MS`.

**`WM_IDLE_WAIT_MS` is the cadence of everything nobody sends an event
for** -- the tray clock, the client pings, the `/etc` generation polls,
the Start-menu click flash, reaping a launched process. 100 ms, because
none of that is animation: the clock renders whole seconds and a
generation poll is one integer compare. Anything that IS animation
arrives as input or as a client timer, and the wait is clamped to it.

**TWO THINGS MUST MAKE THE WAIT ZERO, and the kernel can see neither.**
Injected input from the debug console (`gui click`, `gui drag`) lives in
ring-3 memory, so pushing to it wakes nobody -- and the loop consumes
ONE per iteration on purpose, so a press would block with its release
still queued and every GUI tool would hang. `wm_debug_work_pending()` is
the guard. And a repaint already owed should not wait, which is also
what keeps the first frame prompt -- **since 2026-10-28 no LONGER than
one refresh after the last frame**: an owed frame waits until then and
folds in everything that arrived meanwhile (`wm.c`, "FRAMES ARE PACED TO
THE REFRESH"), so a burst of input costs one frame per refresh, not one
per event. The first change after a quiet moment still goes at once.
**Where the display says where the beam is (QUERY_VBLANK -- Intel, not
QEMU) each frame instead STARTS JUST BEFORE ITS VBLANK** (since
2026-10-31): the next vblank less the cost of the last 16 frames and a
2 ms margin. `gui pacing refresh` and `off` put the older behaviours
back for a comparison; `tools/bench/vblank_pacing.py` makes it on hardware.

The corollary for anything added to the loop: **work that must happen on
a cadence is now bounded by that wait, not by the tick.** A new poll
needing to be faster than 100 ms has to say so -- by clamping the
deadline the way the client timers do, not by assuming the loop spins.

**Measured, host CPU over 30 s untouched, three samples each: 0.76 s ->
0.57 s, about a quarter.** The GUEST cannot see it -- `ps` reports the
same CPU seconds and only the STATE moves, `ready` to `block(event)`.
`tools/bench/idle_cpu.py` is the instrument, and only its DIFFERENCES mean
anything.

## A WINDOW'S SIZE BELONGS TO ITS BUFFER, AND THE COMPOSITOR ADOPTS IT ON THE PRESENT.

A client owns its pixels, so a resize is a proposal it answers
(`WIN_EV_RESIZE` out, `WIN_REQ_RESIZE` back). The question this rule
settles is WHEN the window changes size, and the obvious answer is
wrong: adopting at the ACK puts the chrome around a buffer with nothing
in it yet, and the compositor paints a freshly zeroed window until the
client repaints. That measured **100-240 ms of solid black** on Image
Viewer under TCG -- two whole frames -- and reads as the window
flashing.

So the size travels with the pixels:

- **A resize rebuilds only the BACK buffer.** The front still holds the
  last finished frame at the size it was drawn at, and the compositor
  keeps showing it for the whole round trip.
- **`WIN_EV_CLIENT_PRESENT` carries the front buffer's own w/h**
  (`WIN_PRESENT_SIZE`), and the WM adopts THERE. It never has to guess
  whether a frame was drawn before or after the resize it proposed.
- **The buffer left at the old size is rebuilt inside the next
  present**, where the pixels it holds have just stopped being needed.
  A failure there means NO FLIP -- the compositor keeps the frame it has
  and the next present retries -- rather than handing the client a
  buffer it would overrun.
- **AND "REBUILT" IS DECIDED BY THE DIMENSIONS, NEVER BY THE LENGTH.**
  A buffer is page-rounded, so a one-pixel resize usually leaves the
  rounded byte count identical -- and Toykit's `buf_ensure()` compared
  lengths, so it read a real resize as "already the right size" and did
  not replace the object. That is still the rule: compare w and h.
  **The consequence it used to have is designed out** -- there was a
  second record of every buffer's size, in the kernel, that the client
  had to keep in step with `WIN_REQ_BUFFER`, and skipping the update
  left a frame drawn at one stride and composited at another (a window
  sheared one pixel per row, permanently). The frame carries its own
  size now, so the only thing that can still shear a window is a present
  that lies about it. `tools/tests/gui/resize_stride_test.py` sweeps sixteen
  one-pixel resizes and asserts the composited size is the drawn one.
- **A SINGLE-BUFFERED window still flashes**, because it has nowhere to
  hide the change. That is the same degradation it already accepts for
  tearing.

This is Wayland's rule (a `wl_buffer` carries its dimensions; a surface
adopts them at commit). X11's server-resizes-then-app-repaints is the
shape that flickers, and is what this used to be.

**A resize is INTERACTIVE, and the pacing is one proposal in flight.**
The window follows the pointer during the drag, as on Windows and in
KDE -- there is no rubber-band outline any more. What keeps that from
drowning a slow app is that the next proposal goes out when the client
ACKS the previous one (`wm_input.c`'s `resize_pump()`), so the client
sets the pace; an unanswered proposal times out after half a second,
because ignoring one is legal and a client that does must not take the
grip with it.

**WHETHER IT IS INTERACTIVE IS A COUNT, NOT A SCREENSHOT.** Injected
input drains as fast as the WM iterates, so a scripted drag is over in
~150 ms whatever step count it asks for and any size polled during it is
luck. `gui state` reports `resizes_asked`; a WM that only asked on
release moves it by exactly one per drag. The other half -- that nothing
goes black -- needs a client slow enough to repaint that the gap is
visible, which is why it is checked in `imgview_test.py` and not in
`uapp_test.py` (winclient repaints instantly, and the check passes there
with the bug present).

## A DRAG'S APPEARANCE IS A SETTING, AND `auto` LEARNS RATHER THAN GUESSES.

`desktop.resize_mode` (`auto` | `live` | `outline`, default `auto`) and
`desktop.move_mode` (`live` | `outline`, default `live`), declared by
their files in `/etc/settings.d`, persisted to `/etc/desktop.conf`,
read by the WM when a drag BEGINS -- one syscall per drag, so there is
no poll and no generation tracking.

Windows has had this switch since XP (`SPI_SETDRAGFULLWINDOWS`, "Show
window contents while dragging") and KDE DELETED its version in Plasma
5, on the grounds that a compositor makes live dragging always
affordable. KWin is right about KWin, whose clients redraw in
milliseconds. It is wrong here, because a resize is a round trip to a
client that may be rescaling a JPEG: Image Viewer measures 200-300 ms to
become a size it was asked for under TCG, against Terminal's 20-30 ms.

**`auto` IS THE THIRD CHOICE NEITHER SYSTEM OFFERS, and it works by
REMEMBERING.** The WM already times each proposal against the PRESENT
that adopts it, so `struct window.resize_lag_ms` is free; a window
measured over 100 ms (Nielsen's "instantaneous" threshold) is outlined
from the first pixel of its NEXT drag. Three things follow:

- **The first drag of a never-measured window is live, and that is
  correct** -- there is nothing to judge it on, and `auto` will not
  guess from the app's name or its size.
- **A mid-drag fallback exists too**, for the long human drag where the
  measurement arrives while the button is still down. One strike and no
  way back within that drag: a window alternating between following the
  pointer and being an outline is worse than either.
- **It self-corrects in both directions**, because even an outlined
  drag measures its one resize on release.

**MOVING HAS NO `auto`, deliberately.** The WM owns a window's position
and moves it with no client involved, so a move cannot fall behind and
a third choice would be one that never happens. The outline is offered
for moving because some people want it, not because anything is slow.

**PACE ON THE PRESENT, NOT THE ACK, AND CLEAR ON ANY PRESENT.** A client
acks a proposal from inside its event handler and draws afterwards, so
the ack times a syscall and the present times what the user waits for --
pacing on the ack sends proposals a slow client will never draw, and
measuring it reports every client as fast. Two traps came out of
getting that right: a proposal for the size the window ALREADY IS
produces a present that changes nothing (the press beginning a drag is
a motion with a zero delta, so it is the first thing a drag asks for),
and a rule that waited for a CHANGED size then waited forever with the
rest of the drag queued behind it. So: never propose the current size,
and let any present clear the in-flight slot while only a size-changing
one feeds the measurement.

**THE COUNTS AND THE NUMBER ARE IN `gui state`** -- `resizes_asked`,
`resize_paint`/`move_paint` (what the last drag actually SHOWED, which
is the only place `auto`'s decision is visible), and `resize_lag_ms`.
A test asserts on those, because a scripted drag is over in ~150 ms and
nothing about a drag can be watched.

## THERE IS AN ON-SCREEN KEYBOARD, IT IS A WM OVERLAY, AND IT ENCODES KEYS THE WAY THE PHYSICAL ONE DOES

`userland/apps/system/toywm/osk.c`: a panel of keycaps above the taskbar, toggled by a
tray item, that types into the focused client. It exists because a
machine can have a working pointer and no usable keyboard, which is not
hypothetical here.

**AN OVERLAY, NOT AN APP, AND THAT IS THE WHOLE DESIGN.** GNOME's OSK is
part of gnome-shell; Windows ships `osk.exe` as an app using `SendInput`
with `WS_EX_NOACTIVATE`; KDE uses maliit over Wayland's
`input-method-v1`. Being an overlay buys two things at once: an overlay
is not a window, so a keycap click cannot take focus from the window
being typed into, and the keystroke is a direct `wm_client_send_key()`
call, so no ring-3 program gains the ability to type into another one --
the hole X11's XTEST leaves open and `virtual-keyboard-v1` was written
to close. The cost is that the compositor contains a keyboard; see
`docs/decisions.md`.

Four things to know before editing it:

- **IT ENCODES KEYS THE WAY `keyboard.c` DOES FOR A WINDOW, and every
  branch fails SILENTLY if it does not.** Ctrl-C is the control code
  `0x03`, not `'c'` with `KEY_MOD_CTRL` -- `api/keyboard.h` tells an app
  not to test that bit for a letter, so the naive version reaches the
  Terminal and does nothing at all. Alt-B is `'b'` with `KEY_MOD_ALT`,
  one keystroke (the Terminal adds the ESC its pty wants), and Ctrl with
  a non-letter is the key with `KEY_MOD_CTRL`.
- **IT TYPES THE CONFIGURED LAYOUT WITH THE KERNEL'S OWN TRANSLATOR**,
  `kernel/lib/keyboard_layout.c` compiled into ring 3, and draws through
  `uui_keymap`'s typing board from the snapshot that loaded it
  (`base/ukeymap.h`) -- so a cap cannot show one character and type
  another, and dead keys compose exactly as the physical keyboard's do.
  Never give it a table of its own. It reloads when the settings
  generation moves.
- **THE MODIFIERS ARE STICKY**, armed by a click and consumed by the
  next ordinary key, because one pointer cannot hold Ctrl and click C.
  An armed modifier draws in the ACCENT rather than as hovered --
  selection outranks hover.
- **ITS OVERLAY ROW HAS NO `close` OP**, which is what stops another
  popup dismissing it (`wm_overlay.h`): a keyboard has to survive the
  click that puts the caret in the field it is typing into. It is LAST
  in the table, so a menu overlapping it takes the click and paints on
  top.

**Test it through the filesystem, not through pixels.**
`tools/tests/gui/osk_test.py` types `mkdir /<name>` into the Terminal and asks the
shell whether the directory exists -- one assertion covering the keycap
hit-test, `wm_client_send_key()`, the client, the line editor and the
disk. Ink rising in a Notepad window is the "it responds, therefore it
works" trap: a blinking caret moves those pixels too. And **warp the
cursor rather than clicking open-loop** -- the WM accelerates an
injected delta, so `click_at()` alone misses a 42x40 tray item and reads
as a dead control.

**`gui osk` and `gui osk key <cap>` report the panel, the tray item and
any keycap's box**, so a test never derives a cap's position; the caps
are named (`Space`, `Left`, `Enter`) partly for that reason, since a cap
labelled `" "` cannot be passed as a console token. A character cap is
found by its BASE character (`q`, `/`) or, for one that is not ASCII,
`kc<keycode>` (`kc13`, Finnish's dead acute); `--json` adds the layout
the bar names and a pending dead key.

- **THE TERMINAL'S SCROLLBAR IS THE TOOLKIT'S, THIN AT REST IN THE MARGIN,
  AND THE GRID DOES NOT NARROW FOR IT.** `uui_sbar` (the convention "A
  SCROLLING VIEW EMBEDS `uui_sbar`"): a 3 px thumb at rest on the strip's
  far edge, inside the right margin over no text; under the pointer or a
  drag it widens OVER the last column; drawn only when there is
  scrollback. The one place a bar floats rather than reserving its strip
  (the maintainer's call, 2026-10-10: a column of text is worth more than
  a strip that is empty at rest). **`TERM_MARGIN` must stay wider than
  the resting thumb and its 2 px inset**, or the thumb lands on text.
  **`size_changed()` and `default_size()` both leave the bar out** --
  they are inverses, and a bar counted in only one of them is a window
  that opens a column narrower than it asked for. `bar_rect()` is the
  full bar, the hover zone and the one geometry draw, hit-test and drag
  all use.

  Two things follow. **`sb_view` counts from the BOTTOM** and the bar
  from the top, so `term_sbar()` converts once (`sb_count - sb_view`) and
  every caller reads `g_sb.top` back through the same subtraction. **The
  colours are the page's own** -- the groove a step from the background
  toward the text -- so the bar follows any scheme rather than one dark
  pair; and it is placed in the UI face, since its width is read from the
  face selected.

- **A MOTION WITH NO BUTTON HELD IS IGNORED, NOT TREATED AS A RELEASE.**
  The convention above says to test the `buttons` mask on a drag, and it
  is right that a button-up motion must not move anything. ENDING the
  drag on one is a different act and is wrong: the compositor sends
  exactly such a motion immediately after every press -- a leave at
  `(-1, -1)` telling the window it is no longer hovered, because
  `wm_update_content_hover()` suppresses hover the moment anything is
  pressed. A handler that ends its drag there discards every real motion
  that follows, and the symptom is a selection that never grows past
  zero bytes with the press and the release both arriving correctly.
  `on_release` is what ends a drag.

- **A SELECTION IS ANCHORED IN THE BUFFER, NOT ON THE SCREEN.** The
  Terminal's selection points are lines in a VIRTUAL buffer -- scrollback
  then screen, so view row `r` is line `sb_count - sb_view + r` whichever
  half it comes from -- which is what keeps an anchor on the text it was
  put on when the view scrolls during a drag. It is DROPPED when the text
  moves under it (`vt_scroll()`, a screen clear) rather than tracked
  through, because this scrollback is a ring of evicted rows and carries
  no line identity to follow; Konsole keeps it and has one.

  **COPY-ON-SELECT is on**, which is X11's PRIMARY habit and a Konsole
  option. There is one clipboard here, so releasing a drag does overwrite
  what was last copied -- deliberate, because a terminal selection is
  made in order to be pasted essentially always. **`Ctrl+Shift+C`, never
  `Ctrl+C`**: `0x03` is INTR and has to reach the shell.

- **A ROW-COUNT CHANGE SCROLLS THE GRID; IT DOES NOT JUST CLAMP THE
  CURSOR.** Shrinking pushes the rows the cursor would fall past off the
  TOP into scrollback, exactly as if the program had printed them, and
  growing pulls them back out -- xterm's semantics, shared by Konsole and
  VTE, and the property that makes shrink-then-grow a ROUND TRIP.

  Clamping alone is what this did, and it fails in two visible ways:
  shrinking drops the cursor onto text that did not move, so the prompt
  lands in the middle of old output; and growing leaves it stranded
  there with blank rows below, because nothing ever moves it back. The
  second is the one that gets reported -- "resize it smaller then larger
  and the prompt keeps the small window's position".

  **THE WHOLE GRID MOVES BY THE SAME AMOUNT, and that is what keeps the
  program on the other end correct.** A shell records how many rows
  below its prompt the caret sits; a uniform shift preserves that
  offset, so its own repaint still erases the right rows. A reflow that
  moved rows by different amounts would not.

  **The alternate screen is exempt**: it has no scrollback to scroll
  into, and a full-screen program owns every row and redraws them all
  when it hears the size changed.

- **A FULL-SCREEN PROGRAM MUST HANDLE SIGWINCH, AND ASKING ONCE AT
  STARTUP IS NOT ENOUGH.** `upager.c` read its terminal's size before
  its key loop and then blocked in a read forever, so `doc` and `less`
  in a resized window went on drawing the old page at the old width with
  no way to notice -- and a keypress afterwards did not recover it
  either, because the repaint was gated on the scroll position having
  MOVED. A resize handler has to re-ask the size, re-size any buffer
  derived from it, clamp the position to the new bottom, AND defeat that
  cache.

  The handler sets a flag and nothing else (async-signal-safety), the
  action is installed with `sys_sigaction` and NO `SA_RESTART` -- the
  interruption is the message, and `sys_signal()` would restart the read
  and swallow it -- and EINTR from that read is a resize, not the
  terminal going away. Treating it as the latter closes the pager on
  every window drag.

  **AND RE-PAGING IS NOT RE-WRAPPING.** The pager owns the page; it does
  not own the wrapping, which belongs to whoever RENDERED the text at
  whatever width the terminal was when they asked. The signal pair --
  the kernel raising SIGWINCH on the foreground group (d50fa0c) and the
  pager handling it (f42eadf6) -- delivers the resize and stops there,
  which is worth knowing because "we built a signal for that" is the
  natural reason to assume the whole problem was solved. So `doc` in a widened
  window still showed 62-column paragraphs with the rest of the window
  empty, while every row count and percentage was correct.
  `upager_run_src()` takes a `struct upager_source` for that: a callback
  the pager asks for the text again at the new width, whose buffer stays
  the CALLER's. A caller that pages bytes it merely read (`less`)
  supplies none. The index has to be rebuilt with the text, and sized to
  it -- a narrower width wraps into more lines than the old array holds.

- **A WINDOW IS RESIZED IN A TEST BY `gui resize W H`, NEVER BY
  DRAGGING THE GRIP.** The grip needs a real pointer the compositor
  tracks across frames; injected input is not one, and neither is a
  warped-cursor drag, because the frame drag is the WM's own and not a
  client's. A check that dragged it reported the window as the same size
  before and after and still passed both its assertions -- the exact
  "it responds is not it happened" shape. The command routes through the
  same `resize_ask()` the grip does, so it drives the real path
  (propose, the client answers, adopt) rather than a second one.

## A POPUP OPENED FROM ANOTHER OVERLAY NAMES IT AS ITS PARENT, AND `close_others()` SPARES BOTH

`wm_overlay_set_parent(name)` before opening the child; the child clears
it when it closes. That is Wayland's popup chain -- an `xdg_popup` does
not dismiss the surface it hangs off -- and it is what keeps the Start
menu up while the right-click menu for one of its rows is open, as
Windows does. The table order already supported it: `context` sits
before `start`, so the child takes the click and is painted last.

**A PARENT DOES NOT HOVER WHILE ITS CHILD IS UP.** The popup is drawn
over it, so a row lighting up under the menu belongs to neither -- the
Start menu went on tracking the pointer and highlighted whichever of its
rows the context menu happened to cover. `wm_overlay_hover()` hovers the
parent at a point that is on nothing, which also DROPS the row it was
holding rather than freezing the last one lit. Only a PIXEL sees this:
the highlight is not a state any overlay reports.

**A LAUNCHING VERB STILL DISMISSES THE PARENT.** `ctx_open_app()` closes
the Start menu itself, because opening a window is what closes Start
everywhere else; "Add to desktop" deliberately does not, so you can do
another. **And the child MUST clear the parent on BOTH its close paths**
-- `context_menu_close()` and the commit inside
`context_menu_handle_click()` -- or the next `close_others()` spares an
overlay nobody meant to keep.

## ONE OVERLAY HEARS THE POINTER: THE TOPMOST OPEN ONE UNDER IT, AND A PRESS STAYS WITH THE ONE IT BEGAN ON

Every row's `hover_at` and `update_press` is called each tick, so an
overlay drawn over another overlay's controls used to light AND press
both -- the login screen's Keyboard list, opened over its people, lit
the person under a row and a click on the row also chose that person.
`wm_overlay.c` decides it now, not each overlay: `pointer_owner()` is the
first open row (table order, topmost first) whose `contains`/`rect` holds
the point (no rect: the whole screen; the tooltip and a passive rect-less
row never), and every open row UNDER it is hovered at (-1,-1), as a
parent under its child already was. That is Wayland's pointer focus.
**The press is the IMPLICIT GRAB**: `wm_overlay_click()` records the
owner BEFORE the handlers run (a list that closes on the press no longer
covers the point a tick later), and until the release the other OPEN rows'
`update_press` sees (-1,-1). A press that began on no overlay stays
everyone's, so a menu opened by it may still track the held button.

**A NEW POPUP OVER ANOTHER OVERLAY'S CONTROLS IS TESTED FOR IT**: the
control under it lit with the popup shut (so "not lit" means something),
not lit with the pointer on the popup, and a click on the popup acting
on nothing beneath. The worked example is `users_page_test`'s
`keyboard_over_people()`; an overlay's own lit state goes into its `gui`
debug JSON (`gui login`'s `hot`) for it.

## A SELECTION CHANGE MUST DAMAGE THE RECTS IT CHANGED, NOT JUST SET `redraw_pending`

`redraw_pending` with no damage repaints everything only in a QUIET
frame, and the taskbar clock is damaging one most seconds -- so a
deselected desktop icon kept its highlight PAINTED while
`gui icons --json` said it was not selected. Clicking icons in turn
looked exactly like Ctrl+click accumulating a selection, and no
assertion on the app's own answer could see it: the report was right
the whole time. `desktop_handle_click()` snapshots the selection and
damages every icon whose state moved.

**THE TEST FOR THIS CLASS IS A PIXEL, NOT A REPORT.** `icons_test.py`
asserts both halves and the pixel half is the one that reddens -- its
positive control leaves the JSON check green.

## A DRAG BETWEEN WINDOWS IS BROKERED BY THE COMPOSITOR, AND ITS PAYLOAD RIDES A SLOT BESIDE THE CLIPBOARD

`userland/apps/system/toywm/wm_dnd.c`. A client's toolkit drag cannot see past its
window, so when one starts the client says `WIN_REQ_DRAG_START`
(having put the files in the clipboard page's DRAG SLOT,
`uclip_drag_begin/add/commit`), and the compositor offers the drag to
whatever the held pointer is over that is not the source:
`WIN_EV_DRAG_OVER` while it hovers, `DRAG_LEAVE` when it moves on,
`DROP` on the release. In the receiving client `uapp` turns those into
the router's `uui_router_extern_over/leave/drop`, so a widget's
`drag_over`/`drop` ops serve a drag from anywhere -- the File Manager's
panes and tree accept a drop from the desktop with no code of their
own beyond `do_drop_extern()`, which reads the slot. The desktop is a
target (files land in `/home/user/Desktop`, Ctrl copies) and a source (a file
icon dragged onto a window; the icon stays in its cell when a window
took the drop). Wayland's `wl_data_device` is this shape; X11's XDND
made the two windows talk directly, which every compositor since has
undone.

**THE SLOT IS SEPARATE FROM THE CLIPBOARD AND IS NOT CLEARED ON THE
RELEASE.** Separate, because a drag must not clobber what was copied
(`XdndSelection` and Wayland's data source are separate for the same
reason). Not cleared, because the DROP reaches its target as an event
after the source's release: the first version cleared it on the
release and the pane accepted mid-drag and then moved nothing. The
next drag's begin overwrites it, and nothing reads it between drags.

The source keeps its own session throughout: it still gets
`MOUSE_MOVE`/`MOUSE_UP` with the button held, so a drop back in its own
window is its own toolkit's, and a drop elsewhere reaches it as a
release nothing accepted while the file has moved anyway. Outside the
source the compositor draws the ghost (a count), since a client's ghost
stops at its window edge.

## A RESIZE EDGE IS A `WM_EDGE_*` MASK, AND THE TITLE BAR'S TOP STRIP IS PART OF IT

`wm_find_resize_zone()` returns a mask, not a pair of bools, and a
corner is two bits rather than a ninth case -- Wayland's
`xdg_toplevel.resize_edge` shape. Three things that bite:

- **The edge test must run BEFORE the title-bar test.** The top edge IS
  the title bar on every window here, so refusing the whole bar (which
  is what the code did until 2026-09-16) makes the top edge and both
  top corners unreachable while looking like a deliberate exclusion.
- **The opposite edge is the anchor, so LEFT and TOP clamp the ORIGIN,
  not the extent.** A left drag at the minimum width must stop moving
  `x`; clamping `w` instead walks the window sideways at a constant
  size. The four edges clamp four different quantities on purpose.
- **MOST OF THE BORDER IS OUTSIDE THE WINDOW** -- `RESIZE_OUTSIDE` 8
  against `RESIZE_INSIDE` 2. The inside is expensive (the top edge lies
  over the title bar; at 8 the corner ate 16 rows of a 23-row bar and
  showed a diagonal at its midpoint) and the outside is free. Two
  guards make the band safe: a non-resizable window projects none, and
  a window owns everything genuinely inside it, so a lower window's
  band cannot reach through one in front.
- **Anything that hit-tests a resize edge must CALL this function.**
  `wm_debug.c` open-coded the same two comparisons and so reported the
  old zones for a day; `wm_render.c` asks it every frame for the cursor.
  A second copy of the test is a second thing to forget.

**And a test that drags edges must reset the window between cases.** A
window dragged into the screen corner cannot grow further up or left,
and the clamps correctly refuse -- which reads as five broken
directions. `tools/tests/gui/resize_edges_test.py` resets, and asserts the reset
worked, so a fixture failure says so instead of blaming the WM.

## A MAXIMIZED WINDOW'S CAPTION BUTTONS REACH THE SCREEN EDGE, AND ONE `title_btn_at()` HIT-TESTS THEM

`title_buttons()` is where the buttons are DRAWN; `title_btn_at()` is
where they are HIT, and the two differ on a maximized window: all three
reach up to the top row and close reaches the right column, so a flick
into the top-right corner closes it (Fitts -- Windows and KWin do the
same). The drawing stays put; the corner pixels are the hairline's.
Hover, press, release and `gui probe` all call it -- a fifth caller
that re-derives the rects from `title_buttons()` gets the drawn ones and
a dead corner. `tools/tests/gui/caption_corner_test.py` clicks the corner with the
real pointer.

### A long alpha run is one span, not a loop of `ugfx_blend_pixel()`

`ugfx_blend_pixel()` re-checks the surface, the bounds and the clip and
re-marks damage on EVERY call, so a per-pixel loop pays that overhead
once per pixel. `ugfx_blend_hspan()` does the clipping and the damage
mark ONCE for a whole horizontal run, taking per-pixel coverage from an
array or one constant alpha for the run.

The drop shadows are why it exists. They walk a window's perimeter band
every frame a window is dragged, which is ~113,000 pixels for a large
window; moving the flat middle of each edge onto a constant-alpha span
and the varying left/right bands onto a coverage array made the shadow
**2.6x cheaper** (5.93 -> 2.28 ms per drag step, measured against a
shadows-off control that stayed within 2%).

Two things that made the decomposition exact, both worth knowing before
editing `wm_shadow.c`:

- **The skipped window interior IS the middle segment.** `ix0 == cx0`
  and `ix1 == cx1 + 1`, because the casting rect is offset only in y
  (`sx == x`), so an interior row simply omits its middle span instead
  of needing a second range test per pixel.
- **The straight edges' falloff is a LUT, and only the corners are a
  tile.** `fall_alpha()` divides; it now fills `tile.edge[]` once per
  (radius, alpha) change and the hot path is a lookup.

**`cov` is indexed from the UNCLIPPED `x`**, so clipping a run does not
shift its coverage -- pass the run's true origin, not the clipped one.

## AN OVERLAY ANSWERS WHERE IT IS; THE CORE DAMAGES IT

`struct wm_overlay`'s `rect` op (`userland/apps/system/toywm/wm_overlay.h`). An overlay
reports its rect and nothing else: **the core adds the shadow and the
rect it was LAST DRAWN at**, because those are the two things an
overlay that spells its own damage forgets.

Both were got wrong before it existed. The volume flyout called
`wm_damage_rect()` where every other shadowed popup called
`wm_damage_window_rect()`, and left a ghost of its shadow on close. And
when it grew a slider per audio stream it became the first overlay
whose SIZE changes -- anchored above the taskbar, so gaining a row
moves its TOP UP, and damaging only where it is now leaves the band it
vacated holding the old frame.

**`damage()` SHOULD BE ONE LINE**: `void volume_damage(void) {
wm_overlay_damage("volume"); }`. Keep a hand-written one only where the
damage is genuinely not one rect -- the context menu damages a rect per
open submenu and passes `rect = 0` (and lists each open level in
`wm_glass_frosted_rects()`, since it is glass). **AN OPEN OVERLAY NO
LONGER BUYS A FULL REPAINT**: one that appears without damaging its
rect simply does not appear. The modal confirm dialog has a `rect` and
a `contains` that answers yes everywhere -- modal for INPUT, one rect
for DAMAGE. **EVERY ROW SAYS WHEN IT COSTS A FULL FRAME** (`repaint`,
the last column): `WM_OVERLAY_REPAINT_ON_CLOSE` for one whose action
may change the scene undeclared (the context menu, the confirm dialog),
`WHILE_OPEN` for one that IS the screen (the Leave page), 0 for the
rest. **A CLOSE IS THE CORE'S**: `wm.c`'s render gate asks for the
frame while `wm_overlay_close_pending()` says so (not during a scanout
lease, when no frame is drawn and asking would spin), and
`wm_overlay_frame_begin()` damages the last drawn rect,
shadow included, of every overlay that closed since it was drawn --
whoever closed it -- so a close path neither damages nor sets
`redraw_pending`. Only the context menu, which has no `rect`,
damages its own levels, and a submenu closing under it its WINDOW rect
(`wm_damage_window_rect()`, never `wm_damage_rect()`).

**The core records the rect after it DRAWS each overlay**, so "where
was it" is bookkeeping nobody has to remember. `wm_render.c` already
did this for WINDOWS, comparing each one's last-rendered rect against
its current one, and its own comment called the overlay half "a
deliberately scoped first cut, not the final word". Weston spells the
same idea `weston_view_damage_below()`; wlroots' scene graph keeps each
node's last-rendered box for it.

## AN OVERLAY THAT REFRESHES ONLY WHILE OPEN GETS AN `on_open`, AND THE CORE FIRES IT

`struct wm_overlay`'s `on_open` op. The core compares every overlay's
`is_open()` against the last draw pass and calls the hook on the
transition, from INSIDE `wm_overlay_draw()` -- which is after input and
before drawing, so a click that opened the overlay is served in the
frame that click belongs to.

**THE PER-FRAME POLL IS NOT SOON ENOUGH, and the gap is not one frame's
worth of milliseconds.** `volume_poll_config()` and its peers run
BEFORE input, so the click that opens a panel is the last thing in that
frame and the correcting poll is the NEXT one -- and the compositor
idles between frames, so "next frame" is as long as that idle. Measured
on the test laptop: the volume flyout drew a slider for an audio stream
that had already ended, for 100-300 ms, reported three times as a
flash before it was instrumented.

**DO NOT PUT IT IN THE OVERLAY'S OWN OPEN PATH.** There is more than
one: a tray popup opens inside `tray_slider_click()`, not in its own
`*_open_now()` -- which turned out to have NO CALLERS, so the first
attempt at this fix was dead code that changed nothing anybody could
see. The core knows the transition; no overlay should have to.

NULL for the overlays polled every frame regardless, which is most of
them -- they are never more than a frame behind. It is for state an
overlay deliberately does NOT track while closed because reading it
costs something and nothing draws it.

**AND THE FIELD IS LAST IN THE STRUCT ON PURPOSE**: the table is
written with POSITIONAL initialisers, so a field added in the middle
shifts every row's later ops by one. Adding this before `close` moved
nine overlays' close op into it, and only
`-Wmissing-field-initializers` said so.

## THE COMPOSITOR'S CONFIG IS PUSHED; NOTHING ON THE FRAME PATH POLLS `sys_fs_generation()`

That counter moves on every write in the machine, so a poller keyed on
it re-read its configs every frame under any disk-heavy program -- and
each read queued for the one filesystem lock behind that program's disk
wait (0.6-1.7 s frames, measured). The WM's pollers compare a TOPIC
counter from `userland/apps/system/toywm/wm_watch.h` instead: `WM_TOPIC_SETTINGS` moves
on `WIN_EV_SETTING` (the registry's generation bump, pushed), the path
topics on `WIN_EV_FSWATCH` from a `SYS_FS_WATCH` on `/etc`,
`~/.config/effects`, `/usr/wm/applications` and `/home/user/Desktop`. A new
config poller picks a topic, or adds one with its path; it never reads
the fs generation. The watch is on a directory's DIRECT children, so a
file two levels down needs its own topic (that is why `~/.config/effects` is
separate from `/etc`). Hand edits are covered by the directory watch;
the registry's own writes arrive both ways, which is harmless.

## TRANSPARENCY IS GLASS THE COMPOSITOR PAINTS: A SURFACE'S GROUND GOES THROUGH `wm_glass_paint()`, FROSTED GLASS IS PART OF ITS RECT'S DAMAGE, AND A CLIENT ONLY MARKS WHERE ITS GLASS IS

`userland/apps/system/toywm/wm_glass.h` is the model; `docs/decisions/gui-drawing.md`
("Transparency is glass the compositor paints") has why.

- **A glass surface paints its ground with `wm_glass_paint(surface, ...)`,
  never a fill** -- it IS the fill when transparency is off -- and text
  resting straight on that ground passes `wm_glass_ink_bg()`'s answer as
  its `bg`, which is `UGFX_TRANSPARENT` on glass. A flat `bg` there
  blends each glyph's edge against a colour that is not on screen and
  leaves a halo. A lit row (hover, selection) is opaque and keeps its
  own colour.
- **FROSTED GLASS IS PART OF ITS RECT'S DAMAGE.** The blur of a pixel
  reads its neighbours, so `wm_render_frame()` grows the damage box over
  every rect `wm_glass_frosted_rects()` lists before the frame is drawn.
  A NEW frosted surface must be listed there, or a frame that repaints
  part of it blurs a previous frame's pixels; the damage verifier
  reports it, and `tools/tests/gui/glass_test.py` runs under it. Clear and
  Wallpaper glass are per-pixel and need nothing.
- **A CLIENT MARKS ITS GROUND AND NOTHING ELSE.** A popup opened with
  `UUI_POPUP_GLASS` (`WIN_POPUP_GLASS`) fills its ground with
  `colour | UUI_POPUP_GLASS_PX`; the compositor decides kind and opacity,
  and with transparency off shows the colour. Nothing else in such a
  surface may set a pixel's top byte -- every ugfx primitive writes it as
  zero, which is why the mark is free. Text on a marked ground is
  opaque, its edges blended against the tint, so a very low menu opacity
  shows a faint fringe around glyphs.
- **A GLASS SURFACE CASTS `wm_shadow_draw_hollow()`, never the plain
  shadow**, which shades under the body's own edges and shows through
  Clear glass as a dark outline. `glass_test.py` checks the floating
  taskbar's edges against its middle.
- **The blur cache is keyed by WHAT IS UNDER THE RECT, not by a guess
  at whether it changed** -- the scene is still repainted beneath a
  frosted rect every time, and a hash of it decides whether the last
  blur can be reused. Do not skip that repaint to save time; it is what
  makes the hash a measurement.

## A WINDOW OUT OF SIGHT IS TOLD: `WIN_EV_SUSPENDED`, AND AN APP THAT ANIMATES STOPS

- **The compositor sends `WIN_EV_SUSPENDED` (a = 1) when a window is
  minimized or the desktop goes behind a text VT, and a = 0 when it can
  be seen again** -- xdg_toplevel's `suspended` state. A state, sent on a
  change (`wm_client_update_suspended()` after every minimize, restore
  and VT switch), the latest re-sent when the inbox was full. A window
  under other windows is not suspended.
- **uapp keeps it (`uapp_suspended()`) and calls `on_suspend`**; an app
  that animates stops its frames there and keeps collecting data.

## A "FILE SAVED" CARD IS THE COMPOSITOR'S: `uapp_notice()` / `WIN_REQ_NOTICE`

- **A client that made a file and is about to go asks for a notice**
  (`uapp_notice(a, WIN_NOTICE_*, flags, path)`); the compositor draws
  the card beside its crash notices and acts on Open / Copy / Folder
  itself, so the card outlives the client. Its Save as cannot be the
  compositor's (a chooser is a client window): it spawns Screenshot
  with `--save-as PATH`. The path rides `text` in
  pieces (`WIN_NOTICE_PIECES_MAX`).
- **A new kind is a `WIN_NOTICE_*` and a branch in `crash_notice.c`**
  (title, thumbnail, actions) -- never a client-drawn window pretending
  to be a toast.

## A CAPTURE'S HIDDEN CLIENT IS ABSENT EVERYWHERE, AND `ushot` IS ONE PER PROCESS

- **`WIN_SHOT_NO_SELF` hides the asker's windows, its taskbar button and
  its FOCUS** for the one frame rendered (`wm_render_hidden_pid()`): a
  capture tool takes focus when it opens, and the picture must show the
  window that had it. Anything new that draws per-window state asks the
  same question.
- **One `struct ushot` per process**: its buffer is named after the
  pid, so a second one unlinks the first's. Copy a frame out to keep two
  (the Screenshot overlay keeps two: with and without the pointer).
- **The frame it renders is a FULL repaint**, never clipped to the
  iteration's damage: the hidden client's pixels from earlier frames are
  still in the back buffer, and a clipped frame keeps the undamaged ones.

## A WINDOW EXISTS FROM ITS FIRST FRAME: THE TASKBAR, AND A FULLSCREEN ASKED IN `on_open`

- **A client window is on the taskbar only once it has PRESENTED**
  (`windows[i].first_w`, Wayland's map-on-first-commit): a test that
  waits for a button after spawning waits for the first frame, not the
  create.
- **`uapp_set_fullscreen(a, 1)` in `on_open` HOLDS THE FIRST FRAME** until
  the compositor's size proposal (300 ms at most), so the window first
  appears fullscreen -- xdg-shell's initial configure. `gui windows`
  reports `first_frame`; `fullscreen_test.py` asserts it. Asked later, a
  fullscreen is an ordinary resize.

## THE WM'S FRAME THREAD MAKES NO FILESYSTEM CALL -- A FILE, A FOLDER, A SPAWN OR A SETTING WRITE GOES TO THE WORKER

Every take of a mount's lock by toywm's frame thread is counted by the
kernel's io watch (`PR_SET_IOWATCH`, `gui frameio`'s `fs_calls`) and
`frameio_test` holds it at zero, so a new read on the frame turns the
suite red rather than stalling a desktop on a busy disk. What to use:

- a program: `wm_spawn()` / `wm_spawn_argv()` (`wm_spawn.h`), the pid on
  a later frame -- never `sys_spawn()`;
- a config value the WM saves: `wm_conf_set()`/`wm_conf_unset()`,
  written behind and answered from the queue; a setting:
  `wm_setting_set()`, `done` once it took -- never `usetting_set()`;
- a config value read: `usetting_get()`/`wm_conf_get()` as before -- the
  frame trusts the cache (`uconf_trust_cache()`), which the worker keeps
  fresh; a file the cache cannot hold is read on the worker;
- an icon: `icon_get()` as before -- a new one draws the caller's letter
  tile and lands a frame later;
- a sized bold face (`ugfx_font_display()`, `_hero()`, `_caption()`): as
  before -- each is a whole face rasterized from its `.ttf` on first use,
  so the WM builds all three on the worker (`wm_fonts_prepare()`, at start
  and after a font change); a NEW sized face joins
  `ugfx_font_sized_build()`, or its first draw reads the file on the frame;
- the session's own account (a lock, a name shown): `wm_login_prepare()`'s
  answer, never `getpwuid()` on the frame;
- anything else (a listing, a stat, a small file written, a decode):
  `uworker_call(run, done, ctx)` (`base/uworker.h`), or a job of your own
  with `uworker_submit()`/`uworker_take()`.

Start-up, before the first frame, may read: the watch starts with the
first frame. **A setting changed elsewhere reaches the frame when the
worker's refresh publishes it**, not on the next call -- so a test that
writes a setting and acts at once waits for the desktop to report the new
value (`gui idle`, `gui frameio`'s `refreshes`) before acting. **A red names its calls**: `gui frameio trace on` logs each
frame phase's count, and dmesg's `iowatch:` lines name every call and
its path. The decision: `docs/decisions/gui-compositor.md`, "The desktop's frame
is held at zero filesystem calls".

# Decisions: GUI: the compositor and the window protocol

Windows, surfaces, input routing, damage, the cursor, popups, drag and the display.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## Reading the bochs adapter's capabilities is a WRITE, so it happens once

`bochs_accepts()` put the adapter into `DISPI_GETCAPS`, read the maximum
resolution and video memory, then wrote `ENABLE` back -- under a comment
saying "A read of capabilities only; the display is untouched". That
comment was wrong in the way that matters: GETCAPS is entered and left
by WRITING a live ENABLE register, and `bochs_drv_mode_count()` calls
`bochs_accepts()` once per ladder mode.

So every enumeration of the mode list toggled ENABLE dozens of times
while the desktop was on screen. Reported from a real session as the
screen breaking into coloured vertical bars for about a second on
opening System Settings, on selecting its Screen page, and on changing
resolution -- which are exactly the three things that enumerate modes.
Captured at 1920x1080: one frame per trigger where QEMU's surface is
**1920x56**, magenta and yellow-green.

The limits cannot change while the machine runs, so they are read once
at probe and answered from RAM. Three opens, zero bad frames, against
one per open before.

**The fix's own first version broke something else, and how says more
than what.** It restored ENABLE by rebuilding the value from `g_active`
-- which is 0 during probe, so the call DISABLED an adapter GRUB had
left enabled, and the mode-adoption path below it then claimed a display
that was switched off. `settings_test` went from 71 passed to 68 passed
and 1 failed, on a hover check with no visible connection to the
display. It saves and restores the register now, which is correct
wherever the call happens rather than correct where it was first put.

**The general shape, and it is not specific to this adapter:** a
function whose comment says it only reads, which reaches hardware
through a mode register, is worth distrusting. The cost here was
invisible to every automated test -- the suite drives the GUI and
asserts on settled frames, and this defect lives entirely in the frames
between them.

## Windows remember their geometry per APP, saved on close, keyed by a string

Every app reopened at a cascade position and its `default_size()`, so a
window you had sized and placed came back wrong every launch. The
compositor stores per-application geometry in `~/.config/windows.conf` now
and applies it at create time.

**Keyed by `app_id`, not by `app_identity`** (until 2026-10-19: now the
program's path plus the id, see "A window's remembered state keys on its
program's path"). The identity int looks
like the natural key -- it is the kernel's, which is exactly what
CLAUDE.md says a window's application identity is -- and it is wrong
here: `win_server.c` interns it from a spawn path into a per-boot table
in launch order, so "identity 3" is a different app tomorrow. `app_id`
is a string the app declares (`"settings"`) and the registry defaults to
its Exec basename. Desktop icon positions already key on a name for the
same reason.

**Saved in `close_window()`, not where geometry changes.** Geometry is
written at five call sites -- two drags, maximize, a client's resize
ack, and the pull-back-on-screen -- and a drag rewrites x/y every frame,
so saving there would be hundreds of whole-file rewrites per drag.
`close_window()` is one chokepoint that sees the final answer while the
slot is still live.

**A maximized window saves its RESTORE rect.** Saving the maximized
geometry would reopen the app at exactly screen size but not maximized:
a window that looks maximized, has no restore size to go back to, and
covers the taskbar. The restore rect is already maintained for
un-maximize, so this costs nothing.

**A client's size is a REQUEST, not an assignment.** A client owns its
buffer, so the WM cannot widen its window; the restore asks through
`wm_client_send_resize()`, the same path a user's resize drag uses, and
the client acks through `on_window_resized()`.

**Position is clamped against the SCREEN, size against the WORK AREA,
and the difference is deliberate.** A window may be dragged off an edge
or under the taskbar on purpose, so clamping position to the work area
would silently move a window the user had placed -- 200,150 came back as
200,120 the first time. But a window LARGER than the work area has its
close button off the edge, so size is clamped harder. `wm_ensure_reachable()`
is not enough on its own: its guarantee is that a sliver stays grabbable,
which restored 4000x3000 at (5000,5000) as a 1280-wide window at x=1216.

**Default on, `RememberGeometry=false` in the `.desktop` entry opts
out** -- because the alternative is every app asking for behaviour
people expect from all of them.

**The cache that had to go.** The parsed file was cached and invalidated
only when this module's own save rewrote it, which makes the WM blind to
every other writer -- a person editing the file, and the test that
writes a known geometry before opening a window. It reads fresh per
window opened now. The general shape is worth the sentence: **a cache
invalidated only by its owner's writes is correct only while its owner
is the only writer, and nothing had said that it was.**

## The ring-3 WM owns the back buffer, and its death drops you to a text shell

Two forks settled while writing Milestone 41 stage 4's requirements
(`docs/design/wm-ring3-design.md`, R1 and R7), both of which had a defensible
cheaper answer.

**The back buffer.** The cheaper option was to leave `gfx.c`'s surface,
its dirty box and its write-combining publish in the kernel and map the
buffer into the ring-3 WM -- fewer lines move, and the PAT/WC reasoning
(which this project has already paid for once, on real hardware only)
stays in one audited place. Rejected: ring 0 would then be holding a
rasteriser's mutable state on behalf of a ring-3 client, which is
exactly the half-migration the staged plan exists to avoid, and it
leaves `gui damage verify on` -- the harness for the WM's worst bug
class -- straddling the boundary. So the WM allocates and owns its back
buffer, a guarded successor to `SYS_GUI_INIT` maps the framebuffer to
the *registered compositor only*, and damage verification becomes
WM-internal. The kernel keeps its own publish path regardless, because
the text console and the panic path still need one.

**What happens when the WM dies.** Respawning it is what a real desktop
does, and it was rejected for now because it puts a policy about *which
binary is the desktop* into the kernel. Instead a compositor
deregistering -- cleanly, by `SYS_KILL`, or by faulting, all the same
path -- makes `win_server.c` unmap the framebuffer, drop the client
windows and resume the VGA console, which is what `wm_run()` already
does for itself today (`userland/apps/system/toywm/wm.c`'s `vga_resume()` on exit, and the
`vga_sink` hazard commented just above it). The milestone's exit
criterion is that killing the WM is *survivable*, not that it is
invisible; making it invisible first would hide whether it is
survivable at all.

## The compositor's back buffer is ring-3 memory, and getting it there took two kernel fixes

Milestone 41's R1 decided that a ring-3 compositor allocates and owns
its own back buffer, rather than the kernel keeping `gfx.c`'s and
mapping it in -- because ring 0 holding a rasteriser's mutable state on
behalf of a ring-3 client is the half-migration the whole plan is shaped
to avoid. R6 then said `SYS_SBRK` covers the WM's allocation needs.

R6 was measured against `userland/apps/system/toywm/`'s existing call surface, where the
only allocation is growing `windows[]`, and it was wrong twice for the
same reason -- a back buffer is not in that surface, because in ring 0
it is `gfx.c`'s 8 MiB of `.bss`.

**Wrong about the size.** One screen of 32bpp pixels is 3.5 MiB at
1280x720 and 8.3 MiB at 1920x1080. The ring-3 heap was 1 MiB: heap base
`0x8000100000`, stack top `0x8000200000`, everything between them. So
the compositor could not allocate the one buffer it exists to own.
Fixed by moving the stack top to `0x8000F00000`, into address space that
was already free -- nothing lives between there and `WIN_CLIENT_BASE`
(`0x8001000000`), whose own comment said so. ~14 MiB at the time -- and
SUPERSEDED on 2026-08-18, when the stack top moved again to
`0x807FF00000` and `sbrk` stopped mapping what it reserves, making the
heap ~2046 MiB; see "sbrk RESERVES and the page arrives on touch" in
`kernel-memory.md`. ~14 MiB was a
1080p buffer with room to spare. What does not fit is that buffer AND
the damage-verify scratch copy at once (8.3 + 8.3 > 14); that is
debug-only, fails by reporting rather than faulting, and raising
`WIN_CLIENT_BASE` is the lever if it ever needs to.

**Wrong about it being reachable at all**, which is the more
interesting half. `SYS_SBRK`'s state was a set of file-globals in
`syscall.c` armed by `syscall_reset_heap()`, and the only caller of that
is `elf_run.c` -- the legacy blocking loader behind `run <name>` at the
physical shell. A SCHEDULER-spawned process, which is every GUI app and
everything `gui spawn` starts, never had a heap armed, so `SYS_SBRK`
returned -1 for it unconditionally. `syscall.h` even said so, in a
sentence describing the limit as intentional. Nothing noticed for as
long as it was true, because nothing spawned had ever asked for memory:
Toykit has no allocator, so a ring-3 app's storage is its globals and
its stack. The first program to call `sbrk()` from a spawned process was
the compositor, on its first line.

The break now lives in `struct sched_process` as a `struct sched_heap`,
armed when the slot is created rather than by a separate call --
**an init step reachable by only one entry point is a bug waiting for a
second entry point**, which is the same rule `vfs.c`'s `ensure_layout()`
and `shell_session_init()` already record. The legacy loader keeps its
own single slot, because it has no scheduler slot to put one in, but it
holds the SAME type and goes through the same handler, so the two owners
cannot drift in behaviour. `scheduler_current_heap()` returning NULL
means "the kernel context is running", never "this process has no heap".

**The lesson worth carrying:** a requirement measured from an existing
implementation's call surface can only find what that implementation
already does. R6 counted what the ring-0 WM allocates; what mattered was
what a ring-3 one would have to allocate that ring 0 had been getting
for free from `.bss`. When a migration moves a component across a
boundary, ask what the boundary was silently providing, not just what
the component asks for.

## The kernel owns its idle work, so the WM's departure deletes a call rather than a capability

Milestone 41 stage 4a. `scheduler_idle()` (`api/scheduler.h`) is the one
place the kernel does "while I have nothing else to do" work; what it
owns today is `debug_console_poll()`.

The reason it exists is a dependency nobody had written down: the serial
debug console had no owner. It was polled from whichever loop happened
to be running -- the physical shell's key wait, `userland/apps/system/toywm/wm.c`'s event
loop, a long `cat`, the demo's timer -- and the WM's copy is the
load-bearing one, because all 23 GUI test tools and their ~300 checks
arrive over that console while the desktop is up. Moving the WM to ring
3 (stage 4) removes that loop from ring 0 and takes the whole test wire
with it, silently, in the direction that reads as "the tools are
broken". Naming the work kernel-side means the WM's departure deletes a
CALL and the capability stays.

**Why not the timer tick**, which is the obvious answer and is wrong: a
dispatched command can be `sh cat big`, which blocks on the filesystem,
and an interrupt handler must not. Nothing is lost by waiting for a
normal context -- COM1's receive is already interrupt-driven into a ring
buffer (`kernel/include/kernel/serial.h`), so the bytes are safe there and only the
line assembly is deferred.

**Console upkeep is deliberately NOT part of it.** `vga_cursor_tick()`
and `vga_present()` stay in `keyboard_getchar_mods()`: they belong to
whoever owns the screen, and the GUI desktop owns it while it is up.
What `scheduler_idle()` holds is work that is safe wherever the kernel
is idle.

Unifying the call sites also exposed a live bug. `debug_console_poll()`
is not re-entrant and genuinely re-enters -- a dispatched command's own
wait loop calls back into it -- while `dbg_dispatch()`'s `arg` points
INTO `line_buf`, so a nested call assembling the next command overwrote
the running one's arguments underneath it. It refuses the nested call
now; the bytes wait in the UART ring buffer, so nothing is dropped.

## A ring-3 write to the framebuffer is transient while the WM is still in ring 0, and the test has to say so

Milestone 41 stage 4a. `WIN_REQ_FB_MAP` grants the registered
compositor a writable, write-combining mapping of the real framebuffer;
`WIN_REQ_FB_PRESENT` publishes a rect. The obvious way to test that --
paint a block, look for it in a screenshot -- is wrong, and it fails
against a kernel where every part of the mechanism works.

The reason is the shape of the stage: the ring-0 WM still owns the
screen. A ring-3 write lands in the framebuffer and survives exactly
until the WM's next frame repaints that region. Measured rather than
argued: reading the same address back through the mapping returns the
written colour immediately after the write and the desktop background a
moment later. Two compositors writing one screen is what 4a IS, so the
transience is a property to assert, not a race to defeat.

**What is assertable** is that the mapping is the real screen, from two
independent sides -- the client reports the pixel it reads through the
new mapping, QEMU's screendump reports the same pixel from the
display's side, and they must agree. A mapping onto any other memory
cannot produce agreement.

**The positive control is worth copying, for what stayed green.**
Offsetting the granted physical base by 2 MiB reddens exactly the
two-observers check. It leaves "the write reads back through the
mapping" GREEN -- because a read-back proves only that *some* writable
page is mapped there, not that it is the framebuffer. A test built on
the read-back alone would have shipped a grant onto arbitrary memory.

Two mechanism notes worth having beside that. The memory type has to
reach the USER PTE (`vmm_map_user_page_type()`, `VMM_MT_WC`): the
kernel's identity map and the compositor's mapping are separate PTEs
with separate types, and `paging_set_write_combining()` only touches
the former, so without this the compositor gets a cached framebuffer --
the bug class TCG cannot show. And `WIN_REQ_FB_PRESENT` is required
rather than advisory because a `display_driver` may declare
`DISPLAY_CAP_NEEDS_FLUSH` (vmsvga does), where written pixels are
invisible until the driver is told; `display_flush()` already no-ops on
a scanned-out adapter, so one path serves both and stays exercised.

## The hardware cursor left the ring-3 migration, because it is switched off everywhere

Milestone 41 stage 4a listed "cursor and mouse-bounds ops over TWP" as
requirement R3, to be deferred to 4b so it would have a real caller.
Measuring it removed the requirement instead.

`DISPLAY_CAP_CURSOR` is declared by exactly one driver, `vmsvga` -- and
that driver sets `g_cursor_enabled = 0`, so it does not advertise the
capability at all by default. The reason is recorded in `vmsvga.c`: with
a RELATIVE PS/2 mouse the hardware cursor made the pointer jump, and the
configuration where it genuinely works is virtio-gpu plus virtio-input,
i.e. an ABSOLUTE pointer, which is Milestone 27a. Under the default
`-vga std` adapter there is no cursor capability in the first place.

So the hardware cursor is not untested -- it is unreachable on every
configuration this OS currently boots, and a boot log says so
(`caps: flush`, with `cursor hardware (disabled by default)`).

Two consequences. **A TWP cursor request would be a protocol path to a
capability nothing enables**, which is worse than the "only a test calls
it" problem it was meant to solve -- so R3 moves to M27a, where the
driver and the absolute pointer that make it work both arrive, rather
than to stage 4b. And **the cursor that actually exists is the WM's
software sprite**, which needs nothing from the kernel: a ring-3
compositor draws its pointer into the framebuffer it is already granted,
with its own damage, exactly as the ring-0 one does today.

Cursor THEMING is therefore independent of the migration entirely --
it is about the sprite the compositor draws, so it lives in the
compositor plus data files, with no protocol and no kernel change.

**The general lesson, which is this repo's own rule catching a plan
rather than a bug:** before designing a path to reach a capability, check
that the capability is switched ON somewhere. `tools/lib/vm.py --vga vmware`
exists now partly because that check had no way to be run -- the
modesetting and cursor paths are both unreachable under the default
adapter, the same shape as `--cpu max` for SMEP/SMAP and
`--kvm --cpu host,+invtsc` for the TSC clocksource.

## Cursor themes: shapes are data, colours are not, and the app never sees pixels

Three layers, copied from where Windows and Wayland both ended up after
trying the alternative:

- an **app** names a shape (`arrow`, `text`, `resize-h`, ...);
- the **compositor** owns the theme and turns that name into pixels;
- the **display layer** owns any hardware plane.

Windows is `SetCursor(HCURSOR)` -- a handle, never pixels -- with themes
as `.cur`/`.ani` files named in the registry. Wayland originally had the
CLIENT supply the pixels (`wl_pointer.set_cursor`), which meant every
client had to find, load and scale the theme itself; `cursor-shape-v1`
exists specifically to undo that, letting the client name a shape and
the compositor supply the image. X11 sat in between: themes are
directories of images under `/usr/share/icons/<theme>/cursors/`, pushed
to the hardware cursor by the server. The consensus is worth copying
rather than re-deriving.

**A shape file carries COVERAGE, not colour** -- an outline mask and a
fill mask, coloured by the compositor at draw time. That is X11's classic
image+mask split, and it keeps the two things people change most often
independent: one shape set serves a light theme and a dark one, and a
colour change needs no new art. The arrow in this WM was already built
that way (two baked alpha arrays) before themes existed, so the format
followed the code rather than the other way round.

**The files are plain text**, a key=value header plus two grids of one
hex digit per pixel. There is no cursor authoring tool in this OS and
will not be one soon, so the format a person can open in `edit` beats
the compact binary that needs a host-side tool -- and the shape is
visible in the file. `tools/gen/gen_cursors.py` generates the shipped themes
and doubles as the authoring path; it EXTRACTS the arrow from
`wm_render.c`'s own arrays rather than duplicating them, so the shipped
theme cannot drift from the built-in fallback.

**Scaling is integer nearest-neighbour.** A pointer wants a hard edge;
a smoothly scaled mask reads as blurry rather than large, and a
pixel-value test gets much harder to write. The size is its own
registered setting rather than being derived from `font_size`, because
pointer size is an accessibility choice people make independently of
text size.

**The built-in shapes stay as the floor.** A missing or malformed theme
file costs its own shape, not the pointer -- the same vendor-default /
`/etc`-override pattern `api/config_file.h` already uses. That floor is
also the trap: it means a theme that loads NOTHING still draws a
perfectly good pointer, which is exactly how the first working version
shipped with 0 of 6 shapes loaded and looked correct. Every check in
`tools/tests/gui/cursor_theme_test.py` therefore asserts on the load count or on a
pixel DIFFERENCE between two states, never on a cursor being present.

**Nothing here touches the kernel**, which is the point: the compositor
draws the pointer into the framebuffer it already owns. So the whole
mechanism moves to ring 3 with the WM, and it is independent of the
hardware cursor (which is switched off everywhere -- see the entry
above).

## A cursor theme may carry its own colours: an IMAGE shape beside the masks

The entry above made colour the compositor's and nothing else's. That
holds for what it was written about -- a theme that is a SHAPE set, where
one set should serve a light desktop and a dark one -- and it stopped
holding the day the maintainer asked for coloured, modern pointers
(2026-10-01, chosen from mockups: Graphite, Accent, Amber, Aurora). Those
are themes people pick BECAUSE of how they look: a gradient fill, a rim
in a different colour from the fill, a soft drop shadow, a busy ring
whose arc is the accent. None of that is expressible as two coverage
masks the compositor paints white and black, and a "fill colour" key
would have bought flat colours only -- Amber and Aurora are gradients.

So a shape is now one of TWO kinds, which is the split every real system
has:

- **X11's Xcursor** has both a mask cursor (bitmap + mask, the server
  colours it) and the ARGB cursor that every modern theme uses, one
  image per nominal size plus a hotspot. Plasma, Adwaita and Bibata are
  all ARGB.
- **Windows' `.cur`/`.ani`** carry 32-bit ARGB per size; the old
  monochrome AND/XOR cursor survives beside it. Windows 11's "pointer
  colour" setting is the compositor recolouring a WHITE arrow -- the
  mask idea -- and it is offered beside the ARGB schemes, not instead.
- **Wayland** ships pixels in a `wl_buffer` (`wl_pointer.set_cursor`);
  with `cursor-shape-v1` the compositor loads an Xcursor theme, ARGB.

SaunaOS copies that shape. A **mask** shape (`default`, `bold`) is
unchanged and still coloured by the compositor. An **image** shape names
straight-alpha QOI files beside its descriptor -- `image=` at 1x,
`image2=`/`image3=` rendered natively for the size setting, and
`scale125=` .. `scale175=` for display.scale's in-between steps (keys
that do not start with `image`, so an older parser ignores them rather
than refusing the shape) -- and its
colours are the theme's own; the compositor only composites it. What
did NOT change is the layering above: an app still NAMES a shape and
never supplies pixels, and the theme still lives with the compositor.

Three decisions inside that:

- **QOI, not a new grid format.** A 25x25 ARGB grid in hex is ~5 KiB of
  text per scale, past the descriptor's 4 KiB read; QOI is lossless,
  has alpha, is already decoded in ring 3 (`lib/uimg`, the icon cache)
  and is ENCODED by Pillow, a foreign implementation, so the decoder is
  checked by real files -- the same reason `gen_icons.py` uses it.
- **Pre-rendered sizes, not a scaled 1x.** Doubling a soft-edged
  anti-aliased image with nearest-neighbour doubles its blur; Xcursor
  and `.cur` both carry a picture per size for that reason. The loader
  decodes ONLY the size in use, so a size change reloads the theme.
- **One accessor for both kinds** (`cursor_shape_argb()`), read by the
  software sprite and by the hardware plane's sprite builder, so the two
  paths cannot disagree about what a shape looks like.

The cost, measured under TCG: a theme load decodes ten QOIs and takes
~110 ms, once per settings change. Revisit if the shape count grows a
lot, or if a theme switch is ever on a hot path.

## A compositor's view of a window is at a DERIVED address, and revocation is the feature

Milestone 41's stage 1 lets one process's window buffer be mapped into
another's address space, so a ring-3 window manager can composite
windows it does not own. Two things about its shape are worth stating
because both look like details and neither is.

**The address is derived, not returned.**
`win_compositor_vaddr(owner_pid, window)` is a formula, exactly as
`win_buffer_vaddr(window)` already was for a client's own buffer. The
map call reports the address anyway, so the value has one definition at
the call site rather than two -- but the compositor could compute it.

Three things fall out of that, and the third is the reason:

  1. A resize reallocates a window's frames and re-maps them at the
     SAME address, so a compositor's pointer survives a resize it did
     not initiate and never has to be told the pixels moved. This is
     the trick that made client-side resize simple, reused.
  2. There is no per-mapping table to keep in sync, so the two sides
     cannot disagree about where a window is.
  3. **The kernel can revoke a mapping without being told where it is.**
     That is what makes "the mapping is gone after the client died" a
     checkable property rather than a claim resting on bookkeeping.

**Mapping is three lines; revocation is the whole design.** Frames stop
belonging to a window on four separate paths -- an explicit destroy,
the client dying (a different code path: process teardown calls
`win_server_client_gone()`), a resize that reallocates, and the
compositor itself unregistering or exiting -- and every one of them has
to unmap BEFORE the frames go back to the allocator. Miss one and the
compositor reads memory that now belongs to something else, which
appears as flickering garbage inside one window and gets diagnosed as a
drawing bug for as long as that takes.

That is why the KTESTs assert against `vmm_validate_user_range()` --
the page tables -- rather than against the server's own `comp_mapped`
flag. The flag is precisely the thing that would be wrong. The recorded
positive control (disable revocation on destroy; exactly two checks go
red, on the page-table assertion) is in
`kernel/proc/win_server_test.c`.

**Why the compositor's address space is captured at registration**
rather than looked up per call: a mapping must not depend on which
process happens to be current when the request arrives, since a batched
or shared-ring transport breaks that assumption -- the same argument the
since-deleted `win_server_ops` made about taking `pid` explicitly. It
also makes the
path reachable from a KTEST, which has no processes to look up, and
that is the only reason these properties are tested at all.

## Revoking a compositor's window mapping leaves the zero page behind, not a hole

Force Quit killed the ring-3 desktop, deterministically, and the fault
names the whole design problem: `CR2` was
`win_compositor_vaddr(victim_pid, 0)` and `RIP` was `ugfx_blit`.

The chain. The WM calls `sys_kill()`; the kernel runs
`win_server_client_gone()` -> `destroy_window()`, which unmapped the
compositor's view of the dying window and freed its frames
SYNCHRONOUSLY, and only QUEUED `WIN_EV_CLIENT_DESTROYED`. The syscall
returns to a compositor whose own window list still names that window,
and its next frame blits from the address the kernel just took away.

The asymmetry was documented in `abi/win_proto.h` -- "by the time the
compositor reads it the buffer is gone" -- and stating it did not make
it survivable. It was free while the WM was ring 0, where the teardown
and the compositing were the same thread of control in one address
space. A compositor that is a PROCESS cannot be held inside a kernel
teardown, so there is no moment at which "the mapping may go now" is
true.

**So a revoked slot is remapped to a single shared, read-only zero page
rather than unmapped** (`comp_poison()` in `kernel/proc/win_server.c`).
The invariant is: while a compositor is registered, a window buffer's
slot in its address space is never a hole. A stale blit reads black for
at most one frame, until the queued event is drained and the window
leaves the compositor's list.

Note this is NOT a use-after-free -- the frames really are freed and
handed back to the allocator, which is the property the original unmap
existed to guarantee. The rejected alternative, leaving the real
mapping in place, IS one, and it fails as garbage inside a window that
gets diagnosed as a drawing bug.

Three things it costs, all small and all in the same file. The poison
has to be taken back out before real frames are mapped over it
(`comp_unpoison()`, called from `comp_map()`) -- **because
`vmm_map_user_page_type()` does not invalidate the TLB when it replaces
a PRESENT entry**, so a live compositor would go on reading zeros from a
window that draws perfectly. The page count of the DEAD window is what
must be unmapped, so it is recorded per window rather than recomputed
from the new one. And a compositor losing the role drops its poison
along with its mappings, since both live in an address space that is
about to stop existing.

Read-only rather than writable on purpose: a compositor composites OUT
of a client buffer and never writes one, so a write there is a bug worth
faulting on rather than absorbing into a page every dead window shares.

The refcounted alternative -- keep the frames until the compositor
releases them, which is Wayland's `wl_buffer.release` -- is the more
general answer and was rejected as too much machinery for the problem:
a new protocol message, lifetime tracking on both sides, and a
compositor that never acknowledges leaks frames indefinitely. Poison
needs one frame and no protocol.

Force quit was the deterministic case, not the only one: the same
unmap runs when any client exits on its own, and a ring-3 compositor
preempted mid-blit could always have faulted on it. That race is what
the invariant closes.

## Esc doesn't close a window; Alt+F4 does, and it is a WM shortcut rather than an app key

`userland/apps/system/toywm/wm.c`'s key loop and `wm_request_close()`; landed with the
menu bar's follow-up, see the git history.

Six ring-3 apps used to quit on Esc, which was always a papercut and
became a real hazard once Esc was also the key that closes a menu: one
stray press in Notepad with no menu open discarded unsaved text. Neither
Windows nor KDE closes a window on Esc. It is now app-local everywhere --
cancel a dialog, close a menu, clear a selection -- and closes nothing.

**Alt+F4 is handled by the window manager, not delivered to the focused
app.** That is what both desktops actually do: Windows routes it through
`DefWindowProc` to `WM_SYSCOMMAND`/`SC_CLOSE`, and KDE's is a KWin
global shortcut, so in neither case does the application see the
keystroke. The alternative -- deliver the key and let each app call
`uapp_quit()` -- was rejected for three reasons: every app would have to
implement it or the shortcut would silently do nothing, each
kernel-space app would need its own copy, and an app stuck in a bad
state could never be closed from the keyboard, which is precisely the
case the shortcut exists for.

**The app still decides what happens**, because the WM ASKS rather than
tears down: `wm_request_close()` sends `WIN_EV_CLOSE` to a client, and
`uapp_desc.on_close` returning 0 refuses. Alt+F4 and the title bar's X
are indistinguishable to an app -- exactly as they are on Windows, where
both arrive as `WM_CLOSE` -- so no client needed editing to gain the
shortcut, and none can tell the two apart in order to behave
inconsistently between them. A `reason` field on the close event was
considered and dropped: neither model desktop distinguishes these at the
app level, and nothing in the tree wanted it.

**Why all three closes share one function.** They did not, and the odd
one out was broken: the context menu's Close called `close_window()`
directly, destroying a ring-3 window without ever sending
`WIN_EV_CLOSE`. It survived because no test could open a context menu.
`gui rclick` and `gui ctxmenu` exist now for that reason, and
`winclient` refuses its first two close requests so each route is
measured rather than assumed.

**Encoding**: `KEY_F4` + `KEY_MOD_ALT`, not a combined `KEY_ALT_F4`
code. The Shift+arrow family got discrete codes because the terminal
encoding genuinely cannot express them; a function key has no such
problem -- nothing is folded, the modifier bits ride alongside it
already, and matching on them generalises to any future Alt+F<n>. The
driver returns on the function-key check before the Alt-prefixes-with-
ESC path, so Alt+F4 arrives as one key with the modifier set rather than
as ESC followed by something.

**Still not solved: an app that ignores the request keeps its window.**
That is the honest consequence of a polite handshake, and force-quitting
needs a not-responding timeout plus a way to kill the process. See
`docs/roadmap/roadmap.md`, Milestone 41.

## Not-responding is a PING, not a close timeout -- because "refused" and "wedged" look identical to a timer

`abi/win_proto.h`'s `WIN_EV_PING`/`WIN_REQ_PONG`, `userland/apps/system/toywm/wm_client.c`'s
liveness section, `scheduler_kill()`. See the git history.

The obvious build is a timer: send `WIN_EV_CLOSE`, and if no
`WIN_REQ_DESTROY` arrives within N seconds, offer to force-quit. It is
smaller, needs no protocol change, and is wrong.

A client is entitled to refuse a close -- `uapp_desc.on_close` returning
0 is a documented, tested part of the toolkit, and `winclient` does
exactly that. To a timer, a client that declined and a client that is
wedged are the same observation: the window is still there N seconds
later. Acting on that means either offering to kill apps that
deliberately said no, or not offering it for apps that are genuinely
hung. There is no threshold that separates them, because the thing that
separates them was never measured.

So the server asks a question only a running event loop can answer.
`WIN_EV_PING` carries a serial; `WIN_REQ_PONG` echoes it. That is
xdg_shell's ping/pong and ICCCM's `_NET_WM_PING`, adopted for the same
reason both exist: from outside, a wedged client and an idle one are
indistinguishable -- neither draws, neither sends -- so the only honest
thing a compositor can otherwise say about an unresponsive window is
nothing.

Three details worth keeping:

**The toolkit answers, not the app.** `uapp_run()` handles the ping with
no callback and no app involvement. A check an app could forget to
answer would report every un-updated app as hung; and answering from the
event loop is precisely the right test, because an app stuck inside its
own `on_draw` never reaches that line.

**The serial is load-bearing.** Without it, a late pong from a previous
ping clears the current one -- so an app answering one round behind, the
exact behaviour of a badly overloaded app, always looks healthy.

**A hung window nobody is touching gets the title-bar mark and nothing
more.** The dialog is modal and appears over whatever the user is doing;
raising one unprompted, for a window they never interacted with, is
worse than the hang. It is offered only when they have actually asked
the window to close.

Force Quit kills the PROCESS (`scheduler_kill()`), not just the window.
Dropping the window alone would leave a process drawing into a buffer
that is no longer mapped, which is the exact hazard the close handshake
exists to avoid -- and would leave the scheduler slot held, which on a
4-slot table is four rescues before the desktop stops launching
anything.

Still not built: a general "this app is hung" indication outside a close
attempt (the ping is only sent when the WM asks a window to close, so
that is the only time the mark can appear), and any way to recover a
client that is hung but has NOT been asked to close.

## A slow client's input waits in the compositor; it is never dropped

**Input the client's inbox cannot take waits, in order, in a per-process
line the compositor keeps, and is moved in as the client makes room.**
Before 2026-10-13 it was dropped: the inbox is a fixed 64-slot ring the
client drains, a key is two events, and a client busy for one long frame
-- the Web Browser redrawing a heavy page -- lost keys out of the middle
of an address. Measured with `tools/tests/gui/input_backlog_test.py`: a 200-key
burst at a client taking 40 ms a key arrived as 106 characters.

**What real systems do.** Windows queues input per thread and merges
mouse moves into the latest position; posted messages are capped at
10,000 per queue. libwayland had a fixed 4 KiB per connection and
DISCONNECTED a client that overflowed it; since 1.23 the buffer grows to
a cap the compositor sets, and KWin set 1 MiB -- about 30 s of a client
not reading -- because slow apps were being killed by input arriving
faster than they read it. None of them drops a key for an app that is
merely slow.

**Why in the compositor, and not a bigger inbox.** The inbox is shared
memory both ends agree on; growing it changes the page every client
maps, and only moves the point where input is lost. The line is the
growable buffer libwayland grew, kept by the only writer: it starts
empty, doubles to a 1 MiB cap (KWin's), and is freed once it drains, so
a client that keeps up costs nothing. It is PER PROCESS because a
client's windows and popups share one inbox; a line each could deliver
input out of order between them.

**Motion collapses only while the client is behind** -- a move following
a move in the line replaces it -- so a client keeping up still sees every
point of a stroke, and one behind gets the latest position, as Windows
gives everyone.

**At the cap the oldest input goes, and the client's windows are marked
not responding at once**, rather than when a ping times out: a person
typing into a hung app sees why nothing happens. Closing it, as libwayland
did, would lose work in an app that was only slow for a while; the
existing force-quit offer on Alt+F4 is what ends a hung one.

## The window manager is one event loop, not decoupled components

`userland/apps/system/toywm/` is split into `wm.c`/`wm_input.c`/`wm_render.c` by concern
for *readability*, but shares state through `wm_internal.h`'s
`extern`s rather than hiding it behind accessor functions -- it's
still one tightly-coupled event loop, the same thing the single
pre-split `wm.c` was (the commit \""Splitting wm.c into userland/apps/system/toywm/..."\"),
just spread across files. Deliberate: this is one component's internal
organization, not a boundary between independently-reasoned-about
components the way `kapi.h`/`wm.h` are. See `wm_internal.h`'s top
comment.

## Esc no longer exits the GUI desktop -- it's unclaimed at the WM level now

**Superseded -- was "Esc always exits the whole GUI desktop," see below
for what changed and why.**

Through **Build 502**, `userland/apps/system/toywm/wm.c`'s event loop checked `key == 27`
(Esc) and unconditionally left the window manager BEFORE routing the
keypress to whichever window was focused -- no GUI app's `on_key`
callback ever saw an Esc press. That hardcoded shortcut is gone: exiting
to the shell is now a discoverable Start menu item ("Exit to shell",
`wm_system_actions[]` in `wm.c`), not a hidden key, and Esc itself is
deliberately left unclaimed at the WM level -- free for a future
per-window or modal use (e.g. canceling a confirm dialog) instead of
double-booking it as "exit everything, no matter what's open or
focused," which is exactly the conflict this entry used to warn about.
see the git history "Exit to shell" entry.

The original reasoning below is preserved because the underlying fact
(the CLI/GUI editor's exit key had to be F3, not Esc, because of this
same conflict) is still true today -- Esc STILL isn't safe to hand to a
per-window "cancel" handler unless/until something adds its own
WM-level claim on it, which nothing has yet:

`userland/apps/system/toywm/wm.c`'s event loop no longer touches Esc at all -- so no GUI
app's `on_key` callback receives it any differently than before, it's
just not a WM-level exit anymore either. Found the hard way while
wiring the CLI/GUI text editor's exit key to Esc (**Build 377**):
worked fine at the physical console (no WM in that path at all) but
silently could never be received by an editor session running inside
the GUI Terminal, because the old Esc-exits-WM check intercepted it
first. If a future GUI app wants a per-window "cancel this" key today,
it still needs to be something other than Esc until a WM-level Esc
handler (e.g. a confirm dialog's cancel) actually exists -- **Build
377** picked F3 for the editor's exit specifically to sidestep this.
See `wm.c`'s own comment at the old check's former location and
the commit for build 377 for the full story.

## The display layer: cards are drivers, and capabilities must not lie

`gfx.c` used to be a rasteriser AND the framebuffer's owner, and the
moment a second card existed it grew `#include "vmsvga.h"` plus seven
hardcoded calls to that device. `kernel/include/kernel/display.h` is
the interface that replaced it: required `probe`/`get_surface`, optional
`flush`/cursor/accel/modeset behind capability bits, with the registry
in `kernel/drivers/display/`.

Two decisions worth keeping. **GRUB's framebuffer is a driver**
(`vesafb`), registering last as the fallback that always claims -- which
removes the old default-path-vs-driver-path asymmetry AND is the second
implementation that makes the interface a design rather than a guess.
It's deliberately the opposite kind of device from `vmsvga`: passive,
scanned, no cursor, no accel, no modeset, so every optional part of the
interface is exercised by exactly one of the two.

And **`display_probe()` refuses a driver whose caps and function
pointers disagree.** That looks like paranoia and isn't: a card that
needs a flush and doesn't get one renders perfectly into memory and
shows a frozen screen. This project paid for that bug twice in one
session before the check existed.

## Both cursor paths record where they drew the sprite

`wm_render_frame()` (the full path) and `wm_render_cursor_move()` (the
cheap "mouse moved, nothing else changed" path) both draw the cursor, so
both set `prev_cursor_*` -- "where the sprite actually is", which is what
the next damage-limited frame uses to decide where to erase it from.

The cheap path used not to, and it looked safe: consecutive cheap moves
restore what the previous one saved, so nothing is left behind. What it
missed is a FULL frame landing while the cursor has already moved on --
that frame damages the position before the cheap move and the position
after it, never the one in between, and a cursor stays on screen. It was
filed as a harmless inconsistency in `docs/roadmap/roadmap.md` for weeks while
its own symptom sat two entries above it, filed as an unexplained
"resize" damage violation. See the commit that added it --
including why a test driving this with `gui click` cannot catch it.

## The WM clips each app's on_draw() to its window -- containment, not optimisation

`wm_render_frame()` narrows the clip rect to a window's content area
around its `on_draw()` call, then restores the scene clip. That looks
like a compositor optimisation and isn't: the damage-region clip already
handles that. It's there because nothing else stopped an app from
drawing outside its own window, and one of them did -- shrinking the
Control Panel sent System Info's lower rows down the desktop, perfectly
legible, outside any frame.

Two things had to be true at once for that. `gfx_draw_string_clipped()`
bounds **width only** -- it takes a `max_w` and has no row budget, so
the name promises more than it delivers, and the horizontal edge clipped
correctly while the bottom didn't exist as a concept. And the only clip
active while apps drew was the damage box, which by construction covers
the desktop under a window.

The intersection is computed by hand in `wm_render.c` because
`gfx_set_clip_rect()` **replaces** the active rect rather than
intersecting it. Setting the content rect naively would have widened the
damage clip back out and quietly undone Phase 1+2's whole point -- worth
knowing before adding a second nested clip anywhere.

Apps should still budget their own height (`docs/gui-guidelines.md` says
so): clipped-away drawing still costs the CPU that produced it, and a
page that stops at the last row that fits looks better than one sliced
through its glyphs. The WM clip is the backstop, not the plan.

## Title-bar buttons: press-then-commit-on-release, reusing the content_pressed shape

Minimize/maximize/close used to act the instant `wm_handle_left_click()`
saw a mouse-down on them (`left_edge_down`, `wm.c`'s main loop) -- a
slipped click on close had no recovery, and there was no hover feedback
at all. Requested to match Windows/KDE: mouse-down only arms the button,
the action fires on mouse-up *only if the cursor is still over that same
button*, and dragging off cancels silently.

This is structurally the same problem `content_pressed` already solved
for app buttons (Calculator's `on_press`/`on_release`, see the
`ui_button`/`ui_button_group` entry above and `wm_update_drag_resize()`
in `wm_input.c`): a press starts a "which target is armed" state, every
tick while held recomputes whether the cursor is still over that target
(only redrawing when that changes), and release either commits or
cancels depending on where the cursor ended up. `title_btn_armed_win`/
`title_btn_armed_kind`/`title_btn_pressed_active` + a new
`wm_update_title_btn_press()` mirror that shape exactly, just at the WM
level instead of the app level -- there wasn't an existing WM-level
"armed target" concept to reuse, so this is a second, parallel instance
of the same pattern rather than a shared implementation. If a third
armable-target case shows up, that's the point to consider factoring the
pattern out.

Hover (cursor over a button, not held) is a separate, simpler piece --
`title_hover_win`/`title_hover_kind`, recomputed fresh every tick from
the live mouse position by `wm_update_title_hover()`, same "derive live,
don't persist a stale answer" approach as the Start menu's own hover
(see that entry above). It deliberately goes quiet while a button's
armed (`wm_update_title_hover()` no-ops then) -- the press visual takes
over, so the two never fight over what to draw.

Deliberately does *not* `bring_to_front()` a window just because its
title-bar button was pressed -- only the committed action does that
(maximize already did; minimize/close never did), so a press-then-
drag-off-then-release cancel has no visible side effect whatsoever, not
even a restack. See the commit that added it for the full
mechanism and what was verified.

## `struct window *` isn't a stable per-window identity across frames -- don't cache one

**Superseded (2026-12-10):** each window is its own allocation and
`windows[]` holds pointers, so a `struct window *` is the same window
while it is open; what is held across frames is a `struct wm_ref` --
see the next entry. The record below is why the old shape bit.

Caught live during Milestone 1 phase 3's QMP testing (wiring `wm_run()`
to poll a pending write, `userland/apps/system/toywm/wm.c`/`wm.h` -- see the commit that added it): `apps/notepad.c` originally cached the `struct
window *` passed to `notepad_open()` once, in a static, and reused it
later (across many frames) to register a steppable write against.
Wrong -- `bring_to_front()` (`wm.c`) reorders `windows[]` (a fixed
`struct window windows[MAX_WINDOWS]` array) by copying window
*contents* between slots (`windows[i] = windows[i + 1]`, etc.), not by
moving pointers/identity. A `struct window *` captured once can end up,
after any later reorder, pointing at a completely different window's
data -- same memory address, different window. Every existing WM
callback (`on_click`, `on_key`, ...) was already safe from this because
it always receives a freshly-resolved pointer for the CURRENT frame
(`wm_input.c`'s hit-testing loop looks the window up by its live index
every time) and never holds onto it past that one call.

Anything that needs a window handle to survive across MULTIPLE frames
(the new case here: a write polled once per frame until it completes)
can't reuse that pattern -- either capture the pointer fresh at a point
where it's provably still valid (`window_start_write()`'s caller in
notepad.c now does this: captured in `notepad_click()` when Save As...
is pressed, valid because the file picker it opens next is modal, so no
other window can be reordered while it's open -- see
`wm_handle_left_click()`'s dispatch order in `wm_input.c`), or track it
by an index the WM itself keeps accurate across reorders (which
`pending_write_win` does, fixed up inside `bring_to_front()`/
`close_window()` -- see those functions' own comments). The bug was
silent and easy to miss by code review alone: the underlying write
still completed correctly on disk every time (verified via
`tools/tfs2_writer.py ls`), only the UI-facing completion callback fired
against the wrong window, so Notepad's Save As... button just stayed
disabled forever. Caught by clicking a second window in front of
Notepad before Save, not by reading the code -- worth remembering next
time a change wants to hold a `struct window *` past the callback it
was handed in.

## A window is an object; the WM holds a reference to it, not its index

`windows[]` was an array of `struct window` BY VALUE in activation
order, so a raise copied structs and a close compacted them, and the
same index named a different window after either. Nine globals (the
title-bar drag, the edge resize, the outline, the resize ask, the
content press, both hovers, the armed title button) plus the drag
source's target held indices across frames, and `wm_windows_moving()`
renumbered every one of them on every raise and close. A new held index
that missed that list named the wrong window silently -- the failure
the old entry above records, still possible years later.

Every real system separates a window's IDENTITY from its place in the
stacking order: X11 holds an XID and keeps a sibling list; Windows an
HWND and a z-order list; KWin a `Window*` and a separate
`stacking_order`; wlroots a scene node in a `wl_list`. SaunaOS now
follows that shape:

- **Each window is its own allocation**; `windows[]` holds pointers in
  the same activation order, so a raise or close moves pointers and a
  `struct window *` stays one window while it is open.
- **State held across frames is a `struct wm_ref`** -- the window's
  `open_seq`, resolved on use by `wm_ref_get()`/`wm_ref_idx()`, NULL /
  -1 once the window has closed, X11's XID shape. It is a STRUCT so that
  `windows[ref]` and `ref >= 0` do not compile: every use goes through
  a resolver, which is what made the conversion complete rather than
  merely likely.
- **A closed window is freed at the top of the next loop iteration**
  (`wm_windows_reap()`), not inside `close_window()`, so a pointer taken
  earlier in the same pass stays readable (with `open == 0`) instead of
  dangling.

Rejected: holding `struct window *` in the globals and nulling them at
close. That keeps a list to maintain, and a missed entry becomes a
use-after-free instead of a wrong window. A ref needs no list -- a
closed window simply resolves to nothing; `wm_window_closing()` only
puts away what the WM DREW for a capture (the outline's damage, the
armed button's look).

## Why the compositor uses one scene-wide damage region, not per-window exposure tracking

The window manager used to redraw everything -- `desktop_draw()`'s full
clear plus every window/taskbar/menu -- on any scene change at all,
including a once-a-second clock tick. Milestone 19's "real" dirty-rect
compositor replaces that with a scene-level damage-region accumulator
(`wm_damage_rect()`, `userland/apps/system/toywm/wm_render.c`) that's deliberately
separate from `gfx.c`'s existing pixel-level dirty-rect tracking
(`dirty_mark()`/`gfx_present()`'s blit-only-the-touched-bbox
optimization) -- that layer already existed and still does its job one
level lower, blitting only the touched region to the real framebuffer
after software rendering finishes. The new layer sits above it,
deciding what even gets *drawn* in software in the first place, via a
new `gfx_set_clip_rect()` primitive that gates `gfx_put_pixel()` (not
`gfx_get_pixel()` -- a caller reading existing pixels, e.g. to save
content before drawing over it, still wants the real framebuffer
regardless of the active clip).

The core design choice: when something in the damaged region needs
repainting, redraw *everything* within that region, back-to-front
(desktop, then windows in z-order, then taskbar/menus), rather than
computing which specific sub-rectangles got newly exposed by a move/
close/reorder. Explicitly tracking exposure would mean, for every
window-geometry change, diffing the old rect against every
window/desktop area now underneath it -- a real polygon-clipping
problem. Redraw-by-z-order-within-the-damaged-bbox sidesteps that
entirely: whatever should be visible in that region gets drawn last in
the correct order, so occlusion just falls out of the existing paint
order for free. The tradeoff is redrawing a few more pixels than the
minimal exposure set would require (anything already-correct inside
the damaged bbox gets repainted too) -- deliberately accepted as
"simple and correct" over "minimal and fragile," consistent with the
gfx.c dirty-rect layer's own bounding-box-not-rect-list tradeoff.
Verified directly via QMP: dragging Calculator off of Notepad and
confirming Notepad's revealed area redraws correctly and only the
damaged bbox is touched (`screenshots/2026-08-12/
compositor-exposure-after-drag.png`).

Damage sources are a mix of one automatic path and several explicit
ones, because not every scene change is a pure geometry diff:
`compute_window_damage()` (`wm_render.c`) diffs each window's
position/size/visibility against fields stored directly on
`struct window` (`last_x/y/w/h/last_visible`) every frame, which
catches drags/resizes/minimize/restore automatically. But z-order
swaps (`bring_to_front()`), open/close (`open_app()`/`close_window()`),
and interaction-driven redraws that don't change any window's rect at
all (desktop icon drag, `window_invalidate()`, focused-window key/wheel
delivery) all report their own damage explicitly, since there's no
before/after rect diff to detect them from.

Two real bugs surfaced only by interactive QMP testing, not by
re-reading the code:

- **Taskbar staleness on close.** Closing Calculator via its title-bar
  X left its taskbar button drawn (confirmed by screenshot -- code
  review alone missed it because the closing window's own rect *was*
  correctly damaged, just not the taskbar strip). The taskbar's button
  list/layout/tint depends on state outside any single window's rect,
  so `close_window()`, `open_app()`, `bring_to_front()`, and the
  visibility-flip branch of `compute_window_damage()` (minimize/
  restore of the frontmost window changes its own tint) all now also
  damage the taskbar strip explicitly
  (`screenshots/2026-08-12/compositor-close-taskbar-fixed.png`).
- **Desktop icon drag highlight sliver.** Dragging a desktop icon left
  a thin stale highlight-colored line on screen along the drag path.
  `desktop_draw()`'s selection-highlight rect draws 4px *above* the
  icon's own y (`y - 4`, to include the highlight border), but the
  drag's damage strip in `desktop.c` was anchored exactly at the icon's
  y with no top margin, so that top 4px escaped the damaged region and
  was never repainted over. Fixed with a
  `DESKTOP_DRAG_DAMAGE_MARGIN` applied to the damage strip's top edge,
  matching the highlight rect's own offset
  (`screenshots/2026-08-12/compositor-icon-drag-no-artifact.png`).

Deliberately out of scope in the Phase 1+2 round above (falls back to
the old full-screen repaint on any menu/taskbar-content-click/dialog
change, which is safe -- never worse than before, just not optimized):
precise damage reporting for those interactions. That's still open.

**Phase 3** (a later round): skip `draw_window_chrome()`/`on_draw()`/
`draw_resize_grip()` entirely for a window whose rect doesn't
intersect the frame's damage box, rather than calling them and letting
`gfx_set_clip_rect()` drop their writes -- `wm_render.c`'s
`window_intersects_damage()`, consulted in `wm_render_frame()`'s
per-window loop only when a damage box was actually reported that
frame. This is exactly the kind of change that turns a latent bug into
a visible one: `bring_to_front()` (`userland/apps/system/toywm/wm.c`) had only ever
damaged the newly-promoted window's rect, never the
previously-frontmost window's -- but that window's titlebar tint
(focused blue vs. unfocused gray) changes on every z-order swap too.
Under Phase 1+2 this was silently harmless: the previously-frontmost
window's chrome still got *called* every frame regardless, and its
tint pixels happened to fall inside whatever damage box was active in
every scenario tested at the time, so the missing damage report never
actually produced a wrong pixel. Once Phase 3 started skipping the
call itself for windows outside the damage box, that same gap became a
real bug -- a window that had just lost focus would keep showing its
old blue titlebar indefinitely, since nothing would ever call its
chrome-drawing code again until some other damage happened to cover
it. Fixed by having `bring_to_front()` damage the previously-frontmost
window's rect alongside the newly-promoted one. Verified via QMP:
opened two non-overlapping windows, swapped focus between them
repeatedly via taskbar clicks, confirmed both titlebar tints updated
correctly on every swap
(`screenshots/2026-08-12/compositor-phase3-focus-tint-fixed.png`).

The "redraw everything inside the box, back to front" half of this was
narrowed on 2026-10-04: a window is now drawn only inside its VISIBLE
REGION within the box -- see "A window is drawn only where it can be
seen". The box itself is unchanged.

## The taskbar/tray falls back to full-screen repaint on purpose, not as an oversight

`userland/apps/system/toywm/wm_tray.c`'s `tray_damage()` deliberately does NOT call
`wm_damage_rect()` -- it just sets `redraw_pending`, relying on
`wm_render_frame()`'s full-screen fallback, the same as menus/dialogs
(see the compositor entry above). This looks like it's leaving an easy
optimization on the table (the tray API shipped the same day as
Milestone 19's damage-region work), but an earlier version DID scope
tray/clock updates to just the taskbar strip via `wm_damage_rect()`,
and it caused two real bugs, both caught live on the user's own
machine rather than in QMP testing:

1. **Black desktop on GUI entry.** `tray_init()` (which registers the
   clock as tray item 0) runs during `wm_run()`'s setup, before the
   main loop starts. Its `wm_damage_rect()` call poisoned the very
   first frame's "no damage reported yet -- unknown, be safe, draw
   everything" full-screen fallback into a taskbar-only clip, so
   `desktop_draw()`/window chrome ran but had every pixel outside that
   strip clipped away -- the desktop was simply never drawn.
2. **Mouse cursor drift.** The once-a-second clock tick used to report
   no damage at all, which forced a full-screen fallback redraw every
   second -- an implicit, never-designed-as-such safety net that kept
   `wm_render.c`'s cursor-under-pixels snapshot (`cursor_under`, used
   by the cheap `wm_render_cursor_move()` path) resynced against the
   real screen. Scoping the tick's damage to just the taskbar strip
   silently removed that safety net, and the cursor stopped tracking
   correctly.

Both are root-caused and fixed in the same the git history `[Unreleased]`
entry (search "tray damage-scoping regression"). The fix was simply to
stop scoping tray damage at all, matching every other still-unscoped
piece of WM chrome -- not to fix the two bugs while keeping the
optimization. Scoping the tray/taskbar precisely is still a real,
open piece of the Milestone 19 compositor plan (`docs/roadmap/roadmap.md`), but
it needs the pre-loop-damage and once-a-second-safety-net issues above
solved properly first, not just reverted -- a future attempt should
budget for both, not assume the first bug found is the only one.

## An overlay forces a full repaint, because "declares no damage" is not the same as "is drawn unrestricted"

The Start menu, context menu, file picker and confirm dialog draw
outside any window's rect and declare no damage of their own. The
compositor's design note called that "falls back to a full-screen
repaint" -- and for a long time it was true, but only by accident: an
overlay frame usually had nothing *else* reporting damage either, so
the frame went unrestricted for that reason rather than because anyone
arranged it.

The moment something else declares damage in the same frame, the
fallback inverts. The frame becomes damage-limited, the overlay is
clipped away, and whatever was on screen before it stays there.
`wm_render_frame()` (`userland/apps/system/toywm/wm_render.c`) now discards the damage box
outright while any overlay is open, which makes the documented
behaviour actually hold instead of depending on a coincidence.

Blunt on purpose: giving each overlay a real damage rect is the better
end state and needs geometry that only `start_menu` exposes today (see
`docs/roadmap/roadmap.md`'s Milestone 12 entry). Correct-by-construction first,
precise later -- the same order the compositor's other phases took. See
the git history damage-sweep entry for the reproducer
and the two further bugs the change uncovered underneath it.

## Modifier keys ride alongside the key, they don't re-encode it

The input ring carries `(mods << 16) | key`. The KEY half is unchanged
and still terminal-encoded -- Ctrl-A is 0x01, Alt-B is ESC then 'b', as
the "Ctrl and Alt" section of `api/keyboard.h` has always described --
so `keyboard_getchar()` returns exactly what it always did and every CLI
consumer is untouched. The mods half is *additional*, read through
`keyboard_getchar_mods()` / `keyboard_try_getchar_mods()`.

**The motivating case is Shift-Tab.** Shift only swaps the layout's
character table, and Tab has no shifted variant, so Shift-Tab and Tab
are both 0x09 and a focus ring cannot cycle backwards. There is no way
to express it in the terminal encoding at all.

The alternative considered was another discrete `KEY_*` code, as the
`KEY_SHIFT_ARROW_*` and `KEY_CTRL_ARROW_*` families got. That was right
once and doesn't scale: each new GUI combination needs another constant
and another line in `keyboard.c`, and there are only ~32 free codes
before the Nordic block at 0xC4. A live "what is held now?" query was
rejected for the reason those families exist in the first place -- state
read after the fact can disagree with the keypress it describes. The
mods are sampled inside `keyboard.c`'s `emit()` (then `ring_push()`), at scancode-processing time, the
same instant the layout table picks between 'a' and 'A'.

Consequence worth knowing: `KEY_MOD_CTRL` is reported but a GUI should
rarely match on it, because Ctrl has *already* folded the letter away.
`key == 'a' && (mods & KEY_MOD_CTRL)` is never true; match 0x01. Shift
is the useful bit precisely because it doesn't fold the key.

`gui key <c> [shift|ctrl|alt|altgr]` sends them, and
`gui_apps.h`'s `on_key` grew a `mods` parameter -- four apps implement
it, so extending the signature beat a hidden accessor valid only during
the callback.

## A window's application identity is the KERNEL's, not the app's

The taskbar groups by application and `UAPP_SINGLE_INSTANCE` asks "is a
copy of me already running?". Both were keyed on `app_id` -- a string
each app declares about itself -- and that cannot be made safe.

**Two apps declaring the same string fail silently, in two directions.**
`WIN_REQ_ACTIVATE` returned the first window carrying the id, so if Task
Manager and System Settings both said `"system"`, launching Task Manager
while Settings was open would raise SETTINGS, answer "yes, your twin is
up", and Task Manager would exit 0 without ever drawing -- an app that
simply does not start. An app need not even be single-instance to be the
victim: it never asks, but its window is in the search set. And a taskbar
grouping by the string would merge two unrelated programs into one
button.

**No runtime check can catch it.** Two copies of ONE program legitimately
share an identity -- that is the case grouping exists for -- and they are
indistinguishable from a collision at the point of the check. A
build-time uniqueness check over the tree was considered and rejected: it
would keep a hand-maintained registry of names that must stay unique,
which is the "a fact someone has to remember to keep true" shape this
project has deleted everywhere else, and it does nothing for a binary
built outside the tree.

**So identity is derived, not declared:** the full path the owning
process was spawned from, taken from the scheduler at window-create time
(`scheduler_exec_path()`, `struct sched_process::exec_path`). Two
processes of one program share it; two programs never can; and no app can
influence it. `app_id` survives as a display name with no correctness
role.

This is what every real system does, and the giveaway is always the
fallback. Windows has AppUserModelID but groups by the EXECUTABLE when
none is set; macOS ties the bundle id to a bundle on disk; Wayland's
`xdg_toplevel.set_app_id` is a free string that is only dependable
because a compositor matches it against a `.desktop` FILE -- GNOME's
"my app doesn't group" bugs are almost all app_id/desktop-file
mismatches. X11 goes further and makes `WM_CLASS` a *(instance, class)*
pair. None of them trusts a self-declared name as the primary key.

Two consequences worth knowing. **The compositor receives a NUMBER, not
the path** -- `struct win_request_msg`'s only string field is
`WIN_TITLE_LEN` (32) while a path is `FS_PATH_MAX` (64), so shipping the
path would truncate it and two long paths sharing a prefix would collide
silently, reintroducing the exact bug. The kernel interns paths
(`app_identity_for()`) and hands out small indices. And
**`WIN_REQ_ACTIVATE` now takes no input at all**: a question whose answer
the asker cannot influence has no misdeclaration failure mode, and
`UAPP_SINGLE_INSTANCE` no longer needs an `app_id` to work.

## A shrinking window's compositor mapping keeps a POISONED TAIL

`comp_poison()` states the invariant: while a compositor is registered, a
window buffer's slot in its address space is never a HOLE, because the
compositor is a process and cannot be stopped mid-frame. That was written
for a window being DESTROYED, and it quietly did not cover one being made
SMALLER.

A shrink allocates new frames, remaps the slot to FEWER pages and frees
the old ones. But the compositor still holds the window's old width and
height -- it does not learn the new ones until it drains
`WIN_EV_CLIENT_RESIZED`, which is some frames later. Its very next blit
runs off the end of the new mapping into nothing, and the desktop dies.
Measured as a page fault in `ugfx_blit()` at exactly the pixel where the
old size passed the new one.

`comp_span` is the fix: the slot's extent is a HIGH-WATER MARK of every
size the window has ever been, and it never shrinks while the window
lives. Real frames occupy the first `pages` of it and the poison page
covers the rest, so a stale-size blit reads black for at most one frame,
which the compositor corrects the moment it adopts the new size. It costs
only page-table entries -- every poison page in the system is the same
borrowed frame.

The general lesson is the one the original entry already half-stated: a
ring-0 component becoming a process turns every "and then it will notice"
into a race, and an invariant written for one lifecycle event has to be
re-read against every other one that changes the same state.

## The title bar's icon is the compositor's, and the client never names it

Every window's title bar carries its app's icon at the far left, and
the client is not asked for one. It is resolved exactly as the taskbar
button's already was: the window carries the `app_id` its client
declared, a `.desktop` entry carries `AppId=`, and `wm_window_icon_name()`
matches the two.

**That is Wayland's model, arrived at from the same direction.** A
client calls `xdg_toplevel.set_app_id` and the compositor finds the
artwork; `xdg-toplevel-icon-v1` came years later and only for the rare
client that genuinely needs to override it. X11 did the opposite --
`_NET_WM_ICON` is pixel data the client uploads -- which means every
toolkit ships its own scaling, an application can hand the compositor
anything, and the same app renders differently under two window
managers. SaunaOS has the Wayland arrangement already and there was no
reason to add a second, worse one beside it.

**Which is also why nothing new was added to the protocol.** A window
already had everything needed; what was missing was a second reader of
it. The lookup moved out of `wm_taskbar.c` to `wm.c` for that reason
alone -- "which app is this window" is a property of the window, not of
the strip that happened to be the first to draw it.

**Whether to show one at all is decided by whether one DECODES**, not
by whether a name resolves. `title_icon()` returns the picture and the
rect together, so a window whose artwork is missing (Crash Test, on
purpose) gets neither -- rather than a clickable square with nothing
visible in it, which is what a separate "where would the icon go"
helper would have produced. `gui windows --json` reports that same rect,
so a test asserts on what the compositor actually did instead of
re-deriving the geometry and drifting from it.

**Clicking it opens the window menu**, which is what Windows' system
menu, KWin's window-menu button and XFWM all do with that
corner. It opens on button-DOWN -- `docs/gui-guidelines.md` names a
menu as the documented exception to arm-then-commit-on-release -- and
it is anchored under the icon rather than at the cursor, because a menu
attached to a fixed piece of chrome should not move with the pointer.
It shares one implementation with the right-click menu
(`wm_open_window_menu()`); a second copy is precisely where Close would
have drifted back from `wm_request_close()` (ASK the client) to
`close_window()` (seize it), which this file has already shipped once.

GNOME deleted the titlebar icon and macOS never had one outside
document proxy icons, so this is a choice rather than a necessity --
but SaunaOS's chrome is Windows/KDE-shaped everywhere else, and an icon
in that corner is what makes the window menu discoverable at all.

## The overlays became a table, because the hover half kept being forgotten

Six popups the panel draws itself -- the Start menu, the context menu,
the calendar, the volume flyout, the file picker, the confirm dialog --
were each wired into the frame loop by hand. The click order lived in
`wm_input.c`, the draw order lived backwards in `wm_render.c`, and the
hover was wherever each one's author had put it. They are a registry
now (`userland/apps/system/toywm/wm_overlay.h`), the same move `display_driver`,
`block_device` and `sound_device` already made.

**The hover is what forced it, because forgetting it fails silently.**
A mouse move alone takes the compositor's cursor-only path -- no scene
repaint -- so a highlight derived from the live pointer inside a draw is
painted only when something ELSE asks for a frame. On an idle desktop
that is the clock, once a second. Of the six, two tracked a hovered
element and damaged their own rect, two more did the same from a
different call site under a different condition, one forced a
FULL-SCREEN repaint per move, and one did nothing at all -- and that
last one looked exactly like the sixth, which was simply never wired
up. Four arrangements for one behaviour is the shape this project
converts to a table on sight; what made it urgent is that the wrong
answer is invisible rather than wrong-looking.

**The table drives drawing and clicks TOO, and that is the load-bearing
part.** A hover-only registry would have left forgetting to join it
failing the same silent way -- the problem restated one level up. With
all three verbs on the same row, an overlay left out of the table never
appears on screen and cannot be clicked, which nobody ships. That is
the difference between a convention and a mechanism.

**What real systems do, and why this is not that.** In Wayland the
compositor sends `wl_pointer.enter`/`leave`/`motion` to whatever
surface is under the pointer: being a surface IS the registration, and
there is nothing to forget. KWin and Mutter get the same property from
hit-testing a scene graph. The honest comparison for what SaunaOS had is
X11, where a window receives `EnterNotify` only if it selected that
event in its mask -- and "forgot to select the event" is a classic X
bug, which is precisely what happened here. The panel's popups are not
surfaces (they are drawn straight into the compositor's own buffer), so
there is no scene graph for hover to fall out of; the table is the
smallest thing that gives the same guarantee. **If these popups ever
become real toolkit surfaces, this table is what they replace** -- the
toolkit already routes motion to widgets at every depth.

**Two details worth stating.** `hover_at()` returns an OPAQUE TOKEN
rather than a rect or a widget: any two controls must differ, the same
control must repeat, and 0 is none -- which lets one comparison in the
core serve a menu row, a slider, a `<` button and a dialog button with
no shared vocabulary between them. And **nothing re-hovers while the
primary button is down**, moved out of the two dialogs that had that
rule and applied to all six: a control being dragged or armed must not
hand its highlight to whatever the pointer passes over.

## A right-click on a client's content belongs to the CLIENT, not to the window manager

Until Minesweeper, `wm_handle_right_click()` walked the window list and
opened the window menu for a right-click anywhere on a window --
including the middle of the app's own pixels. That was fine while every
window was drawn by the WM itself, and it quietly became a hole once
windows belonged to separate processes: **no ring-3 client could ever
receive a secondary click**, so no app could have a context menu, a
paste target, or -- the case that finally made it matter -- a way to
flag a mine.

**What real systems do.** All three give the button to the client and
claim it only on chrome. Windows sends `WM_RBUTTONDOWN` to the window
procedure and reserves the system menu for the title bar, the icon and
Alt+Space. X11 delivers button 3 to the client, and window managers that
want it take a MODIFIER chord instead (Alt+click in most of them,
KWin included). Wayland has no ambiguity at all: the compositor draws
the decorations, so anything inside the surface is the client's by
construction. SaunaOS was the outlier, and not deliberately -- it was the
shape a single-process WM had left behind.

**The split now.** `wm_handle_right_click()` tests the window's CONTENT
rect (`window_content_x/y/w/h()`) and, for a real client, raises the
window and sends `WIN_EV_MOUSE_DOWN` with button bit `0x2`. Everything
else -- the title bar, the 1px border, the resize margin, the taskbar
button, the desktop -- keeps the menu. The window menu is therefore no
longer reachable from the middle of an app's window, which is the
bargain every desktop above makes, and four ways in remain (the title
bar, the app icon, the taskbar button, Alt+F4).

**The bug this would have shipped without the second half.** A press is
released by the button that made it. `content_pressed` -- the WM state
that routes drag-tracking and the eventual `MOUSE_UP` to the pressed
window -- was hard-coded to end when bit `0x1` went up, because the left
button was the only one that ever set it. Arming it from a right-click
without that fix leaves a client holding a `MOUSE_DOWN` that is never
followed by a `MOUSE_UP`, which is precisely the bug `wm_input.c`
already documents shipping once for the left button ("keyboard input
worked and mouse input did not"). Hence `content_pressed_btn`.

**And the toolkit had to be told, or every app would have regressed.**
`uapp.c` routed any `MOUSE_DOWN` to the widget router, the focus ring
and the button group, because only one button had ever arrived. Deliver
a second one and a right-click starts arming Calculator's keys and
committing menu items. Qt and GTK both hand every button to the app and
act on button 1 alone; Toykit does the same now -- widgets on `0x1`,
`on_press` on everything -- so an app that has never heard of a
secondary click is unchanged, and one that wants it reads `buttons`.

**Why not make it opt-in per client.** A `WIN_HINT_*` saying "send me
right-clicks" was the conservative option and was rejected: it invents
a mechanism none of the three reference systems has, it makes the
default behaviour the wrong one, and the thing it protects -- a window
menu over app content -- is a convenience no real desktop offers.

## A key release is a new event type, and the four modifier keys are keys

`WIN_EV_KEY` was press-only. A client could know a key had been STRUCK
and never that it was HELD -- and "is W down right now?" is the entire
input model of a game, a drag modifier, or push-to-talk. Everything in
this tree edits text or clicks buttons, both of which act on the press,
so nothing had noticed.

**What everyone else does**, because press-only was the outlier here and
not a considered position: X11 sends `KeyPress` and `KeyRelease`;
Wayland's `wl_keyboard.key` carries a pressed/released state, and
`wl_keyboard.enter` additionally hands a client the set of keys already
held when focus arrives; Windows sends `WM_KEYDOWN`/`WM_KEYUP`. All
three keep text entry a separate concern -- Wayland literally splits it
into `text-input-v3` -- which is exactly what `api/keyboard.h` already
argued for when it made modifiers LATCHED at press time rather than
queryable as live state. So this is an addition beside that decision,
not a reversal of it.

**A separate event type rather than a flag on `WIN_EV_KEY`.** A client
written before this existed never asked for the new type and simply
never sees one; a flag on the press would have made every existing
client start receiving events it would decode as presses. That is the
promise `ui/uapp.h` makes about optional callbacks, kept at the layer
where it has to be kept.

### The release cannot ride the console byte stream, and that is what shaped it

The obvious implementation -- push releases where presses already go --
is impossible, and the reason is worth stating because it looks like an
arbitrary refusal. Presses go through `tty_input()` into the console
terminal: `keyboard.c` states that every code it produces fits in a
byte, which is what lets fd 0 be `read()`. A release is not a byte, and
a line discipline has no use for one -- nothing in `klineedit.c` would
ever ask whether W has come up. Pushing releases into that stream would
put bytes in front of every shell in the system to serve a consumer that
is not a shell.

So releases needed a path of their own. The first one was a parallel
transition queue beside the console's ring (0caef160); it is superseded
by the next entry, one ordered key stream.

### The modifier keys needed codes of their own

`KEY_SHIFT`, `KEY_CTRL`, `KEY_ALT` and `KEY_ALTGR` (0xF796-0xF799) exist
**only in the compositor's key stream** and are never pushed into the byte
stream -- pressing Shift must not put a byte in front of a shell, and
`klineedit.c` would otherwise have to learn to ignore four new codes.

They exist because a modifier produces no character, so it produced no
key event at all: it was only ever a bit riding along with some other
key. Doom is the worked example that forced the issue -- fire is Ctrl,
run is Shift, strafe is Alt, so **three of its five stock controls were
invisible to a client**. Left and right are the same key here, exactly
as `shift_pressed`/`ctrl_pressed` already treated them and for the same
reason Super does not distinguish sides; AltGr stays separate from Alt,
which is the one distinction this driver has always made and the one
that matters on a Nordic layout.

### A release carries what the PRESS produced

The driver remembers, per evdev keycode, which code that key's press
emitted, and the release carries the same one. Press W, hold it, press
Shift, release W: the release reports `'w'`, not `'W'`. A client that
watched `'w'` go down and saw `'W'` come up would clear nothing and hold
`'w'` for the rest of the session.

X11 and Wayland avoid this by delivering PHYSICAL keycodes and letting
the client translate with XKB. Doing the remembering in the driver keeps
one vocabulary on the wire, which is the property worth having here --
a SaunaOS client has no XKB and should not need one.

**The subtlety is autorepeat, and the rule is FIRST PRESS WINS.** A held
key repeats, and the repeats are translated afresh -- so W held while
Shift goes down starts reporting `'W'`. Recording each repeat would make
the eventual release report `'W'` and strand `'w'`. Recording only the
first press means the release always ends the hold it started. (Within a
single press the LAST push still wins, which is what makes Alt-B --
pushed as ESC then `'b'` -- release as `'b'`.) A non-zero remembered
code doubles as "this key is already down", so no separate held flag
exists to disagree with it.

**The residual limitation, stated rather than hidden**: a client keyed
on the translated code still sees the repeat `'W'` as a new key going
down, with no release ever coming for it. The real fix is to carry the
physical keycode alongside the translated one, which needs the byte
stream to carry a keycode it currently cannot. Nothing needs it yet: a
client that keys its held-set on what it received and tolerates an
unmatched release -- which it must anyway, see below -- is unaffected.

### The compositor's raw-key slot had to become a queue

`wm_rawin.c` held ONE key per frame, with a comment arguing that two
keys inside one 100Hz frame is not something the hardware can produce.
That was already optimistic under autorepeat and a slow frame, and it is
simply wrong now: a press and its release routinely land in the same
pump, as do a modifier and the key it modifies.

The cost of losing one changed too, which is the real argument. **A
dropped press is a keystroke the user repeats; a dropped release is a
key the client believes is held forever** -- in a game, a player who
will not stop walking. Both are a queue now, and the mouse's coalescing
is unchanged and still right for motion.

### An unmatched release is legal

The WM claims some presses as shortcuts -- Super toggles the Start menu,
Alt+F4 closes a window -- and those act on the PRESS, per
`docs/gui-guidelines.md`'s arm-then-commit rule; firing them again on the
way up would toggle the Start menu twice per keystroke. The release is
delivered to the focused client regardless, so a client can see a
release whose press it never saw. It must tolerate that. Every real
system produces the same shape -- an X11 grab does exactly this -- and
ignoring an up you have no down for is the correct implementation
anyway.

### Proving it needed a client that keeps a held set

`tools/tests/gui/keyup_test.py` drives `userland/tests/winclient.c`, which now
tracks what is currently down. The check that carries the test is the
one using `QMPSession.key_down()`: `send-key` presses and releases in
one go, so a test built on it cannot tell a working release path from a
guest that invented the release itself. Leaving the key physically down
and requiring the client to still report it held several frames later is
what nothing press-only can pass. Disabling `on_key_up` in `uapp.c`
turns 5 of 10 checks red, and the last one reports "still holds 5 keys"
-- a stuck key, seen from inside the client.

## One ordered key stream for the compositor, not a press queue beside a release queue

**While a compositor is attached, every key event goes to ONE ordered
queue of down/up edges** (`keyboard_try_get_key()`, kernel/drivers/
input/keyboard.c) and nowhere else: each press as its translated code
(autorepeats and dead-key output included), each release, and both edges
of the modifier keys. That is Linux evdev's shape -- one stream of
`EV_KEY` events with a value of 1, 2 or 0 -- and Wayland's
`wl_keyboard.key`, which carries pressed and released in one ordered
event.

**Why not the obvious split.** Presses already went to the console's
ring for terminals, so the first design (0caef160) put releases on a
second, parallel queue and the compositor read one press then every
release per poll. Two queues read separately cannot keep ORDER: a press,
its release and a second press queued between two polls came out press,
release, release, press, and the second key stayed held for any client
tracking key-up. Pairing them with position markers was tried and
rejected in review -- the two queues had opposite overflow policies, so
an evicted marker made every later one pop the wrong key. With one queue
the order is simply the order things happened.

**Never lose a release.** A press is admitted only while the free slots
after it still cover the release of every key whose press is queued and
unreleased; on overflow the newest press is refused whole, with its
release, and nothing queued is evicted. The positional stream
(`keyboard_try_get_physical()`, `WIN_EV_KEY_PHYS`) keeps the same rule.
`win_input_poll()` reads every input source only while the compositor's
queue has room for input, leaving the rest queued, and takes keys and
positional edges in turn -- each slot to the stream not served last --
so neither starves the other. In that queue a release -- a key's, a
position's, a button-up edge -- is never evicted: a full queue sheds
only other input, and with none refuses the new event. The kernel's
notices (SCREEN, FONT, SETTING, one FSWATCH per watch) stay in the same
queue in arrival order -- a SCREEN must not jump ahead of motion sampled
under the old mode -- and coalesce by moving the newest to the end, so
at most a known number are ever queued; input never takes those slots,
so a notice is never refused. A lost release (an
i8042 overrun) costs one slot until the key is pressed again, bounded by
the keys tracked, which each ring is sized to exceed twice over. PS/2
Pause, which has no break code, gets its release from the wire driver
at once, so every layer sees a press and a release.

**The streams belong to the compositor ROLE.** Every role change -- a
restart that keeps the screen held, a handoff -- empties both, owed
releases included (`keyboard_events_attach()`), so a new compositor is
never handed its predecessor's Enter or Ctrl+Q, nor a release for a
press it never saw; while the screen is held with none attached, keys go
nowhere. The console terminal gets keys only while no compositor is
attached and the screen is not held, so it holds nothing stale when the
keyboard comes back.

## A window has two buffers, both mapped, and present passes an index rather than remapping

The File Manager flickered on every selection: a flash of panel
background where the rows should be. The cause was not in the app. A
window had ONE buffer, the client drew straight into it, and
`comp_map()` mapped those same physical frames into the compositor --
which repaints on its own cadence, because the taskbar clock forces a
repaint every second whether or not any client has presented. One
buffer, two readers, no synchronisation. `WIN_REQ_PRESENT` said "the
client has finished drawing; composite it", but nothing stopped the
compositor compositing before that.

An app that clears its whole surface before drawing -- which `files.c`
does, and which is the ordinary way to write an `on_draw` -- therefore
had a window in which the buffer held nothing but background, and the
compositor could read it there.

**Wayland's answer, for Wayland's reason.** A client attaches a buffer
and commits it; the compositor never reads one that is being drawn.
That is not a refinement there, it is why the protocol is shaped that
way, and the same shape ports directly.

**Both buffers stay mapped, in both address spaces.** The obvious
implementation is to keep one virtual address and remap it to the other
buffer on each present -- and that costs a page-table edit and a TLB
flush per frame, in the client's address space and the compositor's, on
the hottest path there is. Mapping both once at `base` and `base +
WIN_BUFFER_HALF` makes a flip an integer in a message. A window's slot
is 64 MiB and the largest buffer `WIN_CLIENT_MAX_W * WIN_CLIENT_MAX_H *
4` is 8 MiB, so address space was never the constraint.

**Contiguous physical memory is the constraint**, and it is why the
failure mode is what it is. Each buffer is a `pmm_alloc_contiguous()`
run -- contiguous so the kernel-visible pointer can be a plain
`uint32_t *` over the whole buffer rather than a per-page walk on every
composite -- and that allocation is ALREADY what refuses a window when
memory fragments. Doubling it doubles the pressure. So a window whose
second allocation fails is created **single-buffered** rather than
refused: it tears exactly as every window did before this existed, which
is strictly better than not opening. `front` stays 0, the flip is a
no-op, and neither the client nor the compositor needs a special case --
which is the property that makes the degraded path safe rather than a
second code path to get wrong.

**The flip happens inside the request**, before the event is queued and
before the ring-0 presentation hook runs. A client must know which
buffer is safe to draw into the moment `present()` returns, and the
compositor must never be pointed at a buffer the client has already
started on; doing it in the other order leaves a window where both are
true at once. The request returns the new front index biased by one, so
zero still means "refused" -- the same trick that keeps a sentinel out
of the value space.

**The invariant is tested as memory, not as a flicker.** Catching a torn
frame means sampling the screen fast enough to land inside one client
redraw: timing-dependent, flaky, and -- worst -- a check that passes
MORE often the faster the machine gets, which is the wrong direction for
a regression test to fail in. What actually has to hold is that two
pointers differ, and that is decidable: `winshare`'s "a present flips
the buffer" writes a marker into the back buffer, asserts the
compositor's front view cannot see it, presents, and asserts it now can.
Verified by deleting the flip and watching exactly that test go red.

## The pointer's shape is NAMED by the client and CLAMPED by the compositor

An I-beam over a text field is a request the client has to make, because
it is the only thing that knows where its text is — and one the
compositor has to be able to overrule, because a client is a separate
process that can be slow, wedged or dying.

**Why the client names it rather than drawing it.** X11 let a client
supply a cursor image, and Wayland's original `wl_pointer.set_cursor`
did the same; both meant every client loading the cursor theme, and
Wayland eventually added `cursor-shape-v1` to undo it. Windows settled
the same way: `WM_SETCURSOR` arrives, the app calls `SetCursor(HCURSOR)`,
and the system paints. SaunaOS has no choice anyway — a client draws into
its own buffer and the sprite is composited above every window — but
`cursor_theme.h` had already committed to the layering in its header
comment ("an APP names a shape, the COMPOSITOR owns the theme") and
shipped a `text` shape in both themes. What was missing was purely the
message.

**Why not a region list.** The rejected alternative was a client
publishing text-region rects the compositor hit-tests itself: no round
trip and no latency. It is a second geometry model that goes stale on
every scroll and resize, and it can only ever express "text" — a wait
cursor, or a drag cursor later, needs a different mechanism beside it.
A named shape costs one message per CHANGE and expresses all of them.

**Why the client's list is shorter than the theme's.** A theme has six
shapes; `WIN_CURSOR_*` has two. The resize cursors are the compositor's
own conclusion about a frame the client does not own, and a client
naming `resize-h` would be claiming an edge it cannot drag. Keeping
`enum wm_cursor_kind` and `WIN_CURSOR_*` as two lists with an explicit
mapping is the same call `cursor_theme.c` already made between the WM's
enum and the file format's order, and for the same reason: adding a
shape to either must not silently re-point the other.

**Why the clamp is the load-bearing part.** Honouring a client's named
shape everywhere would mean the last shape it named outlives the pointer
being over it — and "it will notice" is exactly what stops being true
when a component becomes a process (the same lesson the poisoned
compositor mapping records). `client_cursor_at()` honours the shape only
inside that window's content area, only for the topmost window at the
point, and never under the taskbar or an open popup. That bounds every
failure — a dropped event, a wedged client, a client that never resets —
to "a wrong shape inside one window until the pointer crosses a
boundary", which needs nobody to notice for it to end. It costs one
hit-test the compositor was already doing to route input.

**Why the value rides the event.** Every other client→compositor event
here is thin: it says a window changed and the compositor re-reads with
`WIN_REQ_WINDOW_INFO`. That is right when the detail does not fit in 24
bytes. A shape is one small int, `WIN_REQ_WINDOW_INFO`'s four return
slots are all spoken for, and a round trip would sit between the pointer
entering a field and the shape changing — the one place here where a
frame of latency is visible. The cost is that a DROPPED event (a full
queue) is not recoverable by re-reading; the clamp is what makes that
bounded rather than permanent.

**Why the redraw hook is a comparison, not a flag.** A client answers a
motion event some frames later, so the shape usually changes while the
mouse is standing still — and the cheap render path only runs on a move.
`wm_cursor_shape_changed()` compares the resolved shape against what was
last actually drawn, which is the same shape `prev_cursor_*` takes
("where the sprite really is", not "where we think we put it"): there is
no dirty bit for a future caller to forget to set or to clear.

**Why a widget slot AND an app call.** Text is not one widget here.
`uui_textbox`/`uui_textview` declare `WIN_CURSOR_TEXT` in
`uui_widget_ops.cursor` and every app that ever uses one gets the I-beam
with no code — that is the router's whole purpose, and the alternative
was every app re-implementing the same hit-test-then-set. But Notepad
draws its document itself and the Terminal draws a character grid, and
those are the two most obviously text-shaped surfaces in the system. So
the app-facing `uapp_set_cursor()` exists for them, called after the
widget tree has answered so an app has the last word over its own
window. The Terminal names its shape ONCE at open rather than tracking
motion, because its whole content area is text — which is exactly what
xterm does, I-beam over its own scrollbar included.

The slot is optional and nothing enforces it: NULL means
`WIN_CURSOR_DEFAULT`, which is the right answer for almost every widget.
That is why `tools/checks/check_widget_ops.py` has no rule about it, unlike
`release` beside `press` — a missing `cursor` fails at nothing.

## The busy pointer has two sources, and every client is pinged on a cadence

`wait` shipped in both cursor themes with no caller, alongside `text`.
Wiring it raised a question `text` did not: who decides an app is busy?

**Two sources, because neither covers the other.** An app knows when it
is about to do something slow ON PURPOSE — Notepad writing a file, Image
Viewer decoding a JPEG — and can say so before it goes quiet. That is
Win32's `SetCursor(IDC_WAIT)` idiom and it is the only source that can
distinguish "working" from "broken". But the case where a busy pointer
matters most is the one an app cannot report: it is wedged, and naming a
cursor needs the event loop that is wedged. So the compositor raises
`WAIT` for a window that has stopped answering pings, and lets it
OUTRANK whatever that window last named. A stale `TEXT` from a client
that died mid-motion must not survive the client.

**`uapp_busy_begin()`/`uapp_busy_end()` rather than two
`uapp_set_cursor()` calls,** because the second one would have to name
what to go back to, and every app would answer that differently and
wrongly — the pointer sitting over a document would get an arrow until
the next mouse move. The toolkit remembers. It deliberately does not
nest: there is one level of caller today and a depth counter would be
machinery for a case that does not exist.

**The request lands even though the caller is about to block.** It is a
syscall, so the shape reaches the kernel synchronously and the
compositor reads its own queue on its own schedule. The rule is only
that it must be sent FIRST — an app that starts the slow work and then
says so has already lost.

**Why the ping needed a cadence.** `wm_client_ping()` had exactly one
caller: `wm_client_send_close()`. So `not_responding` — and therefore
the title bar's `(Not Responding)`, and now the busy pointer — could
only ever appear while the user was trying to close a window, which is
the one moment a hang is least surprising and most likely to be
explained by the close itself. A window that wedged while nobody was
touching it looked perfectly healthy forever.

`WM_PING_INTERVAL_DEFAULT` is 2s against a 3s timeout. It measures from
the last ASK rather than the last answer, reusing `ping_sent_tick` —
which outlives the serial a pong clears — so a window is only asked
again once the previous answer has landed and worst-case detection is
interval + timeout. The cost is one wakeup per client per interval: a
ping is an event, and an event wakes a client blocked in
`sys_wait_event()`. That is 2s against the 30ms the Terminal already
ticks at, and it buys the only liveness signal this desktop has.

**What the cadence deliberately does NOT change: a hung window nobody is
closing still raises no dialog.** `check_liveness()` gates that on
`close_asked_tick` and it stays gated. A modal appearing on its own, over
whatever the user was doing, for a window they never touched, is worse
than the hang — that reasoning predates this change and the cadence does
not weaken it. The title bar mark and the pointer are ambient; the
dialog is an interruption.

**The consequence to accept:** an app that blocks for longer than the
timeout on purpose now gets `(Not Responding)` as well as the busy
pointer. That is what Windows does, and suppressing the mark for an app
that had named `WAIT` would let a genuinely hung app hide behind one
call. The honest reading is that the two marks say different things —
"this app said it is working" and "this app is not answering" — and an
app that is both really is both.

## The console stops presenting under a desktop, and a panic overrides that

The framebuffer console draws into a kernel-owned back buffer and
publishes it with one full blit. Nothing on that path asked who owned the
screen, so any ring-3 process writing to fd 1 painted the whole text
console over the desktop. `dmesg` covered 100% of it; DOOM was how it was
noticed, because doomgeneric prints a startup banner and DOOM is the
loudest program in the tree.

**Suppress the PRESENT, not the drawing.** The back buffer is the
kernel's own and nobody is looking at it while the desktop is up, so
drawing into it costs nothing and is what keeps the text. Stopping
`fb_putc` as well would leave a hole in the console's buffer and its
scrollback, and returning to the console would then show a screen that
never existed. This is exactly Linux's `KD_GRAPHICS`: fbcon keeps
tracking the text and stops painting, and switching back to the VT shows
you what accumulated.

The precedent was already here and applied to one caller: `vga_reflow()`
skips its `fb_clear()` under a compositor, and its comment names the
mechanism ("fb_clear() ends in vga_present(), which blits the console's
whole buffer over whatever the desktop has on screen"). The guard just
never moved to the place every caller passes through.

**A PANIC MUST OVERRIDE IT, and that is why there are two entry points.**
The fault handler calls `vga_present()` explicitly, because a panic halts
without ever reaching the idle loop that normally publishes. Guarding
that call would have made every panic under a running desktop invisible —
the machine would stop with the desktop's last frame on screen,
indistinguishable from a hang, which is the single worst thing to break
while fixing a cosmetic bleed. So `vga_present()` is the routine path and
carries the check, and `vga_present_force()` ignores it.

**Default-safe, in that direction specifically.** A new routine caller
gets the check without knowing it exists; the two callers that mean to
paint over whatever is there — the panic report, and `vga_resume()` — say
so. `vga_resume()` uses the forced form even though it runs after the
compositor has already been deregistered: a repaint whose whole purpose
is "the desktop is gone, show the console" must not become silently
skippable if someone later reorders `win_server_set_compositor()`.

**Where a GUI-launched program's output goes was left alone.** A child
inherits the WM's fds, so it still writes to `tty0` — now invisibly, and
readable after the desktop exits. Sending it to the kernel log instead
would show it in `dmesg` while the desktop is up, which is better for
debugging, but it makes a GUI-launched process's fds differ from a
shell-launched one's for no rule anyone could state. Discarding it would
destroy the output of an app trying to report why it failed to start.
Fixing the paint fixes every writer at once, which neither of those does.

**And it is not an argument for `Terminal=`.** The question "should DOOM
open a Terminal window to show that text?" has a clear answer: no. No
desktop shows a GUI app's diagnostics that way, and it would put a window
in front of the user on every launch. freedesktop's `Terminal=true` is
for programs whose INTERFACE is a terminal — `edit`, `tosh` — which SaunaOS
still cannot launch from the desktop at all. That is a real gap and it is
on the roadmap; it is a different feature from this bug.

**A ring-3 crash no longer takes the override** (2026-10-02). The
fault handler used to force-present for EVERY fault, so a crashing
app -- or the compositor itself -- flashed the whole text console over
the desktop for the second it took init to restart it, too briefly to
read. It now forces only when the fault is unrecoverable; a ring-3
crash goes through the routine path like any other output. What the
user sees instead is the next entry.

## A crash is said in the desktop's voice: a held frame, a notice, a dialog

Two things went wrong when a ring-3 program crashed. An app's crash said
nothing on screen at all -- its window vanished and a report landed in
`/var/crash`, found only by someone who knew `crashlog`. And a crash of
the COMPOSITOR flashed the kernel console for about a second, which is
too short to read and long enough to alarm.

**What real systems do.** Windows' display driver recovery (TDR) keeps
the last frame, blanks briefly, and says afterwards "Display driver
stopped responding and has recovered"; Windows Error Reporting and
Reliability Monitor hold the per-app record. macOS shows "<App> quit
unexpectedly" with Reopen and a report. KDE's DrKonqi notifies with
Details, and GNOME's ABRT keeps a list. Linux's own kernel side is
`signal(7)`'s "Core" default action: a crash is a signal whose default
dumps core, which is why a `SIGSEGV` sent by `kill` counts too. SaunaOS
copies the SHAPE of all four: a notice, a dialog, a list, and a frame
held across a compositor restart.

**The held frame is the KERNEL's, because nothing else is left.** When
the compositor dies, its windows' memory goes with it and init has not
started the next one yet. The kernel still has the scanout, so
`win_surface_hold_frame()` copies the front buffer into the console's
back buffer, dims it, draws a "Restarting the desktop" card, and
`vga_present()` goes quiet (`vga_held()`) until a new compositor
registers or `VGA_HOLD_S` passes -- then the console comes back, because
a desktop that is not returning must not leave a picture of itself
standing in for a hung machine. Only a compositor that CRASHED holds --
a fault, or a signal whose default dumps core (`signal_dumps_core()`). A
clean exit or a `SIGTERM` is someone asking the desktop to go, and hands
the screen straight back.

**The WM learns of a crash from the kernel, not by inference.** A window
disappearing is also what a clean exit looks like, and watching
`/var/crash` would miss a crash whose report was refused (a busy
filesystem, the legacy loader). So the kernel keeps a ring of this
boot's last eight ring-3 crashes as `QUERY_CRASH` records, each with a
monotonically increasing `seq`, noted BEFORE any refusal; the WM polls it
twice a second and tells each `seq` once. A restarted WM reads the ring
at startup, and a toywm crash within the last minute becomes "The
desktop restarted after a problem". A record says whether a report was
saved, so a refusal is said, not hidden.

**The notice is a PASSIVE overlay.** It takes clicks on its own cards
and nothing else, does not count as "a menu is open", and expires after
12 s unless the pointer is on it. An ordinary overlay would have
swallowed the next click anywhere on the desktop, which is the wrong
cost for a message that needs no answer.

**One app, two faces.** `/bin/wm/apps/crashreports --report <path>` is
the dialog (the notice's Details), and with no argument it is the list
(Start menu, and the dialog's All reports). They parse the same report
header and say the same things in the same words, which two programs
would drift apart on. The dialog has its own `app_id` because the WM
remembers a window's size per id.

**A core-dumping signal writes a report too.** `SIGSEGV`, `SIGILL`,
`SIGFPE` and `SIGABRT` whose default action kills the process now
write `Killed by SIG<name>`, as Linux dumps core for them. Without it
Crash Test's "crash the desktop" -- a `SIGSEGV` sent to toywm -- would
restart the desktop with nothing to say why.

## A client may post an event to itself, and only that

`WIN_REQ_EVENT_PUSH` was compositor-only, and for a good reason: it is
the one request in the protocol that reaches across processes, so a
client able to call it could synthesise a keystroke into any other
program. The protocol's entire access-control story is "a window belongs
to a process", and that request is the exception.

Threads made the restriction cost something. A Toykit app blocks in
`SYS_WAIT_EVENT`; a worker thread that finishes has no way to wake it,
so the completion is only noticed on the next `tick_ms` — and the whole
point of moving work off the event loop was to stop paying a cadence.
Every real toolkit solves this the same way and calls it something
different: Qt `postEvent`, GTK `g_idle_add`, Win32 `PostMessage`, and a
Wayland client an eventfd in its poll set.

**The relaxation is bounded twice: the target must be 0 ("me") and the
type must be `WIN_EV_USER`.** Bounding the target is the obvious half —
a process can already do anything it likes to its own state, so letting
it wake itself grants nothing new. Bounding the TYPE is the half worth
explaining: without it a client could push itself a `WIN_EV_KEY`, and
while that harms nobody else it would make "an event of type KEY came
from the compositor" false, which is a property a diagnostic reading a
log should be able to rely on. A stray self-post can never be mistaken
for input.

**Two numbers, not a pointer.** An event here is a message — fixed
layout, pointer-free, readable in a log — which is why the protocol
spells every other event out field by field rather than copying a
struct. A worker with a larger result puts it where both threads agreed
and posts an index. That also keeps the door open for the payload to
cross a process boundary later, which a pointer would have closed.

## The hardware cursor: the kernel moves it, the compositor shapes it

The plane the M41 migration measured away (see the entry above on the
ring-3 migration) is consumed now: `wm_hwcursor.c` defines the sprite
over `WIN_REQ_FB_CURSOR` and the software sprite stands down. Three
calls were real forks.

**The kernel moves the plane; the compositor never sends a position.**
`win_input.c` calls `gfx_hw_cursor_move()` at the exact line it already
holds screen coordinates for the compositor's mouse event -- so pointer
motion costs ZERO syscalls, and the plane moves even before the WM's
event loop wakes. The alternative (everything through the request, one
syscall per motion at compositor cadence) was cleaner layering and
strictly worse at the one thing a pointer must be, which is immediate.
On QEMU + virtio-gpu the host renders the plane as the actual host
pointer, so motion is host-latency and crossing the window edge has
nothing to hand over -- the seamlessness this was built for.

**The handover is per SHAPE, not per boot.** `wm_hwcursor_sync(kind)`
answers for the shape being resolved this frame: a themed shape that
fits the plane's fixed 64x64 rides it; `cursor_size=huge` (3x scale can
exceed 64px) and the built-in resize/text/wait shapes (draw calls, not
masks) fall back to the software sprite for exactly as long as they are
the resolved shape. The sprite bookkeeping stands down BY THE SAME
ANSWER -- `draw_cursor_at()` skips save-under and draw, the damage adds
no cursor rect, and the prev box records zero size -- because the
roadmap's own warning was that this bookkeeping "has to be disabled
cleanly rather than bypassed" (a stranded-sprite bug lived there).

**The sprite is the theme's masks, composited once.** cursor_theme.h
promised the mask pair to a hardware plane when it was written; the
compositor folds outline-under-fill into straight ARGB per shape
change, instead of per pixel per frame. The plane belongs to the ROLE:
`win_server_set_compositor()` hides and disarms it wherever the role
dies, beside the framebuffer grant's revoke.

The trap that cost the debugging round: `vmm_copy_from_user()` returns
1 ON SUCCESS (vmm.h's convention), not 0 -- the DEFINE handler read it
errno-style and refused every valid sprite. Read the ABI comment of any
call you swap in; this entry is that rule's newest receipt.

## Scroll direction and speed are one kernel knob, not per-app options

`mouse.scroll_dir` (normal/inverted) and `mouse.scroll_step` (1..5x)
are registered settings applied in `mouse_get_wheel_delta()` -- the one
point every wheel source (PS/2's 4th byte, virtio-input's REL_WHEEL)
and every consumer share. Applied at the CONSUMING read rather than at
feed time, so a multiplier cannot re-scale notches that accumulated
between reads of the setting. Registering them beside the pointer's
speed/accel is what puts them on System Settings' Mouse group with no
UI code at all -- the settings registry's whole point. Per-app scroll
options were not considered seriously: an inverted wheel is a fact
about the MOUSE, and every desktop (macOS natural scrolling, Windows,
KDE) keys it system-wide.

## The resize cursors stopped being the frame's alone

`abi/win_proto.h` capped the client-facing cursor set at three shapes
and said why: "the resize cursors are the frame's, which a client does
not own". That was true while the only thing being resized was a window,
and it stopped being true the moment a client had a divider of its own
to drag.

Wayland made the same move in the other direction and is the check on
this one: `cursor-shape-v1` enumerates `ew-resize`, `ns-resize`,
`col-resize` and `row-resize` for clients precisely because a toolkit's
splitter has to name them, while the compositor still draws its own for
a window edge. `WIN_CURSOR_RESIZE_H`/`_RESIZE_V` are that, and
`resolve_cursor_kind()` keeps the frame's answer first, so hovering a
window edge shows the edge's cursor even if the client under it asked
for something else.

It cost two defines and one `switch` arm. The shapes had been on disk in
every cursor theme since themes existed (`data/cursors/*/resize-h`), and
the compositor was already resolving them for its own frame -- so what
was missing was a NAME a client could say, not a capability.

The testing half is worth recording because it decided the shape of the
check: `gui state --json` reports the RESOLVED shape now
(`cursor.shape`), so a test asks the compositor what it would draw
rather than trying to recognise a 15x21 sprite in a screenshot. A pixel
check would have been possible and would have proven less -- it could
not tell "the client asked for the wrong shape" from "the theme failed
to load".

## The clipboard is a copy a SERVICE holds, not a promise from the source

X11 selections and Wayland's `wl_data_source` both work the same way:
the source application keeps the data and serves it on demand when
somebody pastes. That is why closing the app you copied from loses your
clipboard, and why every desktop ships a clipboard manager whose entire
job is to paste-and-re-copy in the background to work around it.

SaunaOS copies instead. A copy hands over the bytes and they stay handed
over; the source may exit immediately and the paste still works.

The trade is real and it is the right way round at this scale. Serving
on demand exists because X11 clipboards can hold a bitmap and nobody
wants a copy of it in the server, plus it lets the source offer several
TYPES and the paster pick one. Here the payload is a list of paths or a
run of text -- 64 KiB at the cap -- so the copy is cheaper than the
machinery for avoiding it, and the type negotiation would be a protocol
for two types the source already knows the answer to.

**It is a RING-3 SERVICE, and it took two goes to get there.** It began
as a buffer inside `kernel/proc/win_server.c` reached by `SYS_WIN_CLIP`,
for a reason that was real: the compositor is a process this desktop
kills on purpose (`compositor_death_test.py` exists), so a clipboard the
compositor owned would be emptied by a Force Quit. The mistake was
concluding that the only alternative to the compositor was the kernel.
It put untrusted user data and a piece of desktop POLICY -- what a
clipboard is, what a cut means, how large one may be -- in ring 0, which
is the one thing CLAUDE.md says ring 0 must not contain, and it only
ever grows: a history ring or an image format would have put megabytes
there.

Every system that has thought about this puts the clipboard in
userspace. macOS has `pboard`, a daemon. Android's `ClipboardManager`
lives in `system_server`. Windows is the outlier that copies into
system-owned memory, and that design sat in `win32k.sys` in kernel mode
and has been moving out ever since. The lifetime argument is answered by
SUPERVISION rather than by privilege: `/bin/clipboardd` is an init
service, so the clipboard outlives every app that copied into it and
outlives the compositor -- which was the case that mattered.

**The service is not in the data path, and that is the part worth
copying.** It creates a named shared-memory page and owns its lifetime;
clients read and write the page themselves (`userland/libs/media/uclip.c`), so
a paste costs no syscall and no context switch, and an app greying out
its Paste item watches a serial for free. That is cheaper than the
syscall it replaced, not a tax paid for the architecture. It also
deleted the broadcast: `WIN_EV_CLIPBOARD` existed to tell clients the
clipboard changed, and with the state in shared memory they can simply
look.

What the daemon does do is own the lifetime and break a lock whose
holder died. It does NOT survive its own restart -- a fresh page is
zeroed -- which is the same thing an X server dying does, and nothing
has asked for more.

**Readers use a seqlock; writers take a lock.** A seqlock alone assumes
one writer and any app may copy, so there are two mechanisms and they do
different jobs: the sequence number lets a reader detect that it read
across an update and retry, with no syscall and no blocking, and a
compare-exchange word keeps two copiers from interleaving. A writer that
cannot take the lock REFUSES rather than forcing it, because forcing it
would race a live holder; the daemon breaks a lock older than a couple
of seconds, since the only way one stays taken that long is an owner
that died inside it -- and if the sequence was left odd, the clipboard
is emptied rather than left as half of something.

**A refusal, never a truncation.** A copy larger than the cap puts
nothing on the clipboard. Half a cut set pasted is files silently left
behind in the source directory, and half a pasted paragraph is worse
than none -- the same failure mode this codebase's formatter and parser
rules exist to prevent.

**Two kinds, declared and never sniffed.** `kind` is FILES or TEXT, the
copier states it, and the paster asks. Sniffing -- guessing from the
bytes whether they look like paths -- is the version of this that
pastes `/etc/hostname` into a document as a line of text. FILES is 0 so
that a zeroed page means what the file-only clipboard meant.

## Ctrl+C is not the window manager's to route

The roadmap said the standard keybindings should be "routed through the
WM". They are not, and the reason is one key: `Ctrl+C` is INTR in a
terminal. A compositor that intercepted it globally would take
interrupt away from the GUI Terminal, which is a real regression traded
for a convenience.

So the clipboard keys are ordinary keys that the focused client
interprets: the File Manager reads `0x03`/`0x18`/`0x16` as copy, cut and
paste, and the Terminal keeps `0x03` as INTR. Windows takes the same
view -- copy/paste keys are per-application there too, and Windows
Terminal specifically resolves the collision itself by copying when
there is a selection and interrupting when there is not, which is a
choice only the terminal can make.

The cost of not routing them centrally: every app that wants clipboard
keys binds them itself, and two apps could disagree about what Ctrl+C
means. That is what the Terminal needs in order to differ, so it is the
feature and not the bug.

## The page flip is a buffer-age protocol, and virtio-gpu got it so the suite could see it

A display that can point its scanout at a second buffer gives a
tear-free desktop for one register write, and the Intel driver can.
What stood in the way was the compositor: `ugfx_screen_present()`
copies only each frame's damage box into the scanout, so a second
scanout would show pixels two frames old outside that box. Three
shapes were on the table.

**Hide it in the kernel** by copying every damage rect into both
buffers at present time -- an extra ring-0 copy per frame, from
write-combined memory, which is exactly the cost the flip was meant to
remove. **Remap `WIN_FB_VADDR`** to whichever buffer is back on each
flip -- thousands of PTE writes and a TLB shootdown per frame, the
trick `win_proto.h` already refuses for window buffers. Or **tell the
compositor**, which is what Wayland does: `wl_buffer` plus
`buffer_age` says how many frames old the buffer it is about to draw
into is, and the client repaints the union of that many frames' damage.
That is the one built. `WIN_REQ_FB_MAP` maps every scanout and returns
the back index; `WIN_REQ_FB_PRESENT` flips and returns the new one; the
compositor keeps the previous frame's damage and copies the union. The
QEMU adapters with one buffer report index 0 forever, so nothing they
run changed.

**Three buffers and no wait, after two buffers and a wait tore worse
than nothing.** A flip lands at the next vblank, up to 16 ms later,
and the compositor must not draw into a buffer still being scanned.
The first version had two scanouts and waited for the PREVIOUS flip to
land at the start of the next present -- which guards the register
write and not the drawing: the compositor had already drawn the frame
into the buffer it was handed, and with two buffers that buffer is the
live one until the pending flip lands. Window drags tore visibly more
than before the flip existed, and the maintainer said so within the
hour. Waiting after each flip instead would stall the machine with
interrupts off for up to a frame per present (a present is a syscall,
and this laptop hangs outright on a wait there). The answer every
compositor without a vblank event reaches is triple buffering in
mailbox mode -- Windows' DWM, and Mutter's triple-buffering option:
the flip is a register write that never waits, a second write before
the first lands replaces it, and the buffer handed back is the one that
is neither live nor just asked for, which a third buffer always
provides. A frame drawn faster than vsync is dropped rather than shown,
which is what a desktop wants. The cost is a third framebuffer's worth
of contiguous frames (8 MiB at 1080p) and a buffer age of up to three
frames, which the damage ring covers.

**Why virtio-gpu grew a second resource too.** The Intel driver is
testable by eye on one machine. A protocol change to the path every
GUI tool drives cannot rest on that, and `SET_SCANOUT` to a second
resource is a real flip on a device every headless test can boot -- so
the suite exercises the buffer-age copy, the KTEST counts the commands
a flip costs, and `gui fb` reports flips happening. It is also the
second real caller the display capability needed to be a design rather
than one driver's convenience.

**What was measured.** On the laptop every present flips (`guictl fb`
reports flips equal to presents after boot). Under the virtio GPU the
pixel-restoring tools (calendar, volume, brightness, menubar, notepad)
pass on the three-scanout path, which is the check that catches a
wrong buffer age: a popup closed over stale pixels fails their
before/after comparison. The KTESTs flip a scanout and read the live
one back, and skip while a compositor holds the grant -- flipping
under a live desktop is exactly the thing the protocol forbids.

## A mode change is a kernel setting with one ordered function behind it, not a compositor request

Linux puts modesetting in the compositor: Mutter and KWin own KMS
through atomic commits, allocate their own framebuffers at the new
size and tell clients through `wl_output`. Windows lets any process ask
through `ChangeDisplaySettings`, the display driver switches, DWM
re-creates its surfaces and every window gets `WM_DISPLAYCHANGE`. SaunaOS
takes the Windows shape.

**Why kernel-driven.** The compositor here does not own the
framebuffer: the kernel allocates the scanouts, `gfx.c` draws the
console into the first, and the compositor is GRANTED a mapping. A
compositor-only request would leave the console and a text-mode boot
with no way to change mode, and would need the desktop to grow its own
settings UI for one control -- while the registry already gives a
setting a System Settings row, `config set`, persistence and an
`unavailable` sentence for free. So `system.resolution` is an ENUM
whose choices are the driver's mode list, its apply is
`screen_set_mode()`, and the compositor learns through `WIN_EV_SCREEN`
exactly as it learns about a font change. `font_config.c`'s discipline
is copied on purpose: ONE function changes the screen for real, so
there is one place that can forget a step.

**Why the grant keeps every address it ever had.** The compositor is a
process, preempted wherever it was -- possibly halfway through
`ugfx_screen_present()`'s blit. The mode change runs inside one syscall
with interrupts off, so nothing in ring 3 runs between the driver
freeing the old framebuffer (virtio-gpu really frees it) and the new
grant; but the blit RESUMES afterwards at the old geometry. Unmapping
the old extent would fault the desktop; leaving it mapped to freed
frames would scribble on whoever got them next. So `win_surface.c`
keeps a high-water mark and pads every slot past the real buffers with
one writable scratch frame, which is `comp_span`'s rule for a client
window applied to the screen. The stale stores land in the scratch
page, and the first frame after `WIN_EV_SCREEN` is unconditional.

**Why bochs now adopts GRUB's mode instead of declining.** The decision
below this one records bochs declining a boot it cannot improve, so
that vesafb takes the same pixels with less machinery. That was right
when a claim meant re-programming a live console for nothing; it is
wrong once claiming is what makes a later mode change possible at all,
since vesafb can never change one. bochs now claims by ADOPTING the
firmware's surface without a register write -- the same readout the
Intel driver does -- and the console is never blanked. The `-vga std`
adapter every headless test boots therefore has a modesetting driver,
which is what lets `modeset_test.py` run in the ordinary suite.

**What was measured.** On bochs, vmsvga and virtio-gpu a live
1280x720 to 1600x900 and back: a QMP screendump's own pixel size (the
device's answer) equals what `gui state` reports (the desktop's
belief) at every step, the Start menu paints at the new size, and a
maximized window fills the new screen with its pixels in the corner
outside the old mode. virtio-gpu keeps its three scanouts across the
change. Not built: a revert countdown for a mode the monitor cannot
show (Windows' fifteen seconds); every adapter this covers is an
emulator that shows any mode, and the Intel driver has no modeset yet.

## The scaling policy is a display-layer setting, not a driver detail

`system.scaling` (aspect, full, center) decides where a mode smaller
than a fixed panel lands. Linux exposes this per connector as the
`scaling mode` property, set by the compositor; Windows' Intel driver
puts three radio buttons in its own control panel. SaunaOS makes it a
registered setting beside Resolution, stored in the display layer
(`display_scaling()`), for the reason the resolution is one: the kernel
owns the framebuffer and the mode here, the registry gives a System
Settings row, `config set`, persistence and an `unavailable` sentence
for free, and a policy held by the layer is read by whichever driver's
`set_mode` runs -- at boot, before any compositor exists, the stored
resolution is placed the way the user chose. The alternative, a
per-driver knob, would have needed a third path into the Intel driver
and would have been invisible on every other machine; the registry's
sentence on a display without a scaler is the better answer to "why is
this greyed out". The window maths is a pure function so it is KTESTed
on every machine, and the arming order of the fitter's registers is the
driver's trap, recorded in `docs/conventions/INDEX.md`.

## Motion is coalesced in the kernel queue, and a notification is never the event shed

The compositor's event queue is 32 deep and drops the oldest on
overflow, which is the right policy for input: a client that has fallen
behind wants the current state, not the backlog. It was the wrong policy
for `WIN_EV_SCREEN`, which is not input but a fact -- the screen changed,
re-map the grant -- that the receiver has no other way to learn. On the
laptop a real mouse moving through one slow frame pushed 33 events
behind it and the notification was the one to go; the kernel scanned the
new mode while the desktop painted the old one.

The obvious fix, a deeper queue, only moves the cliff: a 125 Hz mouse
fills any depth in a long enough frame. The two rules that hold are the
ones real windowing systems settled on. **Motion is a state**: Windows
posts a single `WM_MOUSEMOVE` per thread queue and replaces it, and X
compresses `MotionNotify` in the server, so the kernel merges a move
into the newest queued move (same buttons, same window) and the queue
holds at most one. The compositor was already doing exactly this on its
side ("newest position wins"), so nothing observable changed except that
the flood no longer reaches the queue. **A notification outranks
input**: Wayland never drops an event at all -- the socket fills and the
client stalls -- and SaunaOS deliberately keeps dropping, because a
stalled input path is the worse failure here; but what it sheds is the
oldest INPUT event, raw or delivered, and only with none queued the
oldest of all. Both are in `win_events_push()` with a KTEST each, and
the positive control (both rules off) reddens exactly those two.

Deliberately NOT done: blocking the producer, as Wayland does. The
producers are the mouse IRQ and a client's syscall, and neither can
wait on a compositor.

## A resized window adopts its new size when the client PRESENTS, not when it acks

Resizing a client window flashed: the whole content went black for
100-240 ms under TCG, measured on Image Viewer by sampling raw frames
through a grip drag. The cause was in two halves that agreed with each
other. `resize_window()` allocated new frames for BOTH of a window's
buffers and zeroed them, and `on_window_resized()` in the WM adopted the
new geometry the moment the client acked -- so the compositor drew
chrome around a buffer that was, by construction, empty, until the
client got a repaint out.

The obvious repairs both fall short. Copying the old pixels into the new
buffer (Windows' `WVR_VALIDRECTS` BitBlt, which is exactly what USER32
does to fill this gap) removes the black but shows content in the wrong
place for a frame, and content that MOVED -- a centred image -- lands
visibly offset. Snapshotting the composited window and stretching it
until the client catches up (KWin, DWM) is more code and a scratch
buffer, and it papers over the timing rather than removing it.

Wayland does not have the gap at all, because a `wl_buffer` carries its
own dimensions and a surface adopts them at `commit`: the compositor
keeps showing the old buffer at the old size until a new one arrives.
SaunaOS had already copied the configure/ack handshake and stopped one
step short of that. So the size is on the buffer now
(`struct win_buf`), a resize rebuilds only the BACK one, and
`WIN_EV_CLIENT_PRESENT` carries the front buffer's w/h for the WM to
adopt. There is no intermediate state to see, and no frame is ever
composited that was not fully drawn at the size it is shown at.

Three consequences worth knowing. The buffer left at the old size is
rebuilt inside the NEXT present, which is the only moment its pixels
have stopped being needed and the client has not yet started on it; a
failure there defers the flip rather than handing the client a buffer it
would overrun. A single-buffered window (its second allocation failed)
has nowhere to hide the change and still flashes -- the same degradation
it already accepts for tearing. And peak memory is unchanged at three
buffers during a resize, because the old back buffer is freed before the
replacement for the front one is asked for.

The alternative that was NOT taken, and why: keeping the old FRONT
frames alive as a third allocation until the present would let the
window shrink and grow with no rebuild at present time at all, but it
raises peak contiguous memory to four buffers -- 32 MiB at 1080p, from
an allocator `abi/win_proto.h` already documents as the thing that
refuses a window when memory fragments.

## A client window resizes LIVE, and the pacing is one proposal in flight

The rubber-band outline is gone. It was there because a client's buffer
cannot be resized by the WM, so the frame could not follow the pointer
without showing content stuck in a corner -- but that reasoning was
about the FRAME being ahead of the pixels, which adopting on the present
fixes outright. Windows and KDE both resize live, users expect it, and
an outline is what X11 window managers did before compositing made
anything else affordable.

What live resize needs that release-only did not is pacing: a drag
produces a motion event per frame, and a proposal per motion would queue
sizes a slow client draws and throws away, each costing two contiguous
allocations and a zeroed buffer. So `resize_pump()` sends the next
proposal only when the client ACKS the last one -- the client sets the
rate, exactly as a Wayland compositor waits for `ack_configure`. The
drag records what it WANTS and the ack sends it, which is also why the
ask outlives the drag: a client still answering the second-to-last
proposal gets the final size when it comes back.

Two details. An unanswered proposal times out after half a second,
because ignoring `WIN_EV_RESIZE` is legal (`abi/win_proto.h`) and a
client that does must not take the grip with it. And the ask is keyed on
the window's (pid, id) rather than only its index into `windows[]`,
because closing a window compacts that array -- a bare index would then
name somebody else and resize the wrong app.

## The outline came back as a setting, and `auto` is the default

Live resize landed by deleting the rubber-band outline outright, on the
grounds that Windows and KDE both drag windows live and an outline is
what X11 window managers did before compositing. That was right about
the default and wrong about the choice: KDE could delete its
*"Display content in moving/resizing windows"* switch in Plasma 5
because a KWin client redraws in milliseconds, and SaunaOS's do not.
Image Viewer takes 200-300 ms to become a size it was asked for under
TCG -- it rescales a JPEG per proposed size -- while Terminal takes
20-30 ms. A window lagging a third of a second behind the pointer is
worse than an outline that does not lag at all, and no single default
is right for both.

So the outline is back, as `desktop.resize_mode`. What is new is the
third choice.

**`auto` measures instead of asking the user to.** Windows and KDE both
make the choice in advance, for every application at once, which is the
part that has aged badly: the answer differs per app and the user has
no way to know which of theirs is slow. The window manager does know --
it already times each resize proposal against the present that adopts
it, because that pairing is what paces the proposals. A window over 100
ms (Nielsen's threshold for a response that reads as instantaneous) is
outlined; one under it follows.

**It REMEMBERS, per window, rather than only reacting.** A reaction
alone is nearly useless: a slow client's first frame arrives after a
short drag has already ended, so the fallback would never fire on the
drags that provoke it. `struct window.resize_lag_ms` holds the last
measurement, `auto` reads it when a drag begins, and a window already
known to be slow is outlined from the first pixel. The mid-drag switch
is kept for the long human drag whose measurement arrives while the
button is still down. Both directions self-correct, because even an
outlined drag measures its one resize on release. Per WINDOW rather
than per app because identity is the kernel's and a lag is not: two
windows of one program can be very different sizes, and size is most of
what the number measures.

**MOVING GETS NO `auto`.** Windows covers dragging and sizing with one
switch, and that is a fair fit for a system where both go through the
same repaint. Here the WM owns a window's position and moves it with no
client in the loop, so a move cannot fall behind and an `auto` for it
would be a choice that never happens. `desktop.move_mode` is therefore
`live` | `outline` -- offered because an outline move is a thing some
people want, not because anything is slow.

## Pace an interactive resize on the PRESENT, and clear on any of them

The first version paced proposals on the ACK: send one, wait for the
client to accept it, send the next. It looked right and measured
nothing useful, because a Toykit client acks from inside its event
handler and draws afterwards -- so the ack times a syscall round trip
(a few milliseconds for anything at all) while the present times what
the user actually waits for. Every client looked fast, and `auto` never
fired. Pacing on the present is also what Wayland does: a compositor
waits for the commit, not for `ack_configure`.

Two traps came with it, and both wedged a drag rather than degrading
it. **A proposal for the size a window already is produces a present
that changes nothing** -- and the press that begins a drag is itself a
motion, with a zero delta, so that is the first thing a drag asks for.
**And a rule that waited for a size-CHANGING present then waited
forever**, with every later size in the drag queued behind an in-flight
slot nothing would clear. The answers are separate: never propose the
size a window already has, and let ANY present clear the slot while
only a size-changing one feeds the measurement. Sending the next
proposal a frame early is harmless; never sending it is a drag that
stops following after its first step.

## The on-screen keyboard is compositor code, not an app

`userland/apps/system/toywm/osk.c` is a `wm_overlay` row that calls
`wm_client_send_key()` on the focused window. The obvious alternative --
an ordinary ring-3 program in `userland/apps/` -- was considered and
deliberately not built, and the reason is worth recording because the
app version is the one that looks more correct.

The three real systems split the same way. Windows ships `osk.exe`, an
ordinary process that calls `SendInput` and sets `WS_EX_NOACTIVATE` so
clicking it cannot take focus. KDE runs maliit as a separate process
speaking Wayland's `input-method-v1`. GNOME's is part of gnome-shell,
drawn by the compositor. X11's `xvkbd` and `onboard` fake events through
XTEST, and "any client can synthesise input into any other" is precisely
the property `virtual-keyboard-v1` exists to remove.

An app here would need TWO new mechanisms before a single key could be
typed: a way to send a key to a DIFFERENT client, and a window type that
does not take focus when clicked. The first is the expensive one -- it
is a general input-injection protocol, and once any ring-3 program can
call it, a keylogger and a click-jacker are ordinary programs. Wayland
gates its equivalent behind a compositor-granted privilege for exactly
this reason, which means the honest ring-3 design here is "an injection
syscall plus a permission model", not "an injection syscall".

The overlay needs neither. It is not a window, so focus is not a
question that arises; and the keystroke never leaves the compositor, so
no new capability is exposed to ring 3 at all. That is a smaller change
AND a smaller attack surface, which is an unusual pairing and the reason
this was not a close call.

What it costs is that the compositor now contains a keyboard layout --
a second copy of `kernel/lib/keyboard_layout.c`'s `FALLBACK_US`, which
is a real duplication and is why the convention entry says the two must
agree character for character. The roadmap carries both follow-ups:
reading `/usr/share/kbs` so the caps match the configured layout, and moving
the panel to a ring-3 app once there is a virtual-keyboard protocol
worth having. Neither is needed for the thing this was built for, which
is a machine whose only working input device is a touchpad.

**The encoding is the part that had to be got right, not the drawing.**
A keycap does not send "the letter plus a modifier bit": Ctrl-C is the
control code `0x03` and Alt-B is ESC then `'b'`, because that is what
`kernel/drivers/input/keyboard.c` produces and what every consumer --
the line editor above all -- already expects. `api/keyboard.h` even
warns that an app cannot usefully test `KEY_MOD_CTRL` for a letter,
since the fold has already happened by the time the key arrives. An OSK
that passed the bit instead would draw correctly, respond to every
click, and leave Ctrl-C doing nothing in the Terminal -- which is most
of what a machine with no keyboard needs it for.

## A client's identity is its spawn path, asked of the kernel, not kept per window

Single instance and taskbar grouping both key on "what program is this
client?", and both fail silently when that is wrong -- a wrong merge
puts two programs on one taskbar button, and a wrong match makes an app
exit without ever drawing, because a single-instance app reads "your
twin is up" as "go away". So the answer has to be something a client
cannot influence, which rules out the `app_id` it declares about itself:
two apps choosing one string is indistinguishable from two copies of one
program, which MUST match.

The kernel is the only party that knows a process's spawn path, so for
one stage it also answered the question -- `WIN_REQ_ACTIVATE` scanned
the window table for a window whose identity matched the asking process
and told the compositor which one to raise. That worked, and it is why
`struct client_window` carried an `app_identity` at all. It is also the
last thing keeping presentation state in ring 0 that PRESENT does not
need, so stage 6a split the two halves apart:

- **The kernel answers the FACT**, `QUERY_PROCPATH` -- pid and spawn
  path, one record per live process, no window state anywhere in it.
- **The compositor answers the QUESTION.** It owns the window list, so
  it is the party that can; it interns each client's path at window
  create and matches on the interned int.

Both real systems anchor identity the same way and for the same reason:
Windows falls back to the executable behind an AppUserModelID, macOS to
the bundle, and Wayland's `app_id` is only dependable because a
compositor matches it against a `.desktop` FILE rather than trusting the
string. Deriving it from the `.desktop` entry the launcher used was
considered and declined here: it covers only apps started FROM the
launcher, and fails silently for anything spawned another way.

**The cost is one round trip, and it is bounded.** Activate is now the
only message on the compositor channel that waits for a reply
(`uchan_call()`), where it used to be a syscall. It happens ONCE, before
a single-instance app opens anything -- the per-frame traffic a
synchronous carriage would ruin is untouched. No channel, or no answer
inside the timeout, is read as "no twin": the asymmetry is deliberate,
since a false yes hides an app completely and a false no opens a window
the user can see and close.

## A frame carries its own size, so nothing has to remember to say so

A window's two buffers can be different sizes: a resize rebuilds only
the one the client is about to draw into, so the front keeps showing the
last finished frame at the size it was drawn at. That is Wayland's rule
and it is what stops a resize flashing a window of black.

It follows that the compositor must know how big the buffer it is about
to show actually is, or it walks the pixels with the wrong row stride --
which draws the window sheared one pixel per row, and leaves it that way
until some later resize happens to correct it.

For several stages the kernel held that size, one record per buffer, and
a present answered from the record. Keeping it true was the client's
job: `WIN_REQ_RESIZE` and `WIN_REQ_BUFFER` existed for nothing else. So
the correctness of every frame depended on a message being sent, and one
day it was not -- Toykit decided whether a buffer needed rebuilding by
comparing PAGE-ROUNDED byte counts, a one-pixel resize left the count
unchanged, and the update was skipped. The window sheared.

The fix was to compare dimensions. The **design** answer is that the
frame should carry its own geometry, which is what stage 6b did:
`WIN_REQ_PRESENT` names the buffer, its generation and its width and
height, and the compositor adopts what it is about to show. Both
messages that existed to maintain the second copy are retired, because
there is no second copy.

Three things this decides beyond the bug:

- **The generation belongs to the object's creator.** The client
  replaces the shm object; only it can say which replacement this is.
  The kernel was counting on its behalf, from a message.
- **The front index is the client's too.** It knows which buffer it just
  drew. The kernel flipped and answered, which made every present a
  round trip for a fact the caller already had.
- **The table had nothing else load-bearing left**, which is why 6b
  could delete it rather than shrink it.

The general form, and the reason this earns an entry: **a second record
of a fact, kept in step by remembering to send a message, is a record
that will go stale.** Prefer carrying the fact with the thing it
describes. The alternatives here were a validating handshake (more
messages, same failure mode) or having the compositor measure the object
itself -- which it cannot, since an shm object's page count is rounded
and does not name a width.

## A popup is a surface of its client, placed by the compositor, and a press outside the client's surfaces dismisses it

`abi/win_proto.h` (`WIN_REQ_POPUP`, `struct win_popup_pos`,
`WIN_EV_POPUP_DONE`), `userland/apps/system/toywm/wm_client.c` (`on_popup_created()`,
`place_popup()`, `wm_client_popup_route()`), `userland/libs/ui/uui_popup.h`,
`userland/libs/ui/uapp.c`, `userland/libs/ui/uui_menubar.c`; landed 2026-09-09.
`tools/tests/gui/popup_test.py` is the check.

**What real systems do.** Under Wayland a menu is an `xdg_popup`: a
child surface with an `xdg_positioner` -- an anchor rect in the PARENT's
coordinates, a gravity, and flip/slide/resize constraint adjustments --
that the COMPOSITOR resolves against the work area, answering with a
`configure` that says where it landed. `xdg_popup.grab` gives the popup
keyboard focus and a pointer grab; a press outside dismisses the whole
chain with `popup_done`, and that press is consumed. wlroots and KWin
stack popups as children of the parent's scene node. On Windows a menu
is an owned `#32768` HWND kept above its owner, `TrackPopupMenu`
captures the mouse, and a click outside cancels via `WM_CANCELMODE` --
consumed. Neither is bounded by its parent window, neither has chrome or
a taskbar button, and in both the OWNER stays the active window.

SaunaOS follows that shape. Six calls, each with the obvious alternative
it declined:

1. **The compositor places the popup.** The client sends the anchor in
   its parent's content coordinates and the side it prefers; the reply
   says where the popup landed, in the same coordinates. The alternative
   was the client resolving placement against the screen, which needs
   the compositor to push the window's screen position on every move --
   X11's shape, a new event on the drag path, and a race between the
   move and the menu. A client here never learns its screen position,
   and `place_popup()` is the widget's own flip/slide/clamp against the
   work area instead of the window, so a menu keeps clear of the taskbar
   the widget cannot see.
2. **A popup is a row in `windows[]`, not a `wm_overlay`.** As a window
   with `popup` set it inherits the blit, the damage tracking, the ping,
   the dead-client sweep and the buffer mapping for nothing; the four
   `window_content_*()` accessors answer the whole rect, which is the one
   place "no chrome" lives, and the taskbar and the geometry file skip it.
   An overlay would have meant painting a client's pixels from WM-owned
   draw code and a full-screen repaint every frame while open (the cost
   the Start menu was converted away from). What it gives up: a popup is
   drawn below the taskbar and cannot cover it. WM popups already keep
   clear of it (`wm_popup_place()`), so nothing on this desktop does.
3. **Where a press lands decides three ways, and the middle one is the
   subtle one.** Inside one of the owner's popups: delivered there.
   Inside another surface OF THE SAME CLIENT (its window's content):
   delivered normally, and the compositor dismisses nothing -- the client
   decides, which is how sliding to another menu title switches menus
   and how `uui_menubar_press()`'s "anything else closes" keeps working
   unchanged. Anywhere else -- another window, the desktop, the taskbar,
   the parent's own title bar: every popup of that client is closed,
   each is told with `WIN_EV_POPUP_DONE`, and the press goes no further.
   That is wlroots' rule exactly (a `wlr_seat_pointer_send_button` that
   reaches a surface of the grabbing client returns a serial; one that
   reaches nobody ends the grab), and it was chosen over "deliver the
   dismissing press to the parent too", which makes a button behind a
   menu fire on the click that closed the menu. Motion follows the same
   split: while a grab is up, hover reaches only the owner's surfaces.
4. **The parent keeps focus; the popup gets the keys.** `wm_focus_index()`
   is the topmost TOPLEVEL, so the active title bar, the taskbar tint
   and Alt+F4 stay the parent's (Alt+F4 must not ask a menu to close),
   while `wm_key_target()` routes the keys to the client's topmost popup,
   as `xdg_popup.grab` does. No focus event is sent to the parent when a
   popup opens: it did not lose anything.
5. **In the toolkit, coordinates stay the parent's and only the drawing
   moves.** `ui/uui_popup.h` is the seam (GTK's `GdkPopup`): a provider
   uapp installs, a widget asks through, and a refusal means "draw it in
   the window". A `uui_menu_level` keeps its rect in the window's content
   coordinates -- the compositor's reply -- so hit-testing, `describe`
   and every test rect are untouched; `draw_level_at()` subtracts the
   level's origin when the target is the popup's own surface. uapp does
   the inverse on the way in: a pointer event arriving on a popup slot is
   moved by that slot's offset before any widget sees it. Two rules fell
   out of the first run. **A LEAVE CARRIES NO POSITION**: the
   compositor says "the pointer left you" as a move to (-1,-1) in the
   surface's coordinates, harmless on the toplevel and a REAL point one
   pixel above-left of a popup once translated -- the menu bar, in
   Notepad's case, so every submenu hover switched menus. It is dropped
   for a popup, as `wl_pointer.leave` has no coordinates. And **AN EVENT
   FOR A SLOT NOT IN USE IS STALE** -- the client closed the popup while
   the press was in flight -- and is dropped rather than read as the
   toplevel's with raw coordinates.
6. **A popup is not drawn until its first present.** The buffer opened
   at create holds whatever the client has drawn so far, which for one
   frame is nothing; Wayland maps a surface on its first commit for the
   same reason. `on_window_created()` still has the flash for toplevels
   and is left alone -- a window opening is a different moment from a
   menu dropping.

Two consequences worth stating. **`WIN_CLIENT_MAX` is 8 now and it sizes
the CLIENT's table only** -- the compositor grows its list on demand and
never enforced it; a toplevel plus a five-deep menu is six surfaces.
(Since 2026-11-26, fixed tables round 4 B, the client's table grows too
and the constant is gone: the first eight slots static, each past them
its own block, as a slot must never move under a handle.)
And **three widgets use the surface now** -- `uui_menubar`'s levels,
`uui_dropdown`'s list and `uui_toolbar`'s tooltip. Each keeps its
in-window fallback for a refusal. The tooltip is what made the grab a
flag rather than a property of being a popup; see the entry below.

## A popup's GRAB is a flag, because a tooltip is a popup that must not take the pointer

`WIN_REQ_POPUP` gave every popup an implicit grab: while one was up, a
press inside it went there, and a press anywhere else dismissed every
popup of that client and was CONSUMED. That is right for a menu and
wrong for the two callers the roadmap named next.

A tooltip is a popup. It wants everything a menu wants -- to leave its
window, to be placed against the work area, to sit above everything --
and none of what a grab does. A tooltip that grabbed would swallow the
click meant for the button it is describing, so a button would go dead
for exactly as long as its own tip was showing.

Wayland separates at this line, which is what makes the split cheap to
copy: `xdg_surface.get_popup` creates the surface and `xdg_popup.grab`
is a SEPARATE request. A menu issues it; a tooltip does not. Win32 is
the same shape by another route -- a menu runs a modal loop with a
capture, a tooltip is a plain window that never captures.

So the grab is `WIN_POPUP_GRAB` in the positioner's flags word, which
was `reserved` and already documented as where flags would go. The
compositor stores it per window and `wm_client_popup_owner()` answers
only for a GRABBING popup, so a popup without one routes input as
though it were not there.

**OPT-IN rather than opt-out**, which is the one real choice here. A
forgotten flag then yields a menu that does not dismiss -- visible the
first time anyone opens it. Opt-out would make the same slip a tooltip
that eats clicks, which presents as a broken button somewhere else
entirely.

The migration's own lesson, and it cost a measured regression: **a
grabbing popup's KEYS go to the popup's slot, not its parent's.** A
dropdown inside the file chooser -- itself a dialog window with its own
router -- seeked with keys that were being delivered to the MAIN
window's widgets, because uapp translated a popup's pointer events back
to the owning window and let everything else fall through to the
toplevel. A popup now records which window it hangs off, and every
event type routes home.

## A client's events ride its own channel ring, and the kernel queue serves one reader

Stage 8 of `docs/design/winserver-ring3-design.md` (2026-09-09). Before it,
the compositor delivered every key, motion, resize and close by asking
the kernel to put it on the client's per-process queue
(`WIN_REQ_EVENT_PUSH`), and the client parked in `SYS_WAIT_EVENT`.

**What real systems do.** Linux keeps evdev in the kernel and nothing
else of a display server's traffic: a Wayland client's events cross a
Unix socket the compositor writes and the kernel merely carries.
Windows keeps a per-thread message queue in win32k and `PostMessage`
writes into it -- exactly the shape SaunaOS had, and the one Microsoft
has spent two decades paying for (win32k is the kernel's largest
attack surface). Stage 8 moves SaunaOS from the NT shape to the Wayland
shape, with shared memory in place of the socket because that is what
the channel already was.

**Why the inbox is inside the client's existing ring.** A second shm
object per client would double the compositor's per-frame name scan
and duplicate the head/tail/futex logic beside `uchan`. The client's
ring object grew a second single-writer ring the other way round, so
one object, one lifetime and one scan serve both directions; `uchan`
is where the SPSC discipline lives, and the compositor is its second
server-side user only by being the first to write back.

**Why a state is re-sent and input is dropped.** The kernel queue
could evict the oldest input to make room for a notification because
it owned both ends. A ring's writer cannot reach past the reader's
tail. Two answers were weighed: a bigger ring that drops the newest of
everything (simplest, and loses the invariant that a stuck client
still hears its close), or treating the notifications as what they
are -- STATES, whose latest value is all that matters -- and re-sending
them from a per-window pending mask when room appears. The second is
`xdg_surface.configure`'s model and was chosen; input is dropped-new
and counted, because a client 64 events behind is not one that wants
the backlog.

**Why the kernel does not announce its own death to clients.** It
would need the client list it just stopped keeping. A client that has
had nothing to read for one wait interval checks that the beacon's
live pid is the one its ring was granted to; a successor compositor
has a different pid and no knowledge of the window, so "the name
resolves" alone would be wrong. This is what a closed socket tells a
Wayland client, arriving on a timer instead of at once.

**Why `uapp_post()` has a spinlock and the ring does not.** A worker
posting from another thread is a second writer, and the inbox's
head belongs to the compositor. The post queue is private to the
process, guarded by an `xchg` spinlock, and wakes the loop by bumping
the inbox word with `lock xadd` -- the one word in the page with two
writers, stated in `uchan_page.h`. `WIN_EV_USER` is now an event the
client synthesises for itself and nothing else ever carries.

**Declined:** keeping `EVENT_PUSH` for self-posts only (a per-client
queue in the kernel for one message type); a kernel "creator died"
signal to clients (per-client state again, and sheddable under load);
and measuring latency by anything other than the ping the compositor
already sends (`tools/tests/sweep/ping_rtt.py`), since a synthetic probe would
have measured the probe.

## A copied picture is a file the clipboard names, not pixels in the page

A picture on the clipboard is a third KIND beside files and text: one
entry, the path of a QOI file in `/tmp/clipboard/` (RAM) that the
copier wrote, and `/bin/clipboardd` deletes the ones no clipboard names any
more. Paint's Copy picture and the Image Viewer's Copy put one there;
Paint's Paste takes that, or a copied picture FILE (Screenshot's and the
File Manager's Copy), which needed no new kind at all.

The obvious ways are each worse here. **Pixels in the page**: the page
is 64 KiB, and a Full HD picture is 8 MB, so the page would grow two
hundredfold for every client mapping it, to hold something most copies
are not. **A shared-memory object per copy**: right on a desktop that
copies pictures all day (Windows' `CF_DIB` lives in a global handle),
but it is a create, size, map and hand-over protocol in clipboardd for a
feature two apps use, and it still dies with the service. **Served on
demand by the source** (X11, Wayland): the reason the clipboard is a
copy at all -- see the entry above.

A file is the copy this design already makes, at the size a picture
needs, with the cost paid only by a picture: the copier encodes once,
the paster decodes once. QOI because it is lossless and the fastest
codec here both ways. It dies with the page, as everything on the
clipboard does; the sweep is what keeps the files from piling up.

## Cross-window drag is the compositor's, carried by a drag slot in the clipboard page

Dragging a file from the File Manager onto the desktop, or a desktop
icon into a pane (2026-09-10), needed something no client can do: know
what window the pointer is over once it leaves its own. Three shapes.

**Clients talk to each other** -- X11's XDND: the source finds the
window under the pointer through the server and sends it client
messages, the data travels as a selection. Every step is a round trip
between two processes that do not trust each other, and it needs a
"which window is at (x, y)" query SaunaOS deliberately does not expose to
clients. Rejected.

**The compositor brokers, the data rides shared memory** -- Wayland's
`wl_data_device`: the source starts a drag, the compositor sends
enter/motion/leave/drop to whichever surface is under the pointer, the
data source is separate from the clipboard. Chosen, minus the MIME
negotiation: there is one kind of payload here. The compositor already
had the state a drag hangs off (`content_pressed`, a held pointer
delivering motion to one window) and the hit test (topmost window under
the pointer), so `wm_dnd.c` is a hundred lines beside them.

**Reuse the clipboard as the carrier** -- put the dragged paths where
Ctrl+C puts them. Rejected because a drag then destroys what the user
copied, which every desktop treats as a bug; the page grew a second,
smaller slot instead (8 KiB: paths, not text), with the same seqlock
and writer lock. The slot is deliberately NOT cleared when the drag
ends: the drop reaches its target as a queued event, after the source
has seen its release, and the first version's release-time clear
handed the File Manager an empty payload. A stale slot costs nothing,
since only a drag's own events ever read it.

What is not built: a drag INTO Notepad or another app that has no
drop target (the router will offer it; nobody accepts), a drag cursor
shape, and offering the drag to a client's popup surfaces.

## A copy too large for the clipboard page goes in an object clipboardd makes

The clipboard page held 64 KiB, which a path sized to fit (4096 bytes)
filled sixteen times over. Four shapes were on the table
(`docs/design/clipboard-design.md`, 2026-11-27); the maintainer took B1 on
2026-11-28.

**A bigger page** is a cap again. **Wayland's whole shape** -- the
source serves the bytes over a pipe -- throws away the one property the
service exists for (the copy outlives the copier) only to rebuild it
with a clipboard manager, and touches every one of the ~40 callers.
**A file under `/tmp/clipboard`**, what a picture does, moves the cap to
a RAM disk's size, costs a paster two copies, and with several accounts
asks who may read the directory.

So a copy that fits stays in the page, a memcpy under its lock, and one
that does not goes in a shared-memory object sized to it. **The daemon
makes the object, not the copier**, because `shm_unlink` is the
creator's alone and a dead copier's names go with it: made by
clipboardd, the object outlives the copier and the daemon can unlink it
when no page names it. The other way (B2: the copier makes it, the
daemon adopts it) needed a kernel exception to that rule. The cost is
one round trip, on `clipboard/ctl`, for a large copy only.

**The names are a namespace**: the kernel's shm names take '/' between
segments since this change, and the page, the channel and every object
are under `clipboard`, so a sandbox's `unveil("shm:clipboard")` reaches
all of it -- a process allowed the clipboard is allowed the clipboard --
and nothing else. A grant per paste was the alternative: no unveil, but
a round trip every time.

No ceiling but memory, as on Windows; clipboardd logs an object past
64 MiB. The kernel's 32 MiB per-object cap went with it. A picture
stays a file (the entry above): it is decoded from QOI by the paster
either way, so an object would only move where the file lives.

## A fullscreen client is leased the display's scanouts, not imported into the GGTT

Asked and answered 2026-09-11, when direct scanout was built for the
laptop's Intel display (`docs/design/scanout-design.md`). The obvious design
is Wayland's: import the client's buffer into KMS and put it on the
primary plane. Here that buffer is a page list of scattered frames,
write-back cached, with an unaligned stride -- scanning it out means a
GGTT entry per frame, a write-combining retype per frame (each a 2 MiB
identity-map split) and a cache flush per present. That is the blitter
measurement's cost with none of its payoff.

**Chosen: the compositor LENDS its own grant.** `win_surface_grant()`
already gives the compositor three panel-sized scanouts, WC-typed and
GGTT-mapped, flipped by one register write; `WIN_REQ_FB_LEASE` maps
the same three into the fullscreen client and lets it present. That is
`drmModeCreateLease`'s shape -- a compositor handing a CRTC to another
process, as a VR runtime is handed a headset -- with direct scanout's
policy on top: per frame, topmost, unoccluded, opted in. Nothing in the
GPU driver changed, and the same mechanism works on virtio-gpu, which
is what makes it testable in the suite rather than only by eye.

**What it costs.** The client draws into write-combining memory, so it
must draw write-only -- `UAPP_SCANOUT` is that promise, and a widget
app that blends must not make it (it stays composed, correctly, with
its fullscreen state). And a fullscreen client's size must be the
panel's, which it is by definition of the state. What it does NOT cost
is a second copy of the buffer-rotation rule: the kernel's mailbox
(three buffers, never wait, `scanout_live()` decides the free one)
serves the lessee exactly as it serves the compositor.

**Why the hardware cursor is a precondition.** With the compositor not
presenting, its software cursor is not drawn; a lease without a cursor
plane would leave the pointer invisible. `-vga std` therefore composes
a fullscreen window, and the Intel driver and virtio-gpu lease. The
alternative -- the compositor drawing a cursor into the lessee's buffer
-- would have the two processes writing one buffer, which is the race
the whole design avoids.

**Why a lease ends in two phases.** The display is the compositor's
again the instant it asks, but the ex-lessee keeps its mapping until
its next present from its own buffer. A game draws continuously, so
when the lease ends it is mid-frame into the leased buffer; the first
version unmapped at once and DOOM took a page fault at `WIN_FB_VADDR`
20 ms later, on the laptop, twice. That is `wl_buffer.release`'s rule
-- a buffer is the client's until the compositor says otherwise, and
"otherwise" cannot be while the client is drawing into it. The kernel
is told of a dying address space before a page of it is freed
(`win_surface_space_gone()`), which is what makes the deferred unmap
safe: a mapping it still holds is in a space that still exists.

**Why the compositor forgets its buffers when a lease ends.** Buffer
age (`ugfx_screen_present()`'s damage union) assumes every scanout holds
one of this compositor's earlier frames. After a lease they hold the
client's, and the rotation index moved; `ugfx_screen_forget()` resets
both, so the first present after a lease is a whole screen. A partial
one showed the client's last frame through the desktop.

## A screenshot is the compositor copying pixels, and the client encoding them

A capture has to start at the compositor, because nothing else can see
the composited frame: the mapped framebuffer is write-combining and is
never read, and the finished picture lives in the compositor's own back
buffer (`ui/ugfx.h`). The question was what crosses the boundary.

**The obvious design -- the client names a file and the compositor
writes it -- does not fit, and the reason is a number.** A client
channel slot is 64 bytes (`base/uchan_page.h`) and `FS_PATH_MAX` is 64 on
its own, so a path cannot ride a request at all. Widening the message
was available and was not taken: `struct wmchan_msg` is on the path of
every `WIN_REQ_PRESENT`, which is once per client per frame.

So the compositor copies into a shared-memory object the CLIENT created
and granted, and the client does everything else. That is
`wlr-screencopy-v1` exactly (the client provides the buffer, the
compositor fills it) and it is KWin's `ScreenShot2` with a name instead
of a passed fd. X11's `XGetImage` on the root window is the shape this
deliberately is not -- any client reading the whole screen with no
mediation is now regarded as a hole, which is why Wayland forbids it and
routes captures through the compositor or a portal.

**What the split bought, beyond fitting in 64 bytes.** The compositor
contains no image encoder and never learns that file formats exist, in
the same way it contains no decoder (see `uimg.h`'s header for that
half). And `/bin/screenshot` is an ordinary program with no window: it
connects to the compositor like any client, so it works from a terminal,
from the physical console, and over `telnet` on a machine whose screen
nobody is watching. That last one is the whole reason a bare-metal
capture is possible -- `tools/dev/remote.py screenshot` runs it on the
laptop and fetches the file, where `vm.py`'s QMP screendump has no
equivalent.

**A capture renders a frame before it copies.** A request is handled in
the middle of the frame loop's message pump, so anything that changed
this iteration is not in the back buffer yet -- including, critically,
the asking client having just been hidden. A client-side sleep was the
alternative and it would have been guessing at a frame rate this loop
does not have.

**`WIN_SHOT_NO_SELF` hides the asker rather than minimizing it.** The
first attempt added a `WIN_REQ_MINIMIZE` so the tool could put itself
away, which is a real gap in the protocol (`xdg_toplevel.set_minimized`
exists, and so does `ShowWindow(SW_MINIMIZE)`) -- but it has no inverse
here by design, since an app that could put itself back on screen
unasked is an app that steals focus. Leaving the client's windows out of
one rendered frame needs no new request, no restore path, and produces
the same thing on screen: the window goes away, the shot is taken, it
comes back.

## The pointer is excluded by default, and both directions are work

Every system's default is to leave the pointer out -- X11's `XGetImage`,
Windows' PrintScreen, GNOME and Spectacle's unticked checkbox -- because
the common use is documenting what is on screen, not where the mouse
was. SaunaOS follows.

What is not obvious is that "exclude it" and "include it" are each real
work, and which one is work depends on the machine. With a SOFTWARE
cursor the compositor has already drawn the sprite into its back buffer,
so excluding means UNDRAWING it; the pixels it covered are already saved
(`cursor_under`, which exists for the cheap cursor-move path), so the
result is the frame as it would have been rather than a repaint of it.
On a HARDWARE cursor plane the pointer was never in the back buffer, so
including it means drawing the sprite into the copy -- which is why
`wm_render.c` gained a destination surface for its cursor drawing at
all.

Neither is something a caller could get right from outside, which is why
this is a flag on the request rather than something a client does to the
pixels afterwards. The laptop exercises the second half and no emulated
setup here exercises it the same way: `guictl state` reports
`hwcursor: true` there and `false` under QEMU.

## A resize edge is a MASK, and the opposite edge is the anchor

`wm_find_resize_zone()` answers a `WM_EDGE_*` bitmask rather than the
`out_right`/`out_bottom` pair it used to, and only the right and bottom
edges started a resize before 2026-09-16 -- the whole title-bar row was
refused outright, which made the top edge and both top corners
unreachable on every window here, since the top edge IS the title bar.

**The mask is the shape Wayland's `xdg_toplevel.resize_edge` uses**, and
X11's `_NET_WM_MOVERESIZE` before it: four edges, a corner being two of
them at once. The alternative -- eight named zones, as Win32's
`WM_NCHITTEST` returns HTLEFT/HTTOPLEFT/... -- needs eight cases in
every consumer. With a mask the drag code asks "is LEFT set" four times
and never enumerates a corner at all, and the cursor picks its diagonal
from which pair is set.

**The opposite edge is the anchor, so the minimum size and the screen
edge clamp the ORIGIN rather than the extent.** A left drag that has hit
`MIN_CONTENT_W` must stop moving `x`; clamping the width instead lets
the window walk leftwards while staying the same size, which reads as a
move with extra steps. Each of the four edges therefore clamps a
different quantity, and that asymmetry is the whole of the arithmetic.

**The window moves LIVE, and a client sizes itself a frame or two
later**, so the anchored edge can visibly lag on a slow client -- the
compositor owns `x`/`y` and can move them at once, while `w`/`h` only
change when the client presents at the new size (`resize_pump()`). The
alternatives were considered and declined for now: applying the origin
on the ack, as KWin and Mutter do with `ack_configure`, is the correct
answer and needs `resize_pump()` to carry the edge mask and the anchor
origin; forcing outline mode on left/top drags makes one half of the
frame behave differently from the other. `desktop.resize_mode = outline`
already answers it for anyone the lag bothers, which is why the simple
version was taken first.

**The title bar's top strip resizes and the rest of it drags.** Windows
and KWin carve the same strip, and the ordering matters: the edge test
runs BEFORE the title-bar test, or the bar swallows the top edge again.

**A corner is bigger than its edges** (`RESIZE_CORNER`): within that
distance of a corner the perpendicular edge joins the mask, so a
diagonal drag has a square to aim at rather than the point the two
strips intersect in. Every desktop does this.

**AND THE BORDER IS MOSTLY OUTSIDE THE WINDOW** -- `RESIZE_OUTSIDE` (8)
hanging over whatever is behind, against `RESIZE_INSIDE` (2) on the
frame itself. This is Windows' `SM_CXPADDEDBORDER` and KWin's
resize-only border, and the reason is that the inside is expensive while
the outside is free: the top edge lies over the title bar, so every row
it claims stops dragging the window. An 8px inside border put the corner
16 rows into a 23-row bar and raised the diagonal at the bar's own
MIDPOINT -- reported as a corner cursor appearing far from the corner,
which is what it was. Thinning the inside alone would have shrunk the
target; moving it outside keeps a 10px-deep grab with a bar draggable
end to end.

**The band steals from whatever is behind it**, which is the bargain
every desktop with an invisible border makes, and it is bounded two
ways. A window that cannot be resized projects NO band -- otherwise a
fixed-size popup would swallow the resize border of the window under it
-- and because the search is topmost-first and a window owns everything
genuinely inside it, a lower window's band can never punch up through a
window in front. Both directions are asserted in
`resize_edges_test.py`, along with the band ENDING: a moat of
unclickable desktop around every window is the failure mode.

## Global shortcuts are the compositor's, and Super is a modifier that also acts alone

Nothing here was ever going to let an application grab a key. A Wayland
client cannot, deliberately -- one that could would be a keylogger -- so
the compositor matches every binding before routing, and SaunaOS already
had exactly that shape for Alt+F4. What changed is that the set became
DATA instead of a chain of `else if`s.

**They are registry settings, not a file of bindings.** KDE keeps
`kglobalshortcutsrc`, a `binding = command` file, and that buys arbitrary
custom commands. But System Settings here is registry-driven: a
registered setting gets a row, a label, validation and `config set` for
free, where a file would have needed a page written from scratch. GNOME
makes the same split and keeps its named actions in GSettings. The cost
is that the ACTION LIST IS FIXED in `kernel/lib/shortcut_actions.c`;
binding a key to an arbitrary command is a second mechanism and is on the
roadmap, not in this.

A value may name SEVERAL combinations, comma-separated, because one
action genuinely wants two keys -- the screenshot tool answers to
Shift+Super+S and to Print Screen, as Windows binds both. GNOME's
keybindings are arrays of strings for the same reason.

**The harder half is Super.** It used to open the Start menu on the
PRESS, which is fine for a key that only ever acts alone and impossible
for one that also modifies: holding Super to type Super+E would open the
menu on the way out of every shortcut. So Super is a modifier now
(`KEY_MOD_SUPER`), and "Super alone" became a compositor POLICY rather
than something the driver decides -- it acts on the RELEASE, and only
when no other key was pressed in between. Windows and KDE both behave
exactly this way. The driver no longer pushes `KEY_SUPER` into the byte
stream at all; it is a transition, like the other four modifiers, which
is also what stops Super reaching a shell.

**And a capture control needs the compositor to stand down.** Binding
Super+E means RECEIVING Super+E, which the compositor would otherwise
match and spend. `WIN_REQ_INHIBIT_SHORTCUTS` is Wayland's
`zwp_keyboard_shortcuts_inhibit_v1` under another name, and it is scoped
to the focused window and released automatically when that window loses
the focus -- so a client that crashes mid-capture cannot leave the
desktop with no shortcuts. Alt+F4 is deliberately NOT inhibited: it stays
the break combination, which costs the ability to rebind Alt+F4 itself
and buys a window holding the inhibitor always being closeable.

**Task Manager is Super+Esc and Ctrl+Shift+Esc, Windows' keys** (since
2026-12-03). The driver folds Ctrl+letter to a control code before anyone
sees it, and `keycombo_matches()` undoes that fold so nothing above it has
to know; Ctrl with any other key arrives as the key plus `KEY_MOD_CTRL`.
It once dropped Ctrl with a non-letter, which made Ctrl+Shift+Esc a
default that could never fire, and Ctrl+Alt+Delete stood in for it until
then. Ctrl+Alt+Delete is left unbound: on Windows it is the secure
attention key, a screen of its own, not a launcher for one program.

## Five mouse buttons, and the app decides what the extra ones mean

The kernel masked pointer buttons to three (`mouse_feed_buttons()`,
`& 0x07`), and a KTEST asserted that truncation. Above it the window
manager had edge detection for exactly two: bit 0 and bit 1. So a middle
click travelled the whole way up from the driver and was dropped by the
compositor having never reached a client, and the thumb buttons were
discarded three layers below that.

**The numbering follows evdev, not X11, and it was free.** X11 numbers
pointer buttons 1-3 left/middle/right and then spends 4-7 on the WHEEL,
which is why a thumb button is button 8 there and why every X11 app
carries that table. Wayland does not inherit it: `wl_pointer` carries
evdev codes and scrolling is a separate `axis` event. This protocol
already made that choice -- the wheel has been `WIN_EV_WHEEL` since it
existed -- so bits 3 and 4 were never spoken for and `WIN_MOUSE_BTN_SIDE`
and `_EXTRA` sit where Linux puts `BTN_SIDE` and `BTN_EXTRA`. Nothing had
to be renumbered and no ABI changed: `WIN_MOUSE_BUTTONS()` already masked
the low byte with the modifiers shifted clear of it.

**They are named for the POSITION, not for "back" and "forward".** What a
thumb button means is the application's decision, and the three systems
worth copying all agree: Wayland delivers an evdev code, Windows delivers
`WM_XBUTTONDOWN` with `XBUTTON1`/`XBUTTON2`, Qt exposes
`Qt::BackButton`/`Qt::ForwardButton` -- and in every case it is the
application (Explorer, Dolphin, a browser) that reads them as
navigation. A compositor that hard-coded "back" would be wrong in a
paint program, and one that synthesised Alt+Left instead would be lying
to the client about what happened.

**So the compositor delivers and does nothing else.** A thumb or middle
press goes to the client under the pointer -- by POSITION, which is both
Windows' rule and Wayland's -- and does not raise, focus, drag or touch
the chrome. Navigating back inside a window you are already looking at
should not reorder the desktop.

**The PS/2 driver has to ask twice.** A 5-button PS/2 mouse is Microsoft's
IntelliMouse Explorer, reached by a SECOND sample-rate knock
(`200, 200, 80`) after the wheel one, and it changes the packet: at
device ID 3 byte 3 is a signed 8-bit wheel count, at ID 4 it is a signed
FOUR-bit count with the two buttons in bits 4 and 5. Decoding an ID 4
packet with the ID 3 rule reads a thumb press as a wheel spin of -16,
which is why the two decode paths are split rather than shared.

**USB HID leans on a fact outside the spec, and that is stated rather
than hidden.** This driver has no report-descriptor parser, so it runs
boot protocol, whose mouse report formally defines three buttons. Every
real 5-button mouse puts the extra two in bits 3 and 4 of that same byte
and reports them in boot mode anyway. A device that does not simply
never sets the bits, so the cost of being wrong is zero -- but it is an
assumption about hardware rather than a guarantee from a document.

**virtio-input was worse than truncating.** Its range test ended at
`BTN_MIDDLE`, so codes `0x113`/`0x114` fell past it into the key branch
and were delivered as KEYBOARD keycodes -- a thumb click injected a
keystroke no keymap names. Found while widening the others.

## An overlay's damage is checked where it MOVES, not where it draws

A tray popup is anchored to its tray ITEM, and the tray's layout is not
fixed: hiding or showing an icon shifts everything left of it by that
icon's width, and the clock is re-measured every second in a
proportional font. So the panel's rect changes with nobody touching it,
it paints at the new anchor, and the pixels at the old one stay on
screen. Measured on the bare-metal laptop as a 46 px jump (one tray
item) and a 1 px one (a clock digit), reported by the WM's own damage
verifier as ~3 violations per 30 seconds of IDLE with a panel open.

**THE CHECK RUNS LAST IN THE FRAME, IMMEDIATELY BEFORE RENDERING, AND
THAT POSITION IS THE WHOLE FIX.** The obvious home is beside the other
`*_poll_config()` calls, and there it NEVER FIRED ONCE: the things that
move an overlay run late. `tray_update_clock()`, `remote_poll()` and
`network_poll()` sit in a once-a-second block after input handling, so
a tray popup's rect changes after every other poll has already run. A
check placed earlier reads the OLD layout, compares it against the old
drawn rect, finds them equal, and concludes nothing moved -- which is
indistinguishable from working.

**IT COMPARES AGAINST WHERE THE OVERLAY LAST DREW**, the `g_drawn`
record the overlay core already keeps for `wm_overlay_damage()`, and
damages BOTH rects: the one being vacated and the one being taken.
Damaging only the new rect leaves the old pixels exactly as they were,
which is the bug.

**WHY NOT MAKE THE TRAY ANNOUNCE ITS OWN RELAYOUT.** It would be
narrower and would need every future mover -- a resolution change, a
font change, a taskbar that grows -- to remember to announce itself.
Asking each open overlay where it is now is one comparison per open
overlay per frame, of which there is almost never more than one, and it
cannot be forgotten by something added later.

**WHAT MADE THIS EXPENSIVE, and it is a testing lesson rather than a
GUI one.** The fault does not reproduce under QEMU at all: it needs
tray icons that come and go, and the laptop has one that lights up for
REMOTE ACTIVITY -- so driving the machine to observe it was itself
creating it. And with shadows ON the verifier's first differing pixel
is the shadow's faint outer edge, a one-or-two-point blend difference
that reads as "composited twice" when the real fault is a whole panel
46 px from where it was. `config set shadows off` before reading those
colours.

## Ctrl and Alt reach a window as bits, and a game reads keys by position

The keyboard driver encoded Ctrl and Alt for a terminal -- Alt+key as
ESC then the key, Ctrl with a non-letter dropped -- and a window got the
same bytes. Doom plays with Ctrl (fire), Shift (run) and Alt (strafe)
held, so firing while pressing 1 switched no weapon, and strafing while
pressing Space (use) was an Esc press that opened the menu and never
came up. Every GUI app also saw Alt+x as an Esc that cancelled whatever
dialog was open.

**Two changes, one per kind of reader.** Real systems separate them:
SDL has scancodes beside its text-input event, Windows WM_KEYDOWN
beside WM_CHAR, Wayland `wl_keyboard.key`'s evdev keycode that the
client translates with xkbcommon, and X11 a keycode plus a state mask.
None of them lets a modifier change which key is reported.

1. **A window gets the key with its modifier bit.** Ctrl+1 is '1' with
   `KEY_MOD_CTRL`, Alt+B is 'b' with `KEY_MOD_ALT`. The terminal
   encoding moved to where the ANSI encoding of an arrow already lived
   -- `tty_input()` below the bypass, and the GUI Terminal for its pty
   -- the split this repo's conventions already stated ("what crosses a
   tty is ANSI; what reaches a window is a keysym") and the driver had
   not followed for Ctrl and Alt. **Ctrl+letter stays a control code**
   for windows too: every app's shortcuts are written against 0x13 and
   friends, and changing that would have been a rewrite of all of them
   for no user-visible gain. A character with Ctrl or Alt held is a
   SHORTCUT and is never typed: uapp routes it past the widgets to
   `on_key`, and a text widget declines it (`uui_key_is_shortcut()`),
   the line Qt and GTK draw.

2. **A game reads keys by POSITION**, on a second, opt-in stream:
   `WIN_EV_KEY_PHYS` carries the evdev keycode (`abi/input_keys.h`),
   both edges, no autorepeat, delivered only to a focused window that
   set `WIN_HINT_PHYS_KEYS` (uapp sets it when `on_phys_key` is
   present). **Opt-in** because every key would otherwise cost every
   client a second event it never reads; **in addition to** the
   translated keys, never instead, so text and shortcuts keep one path.
   The kernel dedups typematic repeats with a held bitmap -- a game
   counts presses. A press is withheld while a WM overlay is open (the
   Start menu is being typed into) but a release never is, and a
   window losing focus gets no releases for keys still held, which the
   client treats as all of them coming up -- `wl_keyboard.leave`'s rule.

**Doom maps positions to what a US keyboard prints**, the layout its
defaults and a WASD binding assume; a save-game name typed on a Nordic
layout gets US characters, which Doom's ASCII-only font could not show
otherwise anyway.

Not taken: **only B** (bits, no position stream) would have fixed
Ctrl+1 and Alt+Space but left a game's controls moving with the
layout; **only A** would have fixed Doom and left every other app
seeing Alt as Esc. **Moving Ctrl+letter to a bit as well** is the
Wayland shape but a rewrite of every shortcut table for nothing a user
sees.

## A client draws only into a buffer the compositor released, and a window has three

Two buffers and a flip ended the File Manager's flicker on selection,
and a second one came back while scrolling: the icon pane showed bare
window grey with the toolbar and tree drawn above it, 123 frames in 400
under TCG while `/bin` scrolled in icons view. The present was fire and
forget. A client presented buffer B and began repainting A at once --
and A was exactly what a composite preempted mid-read was still
scanning, so the composite finished on a half-cleared buffer and that
frame stayed up until the next present.

**Wayland's answer: `wl_buffer.release`.** The compositor says when it
has stopped reading a buffer, and a client draws only into one it has
been handed back; X11's Present has `PresentIdleNotify` for the same
reason. Here it is `WIN_EV_BUF_RELEASE`, sent for the old front while
the compositor handles the present that replaces it. That moment is
safe because the compositor is single-threaded: no composite is in
flight while a message is being handled, and nothing reads the old
front after it.

**Three buffers, so the client never waits** -- the mailbox shape the
scanout flip already uses, after two buffers and a wait tore worse than
none. One is shown, one may not have come back yet, one is free. GTK
and Qt keep a small pool of shm buffers for this. The cost is memory, so
the third is made lazily: the client picks its back buffer when a frame
STARTS, by which time the release for the previous front has usually
arrived, and two buffers alternate exactly as before. Picking at
present time would always find the old front still busy and use all
three on every frame.

**A frame with no free buffer is skipped, not waited for**: it stays
dirty and the release wakes the loop. A release lost to an overflowed
event queue would strand a buffer for ever, so after 250 ms the oldest
busy one is taken back; by then the compositor is either long past it or
not running at all.

Considered and not taken: **the compositor copying a frame at present
time** (a shm-copy compositor's habit). The copy still races, because a
compositor that is behind can handle a present after the client has
started on that buffer again -- only a handback closes the window.
`tools/tests/gui/half_frame_test.py` is the check, its positive control a
`surf_back()` that ignores the busy flags (81 frames in 240).

## A held button keeps the pointer's window: no leave until the release

While a button is held or a press is armed, `wm_update_content_hover()`
changes nothing: the window under the press keeps the pointer, hears no
leave, and the window the pointer crosses hears no enter. The release
re-runs it, and that is when a leave or an enter goes out.

**This is Wayland's implicit grab** (a `wl_pointer` keeps its focus
surface for as long as a button is down), and Win32's `SetCapture` and
X11's automatic grab have the same shape. The obvious alternative, the
one SaunaOS had, was to treat "a button is held" as "no window is
hovered", so that hover highlights would not fight the press visual.
It also sent the pressed client a LEAVE on the first held move. A
client hears a leave as a move to `(-1, -1)` with no button bits, which
is exactly what a release looks like to an app tracking its own drag in
`on_motion`. So every app-level drag ended on its first motion, and the
Image Viewer's pan never moved at all. Widget drags survived because
the toolkit's router grabs on press and ignores the leave, which is why
the bug hid for so long.

Freezing the hover changes nothing visible for highlights: the press
visual still owns the feedback, and a stale hover cannot repaint
because nothing reaches `on_hover` until the release.

## A window is drawn only where it can be seen, and a client's damage is measured

Measured on the bare-metal ASUS (2026-10-04, `guictl compositor`): a
window drag cost 14 ms a frame with one Notepad visible, 40 ms with
seven and 76 ms with fifteen (about 11 fps); fifteen processes with
fourteen windows MINIMIZED cost 9 ms, so the cost was per DRAWN window,
not per process. Three things made it so. `render_scene()` painted
every window bottom to top inside the frame's damage box, skipping only
windows outside the box or under a fullscreen one -- fourteen Notepads
stacked on one rect were each drawn whole, shadow, chrome and content,
for the top one to cover. A present damaged the client's WHOLE content
rect, so a caret blink repainted a window-sized area through every
window beneath it (45 ms every 500 ms). And while the context menu, the
calendar, the confirm dialog or the Leave page was up, every frame was
a full-screen repaint (100-119 ms with fifteen windows).

**What real compositors do.** wlroots' scene graph and Weston give each
view a visible region -- its box less the OPAQUE regions of everything
above, as pixman regions -- and draw only inside it; Mutter's culling
(`MetaCullable`) does the same with cairo regions; DWM skips a window
whose rect is covered outright. Wayland makes opacity the CLIENT's
declaration (`wl_surface.set_opaque_region`) and damage too
(`wl_surface.damage_buffer`), and GTK and Qt can declare damage because
they repaint only what was invalidated.

**What SaunaOS does, and where it differs.**

- **Visible regions, as wlroots does them** (`wm_render.c`,
  `base/uregion.h`). Each window is drawn inside its rect plus shadow,
  cut to the damage box, minus the opaque part of every window above;
  an empty region skips the window, and the desktop is cut the same
  way. A region is a bounded list of disjoint rects (32), and a
  subtraction that would not fit is skipped, so the region errs LARGE
  -- drawing a pixel that something opaque covers later costs time,
  missing one leaves a stale pixel. The window is then painted once per
  rect (at most 16; more becomes one pass over their bounding box), and
  the passes must be disjoint because a rounded corner re-blends what
  it saved from beneath.
- **Opacity is DERIVED, not declared.** The chrome is the compositor's
  and a client buffer is blitted opaque, so the compositor knows better
  than any client what is solid: a window's rect less its rounded
  corner squares (the corner is blended over whatever is beneath, which
  must therefore be drawn -- see "Window corners are rounded..."), less
  a glass title bar. A see-through window, a popup and a fullscreen one
  count as no opaque area at all. Small is only slower.
- **Anything that reads beneath itself across its own rect is drawn in
  ONE pass under the damage box** -- frosted glass blurs neighbours and
  clamps at the clip, a see-through window saves its whole rect, an
  in-WM app's `on_draw()` must run once. Cutting those into passes
  would change their pixels, not just where they land.
- **Damage is MEASURED by the client's toolkit, not declared.** uapp
  repaints the whole buffer every frame and keeps no invalidation
  record, so a declared rect would be a claim nothing checks -- one
  forgotten call and the compositor keeps a stale pixel. Instead a
  present row-compares the new buffer with the one last presented (the
  frame on screen, which nothing draws into) and sends up to three
  bands of difference (`uregion_diff()`); TigerVNC's comparing update
  tracker does the same to correct over-declared damage. It costs one
  read of two buffers per present on the client, less than the repaint
  it follows. The list rides the present's 32-byte `text` field, so
  the hot-path message did not grow, and a zeroed field -- every older
  client -- still means the whole surface. A toolkit that learns to
  repaint only what changed can declare instead and skip the diff.
- **Overlays damage their own rects**; only the Leave page, which is
  the whole screen, still repaints everything -- plus ONE full frame
  after one of them closes, because what a menu ran (a desktop sort, a
  Force Quit) may change the scene without declaring damage.

**Rejected: culling only windows covered OUTRIGHT** (DWM's shape). It
fixes the laptop's identical stack and nothing else -- in a cascade
every window is partly visible and was still drawn whole -- and it
leaves the wallpaper painted under every window.

**The check.** `gui damage verify on` renders its reference frame with
culling OFF, so a window wrongly left out is reported like a missed
damage rect; `tools/tests/gui/occlusion_test.py` asserts the cull through `gui
compositor --json`'s window counters and that a glass window still
shows the one beneath. Measured under KVM at 1280x720 (ms a frame,
before -> after): fifteen stacked Notepads, drag 11.8 -> 3.3, caret
blink 5.2 -> 1.1, context menu open 8.2 -> 2.1; fifteen cascaded,
drag 12.8 -> 3.2. The laptop has not been re-measured.

## Title-bar tabs are drawn by the compositor and decided by the app

**Picked 2026-10-06 by the maintainer**: the File Manager's tabs in the
TITLE BAR, as Windows 11 Explorer has them, rather than a strip inside
the window. Explorer gets there with client-side decorations -- the app
draws its own title bar. SaunaOS's title bar is the compositor's (moving,
the buttons, the window menu, snapping), and handing it to a client
would move all of that into every app that wanted a tab. So the split
is KWin's old window tabs': **the client sends what the tabs ARE**
(`WIN_REQ_TABS` with the count and the active one, then a `WIN_REQ_TAB`
per label -- a request carries only `WIN_TITLE_LEN` of text) **and the
compositor draws them and reports clicks** (`WIN_EV_TAB`: select on
press, close and new on release, as its own buttons commit). It decides
nothing: closing a tab is the app's to do or refuse. One geometry
helper, `title_tabs()`, serves drawing, hit-testing and
`gui windows --json`, so a test clicks what is drawn.

A tab is the whole visible state of the window -- both panes' folders,
their Back/Forward histories, the active pane -- saved when it is left
and restored when chosen; the panes themselves are shared, so a tab
costs paths, not listings. Closing the last tab closes the window, as
in Explorer and every browser.

## The compositor never decodes a picture: `/bin/thumb` does

The desktop draws a picture as its thumbnail (2026-10-10), and the
desktop is drawn by the COMPOSITOR. Decoding the files on it there --
JPEG, PNG, GIF, BMP, and video through `lib/uvid` -- would put five
parsers of files anyone can write into the one process every window
depends on: a malformed picture saved to the desktop would crash toywm,
and with it every app's window. Windows runs thumbnail handlers out of
Explorer's process for exactly this (`dllhost` hosting the handler
COM objects), and GNOME's thumbnailers run as separate programs, inside
`bwrap`, for the same reason.

**So the desktop asks `/bin/thumb`** -- `uthumb_make()` in a process of
its own -- to write the entries into the File Manager's existing cache,
and reads back only the finished QOI (`uthumb_load_cached()`), **through
the QOI decoder alone**: the cache folder is writable, and a JPEG placed
under a cache name must not reach the JPEG decoder by being probed. A
picture that crashes a decoder now ends `thumb`, which the crash
reporter says plainly, and the desktop keeps the type icon.

Three rules keep it from running `thumb` more than it must. It loads on
the POLL, never while drawing. It asks about an item ONCE, until the
item changes. And it asks only about a file that has kept still for a
second AND is two seconds old by the clock: a copy grows a block at a
time (asking at each step ran `thumb` once per block, measured), and a
thumbnail made in the same second as its source is refused for good by
the cache's strictly-newer rule. The cache folder's watch brings the
finished entries in; a folder's own contents have no watch, so a folder
waiting on a picture still too new looks again a second later.

The File Manager and the Image Viewer keep decoding in-process through
`uthumb_get()`'s worker: a crash there ends one app, which is the
ordinary cost of an app reading a file.

## The boot splash is drawn by the kernel, statically, and carried on by the compositor on the same pixels

A graphical boot showed the scrolling kernel log, then the ring-0 shell's
prompt and tosh's banner, for a second or two before the desktop (or
First-boot setup's grey hold). Windows and Fedora's Plymouth never show a
console on a graphical boot: the firmware's logo stays up with a spinner
until the login screen or setup appears ("flicker-free boot").

So the kernel draws the SaunaOS mark, near-black ground, and a line of
text ("Starting SaunaOS...") from the framebuffer's first moment
(`kernel/drivers/splash.c`), and the compositor draws the SAME mark on the
same pixels plus a turning spinner while First-boot setup loads
(`userland/apps/system/toywm/wm_setup_hold.c`) -- one geometry, `kernel/lib/splash_layout.c`,
compiled into both rings, because a handover that moves anything is the
flicker this exists to remove. Chosen 2026-10-12 from a canvas: S1 dark
(not setup's grey, not the wallpaper's blue), then T2 -- the mark alone in
the middle, spinner and text together near the bottom, as Windows does.

**The kernel's splash is static.** Animating it would mean flushing the
display from a timer interrupt, and a virtio-gpu flush may not run there;
the spinner arrives with the compositor, which is why T2 puts it at the
bottom where its appearing moves nothing else. **The splash writes the
FRONT buffer and holds back the console's presents**, so the log keeps
collecting in the back buffer and is all there the moment the splash ends
with it -- Esc (Plymouth's key), a panic, a text or rescue target, or no
desktop within 30 seconds. **Its text is drawn by its own front-buffer
routine** rather than by pointing the shared drawing state at the screen:
the console is not serialised against interrupts, and an IRQ that logs a
line draws through that state.

`system.boot_messages` (default `simple`) is the maintainer's "a little
more verbose" option: `detailed` names each stage -- "Starting
services..." once init runs, then "Loading desktop..." for the frame the
desktop takes to draw. `splash=off` on the command line keeps the log.

**The shutdown screen is the same splash in reverse** (2026-11-10):
init's stages over the logo (`SYS_SHUTDOWN_STATUS`), drawn by the
desktop until init stops it and then by the kernel on the same pixels --
Plymouth's shutdown splash, fed as systemd feeds it. **No spinner in the
kernel's half**, for the reason above: it draws per change, never from a
timer, and a frozen spinner reads as a hang where changing lines read as
progress. The desktop is the first service stopped, so the kernel draws
nearly all of it.

## A client may draw its own frame and ask the compositor to run its drags

**Decision.** `WIN_HINT_NO_DECOR` declares that a client draws its own
title bar and border: toywm draws no chrome, cuts no rounded corners,
keeps its own resize band off the window, and the content is the whole
window. `WIN_REQ_MOVE_START` hands the drag of a press in progress to
toywm -- `a` 0 to move, `WIN_EDGE_*` bits to resize -- honoured only
while the button is down on that window, and the client then hears the
button come up. uapp exposes both as `UAPP_NO_DECOR` and
`uapp_move_start()`. The taskbar button, focus and Alt+F4 stay the
compositor's. Built for w16 (`docs/design/w16-design.md`), whose windows look
like Windows 3.1's.

**What real systems do.** Wayland's `xdg-decoration` lets a client ask
for client-side decoration, and `xdg_toplevel.move`/`.resize(edges)`
with the serial of a press is how a client-drawn frame starts a drag the
compositor then runs -- GTK's header bars live on it, and KWin and
Mutter honour it. X11 had no such request until `_NET_WM_MOVERESIZE`;
before it, client-drawn frames moved themselves and fought the window
manager. Windows draws the non-client area in the application's own
process (`WM_NCPAINT`), which is why a Win16 program could own it.

**Why not let toywm draw the 3.1 frame.** It would make the WM carry a
second decoration style per client, and the frame's buttons (the
control-menu box, minimize, maximize) mean things only the program's
USER layer knows. Client-side with a compositor-run drag keeps every
moving window on one drag path -- snapping, the reachability clamp,
outline mode, `desktop.move_mode` -- whatever drew its frame.

**The trap it found.** The resize, maximize and fit paths converted a
window size to a content size with the chrome hard-coded (`- 2`,
`- WM_TITLEBAR_H - 2`), so the first undecorated window grew 34 pixels
short of every drag. They go through `wm_chrome_w()`/`wm_chrome_h()`
now, next to `window_content_*()`, which already knew.

**Its buttons and its menu (2026-10-19).** A client-drawn frame needs
three more things from the compositor, each Wayland's shape:
`WIN_REQ_WINDOW_STATE` minimizes, maximizes or restores the caller's own
window (`xdg_toplevel.set_minimized`/`set_maximized`/`unset_maximized`);
`WIN_EV_RESIZE` carries the state in its `mods` (`WIN_RESIZE_MAXIMIZED`,
as an xdg configure carries its states), so the client draws Restore and
drops its border; and `WIN_POPUP_NO_DECOR` is a popup the compositor
neither rounds nor shadows, for a menu with a look of its own. **Alt+Space
is the CLIENT'S** on such a window: its frame has its own window menu.
Wayland also has `xdg_toplevel.show_window_menu`, the compositor's menu
at the client's request (GTK's header bars use it); w16 does not,
because its control menu is the 3.1 one, and stage 3's program menus
are drawn by the same code (`userland/utils/w16/menu16.c`).

## A window's remembered state keys on its program's path, its app_id a sub-name

Chosen 2026-10-19, after w16's programs all opened at the size of the
last one -- each declared `app_id = "w16"` -- and three programs were
found declaring `"wallpaper"`. Single instance and taskbar grouping had
already moved to the kernel's path identity ("A window's application
identity is the KERNEL's"); the declared string still keyed the
remembered geometry and the window-to-entry match (icon, name).

**Now both key on `app_key`** (`gui_apps.h`'s `wm_app_key()`): the
program's spawn path, plus `:<app_id>` when the declared id is not just
the path's file name. An entry's key is its Exec program plus `AppId=` by
the same rule, so Terminal (`uterm`, `AppId=terminal`) and Shapes still
match, and a window of a program's second mode with no entry of its own
(Crash Reports' `crashview`) falls back to the program's entry. Two
programs cannot collide whatever they declare; one program that is
several apps (w16) names them.

**What real systems do.** Windows gives a window an AppUserModelID,
explicit or else derived from the executable's path -- the derived one
is this. X11's `WM_CLASS` is an (instance, class) pair for the same
"one binary, several apps" case. Wayland's free `app_id` is only
dependable matched against a `.desktop` file, which is the half kept.

**The price, accepted:** a program that MOVES forgets its remembered
size, as the protocol header used to warn. Paths move with a rename or a
new layout, rarely; an id collision was silent and cost every user of
both programs. A line saved under the old id is still read, once, so no
size was lost in the change. The conf separator is `:`, not `#`, which
starts a comment in `/etc/*.conf`.

**The trap it found:** a client that draws its own frame says so in its
hints, AFTER the create that restored its geometry for a frame toywm
would draw -- so a w16 window came back offset by the chrome, and would
have drifted by it each launch. The geometry is restored again when the
hint arrives before the first frame.

## Always on Top is a stacking layer, and the window table stays activation order

**Decided 2026-10-21.** A window can be kept above the rest: the window
menu's ticked row, Ctrl+Super+T, or a program's WIN_STATE_ABOVE.

**The obvious way was to keep pinned windows at the end of `windows[]`**,
which every draw and hit-test loop already walks back to front. But that
array is also the ACTIVATION order: the focused window is its last
toplevel (`wm_focus_index()`), `bring_to_front()` promises the raised
window lands at `window_count - 1`, and four input paths index by that.
Pinned windows at the end would have taken the focus with them, or
broken that promise for every raise under one.

**What others do.** KWin keeps one stacking order sorted into layers
(desktop, below, normal, above, active fullscreen, popups...) and focus
separately; X11's `_NET_WM_STATE_ABOVE` and Win32's `WS_EX_TOPMOST` are
both "a band of the z-order", and on both a click below a topmost window
activates that window without lifting it over the topmost one.

**SaunaOS copies KWin's shape.** `windows[]` stays activation order;
`wm_stacking()` derives the stacking from it -- normal, Always on Top, a
FOCUSED fullscreen window (KWin's active layer: a screenshot overlay or a
video must not sit under a pinned clock), then popups, a dialog in its
owner's layer. Drawing, occlusion culling, the fullscreen cover test and
every "what is under the pointer" walk use the stacking; focus, the key
target and the taskbar do not. It is recomputed, never cached: a few
windows' worth of work, and a cache would be one more thing to keep in
step with every mutation of the table.

**The cost** is that each z-order loop must say which order it means,
and a new one written as `for (i = window_count - 1 ...)` is silently
activation order -- wrong only while something is pinned.

## A window under a modal dialog shows the arrow, and the compositor decides it

A modal dialog's owner hears no pointer motion (`wm_dialog_blocker()`
drops it), so whatever cursor it last named stays over it for as long as
the dialog is up. w16's Paintbrush showed this: it calls
`SetCursor(IDC_WAIT)` and then `ChooseFont`, and the busy circle sat over
its canvas for the whole Font dialog.

**What others do.** On Windows a disabled window answers `WM_NCHITTEST`
with `HTERROR`, and `DefWindowProc` turns that into the arrow (and a beep
on a click), whatever the program set before. Wayland has no global rule:
the pointer shape belongs to the surface under it, and a compositor that
blocks a parent (KWin's modal transients) keeps showing what that parent
last set.

**SaunaOS follows Windows, in `client_cursor_at()`.** The owner cannot fix
it itself, because it would have to notice a motion event it never gets;
and asking every app to reset its cursor before opening a modal dialog is
a rule each new app has to remember. The compositor already knows the
window is blocked, so it shows the arrow there. Not answering still
outranks it (`WM_CURSOR_WAIT`), because a wedged owner is the
compositor's own report.

This is the cross-window case. A modal overlay INSIDE one app's window is
the toolkit's job ("A modal owns the pointer's SHAPE too", above, which is
withdrawn).

## A client's own cursor image, with inverting pixels, copied at definition

A Win16 program ships cursors of its own -- Paintbrush has seven -- and
w16 showed every one as SaunaOS's arrow, because a client could only NAME
a shape ("Cursor themes", above). Most of those cursors are drawn in
INVERTING pixels, the screen under them turned to its complement, so a
crosshair shows on black and on white alike. And Paintbrush does not
only show them: it `GlobalLock`s its DUMMY cursor and draws its brush's
outline into the bits, then `SetCursor`s it.

**What others do.** Windows 3.1's HCURSOR is a global block (a
CURSORICONINFO, then the AND and XOR masks) drawn by the display driver
in software, so inversion was free. Wayland's `wl_pointer.set_cursor`
takes an ARGB buffer and a hotspot, and X11's cursors are two colours
plus a mask (or Xcursor's ARGB): neither can say "invert", so Wine on
both has to approximate such a cursor.

**SaunaOS adds Wayland's request, plus the invert mask.**
`WIN_REQ_CURSOR_IMAGE` defines an image of the client's own -- ARGB, a
byte per pixel saying "invert", a hotspot -- and `WIN_REQ_CURSOR` names
it by id; `uapp_cursor_image()` is the toolkit's call. Inverting pixels
are drawn by the software sprite (`draw_cursor_client()`), which already
saves what is under it; an image with none may ride the hardware plane
like a theme shape. Picked over drawing them black with a white edge
(which keeps every image on the plane) and over mapping each to the
nearest SaunaOS shape (no protocol change), both declined on the canvas
"w16 Paintbrush cursors" (2026-10-23), because only the first matches
3.11 pixel for pixel.

- **Copied, then unlinked: a round trip per definition.** The client's
  shm object lives until the reply says the pixels are in the
  compositor, which keeps nothing mapped. An object per live image
  would pin its frames for the image's whole life, and
  a client rewriting a mapped image could change a shape mid-draw. The
  object stays MAPPED until the reply, because one with no mapping and
  no fd is freed, name and all.
- **The exception to "name a shape" is narrow.** It exists for cursors
  that are a program's CONTENT. A SaunaOS app wanting a shape the theme
  lacks still asks for a theme shape (`docs/gui-guidelines.md`).
- **w16 keeps 3.1's layout, so a program may rewrite a cursor.** An
  HCURSOR is a real global block; SetCursor and SetClassWord re-read it,
  and changed bits bump a generation the UI thread defines again. Paintbrush's
  `GetBitmapBits` into offsets 0x0C and 0x8C of its DUMMY cursor confirmed
  the layout.

## The drag image is the compositor's, and the TARGET says what a release does

**Decided 2026-10-30** (drag lag, step C; mockup canvas "SaunaOS drag
image", option A).

A file drag used to show two things: inside the source window, the
File Manager's own icon-and-name chip, clipped at the window's edge and
repainted by the app on every move; outside it, the compositor's plain
"N items" label. Now `wm_dnd.c` draws one image everywhere -- the first
item's type icon at 80%, a stack and a count for several, and under it a
chip saying what a release would do -- and the source's toolkit stops
drawing its ghost while the compositor has the drag (`ghost_elsewhere`).
That is Windows 11's drag image and Wayland's drag icon: the shell owns
the picture, so it never stops at a window edge.

THE WORDS COME FROM THE WINDOW UNDER THE POINTER, NOT FROM A GUESS. The
compositor cannot know whether Notepad takes files or where a File
Manager pane would put them, and "Move to File Manager" (its title) is
both wrong and useless. So a client answers each drag position with
`WIN_REQ_DRAG_FEEDBACK` -- accepted or not, and the destination's name
from the accepting widget's `drop_name` ("Move to Pictures") -- sent only
when it changes. That is `wl_data_offer.accept` and a Windows drop
target's DROPEFFECT. Until a window has answered, the chip is empty, so
a stale answer never shows over the next window; a window that answers
no shows "Cannot drop here". The desktop words its own targets (its
labels already said "Move to Recycle Bin") and its background ("Move to
Desktop"); Ctrl turns Move into Copy everywhere, as the toolkit's rule.

The alternative of a client-drawn image handed to the compositor (a
Wayland drag icon surface) was not taken: the icon is the file's TYPE
icon, which the compositor already loads for the desktop, so a surface
per drag would carry nothing the compositor cannot draw itself.

## The compositor starts each frame just before the vblank, from a beam position it asks for

**Decided 2026-10-31** (pacing to the vblank; the maintainer picked
"last vblank + period" over flip-done events and a blocking wait).

The one-frame-a-refresh cap (2026-10-28) folded a drag's input into one
frame a refresh, but at whatever phase the last frame happened to start:
each frame then waited in the mailbox for the vblank, and a timer at the
EDID's 60.00 Hz against a panel at 60.02 Hz drifted across the vblank,
so some refreshes got no new frame. On the ASUS a 2 s drag showed 116
of 120 refreshes with a 32 ms worst lag. Now the display driver answers
"the last vblank began at T, a refresh is P" (`QUERY_VBLANK`), and toywm
starts each frame at the next vblank less what a frame costs and a
margin -- Mutter's frame clock and KWin's RenderLoop, which predict the
next presentation from the last and start rendering before it: 120 of
120 shown, 19 ms worst.

THE BEAM IS COMPUTED WHEN ASKED, NOT TAKEN FROM AN INTERRUPT. KMS hands
a compositor a page-flip event stamped by the vblank interrupt, and i915
stamps it from the same scanline register this reads. A per-frame read
of `PIPEDSL` costs one MMIO load and a query syscall, needs no interrupt
handling in a driver that takes none today, and adds no event type to
toywm's queue. What it gives up is the CONFIRMATION that a flip landed
-- toywm infers the vblank that shows a frame from the time it flipped
-- which is why `gui compositor` counts frames replaced before a vblank
showed them: a wrong inference shows there. A blocking wait-for-vblank
(`DRM_IOCTL_WAIT_VBLANK`, GLX_SGI_video_sync) was the third option and
the wrong one: toywm's loop would block on the display instead of on
input.

THE PERIOD IS MEASURED, NOT TRUSTED. The EDID's pixel clock is the
panel's nominal one; the ASUS's runs 0.035% fast, which at 60 Hz is a
vblank's worth of error every 48 s. The driver refines the period from
the distance between vblanks it has dated (`intel_vblank()`), as i915
reads the true dot clock back from the hardware.

A lone change after a quiet moment now waits too -- for the same vblank
it would have reached anyway, with fresher content -- and measured level
with composing it at once (p50 10 ms either way). Displays that cannot
say where the beam is (QEMU's, a firmware framebuffer) keep the refresh
cap.

## A placed dialog stays at its offset from its owner, not where it was put on the screen

Chosen 2026-11-01 for DK's CD-ROM encyclopaedia, whose panels opened at
toywm's centre (then, through a GetWindowRect that answered 0,0, at the
owner's corner) instead of at the 58,27 and 50,23 of its 640x480 screen
that the program asked for. Three shapes were drawn on a canvas: placed
once and then independent (Win32, an X11 transient with PPosition);
attached at an offset that follows the owner (a Wayland subsurface,
Mutter's attached modal dialogs); and w16 compositing its popups into
its own window, 3.1's single screen, with no protocol change.

ATTACHED, BECAUSE A WIN16 PROGRAM'S SCREEN IS ITS MAIN WINDOW HERE. On
3.11 the panels and the machine they sit in could not part: the screen
did not move. Placed once, dragging TIEDE's window would leave its
panels behind on the desktop, and the program never moves them back.
Compositing inside w16 would keep them together but makes w16 its own
window system -- focus, keys and stacking for every popup, and still a
toywm dialog for one bigger than the window. `WIN_REQ_DIALOG_PLACE` is
one request and one event.

TOYWM RECONCILES ONCE A LOOP RATHER THAN AT EVERY MOVE. A window moves
by a drag, a snap, a maximize, the keyboard, a new screen size -- a
dozen code paths. `wm_dialogs_follow()` remembers the owner's origin
and the dialog's own position: an owner that moved takes the dialog
with it, and a dialog that moved by anything else was dragged, so its
offset is the new one and the client hears `WIN_EV_DIALOG_PLACED` --
w16 passes that on as WM_MOVE, so the program's next GetWindowRect
starts from where the person put it.

ONLY A PLACE THE PROGRAM GAVE IS KEPT. CreateWindow's x, y, a dialog
template's, a MoveWindow; w16's own boxes (MessageBox, the common
dialogs) have none, and toywm still centres them. A template's x, y are
its client area's from the owner's client corner, as Wine's
DIALOG_CreateIndirect has them -- measured against the reference VM, y
to the pixel.

## A client may bring its own window forward only while it has the focus

Decided 2026-11-08, for w16: Windows 3.1's `ShowWindow(SW_SHOW)` on a
window already shown, and `SetActiveWindow`, activate it, and the
Windows Tutorial gives its Write window the focus back so after every
page. toywm granted `WIN_REQ_ACTIVATE_OWN` only in answer to a close
the user had just made, so no program could do that.

**What others do.** Windows lets `SetForegroundWindow` succeed when the
caller is the foreground process (or the user's last input went to it),
and otherwise flashes the taskbar button. Wayland's xdg-activation
honours an activation request only with a token from the surface that
had the focus or the last input; KWin and Mutter apply focus-stealing
prevention to the rest. X11 left it to the window manager, which is how
focus stealing became the problem those rules answer.

**SaunaOS takes the same rule:** the request is granted while the
window toywm has focused belongs to the same client -- the focus moving
among one program's own windows -- or, as before, in answer to a single
close. A program in the background still cannot raise itself; it gets
no indication either way (the request is one-way). Measured on 3.11
first: a click on an owner window activates it there too, so nothing
else about activation changed.

## The emoji picker is a compositor overlay at the caret, fed by a caret report; skin tones on a right-click

Chosen 2026-11-16 from a mockup canvas (option A, compact at the caret).
There was no way to type an emoji except pasting one from Character Map.

**What others do.** Windows 10/11 opens its emoji panel with Win+. (and
Win+;) at the text caret: a search box, category tabs, a Recently used
row, a grid, and a click or Enter that types the emoji into the focused
field and closes the panel; the shell knows where the caret is through
the text-input framework (TSF), which the toolkit feeds. macOS's
Character Viewer (Ctrl+Cmd+Space) is the same shape, anchored to the
insertion point the text system reports. GNOME's is GTK's own popover
(Ctrl+. inside a GtkEntry/TextView) plus IBus's Ctrl+Shift+E emoji input
method, so a non-GTK app gets only the IBus one; KDE Plasma has a
separate Emoji Selector window (Meta+.) that copies to the clipboard
rather than typing. Wayland's text-input-v3 is how an input method learns
the caret: the client sends `set_cursor_rectangle` and the compositor
places the candidate window by it. Slack, GitHub and Discord add
`:name:` completion in their own fields.

**SaunaOS follows Windows for the shape and Wayland for the plumbing.**
Super+period opens a compact panel (`toywm/emoji_picker.c`) as a
compositor OVERLAY, like the on-screen keyboard: it is not a window, so
it never takes focus from the field it types into, and the emoji goes
out through `wm_client_send_key()` as 32-bit key code points (base, then
U+FE0F where the data says) -- no ring-3 program gains a way to type
into another, the XTEST hole Wayland's virtual-keyboard protocol closes.
Where it opens comes from a CARET REPORT, `WIN_REQ_CARET_RECT`,
text-input-v3's `set_cursor_rectangle` in this protocol's shape: a
`uui_textbox` or `utext` says where it drew its caret each frame
(`uui_caret_at()`), and uapp sends the rect only when a frame moves it.
With no caret known the panel centres in the window's lower half. The
list is shared data, `base/uemojidata.h`, generated from Unicode's
emoji-test.txt; Character Map's Emoji page draws it with the same
`uui_emojigrid` widget, and `:name:` completion
(`ui/uui_emojicomplete.h`) is a toolkit behaviour of every routed
`uui_textbox`, off in a masked field or one that sets `no_complete`.
Recents are a setting, `desktop.emoji.recent`: the emoji themselves as
UTF-8, newest first -- which the settings ABI's 64-byte value bounds at
16 when any one is a BMP character and 15 otherwise.

**Not chosen:** a picker APP that copies to the clipboard (Plasma's: the
person pastes it themselves, and the window takes focus away from the
field); having each toolkit field open its own popover (GTK's: an app
drawing its own text, the Terminal, gets nothing); asking the focused
client for its caret only when the picker opens (a round trip the
compositor would wait on, from a process that may be busy -- the report
is pushed instead, as Wayland's is); sequences in the list.

**Sequences since 2026-11-18** (the next entry): the list holds every
fully-qualified emoji the emoji face draws as ONE glyph -- ZWJ families,
flags, keycaps -- and the picker types a sequence as one key per code
point, the field joining them into one character. **Skin tones are a
right-click** (or the Menu key, or Shift+F10) on a people emoji: a strip of
its six forms over its cell in `uui_emojigrid`, so the picker and Character
Map share it -- GTK's and macOS's shape, chosen from a canvas over
Windows 11's one tone setting for the whole panel and over listing every
tone in the grid. Nothing is remembered: recents keep the entry itself.
The list carries a TEMPLATE per people emoji (the medium tone, `~` where a
tone goes, one per person), kept when the face draws all five as one glyph.

## A long window title travels in pieces, and the compositor keeps it sized to fit

A title and a tab label rode one channel message's 32-byte `text`, so
every title stopped at 31 bytes -- unseen while toolkit apps had short
ones, until ScummVM named its window "Flight of the Amazon Queen
(CD/DOS/English)" and the bar showed "...(CD/" with room to spare. The
compositor mirrored the same 32 bytes in every window's struct.

**What real systems do.** Wayland's `xdg_toplevel.set_title` is a
string argument of any length, bounded only by the 4 KiB wire message;
X11's `_NET_WM_NAME` and Windows' `SetWindowText` have no practical
bound. KWin and Windows end a title that does not fit with an ellipsis.

**What SaunaOS does.** A text longer than one message goes in 31-byte
pieces (`WIN_TEXT_PIECE` in `c`), the shape a notice's path and a
notification's fields already had, and the compositor allocates each
window's title and tab labels to fit. The whole text is bounded by
`WIN_TEXT_MAX` (1 KiB) -- a wire bound, as Wayland's message is, so a
client cannot grow the compositor without limit; a client cuts past it
between characters and logs. A short text is still one message with
`c == 0`, which is also what every client before pieces sent. The bar
ends a title that does not fit in `..`, as the taskbar already did.

**Declined: a bigger fixed field.** Raising `WIN_TITLE_LEN` would grow
every channel slot -- a present per frame carries the same union -- and
would still be a cap, which "size it to the data" rules out.

## A channel's client is its ring OBJECT, not its pid, so a program a windowed process execs gets its own windows

Decided 2026-11-22 (`userland/libs/base/uchan.c`'s `uchan_server_scan()`,
`kernel/mm/shm.c`'s object serial in `struct query_shm`).

ScummVM's free-games card closes its window and execs ScummVM in the same
process. The exec lets the card's channel ring (`toywm.<pid>`) go, and
ScummVM's SDL layer opens one of the same name a moment later. The
server knew its clients by PID and noticed a departure only when the
ring's NAME stopped resolving -- so when the new ring arrived before the
compositor's next scan, the name never stopped resolving, the compositor
kept reading the card's dead ring, and ScummVM's window request went
unread. On the ASUS that was every time; under QEMU the libraries' load
gave the scan its chance and it passed.

**The ring is identified as an object**, as Linux tells a replaced file
by its inode and a Wayland compositor a new client by its new socket:
the kernel numbers every shared-memory object (`query_shm.serial`, in what
was the record's reserved word, never reused, never 0), the server
records it at adoption, and a ring whose name now belongs to another
object is dropped as a departed client -- its windows retired, its pid
reported gone -- and the new one adopted at the next scan. Nothing is
done to the live process: "gone" retires only what the compositor held
for that ring. A kernel that predates the serial reports 0 and the
check stands aside.

Rejected: a `closed` word the client sets in its old ring before letting
it go -- an exec drops the old program's mappings with no chance to
write it; and the ring name carrying a per-open token -- every server
would need its client table keyed by name, and windows keyed by pid
would still meet two live rings of one pid.

## `SYS_WAIT_EVENT` makes clients loop instead of restarting the syscall

`SYS_WAIT_EVENT` returns 0 meaning "you were woken, ask again", so every
client wraps it in `while (sys_wait_event(&ev) != 1) { }`. That looks
like a missing feature and isn't.

The wake happens inside an interrupt handler, running under whatever
address space happened to be current -- which is not necessarily the
waiting process's. So the kernel physically cannot copy the event into
that process's buffer at wake time; the copy has to happen back inside
the client's own syscall, which means the client has to re-enter it.
This is the same spurious-wakeup contract a condition variable has, and
the loop does not spin the CPU: each pass that finds nothing parks the
process again, using no timeslices.

The alternative, which Linux uses, is to rewind RIP over the trapping
instruction so the syscall restarts itself (`ERESTARTSYS`). Rejected
here: it buries a hard assumption about the syscall instruction's
length inside the scheduler, and would have to be revisited if the
syscall entry ever moved off `int 0x80`. The explicit loop costs a
client three lines and hides nothing.

## The windowing protocol is one syscall carrying typed messages, not a syscall per operation

Every windowing operation a ring-3 client can perform -- create,
present, destroy, retitle -- goes through the single `SYS_WIN_REQUEST`,
which dispatches on the `type` field of a `struct win_request_msg`
(`kernel/include/abi/win_proto.h`). The obvious alternative, a syscall
each, was rejected deliberately.

The reason is Milestone 41's whole architectural bet. SaunaOS is
building toward a GUI where apps are ring-3 processes, and the open
question was whether the window manager itself should move to ring 3
too (the Linux answer) or stay in the kernel (the Windows NT answer).
The chosen path is "kernel compositor now, movable later", and what
makes "later" cheap is that clients and the window server only ever
talk in messages -- never by calling into each other. With a message
protocol, moving the server out is a transport swap and the message
handling is untouched. With one syscall per operation, the syscall
signature IS the protocol, and moving the server means rewriting every
call site.

The same reasoning shapes two smaller choices. Neither
`struct win_request_msg` nor `struct win_event` contains a pointer, and
both have fixed layouts, so the identical bytes work whether copied by
a syscall today or read out of a shared-memory ring later. And a
client's buffer address is DERIVED from its window id
(`win_buffer_vaddr()`) rather than returned by the server, so there is
no address to re-negotiate when the transport changes.

The kernel/WM split follows the same line: `kernel/proc/win_server.c`
owns the memory (ids, buffers, mappings, teardown -- things `apps/`
cannot reach, since `kernel/include/kernel` is off its include path),
`userland/apps/system/toywm/wm_client.c` owns presentation (window list, chrome, z-order,
input routing), and they meet at a registered `struct win_server_ops`
-- the same registry pattern as `display.h`'s `display_driver`.

## A window's pixels are a NAMELESS shared-memory object

**Superseded (stages 5a/5b, 2026-09-08):** a window buffer is now a
NAMED object the CLIENT creates (`WIN_BUF_NAME_FMT`, abi/win_proto.h),
safe because an object belongs to its creator unless granted
(`SHM_PUBLIC`, abi/syscall_abi.h); `shm_create_anon()` has no callers
left. The fragmentation argument below still holds.

`create_window()` took its frames from `pmm_alloc_contiguous()`. Nothing
needed them adjacent -- the client's mapping and the compositor's are
both built a page at a time -- and the demand was itself the failure
mode: a fragmented allocator refused a large window, silently, in a way
indistinguishable from a client declining to open one.

The one thing that wanted a linear kernel pointer was
`win_server_ops`'s `window_created(..., uint32_t *buf, ...)`, and that
is the ring-0 presentation layer, which nothing has registered since the
WM became a process. The argument dropped with it.

**Nameless rather than named, and that is the load-bearing half.** The
shm namespace has no permissions -- `SYS_SHM_OPEN`'s own comment says
"this system has no users, so any process may open any name" -- so a
window buffer with a name would be a way for any process to map anybody
else's window. `shm_lookup()` refuses an anonymous object, and
`shm_create_anon()` is the only way to make one.

What it buys beyond the fragmentation fix is a REFERENCE COUNT on a
window's frames, which is what the poison page exists to stand in for:
the compositor may still blit a slot whose frames the kernel has already
freed, so the slot is remapped to a shared read-only page rather than
left as a hole. A compositor that holds its own reference does not need
that, which is the same answer `wl_buffer.release` gives. See
`docs/design/winserver-ring3-design.md`'s stage 2.

## The window protocol already had wl_buffer; it just never named it

Moving a window's pixels to the client raised what looked like a new
question -- how do you hand over a resized buffer while the compositor
is still reading the old one? -- and the answer is that this protocol
solved it years ago without giving the thing a name.

`struct win_buf` carries its own `w`/`h`, deliberately: "the dimensions
belong to the BUFFER rather than to the window". A resize rebuilds only
the BACK buffer and leaves the front holding the last finished frame at
its old size, so the compositor keeps showing real pixels for the whole
round trip instead of a freshly zeroed window -- measured at 100-240 ms
of black under TCG before that. Two slots, each with an identity and a
size, one of them named as current: that is `wl_buffer`, anonymous.

Client-owned memory makes it explicit. A buffer becomes a named shm
object; the NAME identifies the slot and a GENERATION identifies the
memory in it, so replacing one is an unlink plus a create under the same
name, and a present carries the generation the compositor should be
holding.

**The release semantics come free, and from a promise `shm_unlink`
already made**: an object somebody is still using survives its own
unlink, and its frames go at the last holder. So the compositor goes on
reading the buffer it has until it re-opens the name -- which is
`wl_buffer.release`, and the same mechanism that stopped a destroyed
window flashing black.

Rejected: allocating with headroom so an ordinary resize keeps one
object and only a growth past capacity swaps. It does not remove the
swap, it makes it RARE -- and a path taken once in a hundred resizes is
one that breaks without anybody noticing, which is what this repo's rule
about keeping fallbacks producible says from the other side.

## A dead window's pixels are kept alive by whoever is reading them

Destroying a window freed its frames at once, while the compositor is a
process that learns about it from a QUEUED event and may blit the slot
before it drains one. So the slot was remapped to a shared read-only
poison page -- not a hole, because a hole is a page fault in the
desktop. The cost was a black frame on every close.

The compositor's mapping holds a reference to the window's shm object
now (`WIN_REQ_UNMAP_WINDOW` releases it), so the frames outlive the
window and the compositor goes on reading the last picture it drew.
That is `wl_buffer.release`, and it is here for the same reason: a
compositor cannot be stopped mid-frame to be told a buffer is gone.

**The poison page did not retire with it**, and did later. It survived
because a window's address in the compositor was DERIVED from its
(pid, slot) and slots are recycled, so a client that closed and reopened
faster than the compositor drained its queue could find every slot still
held; the reclaim took one back and poisoned it. **Both went with the
derived address** -- see "The compositor opens a client's buffer by
name" below. Nothing can revoke a mapping the compositor made itself,
so there is no hole to fill and no slot to retire.

The trap, found by an existing test rather than by reading: the
recorded reference named WHICH object it was taken on, because a resize
replaces the object while the reference is still held on the old one.
Releasing `bufs[b].shm` would have put the NEW object and freed it under
a live mapping. It is not a hazard any more -- the compositor's mapping
IS its reference -- but it is the shape to expect from any bookkeeping
that mirrors an owner's state instead of holding it.

## The TWP transport seam never got a second implementation, and was deleted

Milestone 41's stage 3 added `struct win_transport` -- the same
one-struct-of-function-pointers registry as `display_driver` and the VFS
backend probe -- and it had exactly ONE implementation behind it for its
whole life, the `direct` one calling
`win_server_request()`/`win_server_debug()` in process. So nothing ever
proved the interface was not simply syscall-shaped. What follows is the
argument as it stood; how it resolved is at the end.

That matters because this repo's standing rule is the opposite: an
unreachable path is a guess, which is why `ata nodma`, `nopat` and TFS3
v1 exist to keep fallbacks producible. An abstraction with one
implementation is the same problem wearing a different hat, and saying
so is cheaper than pretending otherwise.

**What is most likely wrong with it, named in advance so stage 4 checks
these first:**

- **Batching.** `request()` is one message in, one answer out,
  synchronously. A ring transport wants to submit many and collect
  later, and the WM's ops are called inline from inside that call.
- **Who owns the copy.** The reply buffer lives in `win_server.c`
  between the WM and the transport, which suits a carriage that must
  chunk. A transport that could hand over the whole reply at once (a
  shared ring) would want to skip that copy entirely, and the current
  shape gives it no way to say so.

A cheap throwaway second implementation was considered and rejected: it
would demonstrate the seam is not *syscall*-shaped without demonstrating
it fits anything real, which is the only question worth answering. The
real second implementation is stage 4's, and the honest position until
then is that this seam is untested design, not proven design.

Deliberately NOT built in this stage: the shared-memory ring. It is a
performance item, not a prerequisite -- stage 4 needs the WM to talk
over *something*, and the syscall path already does. See
`docs/design/wm-ring3-design.md`'s "Scope DECIDED" note.

That scoping is still right for the stage it was written about, and it
does NOT generalise: taking the window server's memory half out of ring 0
needs a carriage that can carry a payload the 24-byte `struct win_event`
has no room for, and one that does not make a per-frame present wait for
the compositor. There the ring is the mechanism, not an optimisation.
`docs/design/winserver-ring3-design.md` carries that argument.

**HOW IT ACTUALLY ENDED (2026-09-09), which is the part worth keeping.**
The real second implementation arrived, and it did not plug in here. It
is `uchan`, a shared-memory ring in RING 3: a client's window requests
reach the compositor without entering the kernel at all, so there was
never a second `struct win_transport` to register. The seam was built to
let a carriage be swapped underneath `SYS_WIN_REQUEST`, and what happened
instead was that the traffic left the syscall. It was deleted in stage
6c with its one implementation inlined back into its two callers.

**The lesson is about WHERE an abstraction is placed, not whether to
build one.** The prediction that the seam might be "simply syscall-
shaped" was right, and understated: it was syscall-*sited*. An
indirection inside the thing being replaced cannot survive the
replacement, however well shaped it is. The seam that did survive is the
protocol itself -- `abi/win_proto.h`, typed messages -- which is exactly
what let the traffic move rings without a rewrite, and which is the half
this entry should have been about.

## A client window's close button is a handshake, not a seizure

Clicking the X on a ring-3 client's window does not close it. The
window manager sends `WIN_EV_CLOSE` and waits for the client to answer
with `WIN_REQ_DESTROY`.

Two reasons. The client may have unsaved state and is the only thing
that knows it. And the WM tearing the window down behind the process's
back would leave that process drawing into a buffer that is no longer
on screen -- with the frames behind it freed and possibly reissued to
something else.

The honest consequence is that a client which ignores the request keeps
its window. Force-closing an unresponsive one needs a "not responding"
timeout and a way to kill a process, neither of which exists yet -- see
`docs/roadmap/roadmap.md`'s Milestone 41. Every real windowing system has the
same handshake and the same escape hatch; SaunaOS has the handshake so
far.

## A client blocks between frames -- WIN_EV_TIMER, not a polling loop

A Toykit app with an `on_tick` used to run its loop flat out: tick,
pump without blocking, `sys_yield()`, repeat. That wakes a process 100
times a second whichever cadence it actually wanted -- Task Manager
counted 40 passes to refresh about twice a second, so 98% of its
wake-ups existed only to decide it had nothing to do.

`WIN_REQ_TIMER` arms a repeating timer on a window and `WIN_EV_TIMER`
delivers it, so the app blocks in `SYS_WAIT_EVENT` in between and
`on_tick` arrives as an ordinary event. An app names `tick_ms` and
nothing else changes: Task Manager asks for 500ms, Shapes for 10ms
(one frame per tick, the cadence its yield loop already happened to
run at, so its rotation speed is unchanged).

Four decisions inside it:

**Milliseconds, not ticks.** The tick rate is the kernel's business,
and a client asking to be woken every 500ms should not have to know it
is 100Hz today. The server first rounded to whole ticks and floored at
one; since the kernel's timers became one-shot deadlines it keeps the
interval in nanoseconds, so 16 ms is 16 ms (`wm_client.c`'s
`on_window_timer()`). Zero is still never an interval: `uapp_set_tick()`
refuses it, because zero would fire every frame and turn a request to
slow down into the busiest possible loop.

**A deadline, not a queue.** The next firing is computed from NOW, not
by adding the interval to the previous deadline. Those differ only when
a client is slower than its own timer, and the second form silently
accumulates overdue firings that all arrive at once when it catches up
-- the opposite of what a client asking for less frequent wake-ups
wanted. Same reasoning as the event queue dropping the oldest.

**One timer per window.** A client wanting several derives them from
one short interval, exactly as an app does on top of a frame clock. A
general timer service is a bigger feature than anything here needs.

**Polling stayed as the fallback -- until 2026-10-10.** `tick_ms` of 0,
or a server that declined the request, left the old loop in place, which
kept this additive. That made the timer a REQUIREMENT: an app that
forgot `tick_ms` woke 100 times a second. Now 0 means a 33 ms timer
(`UAPP_TICK_DEFAULT_MS`, what most screensavers chose), a declined
timer is kept by `uapp` in its blocking wait, and the polling loop is
`UAPP_POLL`, asked for by name -- by DOOM, which keeps its own 35 Hz
clock inside `on_tick`. Win32 and SDL draw the same line: a timer by
default, a `PeekMessage` loop when a game asks for one.

This also fixed `COARSE_HZ` being a bare literal at the `pit_init()` call
and a "100 Hz" remark in two comments -- fine until something had to
convert milliseconds to ticks and would have hardcoded it a fourth
time, where being wrong makes every interval silently the wrong length.

## Claiming the compositor role is a message, and it is the one request that works with no window server

Milestone 41's stage 1 landed the compositor registration --
`win_server_set_compositor()`, the access-control idiom every mapping
call copies, and revocation of every mapping when the holder changes --
and nothing outside a KTEST could reach any of it. There was no syscall
and no `WIN_REQ_*` that got there. Stage 2's first job was filling that
gap, and the fork was whether to fill it with a message
(`WIN_REQ_SET_COMPOSITOR = 9`) or a syscall (`SYS_*  = 30`).

The message, for the reason the whole protocol exists: TWP's bet is that
an operation is a typed message on one transport, so moving the server
to ring 3 is a transport swap rather than a rewrite of every call site.
A syscall for the one operation a ring-3 window server needs most would
have been the exact shape the protocol was designed to avoid.

The argument against it was real, though, and worth recording because it
looked fatal at first: every other request was refused outright when no
presentation layer was registered, in TWO places -- the syscall's own
gate and `win_server_request()`'s. A compositor could therefore never
register before the WM did.
That is harmless in stages 2 and 3, where the ring-0 WM is always
registered, and fatal in stage 4, where the ring-3 WM *is* the
compositor and there is no kernel-side presentation layer left to
register first. The registration would have become unreachable at
precisely the point of the milestone.

The fix is small and is the reason the objection did not decide
anything: handle `SET_COMPOSITOR` ABOVE the `!g_ops` guard, and make the
syscall's gate typed (copy the request in first, then apply the gate to
every type except this one). Six lines, and the exception is documented
at all three sites because it is the kind of thing a later edit
re-tightens without noticing.

Two rules came with it. Claiming REPLACES the previous holder -- last
claimant wins, the same non-arbitration `display_register()` already
uses -- and revokes every mapping the old one held. But RELEASING is
only the holder's to do: without that check any process could evict the
compositor and take the raw input stream and every buffer mapping down
with it, a denial of service needing no privilege at all. Both are
KTESTs in `kernel/proc/win_server_test.c`'s `winshare` suite, and the
third one there asserts the no-presentation-layer case directly, with
`WIN_REQ_PRESENT` returning -1 in the same breath as its control.

## Raw input to the compositor is level state, tapped inside the WM loop rather than at the driver

Stage 2 delivers the input stream a compositor needs -- the one
`wm_input.c` consumes, before focus and hit-testing. Two things about
how were decided rather than defaulted.

**It is LEVEL STATE, not synthesised edges.** There is no unified input
event anywhere in this kernel to reuse. `mouse_get_state()` returns an
absolute clamped position plus a button bitmask, and today's WM derives
presses and releases by diffing against its own previous sample; the
wheel is a read-and-reset accumulator; only the keyboard is a real
queue. The only event struct in the tree, `struct win_event`, is
*post*-routing and per-client. So the choice was to synthesise edges in
the kernel or hand the compositor the same level state and let it diff.
The second, because it is what the WM already does -- one differ instead
of two, and an event that stays honest about what the hardware actually
reports. `WIN_EV_RAW_MOUSE` carries screen coordinates and the button
bitmask; `WIN_EV_RAW_KEY` and `WIN_EV_RAW_WHEEL` are separate types
because the keyboard and the wheel are separate mechanisms, not fields
of the pointer's state.

**The tap goes inside `wm.c`'s loop, not at the driver.** This is the
finding that would have cost a session otherwise. `gui click` and
`gui key` inject through `wm_debug.c` and are applied AFTER the real
driver read -- the mouse is overridden for one iteration, and an
injected key is used only when the real keyboard returned -1 so a human
is never pre-empted. A tap on `mouse_get_state()` would therefore be
invisible to every synthetic event, i.e. invisible to every GUI test
tool, which are the only proof any of this works. Tapping after the
override is what makes stage 2 testable at all.

**And it is gated on CHANGE.** The WM loop runs on every timer tick and
the event queue is 32 deep dropping the oldest, so pushing level state
unconditionally floods it while the user sits still. The positive
control for this is worth repeating rather than re-deriving: removing
the gate reddens exactly one check in `tools/tests/gui/compositor_test.py` ("idle
produces no mouse events", 12 lines in one idle second against 0). The
neighbouring `dropped == 0` check stayed GREEN under that control,
because a client blocked in `sys_wait_event()` drains 12 events/second
without effort -- so that check catches a compositor falling BEHIND, not
a flood, and should not be read as covering this.

Both paths run at once, which is the stage's whole shape: stage 4
deletes the WM's own routing and keeps this, so the flip is a deletion
rather than a cutover. `compositor_test.py` asserts every injected input
TWICE -- once in the compositor's log and once in UI Demo's -- because
"the compositor received the click" is equally satisfied by an
implementation that stole the stream outright, which would be a
regression wearing a feature's clothes.

## The compositor's wait reports READINESS, and does not deliver

`SYS_WAIT_READY(ms)` parks a process until its event queue is non-empty
or a deadline passes, and hands back nothing. The obvious call to build
was a timed `SYS_WAIT_EVENT` -- the same signature as the existing one
plus a timeout, returning the event. It would have been wrong, and
silently.

**A compositor drains its own queue.** `userland/apps/system/toywm/wm_rawin.c` loops on
`sys_poll_event()` and dispatches every type: raw input it keeps, client
requests it hands to `wm_client.c`, anything it does not recognise it
drops on purpose. A wait that returned one event would have taken that
event OUT of the queue, so the drain that follows would never see it --
one event lost per wait, and the ones lost would be whichever arrived
while the compositor was idle. That is invisible in every test that
drives the desktop, because driving it means the queue is never empty.

So this is `poll()` beside `read()`, and `/tests/waitready_test`'s
load-bearing check is that a `sys_poll_event()` after the wait still
returns the event.

**The wait needs BOTH kinds of wake source.** Input and client requests
arrive as events. The tray clock, the client pings, the `/etc`
generation polls and -- the load-bearing one -- its clients'
`WIN_REQ_TIMER` timers do not, because the compositor is the thing
serving them. Blocking on events alone stops the clock and starves every
client timer; waiting on a deadline alone is the poll this replaced.

**A 0 return deliberately does not say WHICH happened.** Woken-by-event
and timed-out lead to the same next action -- drain, re-check deadlines,
loop -- so the distinction has no correct use, and a caller that
branched on it would be wrong the first time both happened at once.

**THE KERNEL HALF ALREADY EXISTED, AND THAT IS WHERE THE TRAP IS.**
`scheduler_block_current_until()` (Linux's `schedule_timeout()`) landed
with the blocking socket receive, not with this. Its deadline wake does
NOT write 0: `scheduler_wake_timers()` writes 0 only for a
`SCHED_CHAN_TIMER` sleeper and `SYS_RETRY` for anything else, because a
socket handler woken at its deadline has to look again and decide
whether an empty queue is a timeout or a spurious wake. `SYS_WAIT_READY`
parks on the EVENT channel, so its timeout arrives as `SYS_RETRY` --
which is outside the errno range, so `err()` passes it through
untouched and ring 3 sees `-4095` where the ABI promised 0.

`sys_wait_ready()` folds it, and must NOT loop on it the way
`sys_read()`/`sys_write()` do: looping on a sentinel that means "call
again" would turn a bounded wait into one that never ends. The general
shape is worth the entry -- **a sentinel whose meaning depends on which
channel a process parked on is one a second caller on a different
channel will read wrong**, and it fails as a wrong return value rather
than as a crash.

**WHAT IT MEASURED.** Host CPU of the QEMU process over 30 s with
nothing touching the guest, three samples each: **0.78/0.73/0.78 s
before, 0.56/0.58/0.58 s after** -- about a quarter less, with the
ranges not overlapping. The guest's own accounting shows NOTHING; `ps`
reports the same CPU seconds either way and the only column that moves
is the state, `ready` to `block(event)`, because `ps` bills whoever was
current at the tick and something always is. Absolute figures from
`idle_cpu.py` are mostly TCG and mostly the host's load at the time --
an earlier pair on this same change read 42% of a core against 37-38%,
and neither number is comparable with these. Quote the DIFFERENCE.

## The compositor opens a client's buffer by name, and the client is what grants it

Stage 5b of `docs/design/winserver-ring3-design.md`. A window's pixels were the
client's own shm object already (5a), but the KERNEL still mapped them
into the compositor at an address it carved per (pid, window) --
`comp_map()`, `WIN_REQ_MAP_WINDOW`, and the machinery that had grown
around revoking that mapping safely: `comp_span`, `comp_poisoned`, the
poison page, a retired slot, a recorded reference. The compositor opens
the name itself now and maps it wherever its own `mmap` puts it, and all
of that is gone with `adopt_buf()` beside it. `struct win_buf` is
`{ w, h, gen }`.

**THE CLIENT GRANTS, NOT THE KERNEL**, and the alternative was close.
A kernel-side `shm_grant()` at create time is strictly safer today: it
happens inside the syscall so it cannot be missed or arrive late, and it
needs no beacon. It was rejected because stage 6 deletes the hook it
hangs on -- once a client's create goes to the compositor over the
channel, the kernel never sees a window being created and has no moment
at which to grant anything. The client granting is Wayland's shape (a
client passes an fd; here it names a pid) and is the version that
survives.

The argument that nearly decided it the other way was wrong, and
checking it is what changed the answer: a kernel grant was supposed to
survive a compositor HANDOVER, re-granting every live window as the role
moved. It buys nothing. TWP has no window-enumeration request, so a
compositor only ever learns about windows through
`WIN_EV_CLIENT_CREATED` -- a handover with live windows was already
unsupported, and had been since the role existed.

**THE COST IS THAT A CLIENT WITH NO COMPOSITOR CHANNEL CANNOT OPEN A
WINDOW AT ALL**, where before it merely had no title. Toykit refuses the
create rather than opening a window that draws, presents and never
appears -- the loud version of the same failure, and what stage 6 makes
unavoidable anyway.

**A GRANT LIVES ON THE OBJECT, NOT ON THE NAME.** A resize unlinks the
object and creates a new one under the same name, and the new one's
grant list is empty. So the grant belongs beside every create, in
`buf_make()`, not once at startup: missed, the first resize would be the
last frame the compositor ever saw of that window.

**THE GENERATION IS ON THE PRESENT, not an event of its own.** The name
identifies the slot and never changes; the object under it does. So a
present carries which buffer is now front AND that buffer's generation,
packed into one `int32_t` (`WIN_PRESENT_B`), and a compositor holding a
different one re-opens the name. Three things follow. It is STATE rather
than a notification, so a lost or coalesced event costs one frame
instead of leaving a compositor reading a freed object forever -- which
matters here because the event queue is 32 deep and sheds the oldest
under a present flood. The compositor only ever reads the FRONT buffer,
so it maps lazily and never has to hear about a back buffer being
replaced. And the field belongs to the present MESSAGE rather than to a
carriage: after stage 6 that message travels on the channel instead, and
it goes with it unchanged.

**AND THE SIZE IS NOT A PROXY FOR THE OBJECT.** The generation goes up
whenever a client says it replaced a buffer, never only when the
dimensions changed: re-creating at the same size makes a new object
under the same name, and a compositor left on the old one shows a window
frozen at its last frame. A drag proposing the size a window already
has, and a restored geometry that matches, both reach it.

**THE SIZE CHECK MOVED TO THE READER, AND MAPPING IT IS THE CHECK.** The
kernel used to refuse a window whose object was smaller than the size
claimed; holding no object, it cannot. The compositor asks `mmap` for
exactly the extent the present claims, and `SYS_MMAP` already refuses a
length past an shm object's own pages -- so the check lives in the one
place that knows both numbers, with no new syscall and nothing to keep
in step. A client that lies costs its own window a frame.

What this removes from the ring-3 address map is worth stating, because
the map is read as a whole: `WIN_CLIENT_BASE`'s 64 MiB-per-window region
and `WIN_COMPOSITOR_BASE`'s 16 GiB of one slot per (pid, window) both
go. What is left above the stack is the font mapping and the
framebuffer grant.

## The compositor's config is pushed, into the queue it already waits on

The WM's pollers keyed on `fs_generation()`, one counter for every write
in the machine, so a program writing to `/var/tmp` had the render loop
re-reading `/etc` every frame -- and with a sleeping lock holder each of
those reads queued ~17 ms. Now the settings registry pushes
`WIN_EV_SETTING` on every generation bump, and `SYS_FS_WATCH` pushes
`WIN_EV_FSWATCH` for a change at, or directly inside, a watched path.

**Events on the compositor's existing queue, not an inotify descriptor.**
inotify's shape is a readable fd, and the WM has no `poll()` over
descriptors: it parks on its kernel event queue (`SYS_WAIT_READY`),
which the kernel already uses for exactly this kind of fact --
`WIN_EV_FONT`, `WIN_EV_SCREEN`. Windows delivers both halves the same
way, as window messages (`WM_SETTINGCHANGE`, `SHChangeNotifyRegister`).
The cost is that only the compositor can watch; a per-process
descriptor is a roadmap item once there is a wait over more than one
kind of object.

**Matched by hash, and coalesced.** A watch stores the FNV-1a of its
path and vfs.c hands over the hashes of the changed path and its
parent, because a stepped write finishes with no path in hand and 16
slots of a 4096-byte path would be 64 KiB of kernel data to avoid a
collision whose only cost is a spurious reload. The queue keeps one
pending event per watch and one SETTING, so a program writing all day
costs one event, not a backlog that evicts input.

**The fs generation is still there**, for a watch the kernel refused
(the WM falls back to it and logs once) and for the other pollers that
never ran on the frame path.

## A sign-in and a sign-out hold the last frame, armed by the compositor that is leaving

2026-11-26. Between the greeter's compositor going and the session's
arriving (and back at a sign-out) the kernel gave the screen to the text
console, which showed for about half a second. Windows keeps its Welcome
screen up until the desktop is ready, and GDM keeps the greeter on screen
until the session's compositor has painted. SaunaOS already held a
crashed desktop's frame (dimmed, with a card) until the next one claimed
the screen; a hand over reuses that hold, undimmed and with no card.

**The leaving compositor says so; the kernel does not guess.** The
greeter is killed by init's SIGTERM and a session's desktop exits with
`INITCTL_EXIT_SIGN_OUT`, and neither tells the kernel "another follows";
inferring it from the signal or the exit code would also hold the frame
for a shutdown from the login screen, hiding the shutdown screen. So the
compositor arms `WIN_REQ_SET_COMPOSITOR`'s `WIN_ROLE_HANDOVER` just
before it goes -- the greeter as it asks privd to sign in, disarming on a
refusal; the desktop at Sign out -- and whichever way the role is next
cleared, the frame is held. A new claim clears the arm, and the 15-second
hold timeout still hands a screen no desktop came back to to the console.

## The desktop's frame is held at zero filesystem calls by a kernel io watch, counted at the mount lock

**Decided 2026-11-29** (the maintainer's picks for "Bound how long a
frame can block on I/O"). A thread asks with `PR_SET_IOWATCH`; from then
every take of a mount's lock it makes is counted in its `proc_info` and
the first few are logged with the call and its path. toywm watches its
frame thread from its first frame, and `frameio_test` holds the count at
zero across a desktop tour. The bound is enforced, not a reviewed list of
call sites -- the list had been "what is still on the frame path" for two
weeks, and the watch's first tour found 1239 calls in a minute, most of
them in places nobody had listed (a library's freshness check, the WM's
own page faults, a spawn).

**Why the mount lock, not the syscall's promise group.** The sandbox's
table already classes each syscall (rpath, wpath, cpath), but that is the
wrong question: an `fs_generation` poll promises rpath and reads one
counter, while a `read()` on a file already open promises stdio and can
wait out the disk. What a frame must not do is wait behind a volume, and
every call that can -- a path call, a file descriptor's read or write, a
page fault that reads a file, a spawn loading its program -- takes a
mount's lock first. A hit in the cache still counts: a cached call is
one that would have waited on a busy volume.

**Why in the kernel.** Android's StrictMode does this in userspace, by
hooking its I/O library; here a userland counter would miss whatever
called `sys_*` directly or faulted, which is how most of the first 1239
went unseen.

**What it made necessary**, each its own piece: a snapshot of the
kernel's settings in the settings library (`usetting_kernel_prefetch()`,
taken by the refresh) because a kernel setting's getter may read its file;
`mlockall()` (Linux's
`MCL_CURRENT`, read on the worker) because the WM's libraries paged in on
first use; `uconf_trust_cache()` because the cheapest "did this file
change?" question is a path walk under `/`'s lock (a separate roadmap
item); `icon_cache_defer()`, the letter tile first and the icon a frame
later, Explorer's shape -- with every icon decoded at a menu row's size
(and `tray-*` at the tray's) on the worker at start and again when those
sizes change, since a menu's first opening showed its icons popping in;
and writes BEHIND -- the config and settings the
WM saves are queued, answered from the queue at once, and written on the
worker, as dconf's writer does.

**Considered and dropped:**

- **Counting by the row's promise group.** Above: both wrong ways round.
- **Exempting what the person started** (New folder, a rename, a setting
  from the desktop's menu): a click that waits for its own result is the
  person's wait, but on a busy disk it is a frozen desktop all the same.
  They run on the worker and land a frame later, as GIO's `_async` calls.
- **Placeholders for config as well as icons** -- a cold setting reading
  its default until the worker had it: a setting could flash its default.
  The cache is warmed at start instead (`uconf_warm()`), a missing file
  cached as missing.
- **Spawning on the shared worker.** A child takes the nice value of the
  THREAD that spawned it (Linux's rule too), and the worker runs at nice
  10 -- every app launched from the desktop ran at low priority and
  starved under load, and only init may raise a priority again. Launches
  have a spawn thread of their own, started from the frame thread.
- **Reading a change at once.** A trusting frame sees an outside edit
  when the refresh publishes it, a frame or two later -- dconf's readers
  and GSettings' change signals are just as asynchronous. A test that
  writes a file and acts at once now waits for what the desktop reports
  (`notify_test`, `screen_off_test`).
- **`MCL_FUTURE` for the WM**: a font face is mapped lazily on the frame,
  and a CJK face would be read whole (tens of MB) inside that frame.

## Screen-on sleeps in the driver and is asked from the WM's worker, not a nonblocking commit

**Decided 2026-12-01** (the maintainer's pick for "Turn the panel on at
screen-on without holding a frame"). The ASUS's eDP power-up is ~300 ms
of hardware delays: the power-cycle wait, T1+T3 padded to 210 ms, link
training, T8. `intel_modeset.c` busy-waited through all of it inside
`SYS_DISPLAY_POWER`, which is not an MPSAFE row, so the KERNEL LOCK was
held the whole time. That stalled every core's syscalls, the WM's own
flips among them, and not only the frame that asked. Measured on the
ASUS: a 301 ms frame, 297 ms of it in `clients`, at every wake.

**What was built.** Every wait of a millisecond or more in the eDP
sequence sleeps (`scheduler_msleep()`, Linux's `msleep()`: it parks, or
busy-waits where nothing can park, as during a panic). Because a
sequence can now be parked halfway, a lock in `display.c` (the on/off
state) and one in `intel_modeset.c` (panel power, the fitter, the native
mode) keep a second caller out. `edp_light()` reads the plane's address
just before the pipe comes back, so a flip made during the sleep is the
frame that lights up. toywm's `screen_wake()` sends the call to its
`uworker` and keeps drawing. After: no screen-on frame over 40 ms on the
ASUS except the first after a boot, whose ~100 ms render predates this
change and is its own roadmap item. The panel comes back trained every
time.

**Why not DRM's shape.** Linux's compositors commit with
`DRM_MODE_ATOMIC_NONBLOCK`: the kernel runs the commit tail on a
workqueue and signals a fence. The equivalent here would be a "turn on,
don't wait" op, a kernel thread, a request queue, and a state for "off
asked while on is in flight", all for one caller that already has a
worker. The sleeping waits were needed either way, since a kernel thread
that spins for 300 ms holds a core. Doing the wait in ring 3 is GIO's
shape and needs no new kernel machinery. If a second caller ever needs
the screen on without waiting, that is when the nonblocking op becomes
worth building.

**Left on the frame:** the screen OFF (50-70 ms in `input` on the ASUS).
The screen is going dark when it happens, and its answer ("this hardware
cannot") is what `screen_off_test` reads.

## A window its client grows is kept inside the work area

Chosen by the maintainer 2026-12-04, with DOS's VESA modes
(`docs/design/dos-design.md`, "VESA as built"), the recommended option.
A DOS window switching from text to 1024x768 grew from where the text
window stood, and its bottom -- the status bar with Run again and Close --
went under the taskbar, where nothing moved it back.

**What real systems do.** A Wayland client cannot place itself; the
compositor answers for where a window is. Mutter's `constraints.c` keeps
a window that was fully on screen fully on screen when it resizes
(`constrain_fully_onscreen`), and KWin keeps one inside the work area
the same way. X11 let a client move itself, which is why a toolkit there
could do it instead.

**What was built.** When a present brings a new size its client chose
(toywm's present path, `keep_in_work_area()` in `wm_client.c`), a window
that was all inside the work area before is moved up and left just
enough to stay inside it. Not the person's own drag-resize (its edges are
where the pointer put them), a maximized, snapped or fullscreen window, a
window without chrome (a popup its parent placed), nor one the person had
already put partly off the screen -- that is where they wanted it. A
window larger than the work area keeps its top-left corner on screen.
Every app that resizes itself gets it: a DOS window, a Windows program's.

**Rejected: each app fitting itself.** uapp has no call to move a
window, deliberately (Wayland's shape), and an app does not know the
work area; the DOS window does shrink its picture to fit the screen's
size, which is a size, not a place.

## The icon cache grows; only names that are not there are pooled

**Decided 2026-12-08**, when the menus' start-up warm met the 96-entry
cap: the warm's tail (`tb-undo`, `tb-sort`, a tray picture) was dropped,
since a prefetch never evicted, and the desktop menu's first opening
still drew placeholders. Every fixed cap the cache has had was under its
working set -- 32 thrashed at a re-decode per frame, 96 dropped the warm
-- so the table now grows (GTK's icon theme keeps every size it was asked
for), and each entry is its own allocation so `icon_get()`'s pointer
never moves. What a client can grow without bound is the one thing
pooled: a name with no file (a notification's made-up icon) is kept as
a negative entry in a pool of 64, reused oldest first, which is safe
because no pointer is handed out for one.

**What is warmed is every icon, at a menu row's size** (~270 small
decodes on the worker, 156 ms under TCG): warming only the verbs' `tb-*`
set left the taskbar's and Start's menus popping in on the ASUS, as
their rows carry APP icons (Task Manager, the apps under Start's
right-click) and a window's own.

**Considered and dropped:** a byte-budgeted LRU (Qt's `QPixmapCache`) --
bounded memory, but a budget is the same cap by another name, and the
warm would still have to fit under it; warming only the names the WM's
menus use -- less boot work for a list that goes stale with every menu
(and the verbs' set alone was exactly that list's failure).


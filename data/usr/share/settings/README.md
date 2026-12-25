# `/usr/share/settings` — what a setting IS, and what it says

One file per **namespace** — `desktop.conf`, `system.conf` — and in it one
`[section]` per setting, named by what follows the namespace: `[icon_size]`
in `desktop.conf` is `desktop.icon_size`. A setting's identity is the pair,
so two programs may each own a `theme`. `pages.conf` holds the categories
and pages instead (below).

**Two layers, read by `base/usetting_decl.h`:**

- `/usr/share/settings/<ns>.conf` — what the OS ships. An update replaces
  it, so it is never edited on a machine.
- `/etc/settings.d/<ns>.conf` — the machine's own, empty unless an
  administrator writes one. A key in a section here wins over the shipped
  one, key by key (`[theme]` with only `Default=dark` changes the default
  and nothing else), and a section here that the OS does not ship declares
  a setting of the machine's own.

GSettings has the same shape — a schema file per area under `/usr/share`,
overrides beside it — and systemd's units the same split between `/usr`
and `/etc`. Until 2026-12-16 this was a file per setting, in `/etc`
(`docs/decisions/storage.md`, "Settings declarations: a file per
namespace, under /usr/share").

A section does one of two jobs, told apart by a single key:

- **It DESCRIBES a setting the kernel registered** (`api/setting.h`) —
  its description, its choices' display names, how a UI should present
  it.
- **It DECLARES a setting outright**, when it carries `Type=`. Nothing
  in the kernel knows about that setting; `base/usetting_schema.h` reads
  this section, validates values against it and writes them to the
  `File=` it names. That is how every desktop setting works — the
  wallpaper, the taskbar height, the screensaver, the shortcuts.

The format is `etc_config`'s: `name=value` lines, `#` comments (anywhere
on a line, so no value may contain one), whitespace trimmed.

```
# desktop.conf
[icon_size]               # desktop.icon_size -- a DECLARATION
Type=enum
File=/etc/desktop.conf
Label=Icon size
Category=Desktop
Group=Icons
Default=medium
Choices=small,medium,large
Description=How big the desktop icons are drawn
Choice.small=Small

# system.conf
[mouse.speed]             # system.mouse.speed -- only TEXT; the kernel owns it
Description=How far the pointer moves for a given hand movement
Widget=radio
Choice.slow=Slow
```

## The text keys — for either kind of file

| Key | Meaning |
|---|---|
| `Description` | One line, shown under the setting's label. Not a paragraph. |
| `Preview` | With `Widget=gallery`: what each card's picture shows -- `cursor`, `picture`, `live`, `colour`, `saver`, `font`, `fontmono`, `winmove`, `winresize`, `minimize`, `seethrough`, `theme`, `placement`, `iconsize`, `menuspacing`, `corners`, `tbbuttons`, `tbalign`, `tbcombine`, `startbutton`, `startpos`, `startlist`, `startlayout` (System Settings' `set_preview.c`). An unknown word draws cards with no picture. |
| `Widget` | `auto` (default), `radio`, `dropdown`, `slider`, `gallery`. A **hint** — a client with no such control still shows the setting some other way. `slider` suits an ORDERED enum (off/low/medium/high), where a radio list says nothing about the order. System Settings honours `dropdown` and `slider`; `auto` and `radio` both let it pick from the values — a switch for an on/off pair, side-by-side buttons for up to five short names, a list for a few long ones, a dropdown for many. An `int` is a slider with its value beside it while its range is at most 200 steps, and a spinbox past that. |
| `Choice.<value>` | The display name for one choice. The stored value is still `<value>`; only what is shown differs. |
| `Applies` | `now` (default) or `reboot` — whether the change takes effect immediately. |
| `Advanced` | `1` keeps it behind a disclosure in a UI that has one. |
| `Hidden` | `1` lists it in no UI -- no System Settings page or search, not Start's search -- for state another control already edits (`desktop.tray.quick.tiles`, Quick Settings' pencil). `config` still reads and writes it. |
| `Order` | An integer, lower first, for where the setting sits on its page. A setting without one counts as 0, so it comes FIRST. |
| `Section` | A heading on the page: CONSECUTIVE settings (by `Order`) that share one are drawn as one card of rows under it, hairlines between them -- Windows 11's grouped cards, libadwaita's preferences group. A setting without one keeps a card of its own, and a section named as its page draws no heading -- a one-topic page is one untitled card (Recovery). A gallery whose `Label` is its section's name drops its title and description, the heading saying them (Appearance > Effects' Minimize effect). Text, like `Label`: `Section=Depth and text`. |
| `Sort` | `label` lists an enum's choices A to Z by display name -- for an UNORDERED set whose registry order means nothing (`system.keyboard.layout`, whose order is `/usr/share/kbs`'s directory order). Applied in `base/usetting.c`, so System Settings and `config` list the same order. An ordered enum (off/low/high) never carries it. |
| `Label` | **Page sections only** (`[group.<category>.<group>]` in `pages.conf`), which carry a `Label` and a `Description` for the PAGE rather than for a setting. |

## `pages.conf` — the categories and pages

A section named `group.<category>.<group>` describes the page itself —
`[group.Appearance.Windows]` names and explains the Windows page, and
carries no `Choice.` lines. It declares nothing, having no `Type=`.
A page with no group of its own is keyed by its setting's LABEL, so its
section is `[group.System.Startup target]`, spaces and all. A section
name is under 64 characters, or the parser does not read it as one.

A section named `category.<category>` carries that category's `Order=`.
`pages` is therefore not a namespace any setting may have.

## Debugging pages — `Debug=1`

`Debug=1` in `[category.<category>]` marks every page of that category
as a debugging one, and in `[group.<category>.<group>]` marks one page.
System Settings leaves those pages out of its sidebar, and out of its
search, until **Kernel and debugging settings** is ticked on System
Information -- Android's Developer options, rather than Windows' always-
listed For developers page. The tick is the app's own furniture, kept in
`~/.config/settings.conf` as `show_debug`; opening a hidden page by name
(`settings kernel.heap_debug`) still works. `[category.Kernel]` and
`[group.System.Diagnostics]` carry it.

## Where a page sits — `Order=`

The sidebar is sorted by a DECLARED weight, lower first: `Order=` in
`[category.<category>]` places the category's whole run, and `Order=` in
`[group.<category>.<group>]` places a page within it. Anything without
one is 0 and keeps its first-seen position among its peers, so a
machine whose `/etc` says nothing looks as it always did.

It is data because it used to be an ACCIDENT: the sidebar was built in
the order settings happened to be registered, which was the kernel's
boot sequence — so moving a setting between files, or out of the kernel
entirely, silently rearranged a list people navigate by muscle memory.
KDE and GNOME both give a panel an explicit weight for the same reason.
Leave gaps (10, 20, 30) so a new page can be slotted between two
existing ones without renumbering.

## The declaration keys — `Type=` and what comes with it

| Key | Meaning |
|---|---|
| `Type` | `enum`, `int`, `string` or `keycombo`. **Its presence is what makes the section a declaration.** An unrecognised word reads as `string`, so a client that has never heard of a newer type still shows a text box. A `keycombo` value lists combinations, comma-separated (`Shift+Super+S, Print Screen`); `none` is unbound on purpose, since an empty value reads as the `Default`. |
| `File` | The `/etc` file the value persists to. Its registered name (`config files`) is the setting's NAMESPACE, so this must agree with the file the section is in. A declaration with no `File` is refused: there would be nowhere to put the value. |
| `Scope` | `user` or `machine` (the default). A **user** value is the person's: read from `$XDG_CONFIG_HOME/<File's name>` (`~/.config/desktop.conf`) first and `File` second -- the machine's value is the default -- and written and unset in the person's file only. A **machine** value reads and writes `File` alone. A process with no `XDG_CONFIG_HOME` (`config --machine`), and every root process, sees the machine's value of every key. `docs/design/users-design.md`, stage D1. |
| `Label` | What a UI calls it. Defaults to the key. |
| `Category` / `Group` | Where it lands in System Settings: the sidebar section, then the page. `General` when no category is named. |
| `Default` | What it reads as when the key is absent from `File`. |
| `Choices` | `enum`: a comma-separated list of legal values. |
| `ChoiceDir` | `enum`: the options are the entries of this directory -- or of several, comma-separated, in that order (the live wallpapers: programs, then animated pictures) — so dropping a screensaver in gives it a row with no edit anywhere. |
| `ChoiceDirMode` | `name` (default), `stem` (the filename without its extension — the wallpapers) or `subdir` (directories only — the cursor themes). |
| `Min` / `Max` / `Step` / `Unit` | `int`: the inclusive range, the stepper increment, and what the number means (`px`, `min`, `%`). |
| `Requires` | `<qualified name>=<value>`: the setting only applies while that OTHER DECLARED setting has that value. Meanwhile it is UNAVAILABLE -- a UI greys it and shows `RequiresReason`, and a write is refused (an unset is not). Naming a kernel setting does nothing: `/etc` cannot disable what the kernel owns. |
| `RequiresReason` | The sentence shown in place of the description while `Requires` is unmet. |
| `Otherwise` | The value the setting READS as while `Requires` is unmet -- what GET answers and a UI shows. The file keeps the stored choice, so meeting the requirement again brings it back. `desktop.taskbar.align` is the example: centred while Start is. |
| `WhenUnmet` | `hide`: while `Requires` names a setting ON THE SAME PAGE, System Settings shows this row only while that setting's STAGED value meets it -- so a switch swaps the rows under it as it is clicked, before Apply (the Wallpaper page's Background). Without it an unmet row greys. Apply writes the page in `Order`, so give the switch the lowest. |

`Choices` and `ChoiceDir` **compose**, in that order, so a fixed
choice can sit ahead of a directory the declaration knows nothing
about. No declaration uses both today (a plain background is
`desktop.wallpaper.type=colour`, not a wallpaper named `none`).

**A value is validated against the declaration**, exactly as the kernel
registry validates its own: an `int` must parse and fall inside
`Min`..`Max`, an `enum` must be one of its choices. An enum whose choice
list comes back EMPTY accepts anything — an empty list means a directory
nothing has been put in yet, not a setting with no legal values.

## Two things worth knowing

**The label is the floor.** A missing or malformed TEXT section costs
that one setting its extra text and nothing else. A missing DECLARATION
is different in kind: the setting stops existing. That is the trade for
settings being data — they can be added one at a time, and they can be
removed by deleting a section.

**These are shipped metadata, not configuration.** The tracked masters
are here, in `data/usr/share/settings`; `make iso` content-syncs them onto
the image and an update replaces them, as with the rest of `/usr`.
Editing one here changes what a setting is everywhere; a section in
`/etc/settings.d` changes it on one machine; editing `/etc/desktop.conf`
changes what it is set to.

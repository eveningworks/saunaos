# Filesystem layout

What lives where on SaunaOS's own disk, why, and the rules for adding to
it. This is the source of truth: `tools/checks/check_layout.py` reads the table
below and fails the build if the seeded image disagrees with it, so a
directory can't quietly appear without being described here first.

This is about the **runtime filesystem** (`disk.img`, what you see from
inside the OS). For the repository's own directory structure see
[architecture.md](../architecture.md).

## Is this POSIX?

Mostly a non-question, and worth stating plainly because it comes up:
**POSIX barely specifies filesystem layout.** POSIX.1 mandates `/`,
`/tmp`, and a handful of device paths (`/dev/null`, `/dev/tty`,
`/dev/console`). It says nothing about `/bin`, `/usr`, `/etc` or `/var`.
The specification that defines those is the **Filesystem Hierarchy
Standard (FHS)** -- a Linux Foundation document, not part of POSIX at
all.

So "be POSIX-compatible" imposes almost nothing here. SaunaOS follows a
**trimmed subset of the FHS** instead, because it's what people already
know and what ported software looks for -- not because a standard
requires it. Where the FHS doesn't earn its keep at this scale, this
file says so and diverges deliberately.

## The layout

The **Created by** column is load-bearing, not decoration:
`tools/checks/check_layout.py` requires a `build`-created directory to be
present on a freshly built image, while a `boot`-created one legitimately
won't exist until the OS has run once. (check_layout is format-aware:
it probes the image's magic and parses whichever writer tool's `ls`
output matches -- if either tool's listing shape changes, its parser
in check_layout.py changes with it.)

| Path | Holds | Created by | Status |
|---|---|---|---|
| `/bin` | Real user-facing programs a person runs by name (`ls`, `cat`, `echo`, `rm`, `ps`, `less`, `lspci`, `lscpu`, `hello`, `tosh`), and `sh`, a copy of `dash` -- the POSIX shell make and `#!/bin/sh` ask for by that path -- plus `init` — pid 1, spawned by the kernel rather than by a person | build | present |
| `/bin/wm` | Container only -- holds the windowed apps, split by class | build | present |
| `/bin/wm/system` | The desktop's own (`about`) | build | present |
| `/bin/wm/apps` | Windowed applications (`calculator`, `notepad`, `uterm`, `charmap`) | build | present |
| `/bin/wm/demos` | Things that exist to be looked at or tested (`shapes`, `uidemo`) | build | present |
| `/bin/wm/wallpapers` | Live wallpapers (`aurora`, `drift`, `ember`, `fireflies`, `lava`, `tide`) -- the program the compositor runs as its BACKGROUND client (`userland/apps/system/toywm/wm_background.h`), and the CHOICE LIST of `desktop.wallpaper.live` is this directory's files plus `/usr/share/wallpapers/animated`'s. `players/gif` plays an animated picture; it is in a subdirectory so it is not a choice | build | present |
| `/usr/share/wallpapers/animated` | Animated pictures and videos (`rain.gif`, `dusk.mpg`): LIVE wallpapers, so `desktop.wallpaper.live` lists them beside the effects, and `/bin/wm/wallpapers/players/gif` or `players/video` plays the chosen one (a video silent and looping). Dropping a GIF, `.mpg` or `.avi` in adds a choice | build | present |
| `/bin/wm/wallpapers/players` | Background clients that are NOT a choice of `desktop.wallpaper.live`: `gif`, which plays an animated picture from `/usr/share/wallpapers/animated`, and `video`, which plays a video from there. A subdirectory because a ChoiceDir lists files only | build | present |
| `/bin/wm/savers` | Screensavers (`blank`, `bounce`, `matrix`, `plasma`, `solid`, `starfield`) -- ordinary fullscreen clients the compositor spawns when the machine goes quiet, and the CHOICE LIST of `desktop.screensaver` is this directory | build | present |
| `/etc` | Config: `saunaos.conf`, `storage.conf`, `net.conf`, `display.conf` (`firmware_refused=`, the screen sizes this machine's VESA BIOS turned down when one was tried at a restart, and `firmware_refused_uefi=`, its GOP's on a UEFI boot, `base/ubootmode.h`; absent until one is, each list emptied by a boot-loader refresh of its path, both by `bootcfg resolution forget`), `hwdata.conf`, `remote.conf` (the remote desktop server's switches and `password_set` -- whether a password is set, never the password -- SHIPPED with everything off; root's 0644, changed through privd's `remotedesktop` action, an administrator's; `docs/commands/remoted.md`), `remote.secret` (the remote desktop's password, `[vnc]` then `password = ...`, `root:remoted` 0640 so only root writes it and only `remoted` reads it; written by privd, absent until a password is set, users D3b2a), `resolv.conf` (the nameserver netd learned by DHCP, `nameserver=`; `netd`'s own, 0644, SEEDED ONCE empty since `netd` cannot create a file in `/etc`), `timezones` (the city database, SHIPPED -- tracked in `data/etc` and staged by the build, unlike its neighbours here), `locales` (the regional format database, shipped the same way), `browser.conf` (the Web Browser's `browser.*` settings -- what it identifies itself as, and whether pages run JavaScript; absent until one is set), `software.conf` (the `software.*` settings: `show_gpl`, whether GPL-licensed optional components' apps are listed in the Start menu and on the desktop, `docs/design/software-design.md`; absent until one is set), `software-app.conf` (the Software app's remembered view, `view=cards` or `list`; absent until the view is first changed), `sysusers.conf` (the system's own accounts, `NAME ID HOME DESCRIPTION` a line, which `owners` adds at every boot where `passwd` lacks them, systemd-sysusers' shape -- SHIPPED, `docs/commands/owners.md`), `owners.conf` (who owns what on the system volume, one rule a line, `PATH OWNER GROUP MODE SCOPE [once]`, the most specific rule winning -- read by `owners` at every boot and by the image seeder, `docs/commands/owners.md`; `/etc`, `/var` and `/var/lib` are root's, 0755 (users D3b2a): what the desktop changed there goes through privd or lives in the person's home, and a file it wrote there before is given back to root at the next boot; `/home/user` is 04700, private like every other home and setuid so what root puts there is the person's), `passwd` and `group` (the user and group databases -- `root`, `user` and `greeter`, group `wheel` for the administrators -- read by `<pwd.h>`/`<grp.h>` and init's `User=`, and the daemons' own accounts (`netd`, `ntpd`, `remoted`) that `owners` adds at boot from `sysusers.conf`; SEEDED ONCE, since the machine adds accounts: `user` and Settings > Users write them through privd, which replaces each whole, root's and 0644, `docs/design/users-design.md` D3a), `login.conf` (`autologin=`, the account whose desktop starts at boot, empty or absent for the login screen -- the `login.autologin` setting, users D2b; SEEDED ONCE with `user`; root's, 0644, written through privd's `autologin` action), `shadow` (the password hashes, Linux's format -- yescrypt, an empty field for none, `!` locked -- root's and 0600 and read by privd alone; `<shadow.h>` refuses a file root does not own alone; SHIPPED with no password for `user` and root locked, rewritten whole by `passwd`, `docs/design/users-design.md` D2a), `environment` (what every process starts with: `NAME=value` lines init reads at boot and every process inherits from it -- Linux's `/etc/environment`, no `${}` expansion; SHIPPED with `PATH=/bin:/usr/bin` and `HOME=/` -- an account's `HOME` and XDG folders come from init's `User=`, so a root service has none -- and init falls back to both, saying so in the log, when the file is missing; `docs/commands/env.md`), `shells` (the shells a person is offered, one path per line, shipped the same way -- the Terminal's "New tab with" menu and Options read it; the login shell itself is the `system.shell` setting), `locale.conf` (the chosen region and its overrides, written by the registry when one is changed and absent until then), `history` (the kernel shell's), `tosh_history` (ring 3's, appended), `shortcuts.conf` (the desktop's global key bindings, written by the registry when one is changed and absent until then), `user-dirs.conf` (where a personal folder lives when not `<home>/<Name>`: `MUSIC=/home/user/Audio`, XDG's `XDG_MUSIC_DIR="$HOME/Music"` read too, `base/udirs.h`; absent by default), `places.conf` (the Places list in its order -- Home, Recent, the personal folders, the Recycle Bin and any pinned folder, one entry per line: a path, `recent:/`, `trash:/` or `udir:<key>` (a `quick:/` line from before 2026-12-17 is skipped and dropped at the next rewrite), then `[TAB name]`; and `dev:<mount point>` lines, the order the volumes and shares were dragged into; `base/upins.h`; absent until the list is first changed), `files.conf` (the File Manager's panes, views, Group by (`group=`), each pane's details columns in order with their widths (`left_cols=`, `right_cols=`) and Folder Options -- single click, thumbnails and their size cap, hidden files, extensions, asking before a delete -- which the desktop's icons follow too, `base/ufolderopts.h`; absent until the File Manager first saves) `doom.conf` (DOOM's own: `screen_effect=` from Alt+C, `iwad=` the game data chosen on its card, `show_page=` its launcher, `mirror=` a stand-in download server; absent until one is set) and `scummvm-games.conf` (ScummVM's free-games card: `mirror=` a stand-in download server, and the front's `added_<id>`, `tries_<id>` and `relisted` -- which games it has given ScummVM's list; absent until one is set) | boot | present |
| `/home` | The accounts' homes, one folder each -- root's, mode 0755, Linux's shape (users stage D1, `docs/design/users-design.md`); nothing else lives here | build | present |
| `/home/<name>` | Every other person's home (users D3a): made by privd when `user add` or Settings > Users adds the account, from `/etc/skel`, the account's and `04700` -- private, and setuid so what root copies in is the person's. Kept when the account is removed unless the files are deleted with it; an account added again by that name takes it back | app | optional |
| `/home/user` | `user`'s home -- in `/etc/passwd`, and `HOME` for the desktop and the shells; init sets XDG's four base directories under it (`XDG_CONFIG_HOME` and the rest). `udir_home()` (`base/udirs.h`) is how a program names it. Owned by `user`, everything in it too, its setuid bit making what root puts there the person's (`/etc/owners.conf`). Was `/home` itself before D1; a disk from before is moved by hand, as nobody else runs one | build | present |
| `/home/user/.config` | The person's half of a settings file (`XDG_CONFIG_HOME`): `desktop.conf`, `saunaos.conf`, `locale.conf`, `shortcuts.conf`, `browser.conf` hold the `Scope=user` settings this person changed, read over `/etc`'s file of the same name, which keeps the machine's values (`base/uconf.h`, `docs/design/users-design.md` stage D1). EACH APP'S OWN FILE is here too, named in the code by its bare name and read the same way, key by key over `/etc`'s (users stage D1c): `notepad.conf`, `taskmgr.conf`, `files.conf`, `terminal.conf`, `places.conf`, `start-menu.conf`, `windows.conf`, `mimeapps.conf`, `notify.conf`, `user-dirs.conf`, `settings.conf`, `win16.conf` and the rest, rows below. Made 0700 by the first setting changed | app | optional |
| `/home/user/Desktop` | THE DESKTOP, a personal folder (`base/udirs.h`; `/etc/user-dirs.conf` may move it): every icon is an entry here (the desktop shell, `userland/apps/system/deskshell/desk_items.c`); a `.desktop` file is a launcher, drawn and opened as the app it names. A drop, a paste, "New folder" or the Start menu's "Add to desktop" lands here, and the File Manager browses it like any directory. Five launchers and the Recycle Bin (`data/wm/desktop/trash.desktop`, known by `AppId=trash`) seeded ONCE (`seed/once/`), so a deleted one stays deleted. A LIVE session also gets `installer.desktop`, written at boot by `installer --boot` and left behind by an install. | build | present |
| `/home/user/Documents` | A PERSONAL FOLDER (`base/udirs.h`), the File Manager's and the file dialog's place of that name. Made EMPTY by the compositor at start when missing (`udir_create_all()`, xdg-user-dirs-update's job); what ships stays in `/usr/share` (here `/usr/share/doc`) | app | optional |
| `/home/user/Music` | A personal folder, as Documents; the shipped music stays in `/usr/share/music` | app | optional |
| `/home/user/Pictures` | A personal folder, as Documents; the shipped wallpapers stay in `/usr/share/wallpapers` | app | optional |
| `/home/user/Videos` | A personal folder, as Documents; the shipped videos stay in `/usr/share/videos` | app | optional |
| `/home/user/Downloads` | A personal folder, as Documents; the Web Browser saves downloads here, as `<name>.part` until whole | app | optional |
| `/home/user/Pictures/Screenshots` | Where a capture lands when nobody named a file: `/bin/screenshot` and the Screenshot app both write `shot-<YYYYMMDD-HHMMSS>.qoi` here. Created on the FIRST capture rather than at start -- an empty directory nobody has taken a screenshot into is clutter. Was `/home/screenshots`, moved across once | app | optional |
| `/home/user/Win16` | Drive C: for 16-bit Windows programs (`w16`'s `drive_c` setting): a program's `C:\WINDOWS\FOO.INI` is `/home/Win16/WINDOWS/FOO.INI`, and an INI file named without a path lands in that `WINDOWS`. Created by the first program that writes one; Retro Launcher also looks for programs here | app | optional |
| `/home/user/Win16/WINDOWS` | Drive C:'s WINDOWS folder: where a Win16 program's INI files land, and where `WinHelp()` looks for a bare `.HLP` name. Made by the first write there, or by copying a Windows install in (`todisk/`, `docs/conventions/build.md`) | app | optional |
| `/home/user/Win16/WINDOWS/SYSTEM` | Drive C:'s WINDOWS\SYSTEM: Windows' own DLLs and fonts when an install was copied in, and a runtime DLL a program needs that the person supplied (`VBRUN300.DLL`) -- made by `w16`'s "needs a file" dialog or Retro Launcher's Add file... when it is not there | app | optional |
| `/home/user/.config/mounts.d` | One file per SAVED NETWORK SHARE of this person's (`Source=//server/share`, `User=`, `Domain=`, `Hash=` -- the NT hash, never the password), written by the File Manager's Add network share and, with Remember password, by the Sign-in dialog or `smb login -r` -- as the person -- and read by `smbfsd` while this person's session holds the seat (`userland/libs/net/unetmount.h`, users D3b2a). The folder 0700 and each file 0600, made so by their writer. Created with the first one; **legitimately ABSENT** until then | app | optional |
| `/home/user/.config` | XDG's settings folder (`XDG_CONFIG_HOME`, set by init for the account), for ported programs that keep their settings by that rule: `scummvm/scummvm.ini`. Shipped empty; SaunaOS's own files in it are the row above | build | present |
| `/home/user/.config/scummvm` | ScummVM's `scummvm.ini`: its game list and options, written by ScummVM (the front adds a game with `scummvm --add`) | app | optional |
| `/home/user/.config/desklets.conf` | What is on the desktop: one `[desklet N]` section per desklet -- its type, where its card is, its size, its own look and options (`set.<key>=`) -- the person's half of `/etc/desklets.conf` (`base/uconf.h`; root's is that file) -- KDE keeps the same in `~/.config/plasma-org.kde.plasma.desktop-appletsrc`. Rewritten whole by `/bin/wm/system/desklets` on every change. A desklet's own files (the Note's text) are in `~/.local/share/desklets/<N>/`. Created by the first desklet placed | app | optional |
| `/home/user/.config/start-menu.conf` | The Start menu's own state: `pinned=` (a word list of AppIds, in pin order) and one `run.<appid>=<count> <seq>` per app that has been launched. Written by the desktop when something is pinned or started, read at startup. Keyed by APP ID rather than by name or row, so a pin follows the app through a rename or a re-sort -- which is exactly what `/etc/desktop.conf`'s Name-keyed icon positions pay for. **Legitimately ABSENT**: a machine where nothing has been pinned or launched has no file, and the menu simply shows no Favourites or Recent folder | app | optional |
| `/home/user/.config/notepad.conf` | Notepad's options, `name=value` with booleans as on/off: tab width, insert spaces, keep indent, show whitespace, word wrap, the bars, the Markdown preview's mode and position, startup, line endings for new files, saving and closing (`userland/apps/apps/notepad/np_conf.c`, whose one table names every key). Written by Notepad Options and by the View menu's toggles, only the keys that moved. **Legitimately ABSENT** until an option is changed | app | optional |
| `/home/user/.config/taskmgr.conf` | Task Manager's own options: `columns=`, the Processes table's columns as ids in display order with hidden ones marked `-` (`uui_table_columns_save()`), written when a column is chosen from the header's menu or dragged; `update_speed=` `high`, `normal`, `low` or `paused` (View > Update speed, or the Performance page's bar); `show=` whose processes are listed; `details=` `on` or `off`, the details pane (F9). **Legitimately ABSENT** until one is chosen, which means the defaults (High) | app | optional |
| `/home/user/.config/video.conf` | The Video Player's own preferences, `name=value` with on/off: the playlist panel, Loop. Written when one is toggled; **legitimately ABSENT** until then | app | optional |
| `/home/user/.config/diskmark.conf` | Disk Mark's own preferences: `size=`, the last test size chosen, in MiB (a preset or a custom size); `location=`, a volume's mount point or a chosen folder; `folder1=`..`folder3=`, the chosen folders, newest first. Written when they change; **legitimately ABSENT** until then, which means 16 MiB on the root volume | app | optional |
| `/home/user/.config/mines.conf` | Minesweeper's own preferences: `sound` on/off (Game > Sound). Written when it is toggled; **legitimately ABSENT** until then, which means on | app | optional |
| `/home/user/.config/win16.conf` | `w16`'s defaults and Retro Launcher's folders (`userland/common/w16prefs.c`, whose one table names every key; `docs/commands/w16.md`). Written by the launcher's Options; **legitimately ABSENT** until then | app | optional |
| `/home/user/.config/retrolauncher.conf` | How Retro Launcher shows its list: `view=icons|details`, `sort=` (a column id: `name`, `file`, `calls`, `missing`, `standins`, `last`, `status`, `folder`, `description`), `order=ascending|descending`, `columns=` (the Details table's columns, `uui_table_columns_save()`), `closed=` (the sidebar's closed categories, `S:path` with `|` between) `empty=` (the empty categories New sub-category... made, `|` between), `mains=` (a folder's main program), `games=` (which game a program was said to be, `ID:path`, 0 for none), `gameinfo=not-now` (the information card was put away) and `gameinfo_from=` (another server to fetch it from). Written when one changes; **legitimately ABSENT** until then, which means icons by name | app | optional |
| `/home/user/.config/win16` | One `<program>.conf` per Win16 program whose own settings differ from `win16.conf`, named by its path with `/` made `_` (`usr_share_w16_gdi.exe.conf`). Written by the launcher's details panel. Made by the first option saved | app | optional |
| `/home/user/.config/savers` | One `<name>.conf` per screensaver whose options have been changed from their defaults -- written by System Settings, read by the saver. Made by the first option saved | app | optional |
| `/home/user/.config/wallpapers` | One `<name>.conf` per live wallpaper whose options have been changed -- the same pair as `savers/` (`userland/libs/ui/ulivewall.h`). Made by the first option saved | app | optional |
| `/home/user/.config/effects` | One `<name>.conf` per window EFFECT whose options have been changed -- the same pair as `savers/`, for the compositor's minimize effects (`userland/libs/base/ueffect.h`). Made by the first option saved | app | optional |
| `/home/user/.local` | XDG's per-person data root; `share/` and `state/` are used | build | present |
| `/home/user/.local/share` | XDG's data folder (`XDG_DATA_HOME`): ScummVM's saves in `scummvm/saves/`, DOOM's in `doom/saves/` (its working directory, `.savegame/<iwad>/` under it -- upstream's layout), an SDL program's `SDL_GetPrefPath()` folder `<org>/<app>/`, and the game data a person downloads -- DOOM's IWADs in `doom/`, ScummVM's games in `games/<id>/`, their licences in `licenses/` -- found BEFORE `/usr/share`'s copies (`base/udatadir.h`, `base/udatafetch.h`; Steam's and Flatpak's shape, so a download needs no administrator) | build | present |
| `/home/user/.local/share/themes` | The desktop themes THIS PERSON made -- Settings' Save as and Import, the Theme Editor's Save -- one `<stem>.theme` each, found before `/etc/themes`' and the shipped ones (`userland/libs/ui/utheme_file.h`, users D3b2a; KDE's `~/.local/share/plasma` over `/usr/share`'s). Created by the first one saved | app | optional |
| `/home/user/.local/share/gameinfo` | What the LaunchBox Games Database says of MS-DOS and Windows 3.x games (`docs/commands/gameinfo.md`): `games`, a line a game and then the descriptions (`userland/common/gameinfo.h`), and `pictures/ID-box.qoi` and `ID-shot.qoi`. Made by `gameinfo update`, which Retro Launcher runs when asked | app | optional |
| `/home/user/.local/share/browser` | The Web Browser's kept state, below. Created by its first start. NetSurf's cache is NOT here: it stays in memory | app | optional |
| `/home/user/.local/share/browser/cookie-jar` | The cookie jar, kept by the browser's network process `/bin/webnet` (`net/ucookie.h`): a line per cookie, tab-separated. Saved every ten seconds when it changed and when the browser closes. Session cookies -- no `Expires`/`Max-Age` -- are not written, as no browser keeps them past its exit | app | optional |
| `/home/user/.local/share/browser/bookmarks.tsv` | The bookmarks, `URL<tab>title` a line each, in the order they were added (`net/ubookmarks.h`); written as they change | app | optional |
| `/home/user/.local/share/browser/history.tsv` | The pages browsed to, `when<tab>visits<tab>URL<tab>title` a line each (`net/uvisits.h`), at most 5000 and none older than 90 days; written as each page finishes loading | app | optional |
| `/home/user/.local/share/browser/session.tsv` | The open tabs, each one's back/forward list and scroll positions and which tab was in front (`apps/apps/browser/ns_session.c`), read at the next start; rewritten whole two seconds after a page's title or address changes, and when the window closes. Logins are never in it | app | optional |
| `/home/user/.local/share/browser/permissions` | The sites' own choices, `host<tab>kind<tab>allow\|block` a line each (`net/usiteperm.h`) -- today the JavaScript row of the connection card and the "Allow on this site" of the Scripts blocked badge; a site with no line follows the `browser.javascript` setting. Written as they change | app | optional |
| `/home/user/.local/share/browser/cookies`, `/home/user/.local/share/browser/bookmarks`, `/home/user/.local/share/browser/history` | NetSurf's own files, from before the engine moved into `/bin/webcontent` (stage 5): READ ONCE, the first time the new files are missing, then left alone | app | optional |
| `/home/user/.local/state` | XDG's state folder (`XDG_STATE_HOME`): what a program keeps between runs that is neither a setting nor data -- histories, logs of its own: the shell's `tosh_history` (bash's `~/.bash_history`), `recent` and the apps' folders below (users stage D1c; root's are in `/var/lib`). Shipped empty | build | present |
| `/home/user/.local/state/win16` | One `<program>.last` per Win16 program that has run -- its time and how it ended, `ended` or `stopped` and why, then a line each for the call it lacked (`missing USER.200 OpenComm`), each call answered 0 (`zero ...`) and the trace it wrote (`trace PATH`) -- for the launcher's details panel, and `<program>.trace` when that program's `trace` setting is on or it was run with trace. Created by `w16` | app | optional |
| `/home/user/.local/state/diskmark` | Disk Mark's state: the run history, below. Created by the first finished run | app | optional |
| `/home/user/.local/state/diskmark/history` | Disk Mark's finished runs, one line each, oldest first: when, MiB, volume, device, the four throughputs and the random IOPS and latencies. Kept because a benchmark is read AGAINST the last one; the History table compares each run with the one before on the same volume and size | app | optional |
| `/home/user/.local/state/mines` | Minesweeper's kept state, below. Created by the first best time | app | optional |
| `/home/user/.local/state/mines/best` | Minesweeper's best time per level, one `<level> <seconds>` line each (`beginner 37`); Game > Best Times... shows and resets them | app | optional |
| `/home/user/.local/state/notepad` | Notepad's kept state, below. Created on first use | app | optional |
| `/home/user/.local/state/notepad/session` | The named tabs open when Notepad's window last started closing, one path a line -- reopened at start when Options say "Reopen the last tabs". Unnamed tabs are not kept | app | optional |
| `/home/user/.local/state/recent` | Recent files, every app's: one `<epoch> <app>\t<path>` line per file, oldest first, a file opened again moved to the end, at most 100 (`base/urecent.h`); a file pinned to an app's jump list is `<epoch>p<pinned> <app>\t<path>`, never aged out, with epoch 0 once its history is cleared. Written by `uopen`'s spawn (a double click, `open`), the shared file dialog, the File Manager and an app's own opens and saves (`ui/uui_recent.h`: Notepad); read by the File Manager's `recent:/`, the taskbar's jump lists and an app's File > Recent files, each its own app's lines. `recent.new` and `recent.lock` exist only while it is rewritten | app | optional |
| `/home/user/.cache` | XDG's cache folder (`XDG_CACHE_HOME`): what a program may lose: `thumbnails/` and `retrolauncher/`, below | build | present |
| `/home/user/.cache/thumbnails` | The person's thumbnails (the freedesktop Thumbnail Managing Standard's place), one QOI per (source file, pixel size). **The NAME is the source path with `/` written `%`**, so the directory says what it holds and no two sources collide -- QOI has nowhere to record a URI, which is what the freedesktop spec puts in its PNGs instead. An entry is good while it is STRICTLY NEWER than its source (mtimes are whole seconds, so a tie re-decodes), and a rewritten file overwrites its own entry rather than adding one. Shared by the File Manager, the Image Viewer's filmstrip and the desktop (whose entries `/bin/thumb` makes: the compositor only reads them); capped at 512 files, oldest first (`userland/libs/media/uthumb.c`). Created by the compositor at start, so it can be watched | app | optional |
| `/home/user/.cache/retrolauncher/checks` | Retro Launcher's kept `w16 --check` answers, a record per program: its size and modification time, then w16's answer as it printed it. An answer is current while the file and `/bin/w16` are unchanged; one that is not still places the program until w16 answers again, and an answer naming DLLs it `needs` is never kept. Rewritten whole when a start's checks are done, holding only the programs that start listed (`userland/apps/apps/retrolauncher/check.c`). Root's would be `/var/cache/retrolauncher/checks` | app | optional |
| `/home/user/.Trash` | THE RECYCLE BIN for the system volume (`base/utrash.h`): what Delete moved here, on the freedesktop Trash layout. Another disk's bin is `.Trash-0` at its own top; a RAM or read-only volume has none. Created by the compositor at start (`wm_watch.c`), so the desktop's Recycle Bin can watch it | app | optional |
| `/home/user/.Trash/files` | The deleted files and folders themselves, under a name unique in the bin | app | optional |
| `/home/user/.Trash/info` | One `NAME.trashinfo` per item: its original path and when it was deleted | app | optional |
| `/etc/update.conf` | `server=`, the address `update` and Software's Updates page fetch from -- the `update.server` setting (declared in `update.conf`'s `[server]` under `/usr/share/settings`, default `http://10.0.2.2:8080`, QEMU's host); `channel=`, which of the server's channels it follows (`update.channel`, empty for the server's default); `show_internal=` (`update.show_internal`). **Legitimately ABSENT** until somebody sets it | app | optional |
| `/etc/sound-cards.conf` | Each sound card's output format, one `[<card>]` section keyed by the card's stable name (`hda1`, `usb-041e3256`): `rate=` `match` or a rate in Hz, `allowed=` the rates match may switch to, `bits=` `auto` or a width (`media/usndfmt.h`). Written by `sndfmt`, System Settings' Sound > Output and Device Manager; read by `soundd` and, with no daemon, the playing program. **Legitimately ABSENT** until a card's format is changed: every card then follows what plays, between 44.1 and 48 kHz, at its deepest width | app | optional |
| `/etc/devices.conf` | The devices kept DISABLED across restarts: `[pci]` keyed by slot (`00:04.0=8086:2415`) and `[usb]` by root port and ids, each valued with the vendor:device ids it had, so a different card in that slot is left alone. Written by the Device Manager's "Keep disabled after restart" and `devctl disable -p`, re-applied at boot by the `devices` service (`devctl apply`). **Legitimately ABSENT** until something is disabled that way | app | optional |
| `/etc/win16` | The MACHINE's defaults for `/home/user/.config/win16`'s files, read under the person's key by key (`base/uconf.h`, users stage D1c): an administrator's choice for everyone. **Legitimately EMPTY**, and shipped empty | build | present |
| `/etc/config.d` | One descriptor per registered config file (`Name`/`Path`/`Description`) -- see `api/config_file.h` | boot | present |
| `/etc/services.d` | One descriptor per service init starts (`Name`/`Exec`/`Target`/`Restart`) -- see `data/etc/services.d/README.md` | build | present |
| `/etc/realtime.d` | Programs that are not services but may ask init for realtime when started by hand (`chrt`) -- see `data/etc/realtime.d/README.md`. Holds only a comment-only `README` by default | build | present |
| `/etc/fonts` | The font fallback order, `fallback.conf`: the faces tried in turn for a character the interface face has no glyph for, and which one an emoji goes to first (`base/ufontfallback.h`). The same list is compiled in, so a machine without the file draws the same | build | present |
| `/etc/settings.d` | The machine's own settings declarations: `<ns>.conf` files whose `[section]`s override the shipped ones in `/usr/share/settings` key by key, or declare a setting of the machine's own (`base/usetting_decl.h`). Empty as shipped | build | present |
| `/etc/savers` | The MACHINE's defaults for `/home/user/.config/savers`'s files, read under the person's key by key (`base/uconf.h`, users stage D1c): an administrator's choice for everyone. **Legitimately EMPTY**, and shipped empty | build | present |
| `/etc/wallpapers` | The MACHINE's defaults for `/home/user/.config/wallpapers`'s files, read under the person's key by key (`base/uconf.h`, users stage D1c): an administrator's choice for everyone. **Legitimately EMPTY**, and shipped empty | build | present |
| `/etc/themes` | The MACHINE's desktop themes, for everyone -- put here by an administrator (root's Save as writes here too), one `<stem>.theme` each, the format of `/usr/share/themes`; a stem here wins over a shipped one of the same name, and a person's own in `~/.local/share/themes` over both (`userland/libs/ui/utheme_file.h`, users D3b2a). **Legitimately EMPTY**, and shipped empty | build | present |
| `/etc/effects` | The MACHINE's defaults for `/home/user/.config/effects`'s files, read under the person's key by key (`base/uconf.h`, users stage D1c): an administrator's choice for everyone. **Legitimately EMPTY**, and shipped empty | build | present |
| `/etc/skel` | What a NEW account's home starts as (users D3a): privd copies its entries into `/home/<name>` when `user add` or Settings > Users adds a person -- the XDG folders (`.config`, `.local/share`, `.local/state`, `.cache`) and `Desktop` with the five launchers and the Recycle Bin `/home/user` is seeded with. The new home is the account's and SETUID, so each copied file is the account's (`fs_new_attrs()`). Linux's own path | build | present |
| `/etc/skel/.config` | The new home's `XDG_CONFIG_HOME`, empty | build | present |
| `/etc/skel/.local` | The parent of the two below | build | present |
| `/etc/skel/.local/share` | The new home's `XDG_DATA_HOME`, empty | build | present |
| `/etc/skel/.local/state` | The new home's `XDG_STATE_HOME`, empty | build | present |
| `/etc/skel/.cache` | The new home's `XDG_CACHE_HOME`, empty | build | present |
| `/etc/skel/Desktop` | The new person's desktop: About, Files, Notepad, Settings and Terminal launchers and the Recycle Bin (`data/wm/applications/`, `data/wm/desktop/trash.desktop`) | build | present |
| `/etc/ssl` | The TLS trust store's parent. Exists only to hold `certs` -- there is no key material here: the one TLS *server*, `remoted`, keeps its key in its own home, `/var/lib/remoted` | build | present |
| `/etc/ssl/certs` | One PEM file per trust anchor, read by `utls_connect()`. **Legitimately EMPTY**, and that is a supported state rather than a missing step: with no anchors nothing verifies, so `wget https://` refuses by name instead of connecting to something it cannot vouch for. `make iso EXTRAS=1` stages the Mozilla CA bundle (MPL-2.0) into it -- see `data/etc/ssl/certs/README.md` | build | present |
| `/tests` | Test/demo binaries -- one kernel mechanism each -- plus two FIXTURES, `sample.txt` and `sine1k.wav`. Every line names its own number, because moving identical content is pixel-identical and a scroll test over repeated lines cannot tell a working scroll from a dead one; the content is hostile on purpose (a 400-column line, an exactly-80 one, trailing spaces, a tab, a last line with no newline). Kept apart from the Getting started pages in `/usr/share/doc/guide` so the fixture can be awkward without making the document worse to read, and so editing the document cannot break a test's line numbers. `sine1k.wav` is a steady 1 kHz tone at 44.1 kHz: the shipped sounds under `/usr/share/sounds` are musical and cannot be measured by a zero-crossing count, which is what `tools/tests/sweep/audio_test.py` does on the host | build | present |
| `/tests/web` | Web pages for `tools/hostchecks/browser_hostcheck.py`, one engine feature each (text, tables, floats, flex, forms, charsets, tag soup, CSS, images), `photos.html` with `photo.jpg` (progressive, four quadrants) and `bands.png` (2-bit palette, Adam7, four bands) for `tools/tests/gui/browser_test.py`'s pixel checks -- the host oracle has no PNG or JPEG decoder --, and `net.html` with its own `net.css` and `net.gif` -- a page long enough to arrive in many chunks, with resources fetched separately, for the `--scheme http`/`https` runs -- laid out by NetSurf on SaunaOS and on the host and compared -- and `oom.html`, `browser_test.py`'s page that allocates until its engine's memory limit (not compared: the host build has no limit). Tracked at `data/tests/web/` | build | present |
| `/tests/utf8` | The UTF-8 corpus (`docs/design/utf8-design.md`, "Testing"): `utf8.txt`, line-numbered Polish, Greek, Russian, box drawing, a CJK line (Noto Sans CJK, from the fallback list) and stray Latin-1 bytes; `latin1.txt`, a file written before UTF-8, whose accents must still draw as themselves. Opened by `tools/tests/gui/notepad_client_test.py` and read by pixels. Tracked at `data/tests/utf8/` | build | present |
| `/install` | What `/bin/install` needs to make another disk boot: `kernel.bin`, `grub.cfg`, `boot.img`, `core.img` (`core-msdos.img` for an MBR), `bootx64.efi`, and `core.prefix` and `core.modules` saying what those images are -- the latter the record the Updates page compares with the disk's to offer a newer boot loader (`base/ubootrefresh.h`). In the ROOT rather than in `/boot` because a LIVE boot has no `/boot` at all -- GRUB loads the kernel and a filesystem image into RAM and nothing drives the medium afterwards -- and installing from live media is how a real machine gets SaunaOS. Every SaunaOS filesystem carries it, so `install` reads one path on every medium. Staged by `tools/build/install_grub.py --stage-payload`; ABSENT on a build made without GRUB's BIOS target, which boots fine and cannot install itself | build | optional |
| `/lib` | The dynamic loader (`ld-toy.so`) and the shared libraries (`lib*.so`: `libc`, the toolkit's four in their order -- `libbase`, `libnet`, `libmedia`, `libui` -- and `libhttp`, `libssl`, `libsmb`, `libhash`; SDL's two keep their sonames, `libSDL3.so.0` and `libSDL2-2.0.so.0`, because sdl2-compat `dlopen()`s the first by exactly that name) -- where every Unix keeps them, and short because caller-side path buffers were 64 bytes when it was named, and because `PT_INTERP`'s own field still is. `PT_INTERP` names the loader by this absolute path, and the loader resolves a `DT_NEEDED` name against this one directory (no search path, no rpath) | build | present |
| `/lib/snd` | Sound drivers, one `<name>.so` per chip (`userland/libs/libc/include/snd_driver.h`). `/bin/snddrv` SCANS this directory and `dlopen`s what it finds, so supporting a new card is a file here and no rebuilt binary — the plugin case `docs/design/dynlink-design.md` was built for. Where Windows UMDF keeps a driver DLL and DriverKit a `.dext`, minus the per-vendor directory: one tree, one build | build | present |
| `/lib/desklets` | The desktop's widgets, one `<id>.so` per desklet type (`ui/udesklet.h`), each named by its manifest in `/usr/share/desklets` and `dlopen`ed by `/bin/wm/system/desklets` the first time one is placed -- plasmashell's plugin shape (`docs/design/desklets-design.md`). Each type is an optional component, so Software may remove one | build | present |
| `/lib/modules` | Loadable kernel modules, one `<name>.ko` per driver `build.conf` builds as a module (plus the test modules `hello` and `unexported`), and `modules.alias` -- the PCI-id-to-module table `tools/gen/gen_modalias.py` derives from them, which is what the kernel loads modules BY at boot. `modload <name>` reads `<name>.ko` from here. Where Linux keeps them, minus the per-kernel-version directory: one build, one kernel | build | present |
| `/tmp` | Scratch space, and a MOUNT POINT: the `tmpfs` service puts a ramfs over it at boot (`data/etc/services.d/tmpfs`), so it is in RAM and does not survive a reboot. Sized by `storage.ramfs_size`, whose default of 0 means half of free memory -- tmpfs's own default. Mode 1777, root's with the sticky bit (`mount -o mode=1777`): anyone makes a file, only its owner removes it. The directory created here is what a machine sees only if that service is removed, and what was in it is HIDDEN rather than lost while the mount stands. `/tmp/clipboard-<uid>` holds an account's copied pictures (`media/uclip.h`), mode 0700 and the account's own, which `clipboardd` deletes once nothing names them and empties at the session's end | boot | present |
| `/var/tmp` | Scratch that must SURVIVE a reboot, and must be REAL STORAGE. Mode 1777, as `/tmp`. The FHS's distinction from `/tmp`, and Linux's reason for keeping both once `/tmp` is a tmpfs. Anything measuring the disk belongs here -- `diskbench`, Disk Benchmark's scratch file, the shell's `stress` -- because the same work against a ramfs measures memcpy and reports a number that is enormous and meaningless. So do `remote.py`'s sync checksums and the KTESTs that assert what the DEVICE did | boot | present |
| `/run` | RUNTIME state: init's control file and status (`init.ctl`, `init.status`) and a service's stop marker. The FHS's directory for this, and what `init.c`'s own comment asked for while settling for `/tmp`. It stopped being a tenable stand-in when `/tmp` became a mount point one of init's SERVICES mounts -- init's control channel cannot live under a filesystem init is responsible for putting there. Not emptied at boot, so init unlinks both files itself at startup | boot | present |
| `/run/smbfsd` | One `<name>.pid` per share worker, so a restarted `smbfsd` can stop the workers its predecessor left serving | app | optional |
| `/boot` | MOUNT POINT for the boot volume -- the disk's FAT32 ESP, mounted here READ-ONLY at boot (`kernel/fs/mount.c`). Empty on the root itself, and it stays empty on a machine whose disk has no ESP (a live ISO, a hand-made image), which is the honest picture: that build's kernel came from somewhere else. What is INSIDE it is the volume's own layout, not this table's -- `tools/build/install_grub.py` writes `kernel.bin` and `grub/` at its root, so the running kernel is at `/boot/kernel.bin` (`kernel.old` beside it after an update), and `/boot/grub/core.modules` -- the record of what the installed GRUB core carries, written by whatever wrote that core (`base/ubootrefresh.h`) -- and `/boot/grub/grubenv` -- GRUB's 1024-byte environment block -- appears the first time `reboot --entry` chooses a one-shot entry. `bootcfg` and the Boot Manager leave `/boot/grub/grub.cfg.bak` beside it, the file as it was before their last save (`.new` and `.swp` exist only mid-save) | boot | present |
| `/dev` | MOUNT POINT for devfs (`kernel/fs/devfs.c`), mounted read-only at boot over a directory that is empty on the root itself: the devices -- `null`, `zero`, `full`, `random`, `urandom`, `tty`, `console`, `tty1`..`tty4`, `stdin`/`stdout`/`stderr`, and `watchdog` while one is registered -- listed from the kernel's device table (`kernel/include/kernel/devnodes.h`); nothing can be created there. A device opens even when nothing is mounted, since `open()` asks the table first | boot | present |
| `/mnt` | MOUNT POINT for anything mounted by hand (`mount 3 /mnt`, `mount -t ramfs none /mnt`), and the parent of Disks' mounts: `/mnt/<device>` (`/mnt/virtio0p1`), made by Mount and removed by Unmount. Empty otherwise, and deliberately: it exists so `mount` has somewhere to attach, since a mount point must already be a directory | boot | present |
| `/media` | MOUNT POINTS for removable disks: `/media/<label>` for each USB stick volume, made and mounted by `automountd` when the stick is plugged in, unmounted and removed on Eject or when it is pulled. The FHS's place for removable media, kept apart from `/mnt`'s mounts done by hand. Empty otherwise | boot | present |
| `/net` | MOUNT POINTS for saved network shares: `/net/<name>` for each file in the `~/.config/mounts.d` of the account whose session holds the seat, made and mounted by `smbfsd` (a userfs mount, served by a process) and the account's -- and a share opened by its address, by the person's own worker. `/net` itself is made by `smbfsd` at boot, root's and 1777 like `/tmp`, so each account's worker makes its own point and none removes another's | boot | optional |
| `/usr` | Container only -- holds `include/`, `lib/` and `share/`, and `bin/` and `libexec/` when the image carries the native compiler; nothing of its own | build | present |
| `/usr/bin` | THE COMPILER THAT RUNS ON THE MACHINE (`docs/design/cc-design.md`, stage 3): `cc`/`gcc`, `c++`/`g++`, `cpp`, and binutils' `as`, `ld`, `ar`, `ranlib`, `nm`, `objdump`, `objcopy`, `readelf`, `strip`, `size`, `strings` -- and GNU `make` (stage 4), and `sdl2-config` (`docs/design/sdl-design.md`, stage 3); and `scummvm` (`docs/design/sdl-design.md`, stage 4) on an image built after `make scummvm`, from `toolchain/scummvm/usr`. Present ONLY on an image built after `make native-toolchain` (never under `NOGPL=1`), staged from `toolchain/native/usr`; `cc` and `c++` are COPIES of `gcc` and `g++`, since TFS3 has hard links but the image writer does not make them. tosh searches it after `/bin`. Mirrored exactly, like `/usr/lib` | build | optional |
| `/usr/libexec` | Programs other programs run, the FHS's place for them: GCC's | build | optional |
| `/usr/libexec/gcc/**` | `gcc/x86_64-saunaos/16.2.0/`: `cc1`, `cc1plus` and `collect2`, which the driver runs -- GCC's own layout, found relative to the driver's `--prefix=/usr` | build | optional |
| `/usr/include` | THE SDK's HEADERS (`docs/design/cc-design.md`, stage 0): the C library's (`userland/libs/libc/include/`, verbatim), so `#include <stdio.h>` means what it does in the tree, the toolkit's, and SDL's as `<SDL3/...>` and `<SDL2/...>`. Staged by `tools/build/stage_sdk.py` into `build/sysroot`, which is also the host cross compiler's sysroot, and MIRRORED EXACTLY -- the seed step lists it in `seed/exact`, so a header the tree deletes leaves the image too; `tools/tests/gate/sdk_test.py` compares it byte for byte | build | present |
| `/usr/include/sys` | `<sys/*.h>`, the C library's | build | present |
| `/usr/include/arpa` | `<arpa/inet.h>`, the C library's | build | present |
| `/usr/include/netinet` | `<netinet/in.h>`, the C library's | build | present |
| `/usr/include/rt` | `rt/sys.h`, the raw `sys_*` calls -- `<unistd.h>` and others include it, so they do not compile without it | build | present |
| `/usr/include/base` | The toolkit's headers, one directory per library and included as in the tree (`"base/ufile.h"`); `net`, `media` and `ui` beside it. Each pairs with its archive in `/usr/lib` | build | present |
| `/usr/include/net` | `libnet`'s headers | build | present |
| `/usr/include/media` | `libmedia`'s headers | build | present |
| `/usr/include/ui` | `libui`'s headers | build | present |
| `/usr/include/uixx` | The C++ layer over `libui`, header-only (`"uixx/app.hpp"`, `docs/design/uixx-design.md`); no archive of its own | build | present |
| `/usr/include/SDL3` | SDL3's public headers, `<SDL3/SDL.h>` (`docs/design/sdl-design.md`, stage 3) | build | present |
| `/usr/include/SDL2` | SDL2's, sdl2-compat's: `"SDL.h"` with `-I=/usr/include/SDL2`, as `sdl2-config --cflags` says | build | present |
| `/usr/include/c++/**` | libstdc++'s headers, `16.2.0/` and its tree (`bits/`, `ext/`, `x86_64-saunaos/bits/` for the target's `c++config.h`, ...) -- upstream's layout. With the native compiler only | build | optional |
| `/usr/include/saunaos` | The kernel's headers the ones above reach (`kernel/include/api`, `abi`, `build/gen`), flat, and searched AFTER `/usr/include` (`-idirafter`) -- the tree's `-I` order, which matters because `string.h` and `errno.h` exist on both sides. Which ones is the compiler's `-M` closure, not a list | build | present |
| `/usr/lib` | THE SDK's LIBRARIES: `libc.a`, `libc_nonshared.a`, the four toolkit archives, EMPTY `libm.a`/`libpthread.a`/`libdl.a`/`librt.a` (their functions are in `libc.a`; the names are what `-lm` and friends ask for), the runtime objects every program links (`crt0.o` first, then `sys.o`, `stack_chk.o`, `sigtramp.o`, `tls.o` after it), and the linker scripts as `saunaos.ld` (static, at `0x8000000000`) and `saunaos-dyn.ld`. Debug info stripped. The shared libraries the loader maps stay in `/lib`; `/usr/lib/lib<name>.so` for c, the toolkit, SDL3 and SDL2 is a LINKER SCRIPT naming the `/lib` file (`INPUT(/lib/libc.so)`), what `-l<name>` finds for the compiler's default dynamic link; `/usr/lib/pkgconfig/` holds `sdl3.pc` and `sdl2.pc`. Mirrored exactly, like `/usr/include` | build | present |
| `/usr/lib/pkgconfig` | `sdl3.pc` and `sdl2.pc`, what `pkg-config sdl3` answers on the machine and, through `PKG_CONFIG_LIBDIR`, for the cross compiler | build | present |
| `/usr/lib/gcc/**` | `gcc/x86_64-saunaos/16.2.0/`: libgcc (`libgcc.a`, `libgcc_eh.a`, `libgcov.a`) and GCC's own headers (`include/`: `stddef.h`, `stdarg.h`, the x86 intrinsics) -- GCC's layout. With the native compiler only; `libstdc++.a` and `libsupc++.a` sit in `/usr/lib` itself, beside the SDK | build | optional |
| `/usr/share` | Read-only architecture-independent data | build | present |
| `/usr/share/settings` | Every setting's declaration and text, shipped: a `<ns>.conf` per namespace with a `[section]` per setting (`[icon_size]` in `desktop.conf` is `desktop.icon_size`), and `pages.conf` for the categories and pages -- see `data/usr/share/settings/README.md`. A kernel setting with no section falls back to its compiled-in label. Tracked at `data/usr/share/settings/`; replaced by an update | build | present |
| `/usr/share/desklets` | Each desklet type's manifest, `<id>.desklet`: its name, icon, size, library and settings rows (`base/udesklet_file.h`), read by the desklet host, the desktop's Add widget menu and Software without loading the code -- KDE's `metadata.json` beside a plasmoid. Tracked at `data/usr/share/desklets/` | build | present |
| `/usr/share/services` | AVAILABLE service descriptors -- the ones a `service enable <name>` copies into `/etc/services.d`. init never reads this directory, so a descriptor here does nothing until it is enabled, which is what lets a service ship turned OFF rather than not ship at all. The split is systemd's between `/lib/systemd/system` and `/etc/systemd/system`. Hand-authored, tracked at `data/usr/share/services/` (shipped off) and `data/etc/services.d/` (shipped on, seeded into both, so a disable can be undone) | build | present |
| `/usr/share/components` | The OPTIONAL COMPONENTS this build carries, one `<id>.component` each (`docs/design/software-design.md`): its name, licence, `Needs=` and `Paths=`, and the `Size=`/`Files=` the seed step summed over what is staged (`tools/build/stage_components.py`). Tracked at `data/components/` (its README is the format). BASE system, never a component's own: a removed component is still listed here, so `component list` and the Software app can add it back. Read by `userland/libs/base/ucomponent.h` | build | present |
| `/usr/share/netsurf` | NetSurf's run-time resources: the user-agent stylesheets (`default.css`, `quirks.css`, `adblock.css`, `internal.css`) and its English `Messages`, gzipped, staged from the vendored port (`userland/third_party/netsurf/upstream/`); and the Web Browser's start page, `start.html`, from `data/usr/share/netsurf/`. Absent from a `NOGPL=1` image with the port | build | optional |
| `/usr/share/ui` | Window files: one `<program>.ui` per program whose windows are DECLARED rather than built in C, read when it starts (`userland/libs/ui/uui_builder.h`, `docs/design/ui-files-design.md`; the language is `/usr/share/doc/guide/ui-files.md`). Tracked BESIDE EACH PROGRAM'S SOURCE, staged flat -- two with one name are refused at seed time. Editing one here and reopening the program shows the change without a rebuild | build | present |
| `/usr/share/hwdata` | `pci.ids`, read by `/bin/lspci`; `usb.ids`, read by `/bin/lsusb` | build | present |
| `/usr/share/doc` | Documentation that ships with the system: one directory per category, read with `doc` and the Help app. A loose file here is not a page and `doc` does not list it | build | present |
| `/usr/share/doc/guide` | Getting started: prose about this machine as Markdown pages (`overview` first, Help's Home), each with `**Category:** Getting started`. Hand-authored, tracked at `data/usr/share/doc/guide/` | build | present |
| `/usr/share/doc/windows` | Pages about running Windows 3.x programs (`w16`), each with `**Category:** Windows programs`: `calls.md`, every Windows call w16 answers -- what Windows 3.1 did and what w16 does -- `stand-ins.md`, the ones it answers only partly and why, and `missing.md`, the calls it does not answer that Windows 3.11's own programs import -- what each does and why it is not there (from `userland/utils/w16/missing16.c`); a `## MODULE.ORDINAL Name` section per call, which Retro Launcher's About and Why? and `w16 --why` show one at a time. GENERATED at seed time by `tools/gen/gen_w16_calls.py` from the comment above each handler in `userland/utils/w16/`, never tracked | build | present |
| `/usr/share/doc/cmd` | THE MANUAL: one page per command, and the `cmd` in `doc -c cmd ls`. **A CATEGORY IS A DIRECTORY HERE** -- man's numbered sections done as words, so a new category is a new directory and no code. The files are the repository's own `docs/commands/*.md`, staged UNCONVERTED and rendered at display time by `/bin/doc` (`userland/libs/base/umd.h` says why not pre-wrapped at build time). Its source is the only staged tree that is not under `data/`, which `tools/checks/check_layout.py`'s `SEED_SOURCES` records | build | present |
| `/usr/share/cursors` | Cursor themes: one directory per theme, one descriptor per shape (`arrow`, `resize-h`, ...); an image theme's QOI files (`arrow.qoi`, `arrow@1.25x.qoi` .. `arrow@1.75x.qoi`, `arrow@2x.qoi`, `arrow@3x.qoi`) sit beside them. Generated by `tools/gen/gen_cursors.py`, loaded by the compositor | build | present |
| `/usr/share/cursors/default` | The default theme (masks, coloured by the compositor) | build | present |
| `/usr/share/cursors/bold` | A heavier theme, so switching is observable | build | present |
| `/usr/share/cursors/graphite` | A colour theme (image shapes at 1x/2x/3x): dark, white rim, an accent busy ring | build | present |
| `/usr/share/cursors/accent` | A colour theme: filled in the accent blue | build | present |
| `/usr/share/cursors/amber` | A colour theme: a warm gradient, a dark rim | build | present |
| `/usr/share/cursors/aurora` | A colour theme: teal to violet, from the default wallpaper | build | present |
| `/usr/share/fonts` | Runtime-loadable fonts, named by filename without the extension. A `<name>-bold.ttf` is the BOLD WEIGHT of `<name>` and `<name>-italic.ttf`/`<name>-bold-italic.ttf` its ITALIC styles, not faces of their own, so a family is one to four files listed once (`font_face.h`'s suffixes). Plus the `LICENSE-*.txt` files their licenses require to travel with them. Rasterized on demand by `/bin/fontd` (`userland/services/fontd/fontd.c`) for the session, and by `userland/libs/ui/uglyph.c` in the Character Map, which draws the glyphs past Latin-1, and in the Web Browser, the one place the italics are drawn | build | present |
| `/usr/share/fonts/fallback` | The FALLBACK faces (Noto Sans, Symbols, Symbols 2, Math, Noto Sans CJK -- a `.ttc` whose member the list names -- and the emoji face), drawn per process for a character the interface face lacks, in `/etc/fonts/fallback.conf`'s order. A folder of their own so the face picker and `/bin/fontd`, which list `/usr/share/fonts` itself, never offer one as the interface face. Plus `LICENSE-*.txt` | build | present |
| `/usr/share/fonts/strikes` | A pixel font's other sizes, `<face>-<px>.ttf`, each a drawing of its own: `/bin/fontd` takes the one nearest the size asked for. A folder of their own so the face picker lists the font once. Generated by `tools/gen/gen_pixfont.py` | build | present |
| `/usr/share/icons` | Application icons: one QOI per icon name, which is what a `.desktop` entry's `Icon=` names. 64x64 masters, scaled per use by `userland/libs/media/icon_cache.c`. Generated by `tools/gen/gen_icons.py` | build | present |
| `/usr/share/doom` | The Doom IWADs the IMAGE carries for every account (`doom1.wad`, `freedoom1.wad`, a retail `doom.wad`/`doom2.wad`) -- the levels, sprites and sounds `/bin/wm/apps/doom` plays. NOT in the repository and NOT built: `tools/fetch/fetch_wad.py` stages one with `EXTRAS=1`. What DOOM's game-data card downloads (checked by SHA-256, as `<name>.part` renamed on success, Freedoom's zip waiting in `/var/tmp`) and what "Use a file..." copies in go to the person's `/home/.local/share/doom`, found first. See `docs/decisions.md` | fetched | optional |
| `/usr/share/scummvm` | ScummVM's own data (`docs/design/sdl-design.md`, stage 4): its GUI themes (and `fonts.dat`, the TrueType fonts the Remastered theme needs; `fonts-cjk.dat` is left out), translations, the four engines' data files (`sky.cpt`, `queen.tbl`, `lure.dat`, `drascula.dat`). Only on an image built after `make scummvm`, from `toolchain/scummvm/usr`; mirrored exactly | build | optional |
| `/usr/share/games` | Game data the system carries for every account, one folder per game, `<id>/` -- found after the person's own `/home/user/.local/share/games`, where ScummVM's card downloads its free games (`bass`, `fotaq`, `lure`, `drascula`; `/bin/wm/apps/scummvm`, `base/udatafetch.h`), checked by SHA-256, unpacked into `<id>.part/` and renamed whole, the zip waiting in `/var/tmp`. NOT in the repository and NOT built; nothing ships here today | fetched | optional |
| `/usr/share/kbs` | Generated keyboard layout data, one file per layout in `tools/gen/gen_kbs.py`'s `LAYOUTS` -- and NOTHING else, since the listing is the Settings choice list. Under `/usr` because it is SYSTEM data the update replaces: an `/etc` file is the machine's own and `update` replaced none until 2026-10-10 (now only an unedited one), which left installed machines on their first layouts (Linux keeps console keymaps in `/usr/share/kbd` for the same reason) | build | optional |
| `/usr/share/licenses` | `SOURCE`, always: which commit this build is and where its source is (`tools/build/gen_version.sh`), so an image handed on still says where to get it. `saunaos.txt` (the repository's `LICENSE`) and `<port>.txt`, the licence file of every vendored port in the build, because MIT, BSD, Apache, the LGPL and the GPL each want their notice with the binaries (`NOGPL=1` leaves out a GPL-only port's). Then what this image carries that is NOT covered by SaunaOS's own licence: `extras.txt`, written by `tools/fetch/fetch_extras.py` after a `make iso EXTRAS=1` build, `unicode.txt` (the Unicode License, for `/usr/share/unicode`), `ca-bundle.txt` with Mozilla's roots, `cxx-runtime.txt` with `/lib/libstdc++.so.6`, and `xkeyboard-config.txt`, seeded beside `/usr/share/kbs` whenever the build generated keyboard layouts from the host's XKB data (from `data/licenses/`). (A licence for game data a person downloads -- `doom-shareware.txt`, `freedoom.txt` -- goes to their own `/home/.local/share/licenses`.) With the native compiler (`make native-toolchain`): `native-toolchain.txt`, saying what it is and where its source is, and the licences it travels under -- `gcc.txt`, `gcc-runtime-exception.txt`, `binutils.txt` (GPL-3), `gmp.txt`, `mpfr.txt`, `mpc.txt` (LGPL-3), `gcc-parts.txt` -- and for its GNU make, `native-make.txt` and `make.txt` (GPL-3). It rides inside the image deliberately: a note in a shell's scrollback is gone by the time somebody decides whether to publish the ISO, and publishing one that carries third-party material is distribution | build | present |
| `/usr/share/wallpapers` | Desktop backgrounds: one picture per wallpaper, named by filename without the extension -- what the galleries show -- and beside it an optional `<name>/` folder of the same picture drawn at several sizes (`<W>x<H>.jpg`), from which the desktop decodes the one that fits its screen (`base/uwallpaper.h`, KDE Plasma's package shape). Generated by `tools/gen/gen_imgdata.py`, decoded by `userland/libs/media/uimg.c` in the desktop process (never by the kernel -- see `uimg.h`) | build | present |
| `/usr/share/wallpapers/aurora` | `aurora.jpg` drawn at each size the desktop may pick from (`<W>x<H>.jpg`) | build | present |
| `/usr/share/wallpapers/dusk` | `dusk.jpg` drawn at each size the desktop may pick from (`<W>x<H>.jpg`) | build | present |
| `/usr/share/wallpapers/ember` | `ember.jpg` drawn at each size the desktop may pick from (`<W>x<H>.jpg`) | build | present |
| `/usr/share/wallpapers/lakeside` | `lakeside.jpg` drawn at each size the desktop may pick from (`<W>x<H>.jpg`) | build | present |
| `/usr/share/wallpapers/sauna` | `sauna.jpg` drawn at each size the desktop may pick from (`<W>x<H>.jpg`) | build | present |
| `/usr/share/wallpapers/slate` | `slate.jpg` drawn at each size the desktop may pick from (`<W>x<H>.jpg`) | build | present |
| `/usr/share/wallpapers/tide` | `tide.jpg` drawn at each size the desktop may pick from (`<W>x<H>.jpg`) | build | present |
| `/usr/share/pictures` | Sample pictures: a BMP of each kind the decoders read (24-bit, 8-bit palette, RLE8, 32-bit with alpha) and GIFs, two of them animated. Generated by `tools/gen/gen_imgdata.py --pictures` and tracked; opened by Image Viewer, listed by nothing | build | present |
| `/usr/share/terminal` | Colour schemes for the GUI Terminal: one `<name>.scheme` per palette, named by filename without the extension exactly as a font face or a wallpaper is. `Color0`..`Color15` are in ANSI order -- the order every published palette is written in -- and `userland/apps/apps/terminal/term_conf.c` permutes them into the VGA indices a cell actually stores. Which one is in use is `scheme=` in `~/.config/terminal.conf`; the emulator also carries the VGA palette compiled in, so a machine with no such directory loses the CHOICE and never the window. Hand-authored, tracked at `data/usr/share/terminal/` | build | present |
| `/usr/share/syntax` | Languages for coloured text: one `<name>.syntax` each (C, Markdown, Python, shell, JSON, settings files) -- the file names it is for, its words and its rules, in the format `userland/libs/base/usyntax.h` describes. Tracked at `data/usr/share/syntax/`; read by Notepad when it first opens a named file | build | present |
| `/usr/share/themes` | The SHIPPED desktop themes: one `<stem>.theme` per look (Light, Dark, High contrast, Paper) -- every colour role at top level, the frame's style in `[frame]`, the settings it carries in `[apply]` (`docs/design/theme-design.md`). The `desktop.theme` setting names a stem, from here, `/etc/themes` or the person's `~/.local/share/themes`. Hand-authored, tracked at `data/usr/share/themes/` | build | present |
| `/usr/share/sounds` | Sound effects: one WAV per sound, named by filename without the extension exactly as a wallpaper or font face is. Generated by `tools/gen/gen_audio.py`, decoded by `userland/libs/media/usnd.c` in whichever process is playing (never by the kernel -- see `usnd.h`). Each file is deliberately in a different format, so the shipped data exercises every branch of the rate/channel conversion | build | present |
| `/usr/share/music` | Music: one MP3, FLAC or MIDI file per track, named by filename without the extension exactly as a sound or a wallpaper is. Generated by `tools/gen/gen_music.py` and tracked, so a clean checkout has something to play -- `first-boot.mid` is the same score as `first-boot.mp3`, and `first-boot.flac` its first 20 s at 24 bits; decoded by `userland/libs/media/usnd_mp3.c` or rendered by `usnd_mid.c` in whichever process is playing, never by the kernel. Kept apart from `/usr/share/sounds` because the two are used differently -- a sound is a short effect an app fires, a track is something a person chooses | build | present |
| `/usr/share/w16` | Sample 16-bit Windows programs for `/bin/w16` (`docs/design/w16-design.md`): NE executables BUILT at seed time from `userland/utils/w16/samples/*.asm` by `tools/gen/gen_ne.py`. Never a Microsoft file | build | present |
| `/usr/share/w16/dos` | Sample DOS programs for `/bin/w16` (`docs/design/dos-design.md`): `.COM` and MZ files assembled at seed time from `userland/utils/w16/samples/dos/*.asm` by nasm | build | present |
| `/usr/share/unicode` | `names` (`<hex>;<NAME>`, ascending) and `blocks` (`<lo>;<hi>;<Block>`): Unicode's character names and blocks for exactly the code points the shipped fonts map, generated by `tools/gen/gen_unicode_names.py` and tracked. Read by `userland/libs/base/uunicode.c` for the Character Map; Unicode, Inc.'s data, so `/usr/share/licenses/unicode.txt` travels with it | build | present |
| `/usr/share/videos` | Videos: one clip per file, generated by `tools/gen/gen_video.py` and tracked like the music, each a different path through `userland/libs/media/uvid*.c` -- MPEG-1 + MP2 (`.mpg`), Motion JPEG + PCM in AVI (`.avi`); every frame carries its number and timecode. Decoded in whichever process plays them, never by the kernel | build | present |
| `/usr/share/soundfonts` | SoundFont 2 banks for the MIDI codec (`userland/libs/media/usnd_mid.c`). `toy-gm.sf2` is the built-in General MIDI bank, generated by `tools/gen/gen_sf2.py` and tracked; any OTHER `.sf2` here outranks it (the first by name), and it stays as the fallback. `make iso EXTRAS=1` adds GeneralUser GS and its licence, fetched by `tools/fetch/fetch_soundfont.py` into `data/soundfonts/` -- never tracked | build | present |
| `/usr/wm` | Container only -- holds the desktop's data | build | present |
| `/usr/wm/applications` | THE APPLICATION DATABASE (was `/usr/wm/desktop`): one `.desktop` per installed app, scanned at desktop startup and on change to build the Start menu and the desktop menu's Open > submenu. Puts nothing on the desktop itself | build | present |
| `/usr/wm/startup` | Entries launched when the desktop starts. Empty on purpose | build | present |
| `/usr/wm/wallpapers` | One `<name>.wallpaper` per live wallpaper: what it lets you change, in the savers' descriptor format (`userland/libs/ui/ulivewall.h`). Not beside the programs, whose every file is a choice. Hand-authored, tracked at `data/wm/wallpapers/` | build | present |
| `/usr/wm/savers` | One `<name>.saver` per screensaver that has options: what it lets you change, in `etc_config` format -- see `userland/libs/base/usaver.h` -- and one `<name>.jpg` per saver, its picture in System Settings' gallery (`tools/gen/gen_saver_thumbs.py`). Deliberately NOT beside the programs in `/bin/wm/savers`, whose every entry is a selectable saver. A saver with no descriptor has no options, which is a supported state (`blank` ships without one). Hand-authored, tracked at `data/wm/savers/` | build | present |
| `/usr/wm/effects` | One `<name>.effect` per minimize effect that has options -- what it lets you change, in the savers' descriptor format (`userland/libs/base/ueffect.h`). An effect with no descriptor has no options, which is every effect but `shatter`. Hand-authored, tracked at `data/wm/effects/` | build | present |
| `/var` | Mutable state: logs, crash dumps, and `/var/lib`'s state. **Partly claimed early**: the milestone below still owns the wider design, but `/var/games` exists now because a game needed somewhere to save and the FHS answer is this one | app | optional |
| `/var/log` | The persistent log `logd` writes: `saunaos.log` is the CURRENT boot, read with `log`. Plain text with the source tag first, so `grep` works and a broken reader costs nothing. It exists because the kernel ring is finite (128 KiB) and an intermittent fault can destroy its own evidence -- a driver logging once a second flushed a laptop's whole boot log in minutes, and that boot could not be diagnosed. Bounded by `storage.log.max` (MiB, shared across every retained boot; 0 disables logging entirely) | boot | present |
| `/var/log/update.log` | The LAST `update` or Updates page run, one timestamped line per step -- what Files... > Log shows and `update --log` prints. Rewritten by each run | app | optional |
| `/var/log/boot` | COMPLETED boots, one file each: `<n>.log`, numbered by the counter `logd` keeps in `/var/lib/logd.seq` so the number survives the reboot. journald's shape, minus the binary store -- `log -p 3` reads three boots back and `log --list` says what is there. `storage.log.keep` (10) is how many are kept and each gets `storage.log.max / (log_keep + 1)`; a boot that fills its share stops rather than evicting the older ones. It kept a single `saunaos.log.1` until 2026-09-19, which answers only what the LAST boot said -- no use for a fault appearing on one boot in several. A boot that PANICKED ends with the kernel's last lines, recovered from the RAM store on the next boot and appended by logd (`kernel/include/kernel/panic_store.h`) | app | optional |
| `/var/cache` | Data an app can REGENERATE. The FHS's own test, and the reason it is not `/var/lib`: deleting any of it costs time and nothing else, so `make clean-disk` and a person with `rm` are both allowed to | app | optional |
| `/var/cache/thumbnails` | ROOT's thumbnails -- a `thumb` run as root; the person's are `/home/user/.cache/thumbnails` | app | optional |
| `/var/crash` | Ring-3 crash reports, `<program>-<pid>.crash`, written by the kernel on the way to killing a process that faulted (`kernel/proc/crash_report.c`); `crashlog` lists them, and so does Crash Reports (`/bin/wm/apps/crashreports`). Created on the first crash. NOT kernel panics, deliberately | app | optional |
| `/var/lib` | State a program must KEEP -- the FHS's own distinction from `/var/cache`: deleting any of this loses something, so `make clean-disk` may and a person with `rm` should not. Created on first use | app | optional |
| `/var/lib/netheal` | One integer: how many times `netheal` has rebooted this machine trying to get an address (`docs/commands/netheal.md`). It is on disk rather than in memory for exactly one reason -- it has to survive the reboot it causes, which is also why it is `fsync`ed. Cleared the moment a boot has an address | app | optional |
| `/var/lib/fbs` | Holds `done`, First-boot setup's marker: present means it has run, and its one line says how it ended (`finished 2026-10-11 20:14`, `skipped ...`). Written by the wizard, removed by `fbs again`; `tools/build/seed_disk.py --fbs-done` writes it into development and test images, and `install` leaves it off the disk it makes (`docs/commands/fbs.md`). Also `answered`, written by `install` on the disk it makes: the setup pages the live session already set, which the wizard skips and then removes | app | optional |
| `/var/lib/update` | The update engine's state, below | app | optional |
| `/var/lib/update/installed` | The manifest the last `update` applied, by which the next one tells an edited `/etc` file and finds what is no longer shipped. An image comes with one listing its `/etc` and `/home` files alone (`tools/build/stage_update_record.py`) | app | optional |
| `/var/lib/update/pending` | The TARGETS of a staged update, one per line, which the kernel renames `<target>.upd` over at the next boot and then deletes (`abi/update_abi.h`). Present only between an update that touched `/lib` or the kernel and the restart that finishes it; kept, with the failures logged, if any rename failed | app | optional |
| `/var/lib/update/reboot-required` | Empty; there while an installed update needs the MACHINE restarted (a new kernel, or a replaced module that is loaded), so a soft restart restarts the machine instead. Written by `update`, deleted by the kernel at boot (`abi/update_abi.h`) -- not under `/run`, which a boot does not empty | app | optional |
| `/var/lib/update/components` | The optional components REMOVED here, one `removed <id>` line each (and `added <id>` for one a later build ships off): a DIFFERENCE list from the build's default, so a component a new build brings arrives by default and a removed one stays removed through every update (`userland/libs/base/ucomponent.h`, `docs/commands/component.md`). Written by `component` and the Software app, read by `update` | app | optional |
| `/var/lib/update/statcache` | Each file a check compared: its crc with the size, mtime (ns) and inode it had when read, so the next check reads only files whose stat moved (`docs/commands/update.md`, "What decides that a file changed"). Rewritten by each check that read a file; deleting it makes the next check read everything | app | optional |
| `/var/lib/update/servers` | The update servers used recently, newest first, for the Updates page's server dialog and `update --server` | app | optional |
| `/var/lib/netd` | The `netd` account's home and state (users stage E): `dhcp-<device>.lease`, the address each card asks for again after a reboot (`net/udhcp.h`'s `udhcp_lease_path()`). Made at boot by `owners` from `/etc/sysusers.conf` | boot | present |
| `/var/lib/greeter` | The `greeter` account's home (users D2b): the login screen's compositor starts in it and keeps nothing there; its own `~/.config` would be its look, the machine's until then. `greeter`'s, 0700 (`/etc/owners.conf`) | build | present |
| `/var/lib/greeter/last` | Who signed in last, one account name: the login screen puts them in the middle (users D3a). Written by privd at each sign-in through the login screen -- the greeter is stopped before it would hear the answer -- root's and 0644; absent until the first, which leaves the first person in `/etc/passwd` in the middle | app | optional |
| `/var/lib/remoted` | The `remoted` account's home (users stage E): `remote.key` and `remote.crt`, its TLS key and self-signed certificate for VeNCrypt, MADE on the machine -- never shipped, so no two machines share a key; the key 0600 -- and `remoted.conf`, the certificate's `fingerprint` and the `trusted` addresses with their `[labels]`, written by remoted ("Always allow") and by privd (Settings' list), given to remoted when root made it. Made at boot by `owners` from `/etc/sysusers.conf`; `remoted`'s (`/etc/owners.conf`), `docs/commands/remoted.md` | boot | present |
| `/var/lib/owners` | `owners`' marker: the hash of the `/etc/owners.conf` it last applied IN FULL, `/home/user`'s walk included. A boot whose file still matches walks only the every-boot rules; a changed file, or `owners --all`, walks everything again (`docs/commands/owners.md`) | app | optional |
| `/var/lib/logd.seq` | One integer: the number of the boot `logd` is currently writing, which is what `/var/log/boot/<n>.log` is named by and what `log -p N` counts back from. On disk because it has to survive the reboot it is naming, and `fsync`ed for netheal's reason -- a number still in the write-back cache when the power goes would let the next boot file its predecessor's log under a number already in use | app | optional |
| `/var/games` | Per-game mutable state, as the FHS uses it | app | optional |
| `/var/games/doom` | DOOM's working directory when ROOT runs it -- a person's is `~/.local/share/doom/saves` (above; `/var` is root's, users D3b2a). `/bin/wm/apps/doom` `chdir()`s there before starting the engine, because doomgeneric's config directory is hardcoded to `"."` and a WM-spawned process inherits `/` -- without it Doom writes `/.savegame` into the filesystem root | app | optional |
| `/var/games/doom/.savegame` | Savegames, in the layout doomgeneric creates. **Upstream's structure, not ours** -- the dot and the per-IWAD subdirectory under it are Chocolate Doom's convention, and this directory is not ours to tidy | app | optional |

"Optional" means the build produces it only under some condition, so
it must not be *required* -- but it's still documented, or an
undocumented directory could hide behind the same name. `/usr/share/kbs` is
the case: `tools/gen/gen_kbs.py` needs `xkbcli` (`libxkbcommon-tools`), and
the `seed` target skips it with a message when that isn't installed.
Worth knowing that this was found the hard way -- CI had no `xkbcli`, so
it had been building images with **no keyboard layouts at all**, silently,
until this check compared an image against this table. CI installs it now.

"Reserved" means: the name is spoken for, nothing creates it yet, and
the milestone that will is named. Don't create one early just to have
it -- an empty directory is a name that exists for nothing (and on a
TFS2 image, a record consumed against the 256 -- see the
budget section below), and this project's standing rule is that a
mechanism arrives with its first real caller.

## Deliberate divergences from the FHS

**A ring-3 GUI app belongs in `/bin`, not `/tests`.** Calculator,
Notepad, Terminal (`uterm`) and Shapes spent most of the ring-3
migration in `/tests`, purely because that is where the first client
landed. They moved once the Start menu learned to launch them
(`base/uappreg.h`'s `exec_path`): a program offered in the Start menu is
user-facing by definition, which is the exact thing `/tests` says it
does not hold. The mechanism tests that stayed -- `winclient`,
`uiclient`, `pipe_test`, `spin_test` and friends -- are still precisely
what that directory describes. If a future ring-3 app is a real app,
seed it to `/bin` from the start.

**`/tests` is not an FHS directory.** The FHS answer for "executables
not meant to be invoked directly by users" is `/usr/libexec`, and that
was the alternative considered. `/tests` won on three grounds: it is
unmissable (nobody wonders whether `/tests/nx_test` is part of the real
OS), it keeps paths short, which mattered more when caller-side buffers were
64 bytes (`FS_PATH_MAX` is 4096 now) and is still worth having, and `/usr/libexec` carries an implication these binaries don't
match -- they aren't internal helpers invoked by other programs, they're
exercises a person runs on purpose. The cost is one name a
newcomer-from-Linux won't recognise, which this table answers.

**`/boot` IS A MOUNT POINT, NOT A DIRECTORY WITH FILES IN IT.** The
kernel and GRUB live inside disk.img's FAT32 partition, not in the TFS3
filesystem this table describes -- GRUB cannot read TFS3, which is the
whole reason that partition exists (`tools/build/install_grub.py`). That
volume is now MOUNTED at `/boot`, read-only, on every boot
(`kernel/fs/mount.c`), so `ls /boot` shows what is really there.

**Do not create files under `/boot` on the TFS3 root.** They would be
hidden the moment the ESP mounts over them -- a second set of files of
that name holding none of the ones that boot the machine, which is
worse than an empty directory. The directory itself is created on the
root by `ensure_layout()` because a mount point must already exist and
be a directory (Linux's rule); on a machine whose disk has no ESP it
simply stays empty, which is the honest picture.

**What is INSIDE it is the volume's own layout, not this table's.**
`install_grub.py` writes `kernel.bin` and `grub/` at the volume's ROOT,
so the running kernel is `/boot/kernel.bin` and GRUB's config
`/boot/grub/grub.cfg` -- a Linux `/boot` partition's shape.

**No merged `/usr`.** Modern distributions make `/bin` a symlink to
`/usr/bin`. SaunaOS has no symlinks at all, so that isn't expressible;
`/bin` is a real directory and stays one.

**No `/sbin`, `/opt`, `/srv`, `/mnt`, `/proc`, `/lib`.** Nothing here
distinguishes admin binaries from user ones (no users yet -- Milestone
17), nothing is separately packaged, nothing mounts (Milestone 25), and
there are no shared libraries (Milestone 35). `/proc` is Milestone 26's
introspection tree and will need mount points first.

**`/tmp` is in RAM, and that is what empties it.** The `tmpfs` service
mounts a ramfs over it at boot, so nothing carries across a reboot and
no recursive delete is needed to make that true -- which is convenient,
because `fs_delete()` refuses non-empty directories by design and there
is no recursive delete (see `docs/decisions.md`). The directory on the
ROOT is still created if missing and still never emptied; it is simply
hidden while the mount stands, and comes back if the service is removed.

**So `/tmp` and `/var/tmp` are no longer interchangeable, and picking
the wrong one fails silently.** `/tmp` is fast, volatile and capped;
`/var/tmp` is the disk. Anything that measures storage, or that expects
a file to still be there next boot, wants the second -- and gets a
plausible wrong answer from the first rather than an error.

## Rules for adding something

1. **Add the row to the table above first.** `tools/checks/check_layout.py`
   fails on any directory present on the image but absent here, and on
   any row marked `present` that isn't on the image. The doc leads.
2. **Use an existing directory if one fits.** A new top-level directory
   needs a reason this file can state in a sentence.
3. **Config goes in `/etc`, through `etc_config_get()`/`_set()`** --
   don't hand-roll a parser. Default to the shared `/etc/saunaos.conf`;
   give a setting its own `/etc/<name>.conf` only once it has enough
   keys to be unwieldy there (see `docs/decisions.md`).
4. **Read-only data goes under `/usr/share/<category>/`**, matching the
   name the rest of the world uses for that data where one exists
   (`hwdata`, `man`, `fonts`).
5. **Anything hand-authored that must ship lives in a tracked directory
   and is staged by the Makefile's `seed` target.** It does NOT go
   directly in `seed/sync/`, which is a build staging tree that `make
   clean` deletes and `.gitignore` excludes -- a file placed there works
   for whoever created it and silently doesn't exist for anyone who
   clones. `data/pci.ids` is the worked example.

## Moving or renaming a seeded file: `sync` never deletes

The writer tools' `sync` (both of them -- the Makefile reaches
whichever matches the image via `tools/build/seed_disk.py`) is
**additive**. It copies the seed tree
onto the image and updates anything whose content changed; it does not
remove files that have left the seed tree. So moving a seeded file
leaves the old copy behind, frozen at its last-synced content, on every
image that already existed.

That bites harder than it sounds. When the test binaries moved from
`/bin` to `/tests`, existing images kept a full set of stale `/bin`
copies -- and since `/bin` comes before `/tests` on `PATH`, those stale
copies are what `run nx_test` would have found, forever, with no future
build ever updating them.

Pruning is deliberately not the fix. A `sync` that deleted anything
absent from the seed tree would delete `/etc/saunaos.conf` and
`/etc/history` -- runtime state living in a directory the seed tree also
writes to. Additive is the safe default; the cost is that a move needs a
deliberate cleanup.

**So when you move or rename a seeded file, do one of:**

- `python3 tools/build/tfs3_writer.py delete disk.img /old/path` for each
  one (`tfs2_writer.py delete` on an old TFS2 image -- match the
  image's format; the `/bin` -> `/tests` move used exactly this), or
- `make clean-disk` to start from an empty image, if losing everything
  else on it is acceptable.

**`tools/checks/check_layout.py` now warns when this has already happened** --
it compares each seeded directory on the image against `seed/sync/` and
names any file the seed tree no longer places there, printing the exact
`delete` commands. A warning, not a failure: a dev image legitimately
accumulates state, a freshly built one can never trip it, and failing
the gate over stale bytes that harm nothing only teaches people to
ignore the tool.

It earned itself immediately. The `/bin` -> `/tests` move above is not
the only one that happened: the four ring-3 GUI apps (`calculator`,
`notepad`, `shapes`, `uterm`) later moved the OTHER way, `/tests` ->
`/bin`, and their `/tests` copies were still on the dev image long
afterwards -- runnable, and frozen at whatever build last synced them.
Nothing had noticed, because nothing was looking.

## The record budget -- a TFS2 constraint, now fully retired

**On TFS3 (the default format for fresh images since Milestone 15
landed), the old budget is gone**: ~590,000 inodes on a 9 GiB volume
shared by files and directories, 255-byte names, and no on-disk path
length limit (`docs/design/tfs3-spec.md`'s Limits table). Two ceilings do
remain and are worth knowing:

- ~~**`FS_PATH_MAX` = 64 still binds every CALLER**~~ -- **RAISED to
  4096 on 2026-09-15**, so a path deep enough to need it can now be
  typed and resolved, not merely written by the host tool. Note the
  bound SPLIT in the same change: `FS_PATH_STORED_MAX` (256) is what a
  long-lived struct may remember and `FS_NAME_MAX` (255) is one
  component. See `docs/conventions/storage.md`.
- The host writer tools cap a single written file at
  direct+single-indirect (~4.03 MB) -- a seeding-path bound, not a
  format one.

(TFS2 has since been REMOVED entirely -- a TFS2 disk is refused rather
than mounted or reformatted. Everything below is history, kept because
the budget it describes is why several caller-side path buffers are
sized the way they are.)

A checkout still carrying a TFS2 `disk.img` (the probe used to keep mounting
it -- nothing reformats by surprise) keeps the old budget: **256
records including directories, 64-byte full paths**. `make clean-disk
&& make iso` is the deliberate move to TFS3. Until then, on such an
image, prefer flatter over deeper and one structured file over many
small ones.

## Checking it

`python3 tools/checks/check_layout.py` compares this file's table against a
built `disk.img`. It runs as part of `tools/runners/preflight.sh` (and so
`make verify`), and in CI. It checks both directions -- undocumented
directories on the image, and documented-as-present ones missing from
it -- because drift in either direction is the failure this file exists
to prevent.

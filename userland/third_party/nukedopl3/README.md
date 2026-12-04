# Nuked-OPL3 -- vendored, not written here

`upstream/` is Nuke.YKT's Nuked-OPL3, byte for byte. **Do not edit it**: a
change is a patch under `patches/` (`docs/conventions/build.md`, "A VENDORED
PORT IS NEVER EDITED IN PLACE").

- **Upstream**: https://github.com/nukeykt/Nuked-OPL3, commit `765ec96`
  (2026-08-24, "remove NEW bit checks for 4-op channels"; the header says
  version 1.8)
- **Files**:
  - `upstream/opl3.c` (sha256 `59eb873fdb6d52bc7977a0fcbb97c1bae03dd71cc88e3acddbcc01b7121bfe03`)
  - `upstream/opl3.h` (sha256 `a84266b8d71a4929f15f573afbe407fd24310b77757d855835dacabf68763679`)
  - `upstream/LICENSE` -- the LGPL 2.1 text
    (sha256 `20c17d8b8c48a600800dfd14f95d5cb9ff47066a9641ddeab48dc54aec96e331`)
- **Licence**: LGPL-2.1-or-later (the files' own notices), declared as
  `PORT_LICENSE_nukedopl3` in the Makefile.

## How it is built

`userland/libs/media/uopl.c` (SaunaOS's, MIT) includes `opl3.c` and wraps it
as `media/uopl.h`, so the chip is compiled into libmedia only and reaches a
program through `/lib/libmedia.so`, which can be replaced by a modified copy.
Its one user is w16's DOS machine, whose Sound Blaster and AdLib ports drive
it (`userland/utils/w16/sb16.c`, `docs/design/dos-design.md`).

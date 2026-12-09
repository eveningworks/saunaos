# stb_vorbis -- vendored, not written here

`upstream/` is Sean Barrett's stb_vorbis, byte for byte. **Do not edit it**: a
change is a patch under `patches/` (`docs/conventions/build.md`, "A VENDORED
PORT IS NEVER EDITED IN PLACE").

- **Upstream**: https://github.com/nothings/stb, commit `6b5799b`
  (2026-11-19, "update stb_image_write version"); the file says v1.25
- **Files**:
  - `upstream/stb_vorbis.c` (sha256 `97a8febc738e6a29fafc8d8bc557c7f17ad3db7ba6544485f59395cc6008b764`)
  - `upstream/LICENSE` -- the repository's licence text, public domain or MIT
    (sha256 `eb36e45c704dd0b59730115523e089b051852625b4db0a6fe76c991900af20e7`)
- **Licence**: public domain, or MIT where that is not recognised (the file's
  own notice); SaunaOS takes MIT, declared as `PORT_LICENSE_stbvorbis` in the
  Makefile and in `LICENSE`.

## How it is built

`userland/libs/media/usnd_ogg.c` (SaunaOS's, MIT) includes `stb_vorbis.c` and
wraps it as usnd's Ogg Vorbis codec row, so it is compiled into libmedia only
and reaches a program through `/lib/libmedia.so`. Anything that plays a file
through `media/usnd.h` plays `.ogg` with it -- first among them a CD's music
kept as Ogg tracks beside its `.cue` (`userland/utils/w16/cdrom16.c`).

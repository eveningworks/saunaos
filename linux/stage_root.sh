#!/bin/bash
# linux/stage_root.sh ROOT ELF... -- lays out a SaunaOS root for the Linux
# build (linux/linux.mk): each ELF in ROOT/bin by its name, and the data its
# programs read, from the same data/ files the disk image is seeded from.
# Files it does not write are left alone: a root holds a person's settings.
set -e
root=$1; shift
mkdir -p "$root"/{bin,etc/settings.d,etc/themes,var/tmp,media} \
         "$root"/usr/share/{fonts/strikes,fonts/fallback,settings,themes,sounds,icons,w16/dos}
for elf in "$@"; do install -m 755 "$elf" "$root/bin/$(basename "$elf" .elf)"; done
cp -u data/fonts/*.ttf data/fonts/LICENSE-*.txt "$root/usr/share/fonts/"
cp -u data/fonts/strikes/*.ttf "$root/usr/share/fonts/strikes/"
cp -u data/fonts/fallback/* "$root/usr/share/fonts/fallback/"
cp -u data/usr/share/settings/*.conf "$root/usr/share/settings/"
cp -u data/usr/share/themes/*.theme "$root/usr/share/themes/"
cp -u data/usr/share/sounds/* "$root/usr/share/sounds/"
cp -u linux/etc/settings.d/*.conf "$root/etc/settings.d/"
cp -u data/etc/timezones "$root/etc/"
cp -u data/icons/*.qoi "$root/usr/share/icons/"
# The keyboard layouts, from the host's xkeyboard-config as the image's are.
if command -v xkbcli >/dev/null 2>&1; then
    mkdir -p "$root/usr/share/kbs" "$root/usr/share/licenses"
    python3 tools/gen/gen_kbs.py --all --write --out "$root/usr/share/kbs" >/dev/null
    cp -u data/licenses/xkeyboard-config.txt "$root/usr/share/licenses/"
else
    echo "linux: xkbcli not found -- the US keyboard layout only"
fi
# w16's sample programs, assembled here as the image's are (the Makefile's
# seeding rule), side by side: a hundred small assemblies.
samples=userland/utils/w16/samples
for s in $samples/*.asm; do
    ext=exe; grep -Eq '^[[:space:]]*;w16:[[:space:]]*library([[:space:]]|$)' "$s" && ext=dll
    printf '%s\0' "python3 tools/gen/gen_ne.py $s -o $root/usr/share/w16/$(basename "$s" .asm).$ext"
done | xargs -0 -P "$(nproc)" -I{} bash -c '{}'
for s in $samples/dos/*.asm; do
    ext=com
    for kind in exe iso img; do
        if grep -Eq "^[[:space:]]*;dos:[[:space:]]*$kind([[:space:]]|\$)" "$s"; then ext=$kind; fi
    done
    nasm -f bin -i $samples/dos/ "$s" -o "$root/usr/share/w16/dos/$(basename "$s" .asm).$ext"
done
# The sample music CD's sheet and tracks, beside musicdisc.iso.
cp -u $samples/dos/musicdisc.cue "$root/usr/share/w16/dos/"
cp -u data/tests/sine440.wav "$root/usr/share/w16/dos/musicdisc-2.wav"
cp -u data/usr/share/music/first-boot.mp3 "$root/usr/share/w16/dos/musicdisc-3.mp3"

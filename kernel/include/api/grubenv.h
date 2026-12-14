#ifndef GRUBENV_H
#define GRUBENV_H

// GRUB's environment block and its boot menu, as TEXT -- no file I/O, so
// one implementation serves the kernel shell's `rescue reboot previous`
// and ring 3's base/ubootmenu.c (compiled twice, as klineedit is).

#define GRUBENV_SIZE 1024
#define GRUBENV_HEAD "# GRUB Environment Block\n"

// The block `old` (its text, NUL-terminated, or NULL for none) with
// `name` set to `value` -- or removed when `value` is NULL -- into `out`,
// exactly GRUBENV_SIZE bytes padded with '#' as GRUB writes it. Every
// other variable is kept: the block is GRUB's too. 0, or -1 when it would
// not fit or `value` holds what GRUB escapes ('\n', '\\').
int grubenv_set(char *out, const char *old, const char *name, const char *value);

// The title of the first `menuentry` in grub.cfg text `cfg` whose body
// holds `word` (`kernel=previous` names the rescue entry, whatever it is
// called). 1 with `title` filled, 0 when no entry holds it or the title
// does not fit `cap`. A TOP-LEVEL entry only: one inside a `submenu`
// needs GRUB's "Submenu>Title" path, which this does not build -- the
// repo's grub.cfg has no submenu.
int grubenv_entry_with(const char *cfg, const char *word, char *title, int cap);

#endif

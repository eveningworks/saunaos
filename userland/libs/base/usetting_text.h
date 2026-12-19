#ifndef ULIB_USETTING_TEXT_H
#define ULIB_USETTING_TEXT_H

#include <stdint.h>

// The human-facing text for a setting: its description, and a display
// name per choice. Read from its section of its namespace's file --
// base/usetting_decl.h says where those are and how the two layers merge.
//
// **THE KEYS ONLY -- THE READER IS base/usetting_schema.h.** This was
// api/setting_text.h, and ring 0 read these files to fill a reply's
// description, widget and choice labels. It does not any more: the
// kernel's registry says what a setting IS, and everything about how it
// READS is ring 3's, which is where the settings UI lives and where the
// declared settings' text was already being parsed. One parser for the
// text instead of two that could disagree.
//
// WHY A FILE AND NOT A STRING IN struct setting. `label` is compiled in
// because a setting without one cannot be presented at all; prose is
// different -- it is the part somebody rewords, and eventually
// translates, and neither should need a kernel rebuild. It is also the
// part that can be MISSING without breaking anything, which is what
// makes a file safe here.
//
//   /usr/share/settings/system.conf
//     [mouse.speed]
//     Description=How far the pointer moves for a given hand movement
//     Choice.slow=Slow
//     Choice.normal=Normal
//     Choice.veryfast=Very fast
//
// THE LABEL IS THE FLOOR. A missing section, or a malformed line in one,
// costs that setting its extra text and nothing else: no description is
// shown and choices display as their raw values. A machine with no
// declaration files still has a usable settings UI for the kernel's own.

// The keys a text file may carry:
//   Description=<one line>
//   Widget=auto | radio | dropdown | slider | gallery
//   Preview=<painter>   -- with gallery: what each card's picture shows
//                          (System Settings: `cursor`)
//   Applies=now | reboot
//   Advanced=1 | 0
//   Hidden=1           -- listed by no UI (SETTING_ABI_SF_HIDDEN)
//   Order=<integer, lower first>
//   Sort=label         -- list the choices alphabetically by display name
//                         (an unordered set, like keyboard layouts);
//                         SETTING_ABI_SF_SORTED, applied by base/usetting.c
//   Choice.<value>=<display name>
//
// A PAGE (a category's group) has its own section in pages.conf, named
// `group.<category>.<group>`, carrying `Label` and `Description`, because
// the text belongs to the group rather than to any setting in it --
// putting it on each setting would mean four copies of one string.
//
// A `category.<category>` or `group.<category>.<group>` section may also
// carry `Debug=1`: a page of kernel knobs or diagnostics, which a UI
// lists only when asked to.
#define SETTING_TEXT_KEY_DESC   "Description"
#define SETTING_TEXT_KEY_WIDGET "Widget"
#define SETTING_TEXT_KEY_APPLIES  "Applies"
#define SETTING_TEXT_KEY_ADVANCED "Advanced"
#define SETTING_TEXT_KEY_HIDDEN   "Hidden"
#define SETTING_TEXT_KEY_ORDER    "Order"
#define SETTING_TEXT_KEY_PREVIEW  "Preview"
#define SETTING_TEXT_KEY_COLOUR   "Colour."   // + a choice's value: Widget=colours' dot
#define SETTING_TEXT_KEY_SECTION  "Section"   // System Settings' card groups
#define SETTING_TEXT_KEY_SORT     "Sort"
#define SETTING_TEXT_KEY_LABEL    "Label"
#define SETTING_TEXT_KEY_DEBUG    "Debug"
#define SETTING_TEXT_CHOICE_PREFIX "Choice."
#define SETTING_TEXT_GROUP_PREFIX  "group."

#endif

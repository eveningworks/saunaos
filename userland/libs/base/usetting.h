#ifndef ULIB_USETTING_H
#define ULIB_USETTING_H

#include <stddef.h>
#include <stdint.h>
#include "setting_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

// One setting, by qualified name, for a ring-3 program: the GET and SET
// halves of `SYS_SETTING` with the message built here rather than in
// every caller.
//
// Seven programs carried their own copy of the same twelve lines -- a
// zeroed `struct setting_msg`, an op, two string copies, a syscall --
// and they disagreed about what a successful SET was: one demanded
// SETTING_SAVED, the rest accepted anything but SETTING_INVALID. Both
// are legitimate (a slider wants the LIVE change, a preference wants
// the persisted one), so usetting_set() returns the registry's own
// three-way answer and the caller states which it needs.
//
// ENUMERATION GOES THROUGH usetting_dispatch(), which is the MERGED
// registry: the kernel's settings (SYS_SETTING) and the ones declared
// by schema files in /usr/share/settings (base/usetting_schema.h), presented
// as one list in one message shape.
//
// It exists because the merge has to happen in exactly one place. With
// half the machine's settings owned by ring 3, a client calling
// sys_setting() directly sees only the kernel half -- and two clients
// each merging for themselves is the second source of truth this
// registry was built to remove. So System Settings and `config` call
// this instead, and neither had to change in any other way.
//
// SAME RETURN CONVENTION AS THE SYSCALL: 0 is success, non-zero is a
// bad op or an out-of-range index. That is what makes the substitution
// mechanical at ~30 call sites.

// Reads `name` into `out`. Returns 1 on success, 0 if the setting does
// not exist or the syscall failed; `out` is "" then.
int usetting_get(const char *name, char *out, size_t cap);

// Reads `name` as a non-negative decimal. Returns 1 and sets *out, or
// returns 0 (missing, unreadable, or not a number) and leaves *out.
int usetting_get_int(const char *name, int *out);

// Writes `value` to `name`. Returns the registry's `enum setting_result`
// (SETTING_INVALID / SETTING_SAVED / SETTING_UNSAVED), or -1 when the
// syscall itself failed -- an unknown name, or no registry.
//
// `> 0` means the change is LIVE; `== SETTING_SAVED` means it also
// reached /etc. A caller that reports success must pick one, since
// SETTING_UNSAVED is "applied, and gone at the next boot".
int usetting_set(const char *name, const char *value);

// Says "a setting changed" when none did but what one NAMES did -- the theme
// in use saved again. Setting a value to what it is announces nothing.
void usetting_touch(void);

// Every kernel setting's value, read now (a getter may read its file) into
// the snapshot a thread trusting the config cache is answered from
// (base/uconf.h's uconf_trust_cache()). For the thread that refreshes that
// cache. The count, or -1.
int usetting_kernel_prefetch(void);

// usetting_set() with a decimal.
int usetting_set_int(const char *name, int value);

// The INFO record for `name` -- the one op that carries the range, the
// unit and the `unavailable` sentence beside the value -- and its index,
// which is what SETTING_OP_CHOICE then takes; -1 when no setting has
// that qualified name. `out` is left zeroed on failure. BY NAME, NOT A
// WALK: a declared setting's index comes from the cached listing, and a
// kernel one is looked for among the kernel's own only after a GET says
// it exists -- a walk of the merged registry read every declaration
// file, and made `config set` thousands of syscalls.
int usetting_find(const char *name, struct setting_msg *out);

// The same INFO record WITHOUT its index, for a caller that only reads
// it (`config set`): a declared setting costs one file, where an index
// needs every declaration listed first. 0, or -1 for no such setting.
int usetting_info(const char *name, struct setting_msg *out);

// The merged registry by NAME only, in index order -- the kernel's raw
// INFO and the declarations' file names, no description or value read
// -- for a caller matching names across all of it (`config`'s bare
// names). `each` gets the merged index, namespace and name, and stops
// the walk by returning nonzero. -1 when the registry is down.
int usetting_each_name(int (*each)(int index, const char *ns, const char *name, void *ctx),
                       void *ctx);

// Whether any setting is named under `branch` ("desktop.transparency"
// has children) -- from the kernel's names and the declaration files'
// section names (each file indexed once a process, base/usetting_decl.h;
// the walk copies every section). A YES MAY BE A DESCRIPTION
// rather than a declaration, so a caller takes yes as "walk properly" and
// no as final.
int usetting_has_under(const char *branch);

// An enum's choices, values and labels, in the order every front end
// lists them (Sort=label applied), and which one is current, in two
// arrays sized to them (`*value`, `*label`: the caller frees both).
// Returns how many, or -1 for no such setting or out of memory (both
// NULL). `*current` is -1 when the value is none of them. For a wizard
// or a popup offering one setting's choices without System Settings'
// slot table.
int usetting_choices(const char *name, char (**value)[SETTING_ABI_VALUE_MAX],
                     char (**label)[SETTING_ABI_LABEL_MAX], int *current);

// Serves one setting_msg against the merged registry. `struct
// setting_msg` and `enum setting_op` are the ABI's (abi/setting_abi.h);
// everything a client could ask the kernel it may ask here.
//
// THE INDEX SPACE IS KERNEL FIRST, THEN SCHEMA. Registration order
// within the kernel half, directory order within the other -- so an
// index is usable as a row number for as long as nothing reloads,
// which is the contract the kernel's own index already carried.
int usetting_dispatch(struct setting_msg *m);

// --- a person's kernel settings (users D3c, docs/design/users-design.md) -------
//
// The kernel's pointer, keyboard and font settings are a person's
// (SETTING_ABI_SF_PERSON): a SET or UNSET of one here, by a process with
// a person's layer (base/uconf.h), applies it for the session and keeps it
// in the person's `~/.config/<file>`; /etc keeps the machine's, which the
// login screen and every other person start from. Root writes /etc.

// Applies every kernel setting the person's files hold -- what a sign-in
// does (the desktop's compositor, /bin/login). Returns how many; a value
// the kernel refuses is said on stderr and the machine's kept. init puts
// the machine's back when the session ends (SETTING_OP_REVERT).
int usetting_session_apply(void);

// --- the machine's settings (users D3b, docs/design/users-design.md) ----------
//
// A setting that is neither a person's (SETTING_ABI_SF_PERSON) nor the
// seat's for a process at the machine is root's to change: a SET or UNSET
// of it from anyone else fails with EACCES, here and in the kernel alike,
// and goes to privd instead. 1 if the CALLER must ask for `info`'s.
int usetting_needs_admin(const struct setting_msg *info);
// The same from an INFO record's `sflags` alone.
int usetting_needs_admin_flags(uint32_t sflags);

// `value` as a person reads it: an enum's choice name, an int with its
// unit, else the value itself. Into `out`, always terminated.
void usetting_value_label(const char *name, const char *value, char *out, size_t cap);

// One change for usetting_apply_admin(): `value` NULL puts back the default.
struct usetting_change {
    const char *name;
    const char *value;
};
// Asks privd to make all `n` changes as root, after an administrator
// prompt that lists them (UPRIV_ACT_SETTINGS) -- one per UPRIV_PROMPT_ROWS
// changes. 0, or -1 with errno as upriv_action() sets it (ECANCELED: the
// person said no; EINVAL: privd refused a value -- the ones before it are
// applied). Blocks until the person answers.
int usetting_apply_admin(const struct usetting_change *c, int n);

// WHERE A CATEGORY AND A PAGE SIT IN A SETTINGS SIDEBAR -- the `Order=`
// of pages.conf's `[category.<Category>]` and of
// `[group.<Category>.<Group>]`. Lower first; 0 when no section says.
//
// **THE ORDER IS DATA BECAUSE IT WAS AN ACCIDENT BEFORE.** The sidebar
// was built in first-seen order, which was the kernel's boot sequence --
// so moving a setting between files, or out of the kernel entirely,
// silently rearranged a list people navigate by muscle memory. KDE and
// GNOME both give a panel an explicit weight for this reason; a
// registration order is not a design.
//
// It is answered HERE rather than by the kernel: these files are
// presentation for whatever draws the settings, and ring 0 has no stake
// in what order they appear. The page's LABEL still comes from
// SETTING_OP_GROUP_TEXT, which predates the split.
int usetting_category_order(const char *category);
int usetting_group_order(const char *category, const char *group);

// WHETHER A PAGE IS A DEBUGGING ONE -- `Debug=1` in its category's file
// or its own. System Settings hides those until "Kernel and debugging
// settings" is ticked (Android's Developer options). 0 when no file says.
int usetting_page_debug(const char *category, const char *group);

#ifdef __cplusplus
}
#endif

#endif // ULIB_USETTING_H

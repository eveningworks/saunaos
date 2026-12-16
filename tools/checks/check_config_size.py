#!/usr/bin/env python3
"""No shipped config file may exceed the sanity bound; no descriptor text its ABI field.

WHY THIS EXISTS
---------------
A `name=value` document is read WHOLE, at its own size, up to
`ETC_CONFIG_FILE_MAX` (api/etc_config.h) -- a SANITY BOUND, a megabyte,
not a buffer. A file over it is REFUSED rather than read short, and what
the machine then reports is the consequence rather than the cause --

    init: /etc/services.d/dhcp is ... bytes, over the ... a config file may be
    init: dhcp has no Exec=, will not start it

The bound was once a 4 KiB buffer, and a long comment on a service
descriptor tripped it (`ETC_CONFIG_BUF_MAX`, before files were read at
their own size). **Comments count**: the bound holds the file, not the
settings. Nothing shipped is anywhere near a megabyte; this keeps it so.

WHAT IT CHECKS
--------------
Every tracked file under `data/etc/` and `data/usr/share/services/`
against ETC_CONFIG_FILE_MAX, read from the header rather than repeated
here -- a limit copied into a checker is a limit that drifts from the
code it checks.

IT ALSO CHECKS A SETTING DESCRIPTOR'S TEXT against the ABI's own caps.
`Description=` and `Label=` cross the setting ABI in fixed-size fields
(`SETTING_ABI_DESC_MAX`, `SETTING_ABI_LABEL_MAX`), and a longer one is
`k_strlcpy`'d -- TRUNCATED MID-WORD, silently, with the file itself
still small enough to pass every other check here. That shipped: a
group description ended "...which is a s" on the page it introduced,
and only a person looking at the window could tell.

WHAT IT DOES NOT CHECK, said plainly: files written at RUNTIME.
`/etc/resolv.conf`, `/etc/desktop.conf` and the settings files grow as
the system uses them, and nothing here can see that. A load or a
rewrite of one over the bound refuses rather than truncating
(etc_config.h), and says so in the log once.
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import settings_decl  # noqa: E402
HERE = toolpath.TOOLS
REPO = os.path.dirname(HERE)
HEADER = os.path.join(REPO, "kernel/include/api/etc_config.h")
SETTING_ABI = os.path.join(REPO, "kernel/include/abi/setting_abi.h")
# The SCREENSAVER DESCRIPTORS have their own caps, in the library that
# parses them rather than in the settings ABI -- they are not settings.
USAVER_H = os.path.join(REPO, "userland/libs/base/usaver.h")
DIRS = ("data/etc", "data/usr/share/services", "data/usr/share/settings")

# The descriptor keys that cross the ABI, and the constant bounding each.
# Read from the header rather than repeated here, same rule as the buffer
# limit above: a limit copied into a checker drifts from the code.
TEXT_KEYS = {
    "Description": "SETTING_ABI_DESC_MAX",
    "Label": "SETTING_ABI_LABEL_MAX",
}


def abi_caps():
    """The ABI's text caps, minus one for the NUL k_strlcpy writes."""
    src = open(SETTING_ABI).read()
    caps = {}
    for key, name in TEXT_KEYS.items():
        m = re.search(r"#define\s+" + name + r"\s+(\d+)", src)
        if m:
            caps[key] = int(m.group(1)) - 1
    return caps


def saver_caps():
    """`usaver.h`'s own caps, minus one for the NUL strlcpy writes.

    Read from the header for the same reason every other limit here is:
    a number copied into a checker drifts from the code that enforces it.
    """
    if not os.path.isfile(USAVER_H):
        return {}
    src = open(USAVER_H).read()
    out = {}
    for key, name in (("Label", "USAVER_LABEL_MAX"),
                      ("Desc", "USAVER_DESC_MAX"),
                      ("Unit", "USAVER_UNIT_MAX")):
        m = re.search(r"#define\s+" + name + r"\s+(\d+)", src)
        if m:
            out[key] = int(m.group(1)) - 1
    return out


def saver_text_problems():
    """Over-long per-option text in a screensaver or EFFECT descriptor.

    Same trap as the settings one below and a different set of fields: a
    `Desc.stars=` longer than the struct's array is `strlcpy`'d, so it
    reaches System Settings truncated mid-word with the file itself far
    under every size limit here.

    **BOTH DIRECTORIES, because there are two kinds of descriptor now.**
    A window effect declares its options the same way a saver does
    (userland/libs/base/ueffect.h) and through the same struct, so it has the
    same caps -- and the day effects arrived, a 126-character
    `Desc.pieces` sailed past this check and reached the options dialog
    cut off at "...each piece is thrown fu". A checker that knows one
    producer of a format is a checker the next producer walks around.
    """
    caps = saver_caps()
    if not caps:
        return []
    out = []
    for rel in tracked("data/wm/savers") + tracked("data/wm/effects"):
        path = os.path.join(REPO, rel)
        if not os.path.isfile(path) or rel.endswith(".md"):
            continue
        for line in open(path, encoding="utf-8", errors="replace"):
            line = line.rstrip("\n")
            if "=" not in line or line.lstrip().startswith("#"):
                continue
            key, _, value = line.partition("=")
            # `Label.colour` -> `Label`; the per-option keys are the only
            # ones with a suffix, and `Options=` has none.
            cap = caps.get(key.strip().split(".", 1)[0])
            if cap is not None and len(value.encode("utf-8")) > cap:
                out.append((rel, key.strip(), len(value.encode("utf-8")), cap, value))
    return out


def descriptor_text_problems(caps):
    """Over-long Description=/Label= lines in every settings declaration."""
    out = []
    for stem in settings_decl.stems():
        rel = os.path.relpath(settings_decl.path(stem), REPO)
        for sec, keys in settings_decl.load(stem).items():
            for key, value in keys.items():
                cap = caps.get(key)
                if cap is not None and len(value.encode("utf-8")) > cap:
                    out.append((f"{rel} [{sec}]", key, len(value.encode("utf-8")), cap, value))
    return out


def descriptor_name_problems():
    """A setting whose `<namespace>.<name>` overflows the ABI, or a section
    header the parser would not read as one.

    The name crosses the setting ABI in fixed fields too
    (SETTING_ABI_NS_MAX, SETTING_ABI_NAME_MAX), and an over-long one fails
    quietly: the declaration still shows, but its text never matches it,
    so its page row arrives with no label, choices or Widget= -- as
    `desktop.transparency.window.opacity` did under the old 24-byte cap,
    a bare dropdown of raw numbers sorted first on its page. A header of
    ETC_CONFIG_SECTION_MAX or more is worse: it is not a header, so its
    keys silently join the section above it.
    """
    src = open(SETTING_ABI).read()
    caps = {}
    for key in ("SETTING_ABI_NS_MAX", "SETTING_ABI_NAME_MAX"):
        m = re.search(r"#define\s+" + key + r"\s+(\d+)", src)
        if m:
            caps[key] = int(m.group(1)) - 1
    if len(caps) != 2:
        return []
    out = []
    for stem in settings_decl.stems():
        rel = os.path.relpath(settings_decl.path(stem), REPO)
        with open(settings_decl.path(stem), encoding="utf-8", errors="replace") as f:
            for raw in f:
                line = raw.split("#", 1)[0].strip()
                if line.startswith("[") and line.endswith("]"):
                    name = line[1:-1].strip()
                    if not name or len(name) >= settings_decl.SECTION_MAX:
                        out.append((rel, None, line, 0, settings_decl.SECTION_MAX - 1))
        if stem == settings_decl.PAGES:
            continue
        for name in settings_decl.load(stem):
            if len(stem) > caps["SETTING_ABI_NS_MAX"] or len(name) > caps["SETTING_ABI_NAME_MAX"]:
                out.append((rel, stem, name, caps["SETTING_ABI_NS_MAX"],
                            caps["SETTING_ABI_NAME_MAX"]))
    return out


def limit():
    """ETC_CONFIG_FILE_MAX: a number, or a product like `(1024u * 1024u)`.

    A file of exactly the bound is read, so it is the largest size allowed.
    """
    src = open(HEADER).read()
    m = re.search(r"#define\s+ETC_CONFIG_FILE_MAX\s+([^\n/]+)", src)
    expr = re.sub(r"(\d+)[uUlL]+", r"\1", m.group(1)).strip() if m else ""
    if not expr or not re.fullmatch(r"[\d\s*()]+", expr):
        sys.exit("check_config_size: ETC_CONFIG_FILE_MAX not found (or not a "
                 "plain product) in kernel/include/api/etc_config.h")
    return eval(expr, {"__builtins__": {}})


def tracked(d):
    full = os.path.join(REPO, d)
    if not os.path.isdir(full):
        return []
    r = subprocess.run(["git", "ls-files", d], cwd=REPO,
                       capture_output=True, text=True)
    return [p for p in r.stdout.split() if p]


def main():
    cap = limit()
    bad, seen = [], 0
    for d in DIRS:
        for rel in tracked(d):
            path = os.path.join(REPO, rel)
            if not os.path.isfile(path) or rel.endswith(".md"):
                continue
            seen += 1
            n = os.path.getsize(path)
            if n > cap:
                bad.append((rel, n))

    caps = abi_caps()
    long_text = descriptor_text_problems(caps) if caps else []
    long_text += saver_text_problems()
    for rel, key, n, lim, value in long_text:
        print(f"  {rel}: {key} is {n} bytes, over the {lim}-byte ABI field "
              f"-- it would be TRUNCATED MID-WORD in System Settings, at "
              f"...{value[:lim][-14:]!r}")

    long_names = descriptor_name_problems()
    for rel, ns, name, ns_cap, name_cap in long_names:
        if ns is None:
            print(f"  {rel}: header {name} is not one the parser reads (empty, or "
                  f"over {name_cap} bytes) -- its keys would silently join the "
                  f"section above it")
            continue
        print(f"  {rel}: '{ns}' / '{name}' is {len(ns)} / {len(name)} bytes, over the "
              f"{ns_cap} / {name_cap}-byte ABI fields -- its text would never reach "
              f"the setting")

    for rel, n in bad:
        print(f"  {rel} is {n} bytes, over the {cap}-byte config sanity bound "
              f"-- it would be REFUSED whole, and the machine would report "
              f"its missing keys rather than the size")
    if bad or long_text or long_names:
        if long_names:
            print(f"check_config_size: FAIL -- {len(long_names)} setting name(s) "
                  f"over the ABI or section cap. Shorten the section's name.")
        if bad:
            print(f"check_config_size: FAIL -- {len(bad)} of {seen} file(s) "
                  f"too large. Move the prose to docs/commands/; the "
                  f"descriptor is configuration.")
        if long_text:
            print(f"check_config_size: FAIL -- {len(long_text)} descriptor "
                  f"field(s) over the ABI cap. A System Settings description "
                  f"is one short line, not a paragraph.")
        return 1
    print(f"check_config_size: ok -- {seen} config file(s), all within "
          f"{cap} bytes; descriptor text within the ABI and usaver caps")
    return 0


if __name__ == "__main__":
    sys.exit(main())

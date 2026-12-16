"""The settings declarations as the tree ships them, for the tools.

`data/usr/share/settings/<ns>.conf` holds one `[section]` per setting --
`desktop.conf`'s `[icon_size]` is `desktop.icon_size` -- and `pages.conf`
the categories' and pages' own (`[category.Display]`,
`[group.Display.Screen]`). The guest reads them through
`userland/libs/base/usetting_decl.c`; this reads them the same way
`kernel/lib/etc_config.c` parses: `#` starts a comment anywhere, keys and
values are trimmed, the FIRST of a repeated key wins, a repeated header is
one section, and a header that is empty or 64 characters or longer is no
header at all.
"""
import os

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DIR = "data/usr/share/settings"
PAGES = "pages"
SECTION_MAX = 64   # ETC_CONFIG_SECTION_MAX


def parse(text):
    """{section: {key: value}} of one file; top-level keys under ""."""
    out = {"": {}}
    cur = ""
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if len(line) >= 2 and line[0] == "[" and line[-1] == "]":
            name = line[1:-1].strip()
            if name and len(name) < SECTION_MAX:
                cur = name
                out.setdefault(cur, {})
                continue
        if "=" not in line:
            continue
        key, _, value = line.partition("=")
        key, value = key.strip(), value.strip()
        if key:
            out[cur].setdefault(key, value)
    return out


def path(stem, root=REPO):
    return os.path.join(root, DIR, stem + ".conf")


def load(stem, root=REPO):
    """{section: {key: value}} of `<stem>.conf`; {} when there is none."""
    p = path(stem, root)
    if not os.path.isfile(p):
        return {}
    with open(p, encoding="utf-8", errors="replace") as f:
        secs = parse(f.read())
    secs.pop("", None)
    return secs


def stems(root=REPO):
    d = os.path.join(root, DIR)
    if not os.path.isdir(d):
        return []
    return sorted(n[:-5] for n in os.listdir(d) if n.endswith(".conf"))


def settings(root=REPO):
    """{"<ns>.<name>": {key: value}} for every setting, pages.conf left out."""
    out = {}
    for stem in stems(root):
        if stem == PAGES:
            continue
        for sec, keys in load(stem, root).items():
            out[f"{stem}.{sec}"] = keys
    return out

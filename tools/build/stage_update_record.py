#!/usr/bin/env python3
"""Stage /var/lib/update/installed, so a new machine knows which of its /etc files are untouched.

    python3 tools/build/stage_update_record.py seed/sync

System Update replaces an /etc or /home file only while it is what was
last shipped, and reads that from the manifest it last applied
(userland/common/upd.c, conffile_change()). A machine fresh from an image
had applied none, so its first update kept EVERY such file that had
changed since -- and recorded the new build's checksums, so it kept them
for good -- and put back each service `service disable` had removed.

Only the conffile lines, and no commit or date: those are read from the
program itself when the record has none, and the bytes then change only
when one of the files does. The Makefile's `seed` runs this after
everything that writes to /etc or /home.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
import update_server  # noqa: E402

RECORD = "var/lib/update/installed"   # upd.h's UPD_INSTALLED_PATH


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("staging", help="the seeded tree (seed/sync)")
    args = ap.parse_args()
    text = update_server.Manifest(args.staging, kernel=False).conffiles()
    if not text:
        print(f"stage_update_record: no /etc files in {args.staging}", file=sys.stderr)
        return 1
    out = os.path.join(args.staging, RECORD)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w") as fh:
        fh.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())

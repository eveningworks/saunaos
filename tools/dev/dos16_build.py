#!/usr/bin/env python3
"""tools/dev/dos16_build.py -- a fast dos16_check from the tree as it stands, for digging into a DOS program.

dos16_hostcheck.py builds dos16_check under ASan and UBSan at -O1 inside a
temporary folder that goes when it ends: right for a gate, ~3-4x slower
to run and gone when you want it. This builds the same sources (the
hostcheck's own list, stage_tree()) at -O2 without sanitizers, in
parallel, into a folder that stays -- the binary to run a game, Windows
3.11 or a trace against by hand (`dos16_check run`, `--vxd-trace`,
`--trace`, `--digest`; the usage is at the top of tools/w16/dos16_check.c).

    python3 tools/dev/dos16_build.py                  # build/dos16/dos16_check
    python3 tools/dev/dos16_build.py --out DIR        # elsewhere (a scratch folder)
    python3 tools/dev/dos16_build.py --sanitize       # the hostcheck's flags instead

It prints the binary's path. A scratch patch to try is an edit to the
staged copy in DIR followed by `--no-stage`, which compiles what is
there instead of copying the tree over it again.
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../lib"))
import toolpath  # noqa: E402,F401
sys.path.insert(0, os.path.join(toolpath.REPO, "tools", "hostchecks"))
import dos16_hostcheck  # noqa: E402
import hostcheck  # noqa: E402

FAST = ["-O2", "-g", "-w"]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", default=os.path.join(toolpath.REPO, "build", "dos16"),
                    help="the folder to stage and build in (default build/dos16)")
    ap.add_argument("--sanitize", action="store_true", help="dos16_hostcheck's flags: ASan, UBSan, -O1, -Werror")
    ap.add_argument("--no-stage", action="store_true",
                    help="compile the staged copy in --out as it is (a scratch edit kept)")
    args = ap.parse_args()
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    list_file, inc_file = os.path.join(out, "sources.txt"), os.path.join(out, "includes.txt")
    if args.no_stage:
        if not os.path.exists(inc_file):
            sys.exit(f"dos16_build: nothing staged in {out} -- run once without --no-stage")
        srcs = open(list_file).read().split("\n")
        includes = open(inc_file).read().split("\n")
    else:
        srcs, includes = dos16_hostcheck.stage_tree(out)
        open(list_file, "w").write("\n".join(srcs))
        open(inc_file, "w").write("\n".join(includes))
    flags = dos16_hostcheck.FLAGS if args.sanitize else FAST
    objs = hostcheck.compile_objects(os.path.join(out, "obj"), srcs, flags, includes, tool="dos16_build")
    print(hostcheck.link(out, "dos16_check", objs, flags, tool="dos16_build", libs=["m"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())

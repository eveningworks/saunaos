#!/usr/bin/env bash
# tools/dev/nightly_gui.sh -- the GUI suite, once a night, on what was pushed.
#
# gui_regress.py takes ~17 minutes when every tool runs, so it does not run per
# change (CLAUDE.md, picked 2026-12-14): preflight gates each push, and this runs
# `gui_regress.py` on origin/main at 03:00 from a systemd user timer -- the shape
# of Linux's 0-day bot and Firefox's nightly runs: the suite after landing, a red
# bisected. Weeknights it skips a tool whose inputs, its kernel objects among them,
# are unchanged since it passed (tools/lib/fsdeps_cache.py); Sundays run --full,
# the net under what the cache cannot see.
#
# It builds in a worktree of its own (default ~/CodingProjects/saunaos-nightly,
# detached at origin/main), never this checkout, so an edit or a session's tests
# here are not touched; its guests lease slots from 16 up (--first-slot) for the
# same reason. Every tool's run lands in test_history.py as any run does.
#
#   tools/dev/nightly_gui.sh            # run it now (what the timer runs)
#   tools/dev/nightly_gui.sh --status   # the last night: commit, verdict, failures, logs
#   tools/dev/nightly_gui.sh --full-next  # the next run skips nothing, as Sunday's (a release)
#   tools/dev/nightly_gui.sh --install  # install and start the 03:00 timer
#   tools/dev/nightly_gui.sh --uninstall
set -u
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
TREE="${SAUNAOS_NIGHTLY_TREE:-$HOME/CodingProjects/saunaos-nightly}"
STATE="${XDG_DATA_HOME:-$HOME/.local/share}/saunaos/nightly"
UNITS="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"
KEEP_DAYS=14

case "${1:-}" in
--status)
    if [ -f "$STATE/latest.txt" ]; then cat "$STATE/latest.txt"; else echo "nightly_gui: no night recorded yet"; fi
    exit 0 ;;
--full-next)
    mkdir -p "$STATE" && touch "$STATE/full-next" && echo "nightly_gui: the next run is --full"
    exit $? ;;
--install)
    mkdir -p "$UNITS"
    for u in saunaos-nightly-gui.service saunaos-nightly-gui.timer; do
        sed "s|@REPO@|$REPO|g" "$REPO/tools/systemd/$u" > "$UNITS/$u"
    done
    systemctl --user daemon-reload && systemctl --user enable --now saunaos-nightly-gui.timer
    systemctl --user list-timers saunaos-nightly-gui.timer --no-pager
    exit $? ;;
--uninstall)
    systemctl --user disable --now saunaos-nightly-gui.timer
    rm -f "$UNITS/saunaos-nightly-gui.service" "$UNITS/saunaos-nightly-gui.timer"
    systemctl --user daemon-reload
    exit 0 ;;
"") ;;
*) sed -n '2,21p' "$0"; exit 2 ;;
esac

mkdir -p "$STATE"
day="$(date +%F)"
logs="$STATE/$day"
out="$STATE/$day.log"
note() { echo "nightly_gui: $*" | tee -a "$out"; }
: > "$out"

git -C "$REPO" fetch -q origin main || { note "fetch failed"; }
if [ ! -d "$TREE/.git" ] && [ ! -f "$TREE/.git" ]; then
    git -C "$REPO" worktree add -q --detach "$TREE" origin/main || { note "worktree add failed"; exit 1; }
fi
git -C "$TREE" checkout -q --detach origin/main || { note "checkout failed"; exit 1; }
commit="$(git -C "$TREE" log -1 --format='%h %s')"
note "testing $commit in $TREE"

result=FAILED
# The optional ports (the cross toolchain's libraries, ScummVM) are built once, by
# hand, in this checkout's gitignored toolchain/ -- borrowed, so the image under test
# carries what this checkout's does.
ports=(TOOLCHAIN="$REPO/toolchain/local" SCUMMVM_STAGE="$REPO/toolchain/scummvm")
# seed/sync and seed/once keep what was deleted from data/ and the build (a
# retired app's binary and Start entry ran on, stale, for three nights): the seed
# step copies all of them again on every make, so wiping them rebuilds nothing.
rm -rf "$TREE/seed/sync" "$TREE/seed/once"
if (cd "$TREE" && make -s "${ports[@]}" iso >> "$out" 2>&1); then
    rm -rf "$logs"
    full=""
    if [ "$(date +%u)" = 7 ] || [ -f "$STATE/full-next" ]; then full=--full; fi
    note "gui_regress ${full:-(cached)}"
    (cd "$TREE" && python3 tools/runners/gui_regress.py $full --first-slot 16 --logs "$logs") >> "$out" 2>&1
    rc=$?
    rm -f "$STATE/full-next"    # asked for once; a failed build keeps it for the next night
    [ $rc -eq 0 ] && result=PASS
else
    note "make iso failed -- see $out"
fi

{
    echo "night $day: $result -- origin/main $commit"
    grep -E "^  FAIL |^gui_regress: (FAILED|all clear)|unexpected" "$out" | head -20
    echo "log: $out"
    echo "tool logs: $logs"
} > "$STATE/latest.txt"
cat "$STATE/latest.txt" >> "$out"

find "$STATE" -maxdepth 1 -name '20*' -mtime +$KEEP_DAYS -exec rm -rf {} + 2>/dev/null
[ "$result" = PASS ]

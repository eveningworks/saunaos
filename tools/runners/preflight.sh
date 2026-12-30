#!/usr/bin/env bash
# tools/runners/preflight.sh -- "am I safe to deliver?" in one command.
#
# Every session's delivery step is supposed to end with a clean
# `make clean && make all && make iso` + `boot_smoke_test.py` + `ktest_run.py` run
# against the FINAL state (see CLAUDE.md's "Delivering changes"
# section) -- but that's three separate commands run by hand, and it's
# easy to deliver after only re-running one of them, or after a stray
# uncommitted file got left out. This wraps all of it into a single
# pass/fail so there's one command to run on the commit before pushing
# it, not three to remember (CLAUDE.md: commit locally, then gate).
#
# What it checks, in order (stops at the first failure):
#   1. make clean && make all -- full rebuild from scratch, no stale .o
#      files hiding a real error.
#   2. make iso -- confirms the ISO actually assembles.
#   2a, 2c, 2d and 2e run SIDE BY SIDE (the host lane: no guest is up yet);
#   2b and 2f after them.
#   2a. make all NOGPL=1 into build/nogpl -- a build with no GPL code in
#       it, failing if ANY object was compiled from a GPL-only port
#       (the Makefile's PORT_LICENSE_* block says which). "It builds" is
#       not the claim; "nothing GPL went into it" is.
#   2b. tools/runners/checks.py -- every static rule in tools/checks/, among
#       them check_deps.py, which confirms every build directory's .d files
#       are actually reaching make. A clean build hides this entirely
#       (nothing is stale when everything was just compiled), which is
#       exactly why it went unnoticed for a directory move; the check
#       is cheap and structural, so it runs here rather than nowhere.
#   2c. tools/runners/hostchecks.py --gate -- the host checks whose RUNNER
#       header says `gate`, in parallel.
#   2d. every tools/tests/gate/ test that boots nothing, found by folder
#       -- bar one whose RUNNER header says `quiet` (2f).
#   2e. test_history.py and flake_retry.py --selftest, and genttf.py
#       --check (the generated font header matches its generator).
#   2f. each `quiet` gate test ALONE, after the lane: its timing margins
#       are too tight to share the machine.
#   3. 3a and 3c on four guests SIDE BY SIDE, each on its own disk copy, then 3b alone:
#   3a. tools/tests/gate/boot_smoke_test.py -- confirms the built ISO boots cleanly.
#   3b. tools/tests/gate/ktest_run.py -- runs the in-kernel test suite and fails
#       the whole preflight if any test failed. "Does it boot" and
#       "does it work" are different questions; this asks the second.
#       It runs ONCE more only when every failure is a flake
#       docs/roadmap/test-flakes.md registers for a retry, and says so.
#   3c. tools/tests/gate/usertest_run.py, in three shards dealt by each test's measured
#       time (one plan for all three) -- the same question one ring out. The
#       KTESTs run INSIDE the kernel and so cannot tell whether a
#       /tests binary still links, loads and passes its own checks;
#       that gap is what libc_test was written into, and without this
#       step it would have been run once by hand and never again.
#   4. git status --short -- just informational: lists what's dirty so
#      you can eyeball it against the file list you are about to report.
#   5. background wait loops -- also informational. A backgrounded poll
#      on an artifact that never appears (`until [ -s out.log ]`) cannot
#      exit, and nothing else in a session ever mentions it again.
#
# The closing message warns if `git config user.name` is unset, since a
# commit would then either fail or carry the wrong identity -- this repo
# commits as `SaunaOS <noreply@saunaos.local>` on purpose (see
# docs/decisions.md's history-scrub entry).
#
# Usage:
#   tools/runners/preflight.sh              # full check
#   tools/runners/preflight.sh --skip-clean # skip `make clean` (faster re-check
#                                    # after preflight already passed
#                                    # once and only docs changed since)
#   tools/runners/preflight.sh --head       # the commit alone, without what is uncommitted here
#   tools/runners/preflight.sh --in-place   # here, locking this checkout, not in a copy of it
#
# Exit code 0 = safe to deliver. Exit code 1 = stop, something's wrong
# -- read the last command's output above the FAIL line.

set -uo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# GUARDED, because `set -e` is deliberately not in effect here (this is
# `set -uo pipefail`, so each step's status is checked by hand). An
# unguarded cd that failed would run the whole gate -- make clean
# included -- in whatever directory the caller happened to be in.
cd "$repo_root" || { echo "preflight: cannot cd to $repo_root" >&2; exit 1; }

skip_clean=0
in_place=0
for arg in "$@"; do
  case "$arg" in
    --skip-clean) skip_clean=1 ;;
    --in-place) in_place=1 ;;
    --head) ;;   # the copy's business: tools/lib/snapshot.py
    *) echo "preflight: unknown argument '$arg'" >&2; exit 1 ;;
  esac
done

# IN A COPY of the checkout (tools/lib/snapshot.py), which so stays free to edit and build. A pass
# leaves that copy for `update_server.py --publish`. `exec`: a signal for this process is that one's,
# which hands it on. Run here instead, it comes back with SAUNAOS_IN_PLACE set and the suite's lock held.
if [ -z "${SAUNAOS_SNAPSHOT:-}" ] && [ -z "${SAUNAOS_PREFLIGHT_HERE:-}" ]; then
  [ "$in_place" -eq 1 ] && export SAUNAOS_IN_PLACE=1
  case " $* " in *" --head "*"--in-place"*|*"--in-place"*" --head "*) echo "preflight: --head needs a copy" >&2; exit 1 ;; esac
  SAUNAOS_PREFLIGHT_HERE=1 exec python3 tools/lib/snapshot.py run --kind gate -- bash tools/runners/preflight.sh "$@"
fi

# THE TREE THE GATE STARTS ON is what its pass covers: tools/ and docs/
# stay editable under a running test (tree_lock.py), so the tree at the
# end may hold edits nothing here ran (tools/lib/preflight_stamp.py).
tree_at_start="$(python3 tools/lib/preflight_stamp.py --tree)" ||
  echo "preflight: could not hash the tree at the start -- a PASS will record no stamp" >&2

# THE TEST LOCK (tools/lib/tree_lock.py): refuse to start under another
# test -- `make clean` would pull its build away -- then hold it for the
# whole run, so nothing rebuilds or edits the tree under this one.
python3 tools/lib/tree_lock.py || exit 1
exec 9>"$repo_root/.test-lock"
flock -s 9
mkdir -p "$repo_root/.test-lock.d" && echo "preflight.sh $*" > "$repo_root/.test-lock.d/$$"
export SAUNAOS_TEST_LOCK_HELD=$$

# THE LOCAL TEST HISTORY (tools/lib/test_history.py): this run's output is
# kept and recorded at exit, and every tool it runs names it as parent.
# The original stdout/stderr are saved on 3 and 4 so the exit trap can
# close the pipe into tee -- tee has the log until it has seen EOF.
pf_args="$*"
pf_start=$(date +%s)
pf_reason=""
pf_summary=""
pf_id="$(date +%Y%m%d-%H%M%S)-preflight-$$"
export SAUNAOS_TEST_HISTORY_PARENT="$pf_id"
pf_log="$(mktemp "${TMPDIR:-/tmp}/preflight.$$.XXXXXX")"
exec 3>&1 4>&2
exec > >(tee -a "$pf_log") 2>&1
pf_tee=$!
guests=""
pf_exit() {
  local rc=$?
  # Interrupted while its guests ran: they and their disk copies go too, or they keep slots 2-4,
  # ktest's port and two images' worth of /tmp. SIGINT, not SIGTERM: each tool stops its own QEMU
  # in a `finally`, which Python runs for a KeyboardInterrupt and not for a TERM.
  for p in ${pid_smoke:-} ${pid_user0:-} ${pid_user1:-} ${pid_user2:-}; do
    kill -INT "$p" 2>/dev/null && wait "$p" 2>/dev/null
  done
  # The host lane's jobs ignore SIGINT (background jobs of a non-interactive shell): each one's
  # children first, then the job, or a NOGPL build keeps writing build/nogpl after the gate has gone.
  for p in ${lane_pids[@]+"${lane_pids[@]}"}; do
    pkill -TERM -P "$p" 2>/dev/null; kill -TERM "$p" 2>/dev/null
  done
  [ -n "${lane:-}" ] && rm -rf "$lane"
  # A failed run's last step: timed too, and the table shown.
  if [ -n "${pf_step:-}" ] && [ "$pf_step" != "done" ]; then
    pf_times+="$(printf '%5ds  %s' $((SECONDS - pf_t)) "$pf_step")"$'\n'
    printf '%s' "$pf_times" | sed 's/^/preflight:   /'
  fi
  [ -n "$guests" ] && rm -rf "$guests"
  rm -f "$repo_root/.test-lock.d/$$"
  exec 1>&3 2>&4
  wait "$pf_tee" 2>/dev/null
  # Each step's time goes into the record too ("   45s  make iso" -> --timing 45=make iso), so
  # `test_history.py --times preflight` can say what took longer than it used to.
  local timing_args=() l secs part
  while IFS= read -r l; do
    [ -n "$l" ] || continue
    secs=${l%%s *}; secs=${secs// /}
    part=${l#*s  }; part=${part%% (*}; part="${part#"${part%%[![:space:]]*}"}"
    timing_args+=(--timing "$secs=$part")
  done <<< "${pf_times:-}"
  SAUNAOS_TEST_HISTORY_PARENT="" python3 tools/lib/test_history.py record --id "$pf_id" \
    --tool preflight --rc "$rc" --duration "$(( $(date +%s) - pf_start ))" "${timing_args[@]}" \
    --argv="$pf_args" --log "$pf_log" ${pf_reason:+--failure "$pf_reason"} ${pf_summary:+--summary "$pf_summary"}
  rm -f "$pf_log"
  if [ "$rc" = 0 ]; then                     # what took longer than usual, said every run
    python3 tools/lib/test_history.py --times preflight
    python3 tools/lib/test_history.py --times ktest_run
  fi
}
trap pf_exit EXIT
# A signal is an exit too, so the trap above still runs (bash runs it on SIGTERM only if told).
trap 'exit 130' INT
trap 'exit 143' TERM

# Each step's time, said when the next begins and as a table at the end: where the gate's minutes go.
pf_t0=$SECONDS; pf_step=""; pf_times=""
step() {
  # A step that runs ALONE wants the machine quiet too: tools/dev/test_build.py waits while this is there.
  case "$1" in *alone*|"ktest again"*) touch "$repo_root/.test-lock.d/quiet" ;; *) rm -f "$repo_root/.test-lock.d/quiet" ;; esac
  if [ -n "$pf_step" ]; then pf_times+="$(printf '%5ds  %s' $((SECONDS - pf_t)) "$pf_step")"$'\n'; fi
  pf_step="$1"; pf_t=$SECONDS
  echo "== $1 =="
}
fail() { pf_reason="$1"; echo "preflight: FAIL -- $1"; exit 1; }

# A VM LEFT RUNNING FAILS THIS GATE MINUTES LATER, AND NOT WHERE YOU
# LOOK. `make iso` re-seeds disk.img while a guest holds a write lock on
# it, and the first thing to actually complain is boot_smoke_test, with
# "qemu exited early (code 1)" -- which reads as the kernel failing to
# boot rather than as a leftover from the previous command. A whole
# clean-build cycle is spent getting to that wrong conclusion.
#
# Checked here rather than in iso_guard.py because this is about a
# PROCESS, not about the ISO being stale, and because the fix is one the
# person running it has to make.
# THE COMMIT IDENTITY IS PER-REPOSITORY, AND A CLONE DOES NOT CARRY IT.
#
# `git config --local user.name/email` lives in .git/config, which is
# not part of what gets cloned -- so a fresh checkout falls back to the
# GLOBAL identity, which for most people is their real name and address.
# This project scrubbed exactly that out of every prior commit with a
# history rewrite (docs/decisions.md), and nothing in git warns you
# before the first commit reintroduces it. By then it is in the history
# and only another rewrite gets it out.
#
# WHAT IS CHECKED, and why it is not the exact value: the hazard is
# "you did not decide, so your global identity leaked in". Demanding one
# specific name would also refuse anyone working on a FORK, who has
# every right to commit as themselves -- so a local identity being SET
# is the hard requirement, and this project's own convention is a note.
#
# In the gate rather than in a git hook because .git/hooks is not cloned
# either: a guard against a clone-time problem has to live somewhere
# that travels with the repository.
conv_name="SaunaOS"
conv_email="noreply@saunaos.local"
local_name="$(git config --local user.name 2>/dev/null || true)"
local_email="$(git config --local user.email 2>/dev/null || true)"
if [ -z "$local_name" ] || [ -z "$local_email" ]; then
  echo "preflight: this repository has no commit identity of its own." >&2
  echo "preflight: it is per-repository and a CLONE DOES NOT CARRY IT, so" >&2
  echo "preflight: commits here would use your GLOBAL identity:" >&2
  echo "preflight:   $(git config user.name 2>/dev/null || echo '(unset)') <$(git config user.email 2>/dev/null || echo '(unset)')>" >&2
  echo "preflight: set one deliberately -- this project's own convention is" >&2
  echo "preflight:   git config --local user.name  '$conv_name'" >&2
  echo "preflight:   git config --local user.email '$conv_email'" >&2
  echo "preflight: on a fork, your own name and address are fine; the point" >&2
  echo "preflight: is that it is a CHOICE rather than a leak." >&2
  exit 1
fi
# A Claude Code cloud session commits as Claude, which its signing key
# verifies on GitHub (docs/decisions/build.md) -- the other convention.
if { [ "$local_name" != "$conv_name" ] || [ "$local_email" != "$conv_email" ]; } &&
   { [ "$local_name" != "Claude" ] || [ "$local_email" != "noreply@anthropic.com" ]; }; then
  echo "preflight: note -- committing as $local_name <$local_email>," >&2
  echo "preflight: not this project's convention ($conv_name <$conv_email>)." >&2
fi

# A guest holding disk.img -- any vm.py slot, or a `make run` QEMU no
# pidfile records -- makes `make iso`'s re-seed fail, and the gate would
# fail several minutes from now in boot_smoke_test, looking like a boot
# failure (tools/lib/disk_guest.py).
if ! python3 tools/lib/disk_guest.py >&2; then
  echo "preflight: it holds a write lock on disk.img, which \`make iso\` re-seeds." >&2
  exit 1
fi

if [ "$skip_clean" -eq 0 ]; then
  step "make clean && make all"
  make clean >/tmp/preflight_clean.log 2>&1 || fail "make clean (see /tmp/preflight_clean.log)"
  make -j"$(nproc)" all >/tmp/preflight_build.log 2>&1 || fail "make all (see /tmp/preflight_build.log)"
  touch build/.clean-built   # what --skip-clean may go on from (tools/lib/snapshot.py)
else
  step "make all (--skip-clean: no full rebuild)"
  make all >/tmp/preflight_build.log 2>&1 || fail "make all (see /tmp/preflight_build.log)"
fi

step "make iso"
make iso >/tmp/preflight_iso.log 2>&1 || fail "make iso (see /tmp/preflight_iso.log)"

# THE HOST LANE SIDE BY SIDE: everything between the ISO and the guests that boots nothing -- the
# NOGPL build, the selftests, the font header, the gate hostchecks, tools/tests/gate/'s host tests --
# at once, each with its own output, shown in order after. No guest runs yet, so no timing-sensitive
# test feels the load. The static checks come after: check_deps.py walks every directory under
# build/, and build/nogpl must be gone first (docs/conventions/build.md, "A check runs as fast as it can").
lane=$(mktemp -d)
lane_names=()
lane_pids=()
lane_job() {                                   # name, its description, then the command
  local name="$1" what="$2"; shift 2
  lane_names+=("$name")
  echo "$what" >"$lane/$name.what"
  ( t=$SECONDS; "$@" >"$lane/$name.out" 2>&1; echo $? >"$lane/$name.rc"; echo $((SECONDS - t)) >"$lane/$name.t" ) &
  lane_pids+=($!)
}
nogpl() {
  make all NOGPL=1 BUILD=build/nogpl >/tmp/preflight_nogpl.log 2>&1 ||
    { echo "make all NOGPL=1 failed (see /tmp/preflight_nogpl.log)"; return 1; }
  for p in $(make -s gpl-only-ports); do
    leak=$(find build/nogpl -path "*/third_party/$p/*" -name '*.o' | head -3)
    [ -z "$leak" ] || { echo "NOGPL=1 compiled GPL-only port $p: $leak -- a program built from it is missing from PORT_PROGRAMS_$p"; return 1; }
  done
}
selftests() { python3 tools/lib/test_history.py --selftest && python3 tools/runners/flake_retry.py --selftest; }
step "the host lane, side by side"
lane_job nogpl "make all NOGPL=1 (nothing compiled from a GPL-only port)" nogpl
lane_job selftest "test_history.py and flake_retry.py --selftest (the local run history records, reads and prunes)" selftests
# The baked font's header is GENERATED, and regenerating it needs a font most checkouts do not have
# installed -- so a hand-edit there survives until somebody who DOES have it regenerates and silently
# reverts it. Comment-and-counts only; no font needed to run this.
lane_job genttf "genttf.py --check (the generated font header matches its generator)" python3 tools/gen/genttf.py --check
# The host checks that gate: their RUNNER says `gate`; each one's reason to be here is in its own header.
lane_job hostchecks "runners/hostchecks.py --gate (host-built code against foreign oracles)" \
  python3 tools/runners/hostchecks.py --gate
# Every tools/tests/gate/ test that boots nothing, each named by its RUNNER header -- a `quiet` one
# (tight timing margins) after the lane, alone. The three that boot run after, in their own order.
quiet_tests=()
while IFS=$'\t' read -r rel name covers quiet; do
  case "$name" in boot_smoke|ktest_run|usertest_run) continue ;; esac
  if [ "$quiet" = quiet ]; then quiet_tests+=("$rel"$'\t'"$name"$'\t'"$covers"); continue; fi
  lane_job "$name" "$name ($covers)" python3 "$rel"
done < <(python3 tools/lib/runner_meta.py --folder tests/gate)
wait
lane_pids=()
lane_failed=""
for name in "${lane_names[@]}"; do
  echo "  -- $(cat "$lane/$name.what") [$(cat "$lane/$name.t")s, side by side]"
  sed 's/^/  /' "$lane/$name.out"
  pf_times+="$(printf '%5ss    %s' "$(cat "$lane/$name.t")" "$name (side by side)")"$'\n'
  [ "$(cat "$lane/$name.rc")" = 0 ] || lane_failed+="${lane_failed:+; }$(cat "$lane/$name.what")"
done
rm -rf "$lane"; lane=""
[ -z "$lane_failed" ] || fail "$lane_failed (the output is above)"
# GONE once looked at: check_deps.py walks every directory under build/, and this tree's .d files rightly
# reach no make but its own.
rm -rf build/nogpl

# Every static rule in tools/checks/ -- found by being there, so a new one is in this gate the moment it
# is saved. Several need the build above (check_deps reads build/'s .d files, check_layout the seeded image).
step "runners/checks.py (every tools/checks/ rule: widget ops, key routing, docs, layout, ...)"
python3 tools/runners/checks.py || fail "static checks (the FAILED block above names the rule)"

for t in ${quiet_tests[@]+"${quiet_tests[@]}"}; do
  IFS=$'\t' read -r rel name covers <<< "$t"
  step "$name ($covers), alone: its timing margins are tight"
  python3 "$rel" || fail "$name"
done

# FOUR GUESTS SIDE BY SIDE, THEN KTEST ALONE: boot smoke and the ring-3
# /tests in three shards at once, each on its OWN copy of disk.img (two
# QEMUs on one image fight over its write lock) and its own ports --
# smoke a unix QMP socket, the shards vm.py slots 2 to 4 -- their output
# printed in a fixed order once all have ended. ktest stays on a QUIET
# host: with all four guests at once the kernel suite went red 3 runs in
# 7 against 1 in 22 in series, each time a KTEST reading machine-wide
# state another guest's load disturbs (docs/roadmap/test-flakes.md; the
# commit that split this has the numbers). What sits above stays in
# series too: a -j16 build beside guests is the same kind of load.
step "boot smoke and the ring-3 /tests (three shards), side by side"
guests="$(mktemp -d "${TMPDIR:-/tmp}/preflight-guests.$$.XXXXXX")" || fail "a temporary directory for the guests"
cp --reflink=auto --sparse=always disk.img "$guests/smoke.img" || fail "copying disk.img for the guests"
python3 tools/tests/gate/boot_smoke_test.py --disk "$guests/smoke.img" \
  --serial-log smoke_serial.log --qemu-log smoke_qemu.log >"$guests/smoke.out" 2>&1 &
pid_smoke=$!
# ONE PLAN FOR ALL THREE: each shard dealt by measured time (usertest_run.py's plan()), written
# once so a run recorded between the launches cannot put a test in two shards or none.
python3 tools/tests/gate/usertest_run.py --write-plan 3 "$guests/plan.json" || fail "the ring-3 tests' shard plan"
python3 tools/tests/gate/usertest_run.py --shard 0/3 --plan "$guests/plan.json" --instance 2 >"$guests/user0.out" 2>&1 &
pid_user0=$!
python3 tools/tests/gate/usertest_run.py --shard 1/3 --plan "$guests/plan.json" --instance 3 >"$guests/user1.out" 2>&1 &
pid_user1=$!
python3 tools/tests/gate/usertest_run.py --shard 2/3 --plan "$guests/plan.json" --instance 4 >"$guests/user2.out" 2>&1 &
pid_user2=$!
failed=""
for g in smoke:"boot smoke test" user0:"ring-3 userland tests (shard 0)" user1:"ring-3 userland tests (shard 1)" \
         user2:"ring-3 userland tests (shard 2)"; do
  name="${g%%:*}"
  eval "pid=\$pid_$name"
  wait "$pid"
  rc=$?
  echo "-- ${g#*:} --"
  cat "$guests/$name.out"
  [ "$rc" -eq 0 ] || failed="${failed:+$failed, }${g#*:}"
done
rm -rf "$guests"
guests=""
pid_smoke="" pid_user0="" pid_user1="" pid_user2=""
[ -z "$failed" ] || fail "$failed"

step "ktest (in-kernel test suite), alone"
# ONE MORE RUN, ONLY FOR A REGISTERED FLAKE: every failure must carry a
# `retry: ktest_run: ...` marker in docs/roadmap/test-flakes.md
# (tools/runners/flake_retry.py); anything else -- a new failure, a
# panic, a lost guest -- fails here as before.
flaky=""
if ! python3 tools/tests/gate/ktest_run.py; then
  python3 tools/runners/flake_retry.py --tool ktest_run --parent "$pf_id" || fail "kernel test suite"
  step "ktest again: every failure above is a registered flake (FLAKE RETRIED, once)"
  python3 tools/tests/gate/ktest_run.py || fail "kernel test suite, and its one retry for a registered flake"
  flaky="kernel test suite"
fi

step "git status --short (informational -- compare against your delivery file list)"
git status --short || true

# LINGERING WAIT LOOPS. A session that backgrounds a poll on an artifact
# which never comes to exist leaves a shell spinning until the session
# ends -- `until [ -s out.log ]` cannot tell "not yet" from "never", and
# a superseded run's log is never. Five were found six hours old in one
# session, and only because someone asked what was running.
#
# **THE SHAPE TO MATCH IS `sleep` INSIDE A LOOP, NOT `[`.** This used to
# look for `(until|while) *\[`, which sees only the loops whose test is a
# bracket expression -- so `while ps aux | grep -q foo; do sleep 15; done`
# was invisible to it. Two of those ran for nearly two hours in one
# session and this step printed `none` throughout, because the pattern
# they can never escape (a poll matching its OWN command line) is also
# the pattern this was not looking for.
#
# Informational, never a failure: an interactive session legitimately
# has shells of its own, and this cannot tell them apart. It only says
# what is there, which is the part nobody thinks to look at.
step "background wait loops (informational -- close what is no longer needed)"
# EXCLUDING THIS SCRIPT'S OWN ANCESTRY. The match is over command
# LINES, so a shell whose command merely CONTAINS the words -- this
# comment being written, for instance -- looks exactly like a loop
# running them. The invoking shell is never the leak, so drop it and
# everything above it.
mine=""
pid=$$
while [ -n "$pid" ] && [ "$pid" != "1" ] && [ "$pid" != "0" ]; do
    mine="$mine $pid"
    pid=$(ps -o ppid= -p "$pid" 2>/dev/null | tr -d ' ')
done
# shellcheck disable=SC2009  # pgrep cannot match the loop's shape, and
# the elapsed time is half the answer -- a waiter minutes old is normal,
# one hours old is the leak.
waiters=$(ps -eo pid,etime,args 2>/dev/null \
          | grep -E '(until|while).*;[[:space:]]*do.*sleep' | grep -v grep \
          | while read -r wpid rest; do
                case " $mine " in *" $wpid "*) continue ;; esac
                echo "$wpid $rest"
            done || true)
if [ -n "$waiters" ]; then
    printf '  %s\n' "$waiters"
    echo "  ^ each of these is polling for something. If the run it waits"
    echo "    on is finished or superseded, kill it -- and prefer the"
    echo "    background job's OWN completion signal over a waiter beside"
    echo "    it, which is redundant even when it works (CLAUDE.md)."
    echo "    A waiter that greps \`ps\` for a name its OWN command line"
    echo "    carries matches itself and can NEVER exit: wait on a PID"
    echo "    (kill -0) or an artifact, and bound it -- tools/dev/wait_for.sh."
else
    echo "  none"
fi

echo
python3 tools/lib/preflight_stamp.py --write --tree "$tree_at_start" || true   # what update_server.py --publish checks
echo "preflight: PASS -- build, iso, boot smoke test, ktest and the"
echo "preflight: ring-3 /tests diagnostics all clean."
step "done"
echo "preflight: where the time went ($((SECONDS - pf_t0)) s in all):"
printf '%s' "$pf_times" | sed 's/^/preflight:   /'
if [ -n "$flaky" ]; then
  echo "preflight: FLAKE RETRIED -- the $flaky failed once on a registered"
  echo "preflight: flake and passed its retry; the failed run is in test_history."
  pf_summary="FLAKE RETRIED: $flaky"
fi
# A profile or build.local.conf (make menuconfig's saves) means this run
# tested that configuration, not build.conf alone -- say which.
local_over=$(sed -n 's/^# //p' build/seed-overrides 2>/dev/null)
if [ -n "$local_over" ]; then
  echo "preflight: NOTE -- built from build.conf plus:"
  while IFS= read -r line; do echo "preflight:   $line"; done <<< "$local_over"
  echo "preflight: update_server.py --publish refuses this build (a release profile needs --force)."
fi
if [ -z "$(git config user.name 2>/dev/null)" ]; then
  echo "preflight: WARNING -- no git identity configured. This repo commits"
  echo "preflight: as SaunaOS <noreply@saunaos.local>; set it before committing"
  echo "preflight: so a real name cannot leak into history (see CLAUDE.md)."
elif [ -n "$(git status --porcelain -- . ':!.claude' ':!.mcp.json' 2>/dev/null)" ]; then
  echo "preflight: the tree has uncommitted changes, so this build is not a commit:"
  echo "preflight: commit them, then \`update_server.py --publish --restamp\` to"
  echo "preflight: publish without running this again (CLAUDE.md: commit, then gate)."
else
  echo "preflight: safe to push and \`update_server.py --publish\` (see CLAUDE.md)."
fi

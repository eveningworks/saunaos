# Decisions: Build, versioning and project docs

The build, the version scheme, and how this project records what it decided.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## There is no changelog, milestones are named, and nothing carries a target version

Three separate-looking decisions with one cause, so they are answered
together. Anyone arriving at "where is the changelog?", "which milestone
number is this?" or "what version does this land in?" is meeting the
same rot from a different side.

**The cause: each of them made a FILE responsible for keeping a NUMBER
true, and nobody kept it true.**

- The **changelog** indexed changes by build number. Entries pointed at
  it from 272 places. It reached ~12,000 lines across four files, and
  the reasoning in it was already being written twice more -- in a
  comment beside the code and in this file. Closed 2026-08-15, deleted
  2026-08-18.
- **Milestone numbers** encoded position, so inserting a milestone meant
  renumbering. That happened three times; the third moved eight at once
  and left a translation table from the original numbering that nobody
  read. Milestones are named now, and `docs/roadmap/roadmap.md`'s LAYERS carry
  the ordering that numbers used to pretend to.
- **Target versions** on roadmap items predicted which release the work
  would land in. Before that the convention was one milestone per minor
  release. Both said where work would go and were then wrong. The
  versioning scheme is unchanged -- semver with a `-dev` suffix -- but
  the maintainer picks the number and the contents at release time.

**The rule that replaced all three: point at things addressed by NAME,
and at commits for anything historical.** A name survives edits, moves
and reordering; a commit SHA cannot change at all. What rots is the
third category -- an index maintained by hand.

  - **Present state** -> a file or symbol, a section in this file, a
    named milestone in the roadmap, a rule in `CLAUDE.md` or the skill.
  - **Past change** -> the commit, paired with what it did ("the
    poison-page fix, 978ebf7"), because a bare hash tells a reader
    nothing.

**What this cost, stated plainly rather than glossed:** commit messages
before the freeze are one-liners ("Build 263 (feature, +10): keyboard
Page Up/Page Down scrolling"), so for pre-2026-08-15 work the changelog
was the only detailed account of a change. Before deleting, all 94
entries in this file that cited it were measured: 89 carried their own
reasoning already, and the 5 that did not were read by hand -- each
stated its decision, and three described code that no longer exists. The
decisions survived; the blow-by-blow of old changes did not.

**And the enforcement, because a rule nobody checks is the thing that
rotted in the first place:** `tools/checks/check_docs.py` fails the build on a
pointer to the deleted changelog, a numbered or versioned milestone
heading, a duplicated roadmap entry, or a link to a doc that does not
exist. It is deliberately narrow -- the duplicated-entry check exists
because two of this repo's own roadmap edits duplicated an entry and a
third silently deleted three, and nothing tests documentation. It does
NOT flag `Milestone N` in prose: those are historical, the roadmap's
details file ends with a legend for resolving them, and the noise would
be what stopped anyone running it.

## Third-party extras are FETCHED, opt-in, and the image says it carries them

`make iso EXTRAS=1` fetches optional material that is not ours -- today
just the Doom shareware IWAD. Off by default, so no ordinary build
reaches the network and no ordinary image carries anything but our own
work and the two hardware ID databases `LICENSE` already names.

**The reasoning is that fetching is not distributing.** Copyright governs
copying and distribution; a script that downloads a file onto the
maintainer's machine makes them the recipient, and nothing third-party
enters this repository or its history. That is why `fetch_wad.py` exists
at all and why `docs/reference/filesystem-layout.md` marks `/usr/share/doom` as
fetched rather than built.

**What defeats that argument is publishing a built artifact**, and this
repo does cut GitHub Releases with assets. An ISO carrying a fetched WAD,
uploaded, is us distributing the WAD -- the fetch/ship distinction buys
nothing at that moment. So an EXTRAS build writes
`/usr/share/licenses/extras.txt` INSIDE the image, naming what is in
there and saying that publishing it distributes those things. Inside the
image because that is the only note still attached to it when somebody
decides whether to upload; a warning printed during the build is gone.

*A variable, not a target.* `EXTRAS=1` is an axis on `iso` the way
`VIRTIO=1` is an axis on `run`, and `fetch_extras.py` is a registry with
a row per item rather than a script per item. Both for the reason the
Makefile's own comment gives: a name per combination multiplies exactly
as fast as a recipe per combination.

*Acceptance is remembered, per item, keyed by the licence.* The prompt
shows what the licence permits and records the answer in
`.extras-accepted` -- keyed by item name AND a hash of the licence
summary, so a NEW extra, or a changed licence, asks again. Agreeing to
id's 1990s shareware terms must not silently agree to whatever gets added
next year. The file is at the repo root rather than under `build/`,
because `make clean` wipes that and `preflight.sh` opens with one: an
acceptance re-asked after every clean build is an acceptance nobody
reads.

*A non-tty is refused, never prompted.* A captured or CI build has
nothing to answer with, and `input()` there waits forever -- the same
shape as the mtools trap this repo already records (mtools opens
`/dev/tty`, so a captured prompt hangs). Such a build stops and names the
flag: `LICENSE=agree`, or `SAUNAOS_LICENSE=agree` in the environment.

## The scripted demo tour was REMOVED, and the ring-3 migration is why

`make demo-iso` built an ISO that booted straight into a tour scripted
by a text file on the image (`data/wm/demo.script`, verbs in
`apps/demo.h`): `say`/`sh`/`wait` at the console, then `gui` and
`open`/`click`/`key` performed one step per WM iteration. Deleted
2026-09-06 at the maintainer's request, as maintenance the feature was
no longer earning.

**Why it was built:** to show the system on a laptop with nobody typing
at it. Of the three shapes possible -- a boot flag on the normal ISO, a
recorded input trace, or a script -- the tour won on the grounds the
`gui` debug commands did: it drives the real system through the real
paths, so it cannot drift out of sync with the software it demonstrates,
and when it breaks it breaks visibly.

**Why it went: half of it had already stopped running, invisibly.**
`demo_gui_tick()` was called from `wm_run()`'s loop, and when the
desktop became a ring-3 process that loop moved to `userland/apps/system/toywm/`. The
demo could not move with it -- `demo_load`/`demo_requested`/
`demo_run_cli` were the KERNEL's boot path while `demo_gui_tick` was the
WM's per-frame hook, so it had to be SPLIT first, and that split was
deferred to a stage nobody ever did. The function was left with **zero
callers**. So a demo boot ran its console half and then sat at an
ordinary desktop, and every `open`/`click`/`key` line in the script was
dead. Nothing said so, because the one test that would have noticed
(`tools/demo_test.py`, which waits for `gfxdemo: scene 3d` -- a marker
only those dead steps produce) was on-demand-only by standing
instruction and so was never run again.

That is the real cost being removed: not the 159 lines of `apps/demo.c`,
but a second boot artifact, a second `grub.cfg`, a seeded data file and
a Makefile axis, all maintained for a feature that had been broken for
weeks with a green suite. **The lesson generalises past the demo: a
component split across a boundary that later moves is the shape that
rots silently, and an on-demand-only test cannot notice.**

**If a tour is ever wanted again**, it should be a ring-3 program
driving the desktop through `wm_debug_dispatch()` the way the GUI test
tools already do -- one process, one side of the boundary, and reusing a
path ~300 checks exercise on every run. `git log` has the original.

**The live ISO stays a separate artifact from the normal one**, which
cost a red CI to learn: a 129 MiB GRUB module took the boot smoke test
from 1.6s to 7.0s locally and blew CI's timeout outright, because GRUB
reads the whole module off the emulated CD-ROM before the kernel starts.
Partial block groups have since brought the image to 24 MiB, so folding
it into the default ISO is now arguable -- measure the boot before doing
it.

## Build-number scheme: fix/feature/major tiers, not dates or semver

**Superseded -- see the next entry below.** This scheme (`tools/
bump_build.sh <fix|feature|major>`, retired) replaced an earlier
date-plus-same-day-counter scheme (`YYYY.MM.DD.N`), which itself
replaced a hand-bumped `0.1.0`-style semver. It was a deliberately
coarse, Windows-build-number-style approximation (+1/+10/+50) chosen
for being consistent and easy to sanity-check later, over a freeform
number that would be more nuanced but less predictable. Kept here for
the historical reasoning -- every existing `Build N` changelog
heading and `build-N` git tag still refers to this scheme. See
the commit for build 110 (the switch itself) and
**Build 121** (the git tag + GitHub Release convention added on top of
it) -- both predate the changelog's split into eras, so they're in the
oldest history now.

## Versioning: semver + `-dev` suffix, not a per-change build number

Replaced the fix/feature/major build-number scheme above. Requested
directly: bumping (and picking a fix/feature/major tier for)
`BUILD_NUMBER` on every single change, however small, had become
ceremony that didn't earn its keep -- a build number that changes
constantly isn't meaningfully more informative than one that doesn't
change until something's actually ready to call a version. `VERSION`
(repo root) now holds a plain semver-ish string, `0.1.0-dev` to start,
read into `SAUNAOS_VERSION` by `tools/build/gen_version.sh` exactly the way
`BUILD_NUMBER` was before. It only changes via `tools/build/set_version.sh
<version>`, and only for one of two reasons: starting a new dev round
(`0.2.0-dev`) or cutting a real release (`0.2.0`, no `-dev` suffix).
the git history follows [Keep a Changelog](https://keepachangelog.com/)
from its `## [Unreleased]` section forward -- every change gets an
entry there, no version/tier attached, until a release is cut; cutting
one renames that heading to `## [<version>] - <date>` and opens a
fresh `## [Unreleased]` above it (`tools/build/set_version.sh` does both
steps together). See the commit that added it (added the
same day this switch happened) for the change itself.

Day-to-day mechanics: `tools/build/set_version.sh 0.2.0-dev` starts a new dev
round (rewrites `VERSION` only); `tools/build/set_version.sh 0.2.0` (no
`-dev`) cuts a release (rewrites `VERSION` AND stamps the git history as
above). Git tags moved from `build-N` per push to `v<version>` at real
releases only, cut by hand after `set_version.sh`:
```
tools/build/set_version.sh 0.2.0   # rewrites VERSION, stamps the git history
git tag v0.2.0
git push origin main --tags
```
A GitHub Release (title = `v<version>`, body = that release's
the git history, assets attached) is a judgment call per release now
rather than tied to a fixed tier, since there's no tier anymore -- use
one when a release feels milestone-worthy enough that grabbing a
working build without cloning + building is worth it.

**v0.0.9 (first real release, cut ahead of any milestone) established
the actual asset/publish mechanics, corrected below:**

- **Three assets, not just the ISO** -- `saunaos.iso`, `disk.img.gz`,
  and `tools/build/run_release.sh`. `disk.img` alone isn't optional: it's
  where `/bin/ls`/`/bin/lspci`/the seeded test binaries actually live
  (there's no installer, so the ISO alone boots into a near-empty
  filesystem). `disk.img` is a large SPARSE file (~9GB apparent size,
  ~370KB of real data as of v0.0.9) -- gzip it before attaching
  (`gzip -k -9 disk.img`; shrank to ~9MB) or the raw upload both blows
  past GitHub's 2GB-per-asset limit and wastes bandwidth transferring
  mostly zeros. **Run `tools/tfs2_writer.py trim disk.img` first**:
  sparseness is only ever lost, so an image that has been used at all
  is carrying stale blocks it will happily compress. The dev image had
  reached 8.1 GiB of real data before TRIM existed -- see this file's
  thin-provisioning entry. `tools/build/run_release.sh` ships as a release asset (not
  just a repo file) because someone with just the ISO/disk image, no
  checkout, otherwise has no easy way to know the correct QEMU device
  config (`if=ide` disk bus separate from `-cdrom`'s, no
  `-device usb-mouse`/`usb-tablet` -- see the Makefile's `run:` target
  comments and `CLAUDE.md`) -- it's a standalone `sh` script that
  gunzips `disk.img.gz` itself if needed, then launches with the same
  flags `make run` uses.
- **Rebuild `disk.img` fresh (`make clean-disk` first) before
  packaging a release** -- otherwise whatever's on the working
  checkout's disk image (test files, session-local state) ships as
  part of the "clean" release.
- **Publishing happens from this checkout**, which has real network
  access: `git push origin main --tags` then `gh release create`. (It
  used to have to be handed to the maintainer to run by hand, because
  the retired Cowork sandbox's outbound git egress went through an
  allow-list proxy that blocked writes regardless of credentials.)
- **Version-vs-milestone note:** v0.0.9 was cut *ahead of* Milestone 1
  on purpose (a pre-milestone testing snapshot the user explicitly
  asked for), not part of the `v0.1.0` = Milestone-1-done mapping
  `docs/roadmap/roadmap.md` otherwise uses. `tools/build/set_version.sh` doesn't
  care either way -- it'll stamp whatever version string you give it.

See `gh release create v0.2.0 toy-os.iso disk.img.gz run_release.sh
--title "v0.2.0" --notes-file <path>` (or the GitHub web UI) for the
actual invocation shape now.

Alongside this, commit messages going forward list each changed/added
file with a one-line note in the body -- a separate, smaller
convention adopted at the same time, not tied to the versioning switch
itself:
```
kernel/drivers/keyboard.c   - added SE layout remap
kernel/shell/shell.c                - fixed signed-char gate in shell_read_line()
docs/decisions.md - only if it answers a "why this way"
```
Subject line stays a short summary as always; this is just the body,
so a commit is skimmable on GitHub without opening the full diff.
See CLAUDE.md's own bullet on this.

**The body's VOICE changed in 2026-08-24, at the maintainer's request:
problem, then change, then files.** It had drifted into an essay --
capitalised lede sentences stating the rule the session had learned, the
story of how a bug presented, forty-plus lines of it. The reasoning
itself is worth keeping and this repo has three better homes for it
(`docs/decisions.md` for why-this-way, a comment beside the code for the
trap in it, `docs/conventions/` for the rule), so the commit was saying
a third time what two other files already said. The shape now:

```
settings: show timezone display names, fix list hover and type-ahead

One or two short paragraphs: what was wrong, and what actually caused
it. Present tense, no shouting, no forensics.

- One bullet per change, saying what it does and why.
- ...

Files:
  kernel/lib/tz.c            display column, parser, seed table
  userland/libs/ui/uui_route.c    recursive motion delivery
```

Imperative subject under ~72 characters, prefixed with the area
(`settings:`, `wm:`, `kernel:`) as it already was. What did NOT change:
every changed file is still listed with a one-line note, because that is
what makes a commit skimmable without the diff.

## A release is a minor version, and 0.9 is followed by 0.10

Settled 2026-10-17, at the 0.5.0 release, when the maintainer worried
the numbers were "going too fast for version 1.0.0" and proposed
counting releases in patch steps (0.5.1, 0.5.2) instead.

**What real projects do.** SemVer reserves the patch number for fixes,
so 0.5.1 reads as a bugfix release. Pre-1.0 projects do not stop at 0.9:
Zig is at 0.13, Hyprland at 0.45, Neovim at 0.11, and Rust went from
0.12 to 1.0. In each, 1.0 is a declared promise -- a stable interface,
something you can depend on -- not the number after 0.9. Ubuntu and
Windows avoid the question with dates (24.04, 24H2).

**What SaunaOS does.** Each release bumps the MINOR number and the next
dev round opens one above it: 0.5.0, then `0.6.0-dev`, ... 0.9.0, then
0.10.0. The patch number stays free for a fix to a release that has
already shipped (0.5.1), which the patch-step scheme would have left
with no number of its own. **1.0 waits for a criterion written down
here**, not for the count to reach it; none is written yet.
`tools/build/set_version.sh` takes any string, so nothing enforces this --
this entry is the rule.

## A dev build shows its commit; a release shows only its version

`VERSION` changes about twice a milestone, so for the hundreds of builds
in between, "0.3.0-dev" identified nothing: two ISOs weeks apart carried
the same string. `tools/build/gen_version.sh` now also embeds
`SAUNAOS_BUILD_ID` -- `git rev-parse --short HEAD`, plus `-dirty` when the
working tree did not match it -- and `SAUNAOS_VERSION_FULL`, which is what
the `about` command, the Control Panel and the About window display.

The display rule, and why each half:

- **`0.3.0-dev` shows the commit** (`0.3.0-dev (2034bb1)`). A dev build
  is pinned by nothing else, which is the entire problem being solved.
- **A release shows the bare number** (`0.3.0`), dirty tree or not. It
  is already pinned by its git tag, so the hash is noise on the one
  build where it is not needed.
- **`dirty` appears on a DEV build only.** A build from a tree with
  uncommitted changes came from source that exists nowhere in history,
  so the hash it prints is a lie without the marker -- but that matters
  to whoever is BUILDING, not to whoever is running. "Dirty" is jargon
  about a repository the user does not have.

  The dirty-RELEASE case is therefore a **build-time warning** rather
  than a display string: `gen_version.sh` shouts on stderr when
  `VERSION` has no `-dev` and the tree is dirty, where the person who
  can still act on it will see it, and the shipped string stays clean.
  The first version of this printed `0.3.0 (dirty)` to the user; that
  was simply the wrong audience for the message.

**The trap this had to avoid**, and it is the reason a build TIMESTAMP
is not in there: `gen_version.sh` only rewrites `version.h` when the
content actually changed, because `kapi.h` includes it and an
unconditional rewrite makes nearly every object in the tree look stale
on every build. A commit id changes once per commit and the dirty
marker at most twice per session, so the property holds. A timestamp
would differ every single build and quietly turn every build into a
full rebuild.

`unknown` rather than an empty string when git is unavailable (a release
tarball, a stripped checkout): an empty marker reads as a bug in the
script, and a build that cannot say where it came from should say so.

## Repo is MIT; the baked JetBrains Mono glyph data is separately SIL OFL 1.1

`kernel/drivers/font_ttf.c`/`.h` (generated by `tools/gen/genttf.py`) bake
anti-aliased glyph *bitmaps* rendered from JetBrains Mono directly into
committed C source that ships in the kernel binary -- not just a build-
time dependency, actual redistributed derivative data. JetBrains Mono
itself is licensed under the SIL Open Font License 1.1, not MIT, and
OFL requires its license text travel with the font (or "substantial
rendered derivatives" of it, which baked bitmaps arguably are) --
regardless of what license covers the rest of the software using it.
Relicensing the whole repo to OFL wasn't needed or appropriate (OFL
doesn't require that, and it's a font license, not a general software
one); instead `LICENSE` got a short "Third-party font" section pointing
at `tools/OFL.txt` (already present, already referenced from
`README.md`), so a reader relying on `LICENSE` alone doesn't wrongly
conclude the baked font data is MIT. `tools/gen/gen_kbs.py`'s use of the
system's XKB data is a *different* situation and needed no such
carve-out: it shells out to the locally installed `xkbcli` at build/
seed time and the XKB layout data itself is never embedded or
committed (`seed/sync/` is gitignored, pure regenerable build output)
-- more like depending on `gcc` than bundling third-party data.

## CI is kept for the environment, not the checks -- they duplicate `make verify` exactly

Asked directly, and worth answering once: on a solo hobby project where
`make verify` runs before every push, is a GitHub Actions workflow
earning anything?

Every step `.github/workflows/build.yml` runs -- clean build, iso,
`check_layout.py`, `boot_smoke_test.py`, `ktest_run.py` -- is a step
`make verify` already runs locally. If the value were "run the checks",
it would be pure duplication and should go.

**The value is the machine, not the checks.** CI builds from a fresh
clone on a host that isn't the maintainer's, and that difference catches
a class of bug local verification structurally cannot:

- `tools/gen/gen_kbs.py` needs `xkbcli`, and the `seed` target skips it with
  a message when absent. CI didn't install it, so CI had been building
  images with **no keyboard layouts at all**, silently, for as long as
  that step existed. No amount of care running `make verify` on a
  machine that has `xkbcli` can find that.
- A file that exists locally but was never committed builds fine
  forever locally. `seed/sync/pci.ids` was exactly that (see the
  filesystem-layout entry). Fresh-clone builds catch that class by
  construction -- though not universally: in that specific case nothing
  in the build referenced the file, so CI would have gone green with a
  degraded image anyway. A partial net, not a complete one.
- Ubuntu vs the maintainer's Arch-family host is what the Makefile's
  `grub2-mkrescue` fallback exists for.

**What CI explicitly does NOT cover:** it has no display and no QMP, so
every GUI regression is invisible to it -- a mis-clipped label, a click
handler testing the wrong coordinate space. Those need local screenshot
testing regardless, and a green CI badge must not be read as "the
desktop is fine".

## Repo history scrubbed of the maintainer's real name -- privacy request, not a bug fix

The maintainer's real name and two personal email addresses appeared
in two places: the `LICENSE` copyright line, and as the commit
author/email on every one of 91 commits in git history (both a Gmail
address and a personal domain address). Requested directly, for
privacy reasons -- not something this project would otherwise flag on
its own. Fixed with `git-filter-repo` (not `filter-branch` -- the
maintained, recommended tool), run in an isolated copy of the repo,
never touching the working sandbox clone or the user's real checkout
directly:
- `--mailmap` remapped both old `name <email>` identities to a single
  generic `toy-os <noreply@toy-os.local>` identity, rewriting every
  commit's author AND committer fields.
- `--replace-text` rewrote the literal string in blob content too (the
  `LICENSE` copyright line existed unchanged across its whole history,
  so scrubbing only the latest revision would have left it in every
  earlier commit's tree).
- Verified clean afterward by grepping the *entire* rewritten
  history's authors and full patch text (`git log --all -p`) for the
  name and both emails -- zero hits is the actual proof, not just
  "the current file looks right."

**Delivery mechanic, because that session could not push (see the
publishing entry above):** `git bundle create --all` packaged the
rewritten history into one file and handed it over. The user applied it
themselves: fresh `git clone` from the bundle, fix the `origin` remote
(cloning from a local bundle auto-sets `origin` to the bundle's own
path, so `git remote add origin <url>` collides -- use `git remote
set-url origin <url>` instead, or remove-then-add), then `git push
--force` both the branch and the tag from their own machine. Verified
afterward from the session by fetching from GitHub (read-only git
still works through the proxy) and re-running the same "grep the whole
history" check against `origin/main` and the tag -- don't trust a
local check alone since the point is what's actually live on GitHub.

**Pitfall hit during verification, worth knowing about:** `git log
--all` inside the *session's own sandbox clone* pulled in the sandbox's
own stale local branch/tag refs (never rewritten, and a leftover local
tag that fetch doesn't force-overwrite by default) alongside the
freshly-fetched `origin/main` -- produced a false-positive "still
finding the name" result on the first check. Check specific refs
(`origin/main`, the actual tag ref) explicitly rather than `--all` when
verifying a remote's real state from a local clone that has its own
unrelated history sitting around.

**One loose end, not urgent:** the rewrite ran against the *session's
sandbox mirror's* commit graph (the copy this session had, not the
real checkout's parallel commit with the same content) -- harmless
content-wise (both had identical diffs), but it means one commit now
public on GitHub is authored `Claude (sandbox mirror) <claude@sandbox>`
rather than the generic `toy-os` identity everything else got. Not
PII, just slightly inconsistent -- worth folding into the identity
`SaunaOS <noreply@saunaos.local>` if this repo's history ever gets
rewritten again for another reason, not worth a whole rewrite on its
own just for this.

**Standing convention going forward:** every commit in this repo,
whether made by a session or by the maintainer directly, should use
the `SaunaOS <noreply@saunaos.local>` identity -- never a real name or
personal email. It is configured in this checkout, so an ordinary
`git commit` already does the right thing; the thing to avoid is
overriding it.

## A cloud session commits as Claude, because its signature only verifies under that address

A Claude Code cloud container signs every commit: its global git config
has `commit.gpgsign` and an SSH signing key registered to the
`noreply@anthropic.com` identity. GitHub marks a signed commit Verified
only when the key belongs to the account owning the COMMITTER's email,
so the same signature under `toy-os <noreply@toy-os.local>` -- which
the environment's `GIT_*` variables forced until 2026-10-23 -- showed
"Unverified" on every cloud commit, a worse look than an unsigned
commit's plain one, and no assurance to anybody.

Three ways out were weighed: sign nothing in the cloud (no badge, like
the dev box's unsigned commits); keep it as it was; or commit as
`Claude <noreply@anthropic.com>` and let the signature verify. The
maintainer chose the last. It keeps what the privacy convention is FOR
-- no commit carries the maintainer's name or address -- and it is the
step a "require signed commits" rule on `main` would need anyway. The
dev box still commits as `SaunaOS`; `preflight.sh` accepts both.

## The repo lives in an organization because a personal repo has no read-only collaborator

Wanting to show the code to one person without giving them write access
turns out to be impossible on a personal-account repository. **Every
collaborator on a personal repo gets write.** The Read/Triage/Write/
Maintain/Admin roles exist only for repos owned by an ORGANIZATION, and
paying for GitHub Pro does not change it -- it is a property of personal
repos, not of the plan.

The usual workaround is closed off too: branch protection and rulesets
both return `Upgrade to GitHub Pro or make this repository public` on a
free private repo. Verified by calling the API, before and after the
move -- **a free ORG does not unlock it either**, which contradicts a
guess made mid-session and is why it is written down here.

So on 2026-08-16 the repo moved from a personal account to the
`eveningworks` organization, where an **outside collaborator** can be
added to one repository with the `Read` role. Outside collaborator
rather than org member on purpose: an org member can see the
organization's other repositories and its member list, which defeats the
point once the org holds more than this project.

Two consequences worth knowing:

- **The remote changed** to `git@github.com:eveningworks/toy-os.git`
  (`saunaos.git` since the 2026-10-27 rename, the same reasoning again).
  GitHub redirects the old path, but the local remote was repointed
  rather than left depending on a redirect that dies the moment someone
  claims the old name.
- **Release assets survive a transfer**, as do tags, Actions history and
  pending invitations. Only repository *settings* that are plan-gated
  change meaning.

## The account rename, and the second history scrub -- scoped by measuring, not by instinct

The maintainer's GitHub handle changed after the transfer. Two facts
made that safe, and both were checked rather than assumed: the numeric
account ID is unchanged, so GitHub re-resolves every release author and
commit attribution to the new name; and no commit is *authored* by the
GitHub account at all (authors are all `toy-os <noreply@toy-os.local>`,
per the earlier scrub -- see the entry above).

What did carry the old handle was **committer** metadata on nine
web-UI merge commits (`<id>+<handle>@users.noreply.github.com`), one
line in a frozen changelog archive, and one commit message.

**The scope of the fix was decided by measuring, and the first estimate
was wrong by 4x.** Rewriting only the committer fields touches 60
commits and one tag, because the earliest affected commit postdates
`v0.1.0`. Scrubbing the string from historical FILE CONTENTS as well
reaches back to a commit that predates `v0.0.9` -- 264 commits and all
three tags. That difference was found by asking `git log -S` where the
string was introduced, *after* the smaller number had already been
quoted and a decision made on it. The decision was re-put with the real
number, and the narrower scope chosen.

So: committer metadata and the current tree are clean; old revisions of
the git history still contain the handle if someone checks out a
months-old commit. That was judged acceptable because a GitHub handle is
public by nature -- unlike the real name the first scrub removed, where
the wider blast radius was worth paying.

The mechanics, if this comes up again: `git filter-branch` in a FRESH
CLONE (never the working checkout, and never a repo with worktrees
attached), `--tag-name-filter cat` so tags follow, then verify with
`git diff <old-tip> <new-tip> --stat` -- which must show only the
intended content change and nothing else. `git filter-repo` is the
modern tool but is not installed here; filter-branch is built in and was
sufficient. Take a backup first (`tools/dev/backup_repo.sh`), because a
force-push over a rewritten history is the one operation where the old
objects stop being reachable.

## A backup of this repo is not a `git clone`

`tools/dev/backup_repo.sh` exists because the obvious backup is incomplete
in a way that only shows up when you need it. A mirror clone captures
every commit, branch and tag -- and none of the **release assets**,
which are ~130 MB of ISOs and pre-seeded disk images that live only on
GitHub. Rebuilding a historical release's assets by hand means checking
out that tag and reproducing the exact build, which is precisely the
situation a backup is supposed to avoid.

It also captures what a clone cannot: the repo's own settings, the pull
request bodies, and a bundle of LOCAL refs, since a mirror of the remote
cannot know about a branch that was never pushed.

Two things it deliberately does not do. It does not capture
collaborators, webhooks, secrets or Actions history -- those are
GitHub-side state with no export, and pretending otherwise would be
worse than saying so. And it does not run the restore test, because that
costs a full build: clone the mirror and run `make all` by hand before
relying on a backup for anything irreversible. That test is worth the
minutes -- matching hashes prove the bytes survived, but only a build
proves it restores to a working project.

## Socket fds: scaffolding ahead of the driver, not a working transport

`SYS_SOCKET`/`SYS_SEND`/`SYS_RECV` (build 420) exist and are reachable,
but `SYS_SEND`/`SYS_RECV` always return -1 -- there's no NIC driver or
protocol stack for them to move bytes through yet (see README.md's
"Basic TCP/IP networking": PCI enumeration, IRQ registration, and
contiguous memory are done; the driver itself isn't). Building even a
minimal in-kernel loopback transport (two processes exchanging bytes
through a shared buffer, no real network) was considered and
deliberately not taken -- it would prove the syscalls can move data,
but not the actual thing this scaffolding needs to prove: that the fd
namespace, the syscall ABI, and the tagged fd table (`FD_KIND_FILE`/
`FD_KIND_SOCKET` in `syscall.c`) are right, ahead of a real driver
existing. `sockettest` verifies exactly that surface -- fd allocation,
kind separation (`SYS_WRITE`/`SYS_READ` correctly reject a socket fd),
and cleanup -- without pretending a transport exists. See
`syscall_abi.h`'s `SYS_SOCKET` doc comment and the commit for build 420 for the full writeup.

## Header dependency tracking is a `find`, and a test proves it works

The Makefile's `-include` for the `-MMD -MP` dependency files used to
name six directories by hand. When source discovery went recursive,
kernel objects moved from `build/core/` to `build/kernel/core/`, the
glob stopped matching, and **88 of 161 `.d` files silently stopped
being read** -- `touch kernel/include/kernel/process.h && make all`
rebuilt nothing at all. It is a `$(shell find $(BUILD) -name '*.d')`
now, which cannot drift when a directory moves.

Two things are worth remembering beyond the fix. First, the failure was
invisible in every way this project normally looks: nothing warns, a
clean build is unaffected, and the symptom appears later as a stale
`.o` compiled against an old struct layout -- which is not a compile
error but an array indexed with the wrong stride at runtime. This repo
has paid for that twice already (the Start menu drawing function
prologues as text; a filesystem honesty check reading garbage and
refusing a good backend). Second, that invisibility is why the fix
comes with `tools/checks/check_deps.py` rather than standing alone: it touches
one header per build directory, asks `make -n` what it would rebuild,
and fails if the answer is "nothing". It runs in `preflight.sh` and CI,
and was validated by putting the old glob back and watching it report
exactly the ten directories that had been uncovered. A one-line fix
with no guard would have left the next directory move free to do this
again. See the git history.

## Userland programs link one archive, and name nothing

Each ring-3 GUI client used to need a hand-written `FOO_OBJS = ...`
block plus its own link rule in the Makefile -- four of them, ~50 lines,
identical apart from the object list. That became one
`EXTRA_OBJS_<name>` line per binary, and then, once the toolkit was
about to be split one-file-per-widget, an archive: `libuapp.a` holds
`userland/libs/ui/`, `userland/lib/` and the sources shared with the kernel,
every program links it, and **a program names nothing at all** -- the
linker pulls only the members it references. A new GUI app is a `.c`
file in `userland/apps/` and no Makefile edit.

The archive was deliberately deferred at design time and then brought
forward, which is the rule working rather than a reversal: the bar is a
second real caller, and splitting `uwidgets.c` into ten per-widget
objects was what created one. Without an archive that split would have
turned each app's object list from three entries into eight.

Three mechanics that are load-bearing together, and useless apart:

- `-ffunction-sections -fdata-sections` plus `--gc-sections`. Archive
  granularity alone still links the whole of a member: one checkbox
  would pull in the listbox, dropdown and text field sharing its `.c`.
- **`userland/libs/rt/link.ld` must match `.text.*`, not just `.text`.** With
  function-sections on, a script matching only `*(.text)` places none of
  the code. The link SUCCEEDS and the ELF is nearly empty; the symptom
  is a fault at the entry point, not a linker error.
- **The archive goes last on the link line.** A linker resolves archive
  members against the undefined symbols accumulated so far, so an
  archive ahead of its callers contributes nothing.

Measured on the 29 userland binaries: 171 KB smaller in total, Terminal
-32%, Calculator -27%, `uiclient` -41%, and `hello` gained nothing (it
references no toolkit symbol, so it pulls no member). See
the git history.

**A second trap, found when the first source file was deleted:** `ar
rcs` UPDATES an archive rather than rebuilding it, so a member whose
source has gone stays inside indefinitely. Splitting `uwidgets.c` into
per-widget files left `uwidgets.o` in `libuapp.a` for three commits, and
nothing failed -- a linker pulls the first member that satisfies a
symbol and only errors when two ALREADY-pulled members collide, so the
link kept working while being free to use the deleted file's code. It
surfaced only when `ui_checkbox` became an object and the two versions
of `uui_checkbox_draw` finally differed. The rule `rm -f $@` first, so
the archive is a function of its declared objects rather than of every
object that has ever existed. Note `make clean` hides this class of bug
rather than revealing it: a full `preflight.sh` would have built a
correct archive and said nothing, which is why `--skip-clean` runs are
worth keeping in the loop.

**The trap this exposed, which is general:** the Makefile tracks HEADER
dependencies (`-MMD`/`-MP`), not compiler FLAGS. Adding
`-ffunction-sections` to `USERLAND_CFLAGS` invalidated nothing, so the
first build linked stale objects compiled without it -- and the result
looked like `--gc-sections` half-working (binaries shrank, because
unreferenced archive members were still skipped, but unused functions
inside a pulled member survived). `make clean` after a CFLAGS change,
and be suspicious of a flag that appears to work partially.

## The GUI stack has names: TWP, TWS and Toykit

Three things had no names, which made every sentence about them a
description: "the windowing protocol", "the window manager acting as a
server", "the ring-3 widgets". They are now:

| Name | What | Where | Analogy |
|---|---|---|---|
| **TWP** -- Toy Window Protocol | the client<->server message contract | `kernel/include/abi/win_proto.h` | Wayland, the X11 protocol |
| **TWS** -- Toy Window Server | the compositor implementing it | `kernel/proc/win_server.c` + `userland/apps/system/toywm/wm_client.c` | Mutter, Weston, Xorg |
| **Toykit** | the client toolkit an app programs against | `userland/libs/ui/` | GTK, Qt, Win32 |

**Why three and not one.** The protocol is deliberately meant to outlive
this particular server -- M41 moves TWS to ring 3, and the whole bet in
`win_proto.h` is that this is a transport swap rather than a rewrite.
Naming the protocol separately is what makes that sentence sayable, and
what makes "TWP v2" a thing you could version. One name for all three
would blur exactly the line the design leans on.

**TWP and TWS follow TFS2/TFS3's style** -- short, plain, project-initial
-- because they are the same kind of thing: a format or service with a
contract worth versioning. **Toykit deliberately breaks that pattern**,
because the plain version would be "TUI", which universally means *text*
user interface and would mislead every reader arriving without context.
It is also the name said out loud most often, which is worth a real word.

**The symbol prefixes do NOT change.** Toykit's are `uui_`, `ugfx_`,
`uapp_`; TWP's are `WIN_REQ_*`/`WIN_EV_*`. A toolkit's name and its
prefix need not match -- GNOME's toolkit is GTK -- and renaming several
hundred symbols to spell a name out would be churn with no reader
benefit. The names are for docs, comments and conversation, which is
where the ambiguity actually was.

## Ring-3 GUI apps are callbacks and a layout, not a loop

Every TWP client used to hand-write the same three things: the
create/title/present/destroy handshake, a `for(;;)` around a
`switch (ev.type)`, and a `draw(); present();` pair at every state
change -- about 55 of `winclient.c`'s 141 lines before it did anything
of its own. Then it computed every rectangle by hand as well.

Toykit's `uapp` (`userland/libs/ui/uapp.h`) owns the loop; `uui_layout`
(`userland/libs/ui/uui_layout.h`) owns the geometry. An app is a
`struct uapp_desc` and some callbacks.

**The property that justifies it, and the one to preserve:** every
callback is optional and the library has a defined default for every
event, so TWS can gain a feature without any app being edited. That was
tested rather than asserted -- shipping resize (stage 3) touched ZERO
lines in the clients that did not opt in, and they all kept passing. An
unknown event type is ignored on purpose.

Four pieces of API were written and deleted before landing, each for
having no caller: `gfx_text_index_at_x()`, `uapp_text()`, the
`uapp_open()`/`uapp_pump()` escape hatch, and `WIN_REQ_MOVE`. The hatch
is the instructive one -- the design predicted for three stages that
Terminal would need it because Terminal BLOCKS inside a command, and
porting it showed the requirement was to PAINT at a chosen moment
(`uapp_flush()`, one line), not to own the loop. "This app blocks" and
"this app needs the loop" are not the same requirement.

Full design and staging: `docs/design/uapp-design.md`.

## Parallel test VMs lease a slot, they don't derive one from their position

`tools/runners/gui_regress.py` runs the GUI test tools concurrently, each
against its own VM. Everything that could collide -- pidfile, serial
socket, QMP port, VNC display -- is derived from one slot number
(`vm.py --instance N`), and slot 0 keeps the original unsuffixed names
so every existing caller is unaffected.

The subtle part is how a tool GETS its slot. Deriving it from the
tool's index in the list (`idx % jobs`) looks equivalent to leasing one
and isn't: with `-j4` and seven tools, task 4 also maps to slot 0, but
it starts as soon as any worker frees up, which is routinely while task
0 is still running there. Written that way first, and the symptom was
actively misleading -- the fifth tool's slot-0 `vm.py stop` killed the
FIRST tool's VM, so the first tool died on a broken pipe and the fifth
died on a screenshot that was never written, with neither traceback
pointing anywhere near the scheduling. Slots come from a
`queue.Queue` lease held for exactly as long as the VM exists.

Ports are derived, not probed for. A free-port probe has a bind/close
race and gives a different port every run, which makes re-driving a
failed tool by hand harder than it needs to be; `-j4` always means
slots 0-3.


## Why there is exactly one `run` target

`make run-kvm`, `run-virtio`, `run-virtio-kvm`, `run-vmware`,
`run-audio`, `run-nographic`, `run-menu`, `run-live` and `run-demo` are
gone (2026-08-19). There is `make run`, with every way to boot expressed
as a variable on it, and `make debug`.

This is the second half of a fix whose first half was already recorded
here. Twelve near-identical `qemu-system-x86_64` lines had grown by
MULTIPLICATION rather than addition -- adding `run-virtio` immediately
forced `run-virtio-kvm`, and `run-virtio-audio` and `run-vmware-kvm` did
not exist only because nobody had asked. Collapsing them into one recipe
with `$(if ...)` axes fixed the duplicated COMMAND LINE and left the
NAMES behind as thin aliases, on the grounds of muscle memory.

That was the same problem one level up. A name per combination
multiplies exactly as fast as a recipe per combination: the aliases
covered five of the useful combinations and none of the rest, so
`make run KVM=1 DISK=virtio` -- the fast configuration, and the one worth
typing most -- had no name and looked second-class beside targets that
did. The aliases were also what the docs taught, so the flags stayed
invisible.

**`debug` survives because it is not one of the axes.** It freezes the
CPU for a debugger; that is a different thing to do with the same
command line, not a different way to configure the machine.

**`LIVE=1` was the interesting one to fold in.** It is not a pure
command-line axis -- it selects a different ISO and has to BUILD it
first -- so it changes the prerequisite list as well. That works because
a command-line variable is set before the Makefile is parsed, so
`$(if $(LIVE),live-iso,iso)` expands correctly in a prerequisite. A
target-specific variable would not have; this is precisely why it was a
target in the first place.

**`MENU=1` is the odd axis**, since GRUB's timeout is baked into
`grub.cfg` at BUILD time rather than passed to QEMU. It derives
`GRUB_TIMEOUT` (`?= $(if $(MENU),5,0)`), so the media are rebuilt with
the menu and `GRUB_TIMEOUT=` still overrides both. "Media" plural since
the kernel moved onto the disk: one repo-root `grub.cfg` is generated
into the ISO tree AND into `disk.img`'s FAT32 `/boot/grub`, in the same
`make iso`, so a timeout (or a `KCMDLINE=`) cannot reach one medium and
miss the other.

Verified with `make -n run <FLAGS>` across every axis, which is the
check worth repeating: it prints the command line without running it,
and it is what previously caught a `run-virtio-kvm` that shipped with no
`-enable-kvm` at all.

## The seed rename table is keyed by PATH, not by basename

`make seed` copies each built ELF to its on-disk name, with a small
override table for the three that are not just their own basename
(`gui/apps/terminal` -> `uterm`, `gui/demos/gfxdemo` -> `shapes`,
`tests/echo` -> `echo_test`). That table used to be keyed by BASENAME:
`SEED_NAME_echo = echo_test`.

It broke the day `/bin/echo` was written. The rename meant for the
syscall exercise in `userland/tests/` matched the real `echo(1)` in
`userland/utils/` as well, so the new program was seeded to
`/bin/echo_test` -- on top of the entry `tests/echo` was already
producing there in the same build.

**The failure mode is the reason this is written down.** Nothing went
red. The compile succeeded, the link succeeded, `make iso` succeeded,
`check_layout.py` passed (it checks directories, not names), and
`ls /bin` listed a plausible set of programs. The only symptom was
`echo` reporting `Unknown command` at a prompt where `cat` and
`uptime`, added in the same commit, both worked -- which reads as a
bug in the new program, not in the build.

Keying by the ELF's path under `build/userland/` (`tests/echo`) makes
each override name exactly the one thing it was meant to rename. The
general form, and the reason this is a decision rather than a fix: **a
rename table addressed less specifically than the thing it renames will
eventually rename something else**, and it will do it silently, because
a rename cannot fail.

## The C library's headers get their own root, and the shared sources have it taken away

`docs/design/libc-design.md`'s Stage 1. The C library's public headers live in
`userland/libs/libc/include/` and are reached with angle brackets; `userland/lib/`
keeps the saunaos-internal headers (`cmd.h`, `tosh.h`, `human.h`,
`dirsort.h`) and the implementation.

**Why a separate directory rather than putting `userland/lib/` on the
angle-bracket path**, which would have been one `-I` and no churn: the
libc's public surface would then be "whatever file happens to be in that
directory", so `<cmd.h>` and `<tosh.h>` would be part of the C library
as far as any including program could tell. That is the audience
question `kernel/include/api|abi|kernel` already answered here, and the
answer is a directory per audience with the build enforcing it.

**ORDER IS LOAD-BEARING, and it created the one real problem.**
`kernel/include/api/string.h` -- the `k_*` toolkit -- already owned the
name `string.h`. The C library's has to win it, because a program
written elsewhere asking for `<string.h>` means the C library's, so
`-Iuserland/libs/libc/include` goes ahead of `-Ikernel/include/api`. That leaves
`userland/libs/libc/include/string.h` unable to name the header it is a renaming
of: `<string.h>` and `"string.h"` both come back to itself, where the
include guard turns the reference into a silent no-op and every `k_*`
prototype disappears -- a confusing failure for a line that looks
obviously correct.

`kernel/include/api/kstring.h` exists for exactly that and contains
nothing else: a quoted `#include "string.h"`, which searches its own
directory first and therefore reaches the toolkit's header and cannot
reach the libc's. A header whose whole content is a name.

**AND THE SHARED SOURCES NEEDED THE FLAG REMOVED AGAIN.**
`kernel/lib/klineedit.c`, `kfmt.c` and `heap_core.c` are compiled into
both rings from one source, and all three include `"string.h"`. With
`-Iuserland/libs/libc/include` in front, that single line resolves to the C
library's header in the ring-3 pass and the toolkit's in the kernel
pass: the same source line meaning two different files depending on
which compilation it is. It would have compiled and linked either way,
which is what makes it worth writing down -- nothing would have
reported it.

So `SHARED_CFLAGS` is `USERLAND_CFLAGS` with `$(LIBC_INCLUDES)`
substituted out, and `LIBC_INCLUDES` is a separate variable only so that
subtraction can be written. The Makefile already had the pattern
(`APPS_CFLAGS` subtracts `-Ikernel/include/kernel` from `CFLAGS`), and
the effect is the same in both places: a rule that says what a class of
file is NOT allowed to reach.

The gain beyond correctness is that "everything on the shared list must
be freestanding and toolkit-only" stopped being a comment asking nicely
and became something the build enforces. Verified with `gcc -M` on
`kernel/lib/kfmt.c` both ways -- with the flag it pulls
`userland/libs/libc/include/string.h`, without it `kernel/include/api/string.h` --
rather than reasoned about.

## `printf` is built on a SINK, not on a scratch buffer -- and there is still one formatter

`docs/design/libc-design.md`'s Stage 2. Giving ring 3 a `printf` meant deciding
where the bytes go while a conversion is being produced, and the obvious
answer is the one the kernel already uses: `vga_printf()` and
`klog_printf()` format into a fixed `KFMT_LINE_MAX` buffer and then
write it.

That is right for a diagnostic line and wrong for a C library. It caps
everything a program can ever print at a number `kfmt_print.c` happened
to choose, and the cap is silent -- `k_vsnprintf` reports the length the
result WOULD have had, so a `printf` built this way could detect its own
truncation and still have nowhere to put the rest.

The alternative that a real libc uses is a formatter that emits as it
goes, which `kfmt.c` was already one small change away from: every
conversion funnels through a single `put()`. So `struct out` gained an
optional sink, `k_vsnprintf` and the new `k_vcbprintf` became two entry
points onto one `vformat()`, and the conversions do not know which kind
they are feeding. **There is still exactly one formatter in the tree**,
which was the constraint that mattered -- a private `vfprintf` beside
`kfmt.c` is precisely the duplication the shared-source rule exists to
prevent, and every real libc has one because none of them share a
formatter with a kernel.

Two things about the shape. The sink is called with **one byte at a
time**, deliberately: batching would need a scratch buffer here, which
is the thing being avoided, and the sink this exists for is a stream's
own buffer where a byte costs a bounds check and a store. And `printf`'s
sink is the ordinary `fputc()` path rather than a fast one, so
`printf("a"); putchar('b');` cannot come out in the wrong order.

It also puts Stage 4's `%f` in the right place: a float conversion
becomes a hook inside `vformat()`, compiled only into the ring-3 build,
rather than a second formatter that would have to be kept in step.

## `libc.a` is a second archive beside `libuapp.a`

Same audience question `userland/libs/libc/include/` answered for the headers, one
layer down. A `/bin` program links the C library; a GUI app links the C
library plus Toykit. One merged archive would have made the libc's
audience "SaunaOS apps" rather than "any C program", which is the
opposite of what the port-capable target is for.

`kernel/lib/string.c`, `knum.c`, `kfmt.c` and `heap_core.c` are in
`libc.a` rather than `libuapp.a`, because they ARE the C library's
implementation: `<string.h>`'s inlines call the first two, `snprintf`
and `printf` call the third, and `malloc` is the fourth.

**Link order is `libuapp.a` then `libc.a`, and it is not arbitrary.**
Toykit calls `strlen` and `snprintf`; the C library calls nothing in
Toykit. A linker resolves an archive against what is still undefined
when it reaches it, so the dependency has to come first. Reversing them
fails at link time with undefined `k_*` references from widgets -- loud,
which is the one good thing about getting this wrong.

The split is cheap now and awkward later: every program that comes to
depend on the merged shape makes it harder to separate, which is why it
was done while the libc was three files.

## The C library takes the plain header name; the kernel header gets a `k` alias

Stated once because it has now happened twice and will happen again.

`userland/libs/libc/include/` comes first on the ring-3 include path, because a
program written elsewhere asking for `<string.h>` or `<errno.h>` means
the C library's. Two kernel headers already owned those names:
`kernel/include/api/string.h` (the `k_*` toolkit) and
`kernel/include/abi/errno.h` (the shared error codes). Neither can be
reached from the libc header that displaced it -- both `<name.h>` and
`"name.h"` resolve back to the libc's own file, where the include guard
turns the reference into a silent no-op and every declaration
disappears.

**The rule: the C library keeps the plain name, and the kernel header
gains a k-prefixed forwarding alias** -- `api/kstring.h`, `abi/kerrno.h`
-- whose entire content is a quoted `#include` of its neighbour. Quoted
is load-bearing: a quoted search starts in the including file's own
directory, so the alias reaches the kernel header and cannot reach the
libc's.

The alternative considered and rejected was putting `-Ikernel/include`
on the ring-3 path so both could be spelled `<api/string.h>` and
`<abi/errno.h>`. That resolves the collision and reopens a boundary:
`<kernel/vmm.h>` would resolve too, and "ring-3 code cannot include
kernel internals" is currently enforced by that directory simply not
being on the path. Two forwarding headers are cheaper than an enforced
boundary.

Only those two collide today. `api/` and `abi/` between them also own
`fs.h`, `heap.h`, `timer.h`, `pipe.h` and `query.h`, none of which the
C library wants -- and `time.h` is NOT among them, which is worth
knowing before Stage 5 adds one.

## `struct dirent` became `struct sys_dirent`

POSIX's `<dirent.h>` declares a `struct dirent` with `d_name`, and two
structs cannot share a tag in one translation unit. The syscall ABI's
directory entry had that name; it is `struct sys_dirent` now, across
fifteen files.

The rename is not a concession -- it is the ABI's own convention
arriving late. Every other struct crossing that boundary is `sys_*`
(`struct sys_stat` being the one this most resembles), so `dirent` was
the outlier, and it only looked correct while nothing needed the C name.

The POSIX struct is deliberately NOT a copy of the ABI one with fields
renamed: it carries `d_type` and `d_name` and no `d_ino`, because
`SYS_LISTDIR` does not report an inode and a field that was always zero
would invite somebody to believe it. `SYS_STAT` reports one, and a
caller that needs it has the name to ask with.

## `%f` is a LINKED SPLIT, not an `#ifdef` and not a runtime hook

`kfmt.c` is compiled into the kernel and into ring 3 from one source,
and the kernel is built `-mno-sse`. That is not a stylistic constraint
on floating point -- `va_arg(ap, double)` on x86-64 reads the varargs FP
save area, so the ONE LINE that fetches the argument is SSE, in a kernel
that does not save SSE state on the interrupt path
(`kernel/include/kernel/fpu.h` has why that split is worth copying).

So the conversion sits behind `k_fmt_float()`, and each build links a
different implementation: `kernel/lib/kfmt_nofloat.c` returns 0,
`userland/libs/libc/printf_float.c` formats. **This is not a new pattern in
this module** -- it is exactly the one-header-two-files split
`kfmt_print.c` already uses for the sinks, which is what makes it the
obvious answer once you see it.

Two alternatives were weighed. An `#ifdef` on a `-D` flag added to
`USERLAND_CFLAGS` works and makes the two compilations of one file
differ in behaviour, which is the thing the shared-source rule exists to
prevent -- the flag would be a second, invisible input to what
`kfmt.c` means. A registered function pointer works too and needs
something to call the registration before the first `printf`, which in a
libc with no constructors means either an initialiser check on every
call or a rule nobody can see.

**The kernel returning 0 is a designed failure, not a stub.** It falls
through to the formatter's emit-it-literally path, so `%f` in a kernel
format string appears in the output as `%f`: visible, consumes no
argument, cannot desynchronise the rest of the line. The two silent
alternatives -- printing a garbage number read out of an integer
register, or eating an argument that was never passed -- both look like
data. A KTEST asserts it, and it has to be a KTEST rather than a ring-3
test, because in ring 3 `%f` works.

The same split is where `%f`'s accuracy limit is confined: digits come
from repeated scaling rather than exact arithmetic over the mantissa, so
`printf_float.c` is the entire surface to replace if correctly-rounded
output ever matters. That is the payoff for putting the conversion
behind one function rather than spreading it through the formatter.

## Doom is a vendored port linked into one binary, and it found a printf bug

`userland/third_party/doom/upstream/` is doomgeneric, byte for byte, beside
`userland/third_party/cjson/upstream/` and for the same stated reason one size up: **a
real program nobody working on this repo wrote, built against this OS.**
cJSON (~3,000 lines) proved the C library; Doom (~36,000) exercises the
allocator, stdio over a real 4 MB file, the ELF loader, floating point,
the window protocol and both edges of the keyboard, all at once and for
minutes at a time.

**Linked into exactly one binary** (`EXTRA_OBJS_doom`), which is the
cjson precedent doing real work here: doomgeneric is GPL-2 and SaunaOS is
MIT. The two coexist as an aggregation -- a separate program in the same
repository -- and the per-binary link is what makes "nothing else can
accidentally depend on GPL code" a property of the build rather than a
promise. `userland/third_party/doom/upstream/README.md` says so where somebody editing
it will look.

**Our backend lives OUTSIDE the vendored directory**, in
`userland/third_party/doom/glue/`, so the boundary between third-party and written-here
is a directory boundary rather than a convention. It implements the five
`DG_*` functions and nothing else.

**The file list is WILDCARDED, unlike `EXTRA_OBJS_toywm`'s**, and the
difference is who owns it. The WM's units are ours, so a stray `.c`
there should fail to link rather than be absorbed silently; this list is
upstream's own `SRC_DOOM`, so curating it by hand would mean keeping a
second copy of somebody else's build in step.

**Warnings are off for the vendored tree and the frame-size warning is
NOT.** 36,000 lines of 1990s C does not pass `-Wall -Wextra`, and the
rule for the directory is that nobody may fix it -- so those warnings
are noise nobody is permitted to act on, and noise that would bury a
real one from our own code. The frame-size warning stays (raised to
16 KiB) because it is not style: a frame larger than the 1 MiB guard
below the stack (`UADDR_GUARD_PAGES`) can step over it into the heap.

### Two `KEY_*` vocabularies that cannot share a translation unit

`api/keyboard.h` and doomgeneric's `doomkeys.h` both define `KEY_F2`,
`KEY_F3`, `KEY_F4` and `KEY_F10`, with different values, and neither is
ours to rename. So the app (`userland/apps/apps/doom/doom.c`) includes one and
the backend (`userland/third_party/doom/glue/dg_saunaos.c`) includes the other, and they
meet through `dg_saunaos.h`, which includes neither.

That header carries SaunaOS's codes written out as `TOYKEY_*` literals --
a COPY, which this project normally refuses. What makes it acceptable is
that `doom.c` `_Static_assert`s every one of them against the real macro:
the check compiles in the file that can see both, and a drift in either
direction is a build error rather than a key that quietly stops working.
Without it the failure mode is a wrong constant mapping to a key Doom
does nothing with, which looks exactly like an unbound control.

**Since 2026-09-29 the copies are gone**: Doom reads keys by position
(`on_phys_key`), and an evdev keycode (`abi/input_keys.h`, `INPUT_KEY_*`)
is a third vocabulary neither header defines, so nothing crosses the
seam that needs copying -- see `docs/decisions/gui-compositor.md`, "Ctrl and Alt
reach a window as bits, and a game reads keys by position".

### Enter is 0x0A here and 0x0D in Doom, and the first test could not see it

The port shipped able to open its menu and unable to START A GAME.
`/usr/share/kbs` maps the Enter key to `\n` (0x0A), which is what a terminal
and a line editor want and is not going to change; `doomkeys.h` defines
`KEY_ENTER` as 0x0D. So the menu opened, the arrow keys moved the
highlight, and no item could ever be chosen. Nothing crashed, nothing
logged, and a screenshot of the menu looked perfect.

Translated in `to_doom_key()`, which is what that function is for: both
sides are right for their own world, and the seam is where they meet.
(Backspace is the same shape -- 0x08 here, 0x7f in Doom.)

**THE TEST WRITTEN FOR IT WAS USELESS, AND THAT IS THE LESSON.** The
first version pressed Enter and asserted the screen CHANGED -- and it
passed with the fix reverted, because Doom's attract demo keeps playing
behind the menu, so the screen changes whatever Enter does. A green run
proves nothing until the control has been seen to fail; this one was run
and did not fail.

The oracle that works is the INVERSE: once a new game starts, the player
is standing still, so the screen goes nearly static -- and a demo, by
definition, cannot. Measured both ways: **0.0009** of pixels changing
between frames with a game started, against **0.38-0.67** with the fix
reverted. Three orders of magnitude, where the obvious assertion had
none. It pairs with the existing "DOOM animates" check, since animating
before and still after is a combination only a working Enter produces.

### What the port actually needed, measured rather than assumed

Three things were built for this port in advance. Two of them turned out
not to be required, and saying so is worth more than the tidier story:

- **Key releases WERE required, absolutely.** `DG_GetKey(int *pressed,
  unsigned char *key)` asks for an EDGE; a press-only OS cannot answer
  its signature. And Doom's stock controls are fire on Ctrl, run on
  Shift, strafe on Alt -- three of five are modifier keys, which
  produced no client-visible event at all before they became keys.
- **The 1 MiB image ceiling was NOT required.** Measured at 0.72 MiB
  after `--gc-sections`. The 770 KB figure quoted while planning was the
  sum of the object files' sections; the linker drops what nothing
  reaches. It would have fitted, with 28% to spare.
- **The growable stack was NOT required.** Proven by disabling
  `grow_stack()` and running Doom for 1,750 frames at ~34 fps with no
  fault. It fits in the original four pages.

Both memory changes stand on their own merits and neither was wasted --
but the honest record is that the ceiling was close rather than binding,
and the stack was never the constraint the roadmap had guessed it was.
The roadmap had flagged the stack as the risk and said outright it was
"untested whether Doom's actual stack depth would exceed it". It did not.

### The bug Doom found, which is the whole point of the exercise

Doom died at startup with `W_GetNumForName: STCFN33 not found!` -- a
missing lump, apparently. The lump in `doom1.wad` is `STCFN033`, and
`hu_stuff.c` builds that name with `M_snprintf(buffer, 9, "STCFN%.3d",
j)`. **`kernel/lib/kfmt.c` parsed precision and then ignored it for
integer conversions**, so `%.3d` of 33 produced `33` and Doom asked for a
lump that does not exist.

The header said so explicitly -- precision was "HONOURED ONLY BY THE
FLOAT ONES" -- and justified it by pointing at `%s`, where precision
TRUNCATES and truncating a value is the one thing this file's formatters
may not do. That reasoning was right about `%s` and wrong to generalise:
**precision on an integer can only ADD digits.** The version that
dropped them was the one silently producing a wrong string.

Fixed, with the two corners C specifies and neither of them obvious:

- **The '0' flag is IGNORED when a precision is given**, so `%08.3d` of
  42 is `"     042"` and not `"00000042"`.
- **The two paddings count different things.** The '0' flag pads the
  whole field, sign included (`%08d` of -7 is `"-0000007"`, eight
  characters); a precision pads the DIGITS, sign excluded (`%.8d` of -7
  is `"-00000007"`, nine). The first version of the fix conflated them
  and put one zero too few in front of every negative number -- caught
  by a KTEST written before the code was trusted.

`kfmt.c` is compiled into BOTH RINGS, so this fixed the kernel's own
formatter at the same time. The KTEST that used to assert the old
behaviour (`%.3d` of 5 is `"5"`) now asserts `"005"` and explains why it
changed. **This is the case for building somebody else's program**: the
formatter had tests, the tests passed, and the tests encoded the bug.

## Reading a terminal flushes `stdout` first, and only `stdout`

`printf("Enter a number: "); scanf("%d", ...)` -- the shape of every
"enter a value" program ever written -- printed nothing until the
program exited. `stdout` is line-buffered on a terminal, the prompt has
no newline, and `refill()` in `userland/libs/libc/stdio.c` went straight to
`sys_read`. So the screen stayed blank while the program blocked, and
the prompt and the answer appeared together at `exit()`, on one line.

It was reported as a difference from Linux and Windows, where the same
source is correct, and the report was right. C11 7.21.3p3 lists this
among the moments a line-buffered stream transmits: "when input is
requested on an unbuffered stream, or when input is requested on a
line-buffered stream that requires the transmission of characters from
the host environment". glibc implements it in `_IO_new_file_underflow`
and MSVC's CRT does the equivalent. SaunaOS was the outlier, and
`fflush(stdout)` after every prompt is a workaround for a libc gap
rather than the idiom C asks for.

`flush_stdout_for_read()` now runs before any read that can block --
`refill()`, and the unbuffered path of `fgetc()`.

**NOTHING AUTOMATED COVERS IT, and that is worth saying rather than
implying.** The demonstrator was `/bin/sum`, which existed as this
program and became a checksum calculator; `userland/tests/stdio_test.c`
covers buffering, `ftell` across a boundary and the exit-time flush, but
not this, because observing it needs a stream whose reader BLOCKS and a
`stdout` a test can read back -- the console is neither. The
reproduction is two lines of C at a `$` prompt, and
`docs/roadmap/roadmap.md`'s papercut list carries it.

**`stdout` alone, not every line-buffered stream.** glibc HAS the
general form (`_IO_flush_all_linebuffered`) and ships the narrow one,
because the case being served is a prompt and a prompt goes to
`stdout`; the general form walks the whole stream table on every
refill to serve something nothing has ever wanted. Copy the shape,
not the size.

**Gated on the INPUT stream, not the output one.** The flush fires only
when the stream being read is line-buffered or unbuffered -- i.e. a
terminal. Reading a file flushes nothing, which is both what glibc does
and what stops a program that pipes input through a filter paying a
syscall per buffer. It is cheap when it does fire: `flush_write()`
returns immediately on an empty buffer, so the common case is one
compare.

**Where it is NOT placed, and why.** Not at the top of `fgetc()`: a byte
already sitting in the stream's buffer is not a read, and flushing there
would run the check for every character of a `getchar()` loop rather
than once per refill.

## printf's unknown-conversion path is a bug amplifier, so the case table is exhaustive rather than interesting

`kernel/lib/kfmt.c` is the kernel's formatter and, compiled a second
time into `libc.a`, tolibc's `printf` and `snprintf`. Its handling of a
conversion it does not recognise is to emit the letters literally and
consume no argument — which is the documented behaviour, is deliberate,
and is stated in a comment that calls the alternative "far worse".

The trouble is what it does to a *missing feature*. A conversion nobody
implemented is indistinguishable from a typo, so it takes the literal
path, eats nothing, and **every later conversion in the same call reads
the wrong argument**. A gap therefore corrupts output that has nothing
to do with it, arbitrarily far away from itself, and the symptom points
somewhere else entirely.

Three have shipped:

- **`%.3d`** — precision ignored on integers. Doom asked its WAD for
  lump `STCFN33` instead of `STCFN033` and died at startup with
  `W_GetNumForName: STCFN33 not found!`, which reads as a missing file.
- **`%X`** — missing entirely. `/bin/font` printed `U+%04X slot %d` and
  got `U+%04X slot 103`: the `%X` consumed nothing, so the `%d` read the
  codepoint and the slot number vanished. Diagnosed as a wrong slot
  lookup first.
- **`%p`, `%o`, `%+d`, `% d`, `%#x`, `%hd`, `%hhd`** — found by reading
  the switch after the second one, before anything tripped over them.
  `%p` and `%hu` in particular are what ported C reaches for constantly.

So the rule the case table encodes is that **every conversion and every
flag C defines has a case, including the ones this implementation does
nothing with**. `h` and `hh` are accepted and ignored, because default
argument promotion has already widened a `short` or a `char` to `int`
and there is nothing narrower to read — but they must be *consumed*, and
"does nothing" and "is not parsed" look identical until the argument
after them moves.

**Consumption is asserted separately from rendering**, which is the part
that would be easy to leave out. Each of those cases puts a second `%d`
after the conversion under test and pins its value; a case checking only
the first conversion's own output passes happily while the rest of the
line is wrong — which is exactly how `%X` survived until a person read
an odd-looking slot number.

**The table runs in both rings**, as `klineedit_cases.h` does and for
the same reason plus one. kfmt is compiled twice, so "the same source"
is not "the same behaviour" across two code models and two warning sets;
and its header is one file over two implementations (`kfmt.c` shared,
`kfmt_print.c` kernel-only), so a kernel-only include creeping into the
shared half takes `snprintf` away from userland with no KTEST noticing.
The ring-3 half also goes through `<stdio.h>`'s `snprintf` rather than
`k_snprintf`, so a libc wrapper that had drifted from the shared
formatter is caught rather than agreeing with itself.

`%n` was left out at first as a security footgun — the one conversion
that writes through a caller-supplied pointer. It is in since
2026-11-10: a ported program that uses it got a desynchronised argument
list instead, which is worse than the footgun, and glibc, musl and the
BSDs all have it. Floating point stays behind `k_fmt_float()`,
because `va_arg(ap, double)` alone emits SSE in a kernel built
`-mno-sse`.

## Regex lives in tolibc, not inside grep, and it is an NFA

`grep` needed a matcher and there was none anywhere in the tree — the
only pattern matching in this OS was `strstr`.

**It went into tolibc as POSIX `<regex.h>`** rather than staying private
to the command. That is against this project's usual bar (a second real
caller, not a plausible one) and *with* tolibc's, which is deliberately
the opposite: complete rather than minimal, because its audience is code
not yet written (`docs/design/libc-design.md`). `sed` and `awk` are the obvious
next callers and would each have reimplemented it.

**The engine is a Thompson NFA, simulated, not a backtracker.** A
backtracking matcher is markedly shorter to write and is what most
hand-rolled greps use; it also takes exponential time on `(a*)*b`
against a run of `a`. Patterns here arrive from command lines and files,
which is the same "attacker-shaped data" argument that made `ttf.c`
bounds-check every read. The NFA tracks a *set* of states, so the work
is O(pattern × text) with no bad input. It is Thompson's 1968
construction with Pike's simulation — what RE2 and Go's `regexp` use.

The price is paid in one place and stated in the header: **no
back-references**. They are exactly what an NFA cannot do and what makes
matching NP-hard. glibc supports them as a GNU extension; `regcomp()`
here refuses them by name.

**Jumps in the compiled program are RELATIVE**, which is not a detail:
it is what makes `{n,m}` a `memcpy` of an instruction range instead of a
rewrite of every jump target inside it. Interval expressions are where
regex implementations classically get this wrong.

**`grep` speaks ERE and there is no `-E`.** POSIX grep is BRE — `+ ? |`
literal, grouping spelled `\( \)` — because grep predates the extended
syntax and could not break existing scripts. That is compatibility
baggage this OS has no reason to inherit. `regcomp()` implements BRE
anyway, because it is a lexical difference of about twenty lines and a
POSIX function whose default mode errors would be a worse lie.

## An oracle that shares no code is how an expectation gets checked

`/tests/regex_test` asserts that the engine agrees with a table of
expected spans. Both halves were written by the same person in the same
hour, so it cannot catch the failure that matters most for a spec
implementation: **an expectation that is simply wrong**.

`tools/hostchecks/regex_hostcheck.py` compiles the same table against the host's
glibc and compares. On its first run it agreed on 71 of 74 cases and
isolated three differences, all of which turned out to be deliberate —
and one case where *my* expected span was miscounted had already been
caught minutes earlier by the same table run on the host.

The general rule, and it is the same one `tools/hostchecks/uimg_hostcheck.py`
follows against libjpeg: **when implementing something that has a
specification, find an independent implementation and disagree with it
on purpose.** Every difference is then either a bug or a documented
decision, and there is no third category.

## tolibc stays; porting musl was sized and declined

Asked and answered 2026-08-28, right after dynamic linking landed:
should `/lib/libc.so` be musl instead of tolibc? No -- and the reasons
are structural, not sentimental, so a future session should re-litigate
only if one of them changes.

**musl is Linux-only by construction.** Unlike newlib it has no OS
porting layer; its internals call Linux syscalls directly at hundreds
of sites. "Port musl" therefore means "make this kernel speak enough
of Linux's syscall ABI", and the missing pieces are each a real kernel
project: `fork`+`execve` (musl's `system`/`popen`/`posix_spawn` bottom
out in them; this kernel is deliberately spawn-shaped and has no COW),
`futex` (every musl lock -- pthreads, malloc, stdio -- sits on it;
wait-channels here are kernel-internal), the `*at` family (no dirfd
concept exists), `ioctl` (deliberately dedicated `tc*` syscalls
instead), and a real `struct stat` (deliberately absent -- TFS3 lacks
the fields, and invented zeroes make ported code take wrong branches).
Summed, that is larger than the whole dynamic-linking milestone was.

**And it would cost the compiled-both-rings design.** `kfmt`,
`klineedit`, `heap_core` and `completion` are one source serving ring 0
and ring 3, with shared case tables asserting both builds; errno and
TLS integrate with libsys; strace's decode matches what userland
actually calls. musl can participate in none of that -- the swap
deletes the property that both shells agree what Ctrl-A does because
they run the same lines.

**What IS taken from musl**: individual implementations, with
attribution -- math corner cases, printf edge behaviour, test vectors.
tolibc's bar is already "complete rather than second-caller"; filling
it with battle-tested code keeps everything above.

**When to revisit**: if running unmodified Linux binaries ever becomes
a goal in itself, the prerequisite chain is futex -> per-frame
refcounts -> COW fork -> execve -> the `*at`/stat/ioctl surface -- each
worth building on its own merits or not at all -- and at the end of it
a musl port is nearly mechanical. That would be a Linux-compat
milestone, not a libc swap.

## A second shared library, and what makes one worth building

`/lib/libhash.so` is the first `.so` here that exists to be USED.
`libhello.so` was the loader's Stage-2 proof -- one function of every
relocation shape, a caller that is a test, and nothing else needs it.

**Why a library rather than another member of `libuapp.a`.** Every
`/bin` and GUI program already links that archive, and `--gc-sections`
means a program that never calls a hash pays nothing for one sitting in
it. So the archive was the cheap answer, and it is the wrong one for a
reason the archive cannot fix: `libuapp.a` is *SaunaOS's toolkit*, and a
program built against it takes a private copy of whatever it touched.
Two programs hashing a file carry two SHA-256s in the image and two in
memory. A shared object is one of each, and -- the part that actually
motivated it -- it is a thing a program nobody has written yet can link
without being added to this repo's build at all.

That is the same audience argument `libc.a` and `libuapp.a` already
split on, one step further out: the toolkit is for programs in this
tree, and a `.so` in `/lib` is for programs generally.

**A program names the library, the build does not name every program.**
`ULIB_SO_<program>` in the Makefile, beside the existing
`EXTRA_OBJS_<program>`. Adding the library to the generic `/bin` link
line instead would put a `DT_NEEDED` in all seventy binaries, so every
one of them would load and relocate a library it never calls -- which
is exactly the cost the shared object was supposed to remove. Linux's
answer is the same shape (`-lhash` per target, not a global `LDLIBS`).

**The one thing that had to be checked rather than assumed** was
whether `ld-toy.so` loads a library's OWN `DT_NEEDED`: `libhash.so`
needs `memcpy` and `strcmp` from `libc.so`. It does -- the loader walks
the needed table breadth-first and a library's entries land on the end
of it -- so this needed no loader change. `readelf -d` on the built
`.so` is how that was confirmed, not the source.

**The CRC is compiled three ways from one source**, which is the point
of putting it in `kernel/lib/`: `-mcmodel=kernel` for the GPT code,
`-fpic` for the shared library, and the host's own gcc for
`tools/hostchecks/hash_hostcheck.py`. A GPT header's CRC and `sum -a crc32` cannot
disagree, because there is nothing to disagree with.

## The toolkit is a shared library, and the measurement that decided it

`docs/design/dynlink-design.md` argued, correctly, that a shared libc saves
almost no memory here: `--gc-sections` strips each program to what it
calls, and a `/bin` program calls little. The roadmap carried "decide
whether the widget code becomes a shared library" as a note for months
because nobody had measured the toolkit the same way.

**The measurement.** Summing the text of every symbol each GUI binary
takes from `libuapp.a` (a script over `nm -S`, 2026-09-04): the app's
OWN code is 10-30 KB in every GUI program but Doom and the compositor,
and the toolkit linked beside it is 45-138 KB -- three to ten times the
app. Across the eighteen GUI binaries that was 635 KB of application
text and 1,373 KB of toolkit. Two things drove it that `--gc-sections`
cannot touch: the image and sound codec TABLES (`uimg.c`, `usnd.c`)
reference every decoder, so the 19 KB JPEG decoder rides into About and
Properties because the icon cache touches `uimg`; and the TrueType
rasteriser, `uapp`, `ugfx` and the router are in everything that draws.
`/lib` pages are served from the kernel image cache and mapped BORROWED
into every process, so a `.so` genuinely is one copy.

**What real systems do.** GTK, Qt, `user32.dll`/`comctl32.dll` and
AppKit are all shared, and what they buy is not memory first but ONE
BUILD of the toolkit that every program on the machine runs -- a widget
fix reaches every window without relinking anything. Plan 9's libdraw
and Go went the other way on purpose, so "real systems share their
toolkit" is a majority, not a law.

**The honest payoff.** With five apps open the saving is a few hundred
KB on a machine with hundreds of MB, which is not why it was built. It
was built because the mechanism already existed (`libc.so` is the same
sources compiled twice with `-fpic`; the loader walks a library's own
`DT_NEEDED`; the image cache shares pages), the toolkit uses no TLS and
no constructors so the loader needed no change, and the cost was one
Makefile stanza. `libuapp.a` stays for the static set (init, toywm,
`/tests`), which is why the sources stay in `userland/lib/` and
`userland/libs/ui/` rather than moving to `userland/dynlib/` as an ordinary
library's would.

**What was checked rather than assumed.** `readelf -d` on a GUI binary
shows `NEEDED libuapp.so` then `libc.so`; the `.so`'s own undefined
symbols are libc's and the executable's `sys_*` (resolved exe-first,
the same shape `__errno_location` already relied on); and five GUI
tools plus the whole `/tests` suite passed on the first boot. What was
NOT measured: startup time. Eager relocation of a few thousand more
entries per spawn was assumed to be microseconds, as the design doc
assumes for libc, and a spawn that visibly slowed would be the signal
to measure it.

## `sum` is a checksum calculator with an algorithm table, and its crc32 is not `cksum`'s

`/bin/sum` used to read two integers from stdin and print their sum --
the worked example of an interactive program, and the thing that found
the flush-before-a-blocking-read gap above. The name is the problem:
`sum(1)` is a checksum in every Unix, so a program called `sum` that
adds two numbers is a trap, and it hangs a non-interactive session that
types it expecting a digest.

**The shape is coreutils 9.0's, not 1979's.** GNU shipped
`md5sum`/`sha1sum`/`sha256sum` for two decades and then consolidated
them into `cksum -a`; BusyBox leaves `sum` out of its default config
altogether, and GNU's own manual marks `sum` obsolete and redirects to
`cksum`. So this is one program over a table
(`userland/dynlib/uhash.c`), which is the registry pattern this repo
already applies to `display_driver`, `block_device` and
`syscall_table.c`. A third algorithm is a row.

**A line's shape is the algorithm's own**, and that is what makes the
host an oracle: `crc32` prints `cksum`'s `<decimal> <bytes> <name>` and
`sha256` prints `sha256sum`'s `<hex>  <name>`, two spaces included, so a
manifest crosses between this OS and a Linux box in either direction.
The alternative -- one uniform shape for both -- would have been
simpler to parse and would have thrown that away.

**`crc32` means the zlib/IEEE polynomial, and NOT POSIX `cksum`'s.**
They are different polynomials over different bit orders and agree on no
input at all. This one was chosen because the tree already computes it
for GPT headers, and because it is what zip, gzip, PNG and Ethernet all
mean by CRC32; the cost is that `cksum` on a Linux box disagrees,
correctly, and `cksum -a crc32b` is the one that matches. The man page
says so in its own section rather than in a footnote, because a reader
who compares against plain `cksum` and finds a mismatch will otherwise
conclude this OS is broken.

**`-c` refuses a manifest with no usable line** rather than reporting a
clean run. A file in the wrong format parses as zero checked entries and
zero failures, which is indistinguishable from everything passing -- the
same "what would a broken version still pass" question the test
conventions ask.

## SaunaOS supplies its own compiler runtime, rather than linking libgcc

`unsigned __int128` is not an exotic type on x86-64: `mulq` multiplies
64x64 into 128 in one instruction, so a multiply compiles inline and
costs nothing. There is no 128-bit DIVIDE instruction, so `/` and `%`
on that type become calls to `__udivti3`, `__umodti3`, `__divti3` and
`__modti3` -- names GCC emits and no source file mentions. They live in
libgcc, which every link here deliberately omits (`-nostdlib`, no
`-lgcc`), so the failure mode is an undefined symbol at link time with
nothing in the source to point at.

**The obvious fix is `-lgcc`, and it is refused.** libgcc is the
compiler's runtime, built for a hosted target: it carries unwinding,
soft-float, and transcendental support this OS has no use for, and
linking it puts a second implementation of things tolibc already owns
within reach of the linker. The whole point of `-nostdlib` here is that
what ends up in a binary is code from this repository. Adding one
library to get four arithmetic functions inverts that for a poor trade.

**So `userland/libs/libc/divti3.c` supplies them, and they are checked against
an oracle with arbitrary precision.** `tools/hostchecks/divti3_hostcheck.py` judges
17,022 vectors against Python's integers -- the answer by construction,
not by a second implementation agreeing. The fast path (both operands
under 64 bits, one `divq`) is what `--positive-control` breaks, because
a sweep of large random values would never enter that branch and a
control that reddens the loop would not have noticed.

**`INT128_MIN / -1` is undefined and is excluded deliberately.** Its
true quotient is `+2^127`, which no signed 128-bit type holds -- the
`INT_MIN / -1` shape. libgcc returns `INT128_MIN`; so does this, and
that was confirmed against the host's libgcc rather than assumed,
because "matches libgcc" is the actual contract and the mathematically
correct answer would have failed a correct implementation.

In tolibc rather than `userland/libs/rt/` -- where `__stack_chk_fail`, the
other compiler-emitted symbol, lives -- because tolibc is linked by
every program, static or dynamic, and these are arithmetic rather than
process machinery. The one program that links neither is `ld-toy.so`,
which does no 128-bit division.

## `<limits.h>` includes nothing, and that is what makes `-nostdinc` possible

GCC ships a freestanding `<limits.h>`, but it ends in `#include_next
<limits.h>` to pick up the C library's. With no such header, a
`-nostdinc` compile fails *inside GCC's own copy* -- which is why SaunaOS
could not build anything with host headers excluded until tolibc grew
one.

That matters because `-nostdinc` is the only way to stop a host header
leaking into a userland compile. Nothing here passed it, so any
`#include <sys/socket.h>` in a vendored tree silently resolved to
`/usr/include`'s -- and a library probing with `__has_include` does not
care what the target is, only what is on the path. Combined with GCC
predefining `__linux__` and `__unix__` for every SaunaOS compile, a
portable third-party library concludes it is on Linux and reaches for
interfaces this OS does not have.

**Every integer limit is derived from GCC's own predefines** rather than
written down, so nothing here is a second copy of a number. `CHAR_MIN`
follows `__CHAR_UNSIGNED__` instead of assuming the x86-64 default,
because a `-funsigned-char` build would otherwise be silently wrong.

**`PATH_MAX` is the exception, and it is spelled out on purpose.**
Deriving it from `api/fs.h`'s `FS_PATH_MAX` would mean `<limits.h>`
including the filesystem API -- and this header is pulled in by nearly
every translation unit, ported code earliest of all, so a dependency
here reaches everywhere. `userland/libs/libc/access.c` carries a
`_Static_assert` that the two agree, which turns the duplication into a
build error rather than a thing somebody has to remember.

## mbedTLS is vendored for TLS, and BearSSL was measured and declined

`userland/third_party/mbedtls/upstream/` is Mbed TLS 3.6 LTS, and the candidate it beat
was BearSSL -- which fits this project better on every axis except the
one that decided it.

**BearSSL was the better technical fit, measured rather than assumed.**
293 of its 294 source files compile against tolibc with zero edits (the
one failure is its system RNG seeder, which a backend replaces anyway);
it needs five libc symbols; its generated state machines are committed
so no build step is required; and it is 378 KB of text against mbedTLS's
711 KB on the same compiler flags. mbedTLS needed a jinja2 build step, a
platform port, `MBEDTLS_FS_IO` decisions, and a libgcc symbol this build
does not link.

**It lost on MAINTENANCE, which is the axis that matters for a TLS
implementation.** BearSSL is one author -- 158 of 158 commits -- with
nine commits in four years and no release since 2018. The author still
fixes real bugs (two security fixes in April 2026), and there is no
second reviewer, no advisory process, and no cadence. mbedTLS has a
funded maintainer organisation, published security advisories and many
reviewers. For a library whose entire job is to be correct against a
hostile peer, "somebody is looking at this" outranks 300 KB.

**It also has no TLS 1.3**, which was found by reading
`inc/bearssl_ssl.h` rather than its README -- `BR_TLS12 0x0303` is the
ceiling, and the "1.3" in its documentation is BearSSL's own version
number. That was a second reason, not the first.

wolfSSL was eliminated on licence: GPLv3-or-commercial. The Doom port
survives in an MIT tree because it links into exactly one binary, and a
*shared* TLS library that `wget`, `update` and `httpd` all link cannot
be contained that way.

### What a freestanding build needed, and neither was obvious

**`-nostdinc`.** Nothing else in this build passes it, so a header
tolibc lacks resolves silently to `/usr/include`'s.
`library/x509_crt.c` asks `__has_include(<sys/socket.h>)` to borrow the
host's `inet_pton`, and `__has_include` cares only whether the file is
on the path -- not what the target is. This is what forced tolibc to
grow a `<limits.h>`, since GCC's own ends in `#include_next <limits.h>`.

**`-Uunix -U__unix -U__unix__ -U__linux__ -U__gnu_linux__`.** GCC
predefines all five for every SaunaOS userland compile, because the host
triple is Linux. `library/common.h` reads them, defines
`MBEDTLS_PLATFORM_IS_UNIXLIKE`, and `psa_crypto_random.c` then includes
`<sys/time.h>` for `gettimeofday()`-based fork protection -- meaningless
here, since SaunaOS has no `fork()`. **This applies to any portable
library vendored into this tree**, not just this one.

### Five generated files are committed, and that is the point

Upstream ships templates, not sources, for `error.c`,
`version_features.c`, `psa_crypto_driver_wrappers.{h,c}` and
`ssl_debug_helpers_generated.c` -- produced by Python-with-Jinja2 and
Perl. They are committed so **no SaunaOS build ever needs Python, jinja2,
jsonschema or Perl**. A gate that starts requiring a package a fresh
checkout may not have is the failure that keeps Docker out of
`preflight.sh`. BearSSL commits its T0 output for the same reason, which
is where the idea came from.

### The configuration is written from scratch, and it is the security posture

`userland/third_party/mbedtls/glue/saunaos_mbedtls_config.h` enables what a client
needs and nothing else. Starting from upstream's default and disabling
would have been quicker and leaves DES, Camellia, ARIA, DTLS and the
whole server side enabled -- and `--gc-sections` drops those from the
BINARY but not from the HANDSHAKE. **A suite the config enables is a
suite the client offers and will accept**, so the enabled set belongs
somewhere a person can read it. Measured: 711 KB of text on the default
config against 355 KB on this one.

**A configuration that compiles is not one that interoperates**, and
that cost a debugging session. `MBEDTLS_PKCS1_V21` gives the library
RSA-PSS; `MBEDTLS_X509_RSASSA_PSS_SUPPORT` is what puts
`rsa_pss_rsae_*` in the `signature_algorithms` extension, and
`ssl_tls.c` gates that list on the second macro. TLS 1.3 forbids PKCS#1
v1.5 in CertificateVerify, so without it the client offered only
`rsa_pkcs1_*` for RSA and every TLS 1.3 server holding an RSA
certificate answered with a handshake_failure alert. It built, linked
and could not talk to most of the web. The server's own log
(`tls_choose_sigalg: no suitable signature algorithm`) named it in one
line, after reasoning had not.

## The kernel's debug info is split out rather than compressed

The kernel was 6.1 MB, which is ~22 s of every `remote.py flash` at the
measured 280 KB/s, and the obvious fix -- the one Linux is famous for --
is a self-decompressing kernel. Measuring first gave a different answer.

**4.3 MB of the 6.1 was DWARF, in sections no `PT_LOAD` segment
covers.** GRUB never read a byte of it; `-g` had been paying a file-size
cost with no memory cost and no runtime cost. The four options, measured
rather than estimated:

| | file | needs a decompressor |
|---|---|---|
| as it was | 6.10 MB | -- |
| gzipped as-is | 2.61 MB | yes |
| debug info split out | 1.74 MB | no |
| split, then gzipped | 0.74 MB | yes |

**Stripping alone beats compressing alone**, and does it with no code
running before paging. That is the whole decision. Compression is still
worth having on top, and is a separate change with a separate risk; what
this entry records is that it should not have been the FIRST one.

**`--add-gnu-debuglink` is the piece that makes it free.** The stripped
file keeps a section naming `kernel.debug`, so `addr2line`, `gdb` and
`tools/lib/panic_resolve.py` find the DWARF with no argument and no change
-- verified on all three, including resolving a ring-0 panic address to
`kernel_main (kernel/core/kernel.c:86)` against the stripped binary. The
constraint it buys is that the two files must stay in the same
directory.

**And `build/kernel.bin` had to remain the installed artifact**, not a
second stripped copy beside a fat one. `remote.py flash` verifies by
hashing the LOCAL file against the machine's `/boot/kernel.bin`, so
anything that installed a different file than the one it hashed would
have broken that check -- and five Makefile paths (the disk seed, the
ISO, the USB image, the live ISO, and the flash) would each have had to
learn which copy they wanted. Stripping in place costs none of that.

**A caution for anyone repeating the measurement on a userland ELF.**
The same `-g` is in `USERLAND_CFLAGS`, and the same split would work --
but ring-3 crash reports are resolved by `panic_resolve.py` against
`build/userland/.../x.elf` on this machine, so the debug file would have
to follow each of them. Not done, and not obviously worth it: no
userland ELF is 6 MB.

## GRUB decompresses a gzipped module, so the kernel never needs to

The live ISO carries an ~86 MiB TFS3 filesystem as a Multiboot2 module,
and gzipping it halves the ISO (122 MB -> 59 MB, measured). The
interesting part is who unpacks it.

An in-kernel decompressor was written for this -- `try_live_module()`
sniffing gzip magic, allocating with `pmm_alloc_contiguous()` and
inflating -- on the assumption that the kernel would receive the
compressed bytes. **It never ran.** The first live boot logged the module
at 86016 KiB, the UNCOMPRESSED size, with the "unpacked" line absent:
GRUB had already done it.

**And it is by CONTENT, not by name.** The discriminating experiment: an
ISO with the same gzipped bytes named `live.img`, no extension at all,
still arrived inflated. GRUB's `gzio` decompresses any file it reads
whose first bytes are the gzip magic, so there is no way to hand this
kernel a compressed module through GRUB. The decompressor was deleted
unrun.

**GRUB doing it is also the better arrangement**, which is worth saying
rather than treating this as a consolation. GRUB inflates into the
buffer it was going to allocate for the module anyway, so the peak is
ONE copy of the image; a kernel-side unpack would hold the compressed
module and the inflated image at once, on a machine whose whole reason
for booting live may be that it is short of resources.

**What this cost, and what it is worth knowing for.** It removed the
justification for `kinflate.c` living on the shared-source path: the
live image was to be its ring-0 caller and there is no ring-0 caller
now. The general lesson is the one this repo keeps relearning in other
forms -- check what the layer below already does before building it
again. A boot loader is a layer, and this one has had transparent
decompression since GRUB 2.

## GRUB decompresses the kernel too, which cancelled the boot stub

The entry above records that GRUB unpacks a gzipped MODULE. The obvious
next question was not asked at the time: does it do the same for the
kernel? It does. `gzip -9 build/kernel.bin` is 745 KB, GRUB loads it,
and the kernel relocates and boots exactly as before.

**That cancelled a planned piece of work.** A self-decompressing kernel
-- a stub carrying its own inflate, running in 32-bit mode before paging
and before this kernel's own KASLR relocation -- was queued, and its
entire benefit is what one `gzip` now delivers with no code running
before paging at all and nothing to get wrong. Linux needs
`arch/x86/boot/compressed/` because a PC BIOS hands it no decompressor;
this project's boot loader has had one since GRUB 2.

**The disk needed one line and failed silently without it.** GRUB
decompresses only if `gzio` is in the image doing the reading: the
rescue ISO gets it from `grub-mkrescue`'s full module set, while the
disk's `core.img` carries only what `tools/build/install_grub.py` lists.
Without it the machine produced NO serial output -- indistinguishable
from a dead build, and the kind of failure that would have been blamed
on the compression rather than on a missing module.

**And it settled where the compression code lives.** With GRUB unpacking
both the kernel and the live image, `uinflate.c` has no ring-0 caller
and went back to `userland/lib/`, where its two real callers are. It
kept the caller-supplied scratch it grew while it was briefly shared --
that is worth having in ring 3 too, because it means nothing is hidden
inside a decode, and it is what let the 4 KiB output chunk and the two
Huffman tables come off a stack frame that was three times the budget.

**One line of this entry was written from a fresh install and was
wrong about everything else**: see the entry below. `gzio` being in
the image doing the reading is a property of the MACHINE, and a machine
installed last month has the `core.img` it was installed with.

## An installed machine rewrites its own bootloader, and a flash assumes nothing

The entry above establishes that GRUB unpacks a gzipped kernel where
`gzio` is in its `core.img`, and that `tools/build/install_grub.py` lists the
modules. Both true, and together they hid a third fact: **`core.img` is
written at INSTALL time and nothing ever rewrote it.** The bare-metal
laptop was installed before `gzio` joined that list, so the first
compressed kernel flashed to it was read as raw bytes --

    error: ... grub_multiboot2_load: no multiboot header found
    error: ... grub_loader_boot: you need to load the kernel first

-- and the default menu entry was dead until the rescue entry was
picked by hand at the machine's own keyboard. The evidence that settled
it was a photograph of that screen; the mechanism was confirmed by a
control that installs a `core.img` with `gzio` removed and reproduces
the two lines exactly.

**A kernel install must not depend on a bootloader capability, which is
why Linux ships a self-decompressing bzImage.** `arch/x86/boot/
compressed/` exists so that a kernel package never has to ask what the
installed bootloader can do -- and a Debian kernel upgrade does not run
`grub-install`. So `remote.py flash` sends `build/kernel.bin`, the ELF,
unless the machine can be SHOWN to unpack one.

**Shown, not assumed, and not a flag.** A `--compressed` flag would be a
footgun with a label on it: its precondition lives on the machine and
cannot be checked from the checkout. `core.img` sits in raw sectors
nothing can open and is lzma-compressed besides, so its module set
cannot be recovered by looking at the disk either. The stamp is
therefore written at the only moment anything knows: `install
--bootloader` records the module list it just wrote into
`/etc/grub-core.modules` (beside the core since 2026-11-23, the entry
below), and `flash` reads that back before it dares send a gzipped
kernel. No stamp means the ELF, which every GRUB reads.

**`install --bootloader` is `grub-install`**, and it exists because the
full installer cannot help: it ERASES its target and refuses the disk
the machine runs from, which is right for an install and useless for a
machine that needs one module added. Three things make it safe enough to
run on a live machine:

- **The running disk is the only target.** That is not timidity -- it is
  what makes the layout knowable. Each staged core image carries its
  prefix baked in (`(hd0,gpt2)` against `(hd0,msdos1)`), so writing the
  wrong one produces a GRUB that comes up at a rescue prompt having
  found no config. `QUERY_PARTTABLE` answers for this machine's disk;
  for any other disk it would be a guess.
- **The core image is read back before the boot sector is written.**
  Until that last write the disk still boots the bootloader it has, so a
  mismatch costs nothing -- which is the only window in which checking
  is worth anything. The boot sector is last for the same reason the
  protective MBR is (`partition_write_table()`), and the disk's own
  partition-table bytes at 0x1b8 are carried through it.
- **Nothing else is touched.** No table, no format, no file. The
  previous kernel stays at `/boot/kernel.old` behind the rescue entry,
  which a bootloader refresh does not disturb.

**`/install` joined the synced trees in the same change.** Without it a
machine could never hand on a bootloader newer than its own: the
laptop's `/install/core.img` was three weeks stale, from before `gzio`,
and that is the image `--bootloader` writes.

The sequence is worth remembering as a shape: measure, find the layer
below already does it, delete the thing you built. Twice, on the same
question, a week's worth of planned work each time.

---

## The boot loader's record lives beside the core, and System Update offers a refresh, never writes one

An update replaced every file and the kernel and never GRUB's core
image, so a machine kept the boot loader of the medium it was installed
from: the X99 (2026-11-23) one that set no GOP mode, every machine one
without `videoinfo`. Nothing said so; `install --bootloader confirm` by
hand was the only cure, and nobody knew when to run it.

**Offered, never silent.** Real systems split here. Debian's `grub-pc`
re-runs `grub-install` on every GRUB package upgrade, to the devices it
remembers; systemd-boot updates its EFI file at boot when the installed
one is older; Windows servicing rewrites `bootmgr` unasked. fwupd and
GNOME Software list firmware as an update of its own that a person
chooses. SaunaOS takes fwupd's shape because the core image is the one
write that decides whether the machine boots at all, and a refresh that
failed mid-update would be found at the next power-on, by someone not
looking at the update. So `update` ends with a line, System Update shows
an info bar with "Update boot loader...", and the button asks first with
what is written (`install --bootloader`'s dry run). The write itself is
`base/ubootrefresh.h`, moved out of `/bin/install` so both run one path.

**Any difference counts, GRUB's version included** (the maintainer's
pick over "only a module it lacks"): the staged record carries
`grub-version=` from `grub-mkimage --version`, so a GRUB upgrade on the
build host is offered too, not only a module added to `CORE_MODULES`.
The price is an offer after a build host's GRUB package moves; the
alternative would hide a GRUB bug fix that kept the module list.

**No record is an offer**, worded "may be out of date": every machine
without one was installed before records existed or by the installer
before it wrote one, so its GRUB is older or unknown.

**The record moved from `/etc/grub-core.modules` to
`/boot/grub/core.modules`**, beside the core it describes, because only
there can every writer of a core keep it truthful. `install_grub.py`
builds an image on the host and cannot reach into its TFS3 root;
putting the record in `seed/sync` would have had System Update hand
every machine a record for a GRUB it does not have (`/etc` syncs
`new-only`, so an unedited one would be replaced); `seed/once` goes
stale the moment the host's GRUB rewrites an image's core. The boot
volume is written by whatever writes GRUB -- `install_grub.py`, the
installer's boot stage, a refresh -- and by nothing an update does
(`/boot/grub` is not a synced tree), which is grub-install's own shape
for `/boot/grub/i386-pc`. Readers fall back to the `/etc` file on a
machine refreshed before the move, and the next refresh deletes it.

---

## UBSAN is opt-in, logs and carries on, and is run from a scratch copy

`make UBSAN=1` builds both rings with GCC's `-fsanitize=undefined`, and
`tools/tests/sweep/sanitize_run.py` is how it is run. Three choices in that, each with
an obvious alternative that was measured or considered and not taken.

**Opt-in, not always on.** Measured on the kernel's own objects:
`-fsanitize=undefined` took `.text` from 1.0 MB to 2.6 MB and added
0.9 MB of descriptor data; without the alignment check, 2.2 MB and
0.6 MB. Every check is a compare and a branch on a hot path, and every
automated test here runs under TCG, where that is paid again. Linux
makes the same call (`CONFIG_UBSAN` is a debug option, not a default).
The cost of opt-in is rot, which is why the runner is named by
`tools/runners/ondemand_sweep.py` and carries a positive control.

**Log once per site and return, not trap.** `-fsanitize-trap=undefined`
was the cheap alternative -- +0.27 MB of `.text`, no runtime at all --
but a trap is fatal and reports only an address: no check kind, no
operand values. Logging is Linux's default shape (`lib/ubsan.c`) and
compiler-rt's, and it lets one boot collect every site instead of
stopping at the first. The once-per-site bit is the top bit of the
site's `column`, as both of those use, so a loop cannot flood the klog
ring -- which holds a few hundred lines and is this project's evidence.
`__builtin_unreachable()` is the exception: GCC declares its handler
noreturn, so it reports and then panics (ring 0) or aborts (ring 3).

**Alignment is not checked.** x86 does not fault on an unaligned access,
packed wire structures (USB descriptors, network headers, on-disk
formats) are read in place all over the kernel, and Linux turns the
same check off on x86 for the same reason. Every other check in
`-fsanitize=undefined` is on.

**Both rings from one source.** `kernel/lib/ubsan.c` is compiled into
the kernel and into libc, as `kfmt.c` is; only where a line goes differs
(`ubsan_emit()`: klog with a stack scan in ring 0, stderr in ring 3,
which for a service is the application log). Most of the input this
system parses from strangers -- fonts, MP3, SoundFonts, images, TLS --
is parsed in ring 3, so a kernel-only UBSAN would have missed most of
what it is for.

**Doom and dash are not instrumented.** They are vendored, and their UB
is upstream's to fix; instrumenting them would make every run report
sites nobody here will change, and a report nobody acts on trains
people to skim the list.

**The runner builds a copy of the tree.** `make UBSAN=1 iso` in the
checkout re-seeds `disk.img` and rewrites `saunaos.iso`, and a test
runner doing that unasked is the thing `ondemand_sweep.py` already
refuses to do (`DIRTIES_IMAGE`). Overriding `BUILD`, `ISO` and
`DISK_IMG` was the other way, and does not isolate: `iso/` and `seed/`
are fixed paths shared by every build. The copy costs a cold build
(ccache still helps) and isolates completely.

**What it found on its first run** is why the positive control matters
as much as the report: a real out-of-bounds write in the kernel (the
/lib image cache's check-then-sleep race, 6 boots in 8 before the fix),
a test fake writing through NULL into physical page 0, and signed
left shifts in `fixed.h` and `geom.c` -- none of which any test had
noticed.

---

## KASAN is Linux's generic mode, with a fixed shadow slot and outline checks

`make KASAN=1` builds the kernel with GCC's `-fsanitize=kernel-address`;
`kernel/include/api/kasan.h` has the layout and `tools/tests/sweep/sanitize_run.py`
runs it beside UBSAN. The choices, and the alternatives each beat:

**Generic (shadow-memory) mode, not tags or sampling.** Linux has three
KASAN modes. The two tag-based ones need the top byte of a pointer to
be ignored by the MMU (ARM's TBI, or MTE in hardware); x86-64 has
neither in a form this kernel could use. KFENCE -- a few guard-paged
objects sampled at random -- is cheap enough for production but finds
a given bug only eventually; this is a debug build, where finding it on
the first run is the point.

**A fixed shadow at `0xFFFFC00000000000`, top-level slot 384.** GCC
writes stack redzones straight into shadow memory at a compile-time
offset, so the shadow has to sit at a known address in every address
space. Every kernel address is in the identity map below 512 GiB, so
the shadow is 64 GiB of virtual space in an otherwise unused higher-half
slot, copied into each process's PML4 the way slot 0 is, supervisor-only
and non-executable. Only RAM's share of it is backed: a 256 MiB guest
spends 32 MiB, and everything else maps one shared zero page. The
alternative -- no stack or global checks, and a shadow array anywhere
-- was offered and not chosen: stack and global overflows are half of
what KASAN is for.

**Mapped in two stages.** Stack instrumentation writes shadow from the
first instrumented function, long before there is a frame allocator to
back an eighth of RAM. So `kasan_early_init()` points the whole slot at
one zero page from the first line of C (`kernel_relocate_boot()`), and
`kasan_init()` swaps real pages in over usable RAM once the identity
map covers all of it. Nothing is CHECKED until then; early writes land
in the shared page and are wiped.

**Outline calls, not inline checks.** With the call threshold at 0 every
load and store calls `__asan_{load,store}N_noabort`, so the runtime,
not the compiler, decides what is checkable: a user address, MMIO above
RAM, or anything before the shadow is live is skipped. Inline checks
are faster and would read shadow for every such address -- including
ones with no shadow behind them.

**The heap gets exact bounds and a quarantine.** A block is poisoned
whole and then opened to exactly the size asked for (the size is kept
at the block's end, so `kmalloc_size()` agrees with it), and a freed
block sits poisoned in a 1 MiB FIFO before it can merge or be reused --
Linux's quarantine, without which a use-after-free finds the NEXT
owner's data. The heap's own debug red-zones (`heap debug on`) stay:
they check at FREE time in a normal build; KASAN checks at the access,
in an instrumented one.

**Kernel stacks double.** Redzones grow every frame with an array in it,
and 16 KiB is already the depth budget. Linux doubles `THREAD_SIZE`
under KASAN for the same reason; the frame-size warning goes to 2048.

**Kernel only.** Ring 3's `malloc` is the same `heap_core.c`, but
checking ring 3 is AddressSanitizer proper: a shadow in each process,
`mmap` and signal handling that know about it, and a runtime in libc.
A separate project, and UBSAN already covers ring 3's arithmetic.

## A one-shot boot entry is GRUB's environment block, cleared by GRUB

**The problem.** Picking a GRUB entry needed somebody at the machine's
menu: taking the Lenovo off its kernel debugger for one boot, or a
laptop into its previous kernel, meant a person pressing keys during a
five-second timeout.

**What real systems do.** Linux's `grub-reboot` writes `next_entry` into
`/boot/grub/grubenv`, and `grub-mkconfig`'s header loads it, makes it the
default and SAVES IT EMPTY before booting. systemd's `systemctl reboot
--boot-loader-entry=` does the same through systemd-boot's
`LoaderEntryOneShot` EFI variable; Windows has `bcdedit /bootsequence`,
macOS `bless --nextonly`. Every one of them has the boot manager clear the
choice BEFORE it boots it.

**What SaunaOS does: exactly grub-reboot's shape.** `userland/lib/
ubootmenu.c` writes the 1024-byte block (keeping GRUB's other variables),
`grub.cfg` carries the stanza, and `loadenv` joined the core image's
module list. The obvious alternative -- SaunaOS rewrites `set default=` and
puts it back after a successful boot -- was declined for the reason
every real system clears in the boot manager: an entry that never boots
saunaos would never be put back, and the machine would boot the bad entry
forever. Here a hang costs one reset.

**`/boot` stays read-only.** The one write remounts it read-write and puts
it back, as `remote.py flash` does -- the ESP's mount policy (`mount.c`)
is not loosened for this.

**A machine that could not honour the choice is REFUSED, by name.** A
`grub.cfg` without the stanza, or the core's record
(`/boot/grub/core.modules`) naming a core without `loadenv`, would write `next_entry` and boot the default --
a silent no-op. `reboot --entry` says which, and the Leave page offers
no "Restart into". The laptops needed `install --bootloader
confirm` and the stanza added to their hand-kept `grub.cfg` (done
2026-09-30, both).

## grub.cfg is edited in place by one checked model, and a trial is told by its own word

**The problem.** Changing a boot word on an installed machine meant
`umount /boot`, `mount -w`, hand-editing a copy and `cp`-ing it back --
one typo in a brace and GRUB stops at its prompt, one misspelt word and
the kernel silently ignores it (its flags are matched by substring, with
no registry to complain).

**What real systems do.** Debian never edits grub.cfg: `/etc/default/grub`
plus `update-grub` regenerates it. Fedora's `grubby` edits entries in
place (`--args`, `--remove-args`, `--set-default`), and XP's `bootcfg.exe`
did the same to boot.ini (`/addsw`, `/rmsw`, `/copy`). `bcdedit` edits a
structured store. `visudo` and `systemctl edit` hand out a copy and check
it before installing. `grub-reboot`/`bcdedit /bootsequence` boot an
entry once.

**What SaunaOS does.** `userland/libs/base/ubootcfg.c` keeps the file as TEXT and
an edit rewrites only the lines it owns (a `set`, an entry's first or
boot line), so comments and the one-shot stanza survive byte for byte --
grubby's shape. Generating the file was declined: the repo's `grub.cfg`
is already the build's source, and a second source on the installed
machine would be two truths that can disagree. One model serves
`/bin/bootcfg`, the Boot Manager and the Startup settings page, so the
three cannot check or save differently.

- **The check sorts problems by what they cost.** BROKEN (GRUB would not
  get through: an unclosed brace or quote, no boot line, the default's
  kernel missing) is never saved. RISKY (boots, probably not as meant:
  an unknown word, timeout 0, the stanza gone) needs `--force`. Only a
  problem the edit INTRODUCES blocks, or a fresh machine with no
  `kernel.old` would need `--force` for everything.
- **The word list is generated from `docs/reference/boot-flags.md`**
  (`tools/gen/gen_bootwords.py`), the only list there is -- a second
  hand-kept table would drift on the first new flag.
- **The save is write-new, read back, keep `.bak`, rename in.** FAT32
  has no atomic replace (`RENAME2_REPLACE` is `-ENOTSUP`), so there is a
  moment with no grub.cfg between two synced renames -- the same window
  `upd.c` accepts for the kernel. The `.bak` is what a GRUB prompt loads.
- **A trial carries the word `bootcfg.trial`.** "Which entry did this
  boot come from" first matched the running command line
  (`QUERY_CMDLINE`, new for this) against the entries' words -- and
  named the wrong entry in the first test, because an entry edited
  after boot no longer matches and an untouched one sharing its old
  words then does uniquely. GRUB passes no title. A word of the trial's
  own survives any edit to the others, and the kernel ignores it.

## Release notes are `Release-note:` trailers on commits, cut at the machine's own build

System Update shows what changed before it installs (chosen from
mockups, 2026-10-02). Three sources were drawn with the same 18 commits:
the commit SUBJECTS grouped by area prefix, a TRAILER per commit, and a
paragraph WRITTEN at `--publish`. Subjects cost nothing and read as a
developer's log ("a pid is a field of its slot, not the slot index plus
one"), and most commits -- docs, tests, an ABI rename -- mean nothing to
a person updating. A note written at publish reads best and is a chore
at every publish, so the dev channel would have had none. A trailer is
written ONCE, by the session that made the change and knows what a user
would notice, and a commit without one is simply counted. GitLab's
`Changelog:` trailer is the same shape; Kubernetes' `release-note` block
in a PR is its cousin.

The CLIENT cuts the list, not the server: the notes file is the last
200 commits of the build, and the machine reads until it meets its own
build's commit (the `# commit` of the manifest it last applied) --
apt-listchanges' rule, showing the changelog entries newer than the
installed version. A static file therefore serves every machine however
far behind it is, which a server computing "since X" per request would
not, and `stable`'s snapshot stays a copy. A machine whose build is not
in the list says "Recent changes" rather than pretending to a cut.

The notes are TEXT TO SHOW from an unauthenticated server: one Markdown
string, rendered by the same `uui_markdown`/`umd` pair `/bin/doc` uses,
so there is no second parser of what `**` means.

## A build without GPL code is decided by each port's declared licence

**2026-10-09.** `NOGPL=1` leaves out every program built from a port
whose licence is GPL-only, so a closed product can be built from SaunaOS
without deleting anything by hand. Today that is DOOM alone. The
maintainer asked for it while weighing a move from MIT to GPL-2.0.

Yocto decides the same thing by licence (`INCOMPATIBLE_LICENSE`, each
recipe declaring its own). FreeBSD keeps a knob per GPL component
(`WITHOUT_GPL_DTC`). SaunaOS follows Yocto's shape, cut down: one SPDX
line per port and one rule, "every alternative is GPL or AGPL". A
knob per component would need a new knob, and someone to remember it,
for each GPL dependency.

**Why the programs are declared and not derived.** Each program's
objects (`EXTRA_OBJS_<name>`) already say which ports it uses, and
deriving the drop list from them was the first version. It produced
an empty list: `all:` sits above those definitions and expands its
prerequisites as it is read. So `PORT_PROGRAMS_<name>` names them.
A name left off is then caught by the GATE, not by review: preflight
builds `NOGPL=1` and fails if any object was compiled from a GPL-only
port. Shown red by pointing `PORT_PROGRAMS_doom` at Calculator, a
mistake the licence check cannot see.

**Default unchanged.** Ordinary builds and releases keep DOOM: the
option exists for whoever builds a closed product, and its gate exists
so the option still works the day they need it.

## NetSurf is vendored from a host build's dependency files, generated sources included

**2026-10-12.** `tools/fetch/netsurf_vendor.py` builds NetSurf's headless
front end ON THE HOST with upstream's own Makefiles, then copies into
`userland/third_party/<port>/upstream/` exactly the files that build compiled and the headers
they reached, read off the compiler's `.d` files, and writes each port's
`sources.mk` naming its translation units. The SaunaOS Makefile compiles
those lists.

**Why not a glob, as DOOM and mbedTLS have.** Both of those are one
directory of `.c` files that are all translation units. NetSurf's
libraries are not: libhubbub `#include`s one generated `.c` into
another, so a glob compiles it twice. And NetSurf's tree carries nine
front ends and a dozen optional features; which files a configuration
needs is decided by upstream's Makefiles, and a list kept here would be
a second copy of somebody else's build. The dependency files are that
build's own answer, headers included, so a file nothing includes is never
copied.

**Why the generated sources are committed, as mbedTLS's are, and not
generated at build time, as dash's are.** dash's generators are C
programs in its own tree, built with the host `gcc` the build already
needs. NetSurf's need Perl, gperf and Python, and a build that starts
requiring a package a fresh checkout may not have is the failure that
keeps Docker out of `preflight.sh` (the mbedTLS entry above). The
vendoring tool needs them; the build does not.

**Why the host build is kept around.** The same pinned source built for
Linux is stage 1's oracle (`docs/design/browser-design.md`): its `nsmonkey`
prints what it would draw, so a difference from SaunaOS's is a port or
C-library bug, not an engine one. The work directory lives outside
`build/`, because the Makefile includes every `.d` file under `build/`.

**One generated file is never copied**: `testament.h`, which upstream
writes from the build host and which records the builder's user name,
host name and checkout path. The tool writes a neutral one.

**A host TOOL is pinned and built, never vendored** (stage 6,
2026-10-16): `nsgenbind` turns NetSurf's `.bnd` files and the WebIDL into
the Duktape DOM bindings. It is a bison and flex program, so it is the
generated sources' case again -- the vendoring tool needs bison and flex,
the build does not -- and its OUTPUT is vendored under
`generated/duktape/`, read off the same dependency files. nsgenbind
spells each include with the output directory it was given
(`"build/Linux-monkey/duktape/binding.h"`); the tool rewrites that to
`"duktape/..."`, which `generated/` on the include path resolves -- one
textual rewrite of generated code, where the alternative was the host
build's directory name baked into 669 includes. A host build left by
another configuration is removed first, as its `.d` files would still
name sources this one does not compile (`javascript/none/`).

## Our changes to a vendored port are patch files, applied before the host build

**2026-10-16.** A change SaunaOS makes INSIDE a vendored port is a patch
file under `userland/third_party/<port>/patches/`. `tools/fetch/netsurf_vendor.py`
resets each checkout to its pin, applies the port's patches in name
order, builds the host oracle from that, and copies the result. The
first was NetSurf's `html_redraw_box()` leaving a form control at
`opacity: 0` undrawn.

**Why not edit in place, with a list of edits (Chromium's
`README.chromium`).** The tool `rmtree`s every port directory it owns
before copying, so an in-place edit disappears at the next re-vendor
and nothing says so. A patch that no longer applies stops the tool
instead -- the stale change is found at the re-vendor, by the person
re-vendoring, not weeks later as a regression. That is FreeBSD's ports
(`files/patch-*`), Debian's `debian/patches/` and Firefox's
`mach vendor` with `moz.yaml` patches.

**Why before the host build, not after the copy.** The host build is
stage 1's oracle (`browser_hostcheck.py`). Patching only the copy made
the oracle unpatched NetSurf, so every patched behaviour would read as
a port bug. Applying to the checkout gives both sides the same source,
and the copy carries the patch with no second application.

**Why not move NetSurf out of `userland/third_party/<port>/upstream/` and own it.** That is
a fork: the right shape for a library we stop following, the wrong one
for an engine whose upstream fixes we want at the next pin. The licence
was never the obstacle -- MIT and GPL-2.0 both allow changes; GPL-2.0
asks that a changed file say so, which each hunk does ("Changed for
saunaos, <date>").

**The link-time hooks stay.** Seven `--wrap` hooks replace whole
functions from outside (`ns_boxfix.c` and the rest). A patch is for a
change INSIDE a function -- `html_redraw_box()` recurses through
`html_redraw_box_children()` in the same object file, and `--wrap`
redirects only undefined references, so it never sees the recursion.
They are not converted until one is touched.

## SVG is libsvgtiny over expat, drawn by our own path plotter

**2026-10-16.** NetSurf's `svg.c` handler over libsvgtiny (NetSurf's own,
MIT), which parses through libdom's XML binding, which needs expat (MIT,
vendored at its release tag by the same tool). libsvgtiny flattens arcs
to curves and gradients to flat triangles, and hands the front end
paths: `p_path()` in `userland/utils/webcontent/ns_plot.c` flattens the curves
and fills each path as ONE shape under the NONZERO rule through
`upix_mask_fill_rule()`, then strokes each contour, both anti-aliased.

**Why not librsvg**, NetSurf's other SVG option: LGPL, Rust, and cairo
under it -- a toolchain and a graphics library the tree has neither of,
for a renderer whose extra fidelity (filters, text on paths) is not what
a page's logo and icons need. libsvgtiny is upstream's default and is
what NetSurf's own builds ship.

**Why expat and not libxml2**, libdom's other XML binding: expat is the
size of the job (a few files), MIT, and fuzzed for decades; libxml2 is
an order of magnitude more code for features (XPath, validation) nothing
here calls. Its hash salt comes from `getentropy()`, added to tolibc over
`SYS_GETRANDOM` for it -- without one expat seeds from the clock and is
open to hash flooding from a hostile document.

**Why nonzero, and why one shape.** SVG's default `fill-rule` is
nonzero, and libsvgtiny does not pass the rule on: a letter's counter or
a ring's hole is a contour wound the other way, which nonzero cuts and
two same-way contours fill where they overlap. The old plotter joined
every subpath into one even-odd polygon of chords, which drew a hole
there and a seam between subpaths everywhere.

## The OS is SaunaOS; the old name stays only where changing it would break something

toy-os was renamed SaunaOS on 2026-10-27, and the maintainer chose the
widest scope: not only what a person reads, but paths, file names,
macros, environment variables and the repository. One form outside the
displayed name, `saunaos` -- `saunaos.iso`, `/etc/saunaos.conf`,
`SAUNAOS_*` -- where toy-os had two (`toy-os`, `toyos`).

What real systems do is narrower. macOS kept `/System/Library` and
Darwin through two renames of the product; `/etc/os-release` separates
`NAME` from the `ID` tools match on; Windows ships 64-bit code in
`System32`. Renaming the identifiers too is the more expensive choice,
and it cost three things that a display-only rename would not have:

- **Installed machines move their files at boot.** The kernel reads
  `/etc/saunaos.conf` at `INIT_CONFIG`, before any service could run,
  so `vfs.c`'s `rename_from_toy_os()` moves `/etc/toyos.conf` and
  `/var/log/toyos.log{,.1}` right after the root mount -- only where the
  new name is free, so a machine with both keeps both
  (`tools/tests/sweep/rename_migrate_test.py`). A one-shot SERVICE, the shape
  `bootmigrate` had, would run too late.
- **Some old names are part of the past and stay.** Git history is not
  rewritten (every cited SHA would go stale), so old commits are
  authored `toy-os <noreply@toy-os.local>`; releases up to v0.5.0 ship
  `toy-os-live.iso` and `toyos-usb.img.gz`, which `run_release.sh` still
  finds; the docs that describe those events keep the names they had.
- **Some old names are identifiers inside users' files and must not
  change**: Paint's OpenRaster namespace URI and its `toyos:` attribute
  prefix (`uora.c`) are written into every `.ora`, so a file saved before
  the rename still reads back. The reader matches the prefix LITERALLY,
  length and all -- the sweep's `saunaos:` broke every text layer, which
  `paint_test.py` caught.

The vendored ports (`userland/third_party/<port>/upstream/`) and their patch files keep their
"Changed for toy-os" comments until each port is next re-vendored: they
are copies, edited only by the vendoring tools, and a patch that no
longer matches its port is a worse problem than an old comment.

The `toy*` COMPONENT names -- `toywm`, Toykit, `tosh`, TFS3 -- stay, like
`ext4` and Xorg on Linux: they are what process tables, service files
and crash reports on installed machines match on. The logo changed with
the name, from three toy bricks to three sauna stones in the same
outline, so the Start button kept its shape.

## tools/ is split into folders by role, and a test's folder is its runner

Until 2026-11-02 `tools/` was one flat directory of ~410 scripts, and
three runners -- `preflight.sh`, `gui_regress.py`, `ondemand_sweep.py`
-- each kept a hand-written list of the tests it ran, with per-row
tables beside them (guest flags, preconditions, measured costs). A test
added to `tools/` and to no list ran never; `check_tool_coverage.py`
existed to catch that, and only for `*_test.py` -- `faulttest_run.py`,
`frame_balance.py`, `mem_stress.py`, `regex_hostcheck.py` and
`terminal_probe.py`'s place had all slipped past it.

What real systems do: Linux's kselftest gives each subsystem a directory
under `tools/testing/selftests/` with a Makefile naming its programs;
LLVM's `lit` discovers every test file under a directory and reads
`REQUIRES:` lines from the file itself; Firefox's `mach` and Rust's
`x.py` put one command in front of all of it. SaunaOS takes lit's shape
for the metadata (a `RUNNER = {...}` literal, read with `ast`, never
imported), and goes one step past kselftest for membership: the FOLDER
names the runner, so there is no list at all -- membership cannot drift
from the file system because it IS the file system. `tools/t` is the
`mach`.

**Why the folder is the runner rather than the area** (the maintainer's
pick, over `tests/fm/`, `tests/usb/`...): with the runner in the path,
"in no runner" is impossible by construction; with the area in the path
it would be a header field one could omit, and a check would have to
catch it. The area is a name fragment instead (`tools/t test fm`).

**Why no forwarding shims at the old paths** (also the maintainer's
pick): ~2,700 references were rewritten mechanically, and a shim per
old name would have kept `tools/` a flat listing of ~400 names, which is
the thing being fixed. Old commit messages keep the old paths;
`git log --follow` and `tools/t which NAME` bridge them.

**Why a flat import namespace** (`toolpath` puts every folder on
`sys.path`): 24 tools import `filemanager_test` and others import each
other across what are now folders. A package layout would have meant
rewriting every one of those imports and every `python3 tools/x.py`
invocation into `-m`; the flat namespace keeps both working, at the
cost of a unique-basename rule that `toolpath` enforces on load.

**Why the GUI suite's start order comes from the run history**: its
`COST_S` table was hand-measured once and drifted (`paint`, now among
the slowest tools, was not in it at all); `test_history.py` already
records every run's duration, so the median of the last ten passes is
measured, current and free.

**Why the GUI suite still boots every guest** (the fourth track of the
same round, measured before building): a snapshot taken with the
desktop up and restored per tool (`vm.py savevm` / `--loadvm`, a qcow2
overlay over a fresh image) reached a live desktop in 4.1 s against a
cold boot's 6.6 s, while the tools themselves ran 21 s (`uidemo`) to
110 s (`notepad`) either way, with identical results. About 2.5 s a
tool is 1-2% of the suite, not worth a QEMU line that must match the
saved one device for device; openQA's snapshots pay off because its
boots are minutes long. The time is in the tools, not the boots.
Re-measured 2026-11-18: 5.3 s restored against 8.6 s cold, and 5.1 s
of EVERY start -- cold or restored -- was `iso_guard`'s check walking
the source tree. The suite checks its media once per run now
(`iso_guard.checked_env()`), which takes more off each start than a
snapshot would, with no QEMU line to keep matched.

## The compiler on the machine is GCC with binutils, because only GCC gives C++

**2026-11-04.** The planned on-machine compiler (`docs/design/cc-design.md`)
is GCC with binutils, given an `x86_64-saunaos` target by patch files
and fetched at a pinned version, not TCC vendored in `userland/third_party/<port>/upstream/`.

**Why not TCC, the obvious hobby-OS answer.** TCC is one binary with its
own assembler and linker, small enough to vendor, and about a third of
the work. It compiles C only, and there is no small C++ compiler to pair
it with -- the real ones are GCC and Clang. Wanting C++ at all therefore
meant GCC eventually, and TCC first would have been a second compiler
whose port and driver GCC's own driver then replaces. GCC also brings
real optimisation, every GNU extension ported code leans on, the stack
protector the tree builds with, and the same compiler on both sides of
the corpus comparison.

**Why not a smaller compiler with its own linker (xcc).** Its linker
handles three x86-64 relocation types and silently skips the rest;
tolibc is built `-fpie -mno-direct-extern-access` and full of GOT
relocations, so a program linked against it would be quietly broken.
The compilers that emit assembly (slimcc, kefir, cproc) need an `as`
and an `ld`, which is the three-projects problem.

**Why not Clang.** One compiler for every target is its strength, which
SaunaOS, one target, does not use; LLVM is larger than GCC to build and
needs a C++ runtime just the same. GCC is also what SaunaOS is built
with today, so its quirks are already known here.

**What it costs, accepted.** About twice the work (6-12 sessions,
estimated), libstdc++'s and GCC's demands on tolibc, a download that
puts the toolchain build behind `EXTRAS=1`, and tens to hundreds of MB
on disk. It is still NOT self-hosting: `nasm`, the Python under
`tools/` and the ISO tools stand between it and SaunaOS building itself.


## The source tree is grouped by role under `kernel/` and `userland/`, and a port is one directory

**2026-11-04.** The source tree is being reorganised by role --
`userland/{apps,services,utils,drivers,libs,subsystems,third_party,tests}`
-- with a manifest per component and `libuapp` split into named
libraries; `docs/design/tree-design.md` has the stages (stage 4 made w16 a
command, `utils/w16/`, so there is no `subsystems/`). A vendored port is
`userland/third_party/<port>/` with `upstream/` (the vendored source),
`patches/` (our patch files) and `glue/` (our code that builds it).

**Why keep `kernel/` and `userland/` at the top, when Haiku (`src/`) and
FreeBSD flatten the ring away.** SaunaOS's include rules are by ring
(`kernel/include/{api,abi,kernel}`, `userland/libs/libc/include/`), and the top
level is where a reader meets them; SerenityOS keeps `Kernel/` and
`Userland/` for the same reason.

**Why one directory per port, not `ports/` beside `backends/`.** The two
were joined only by name, so a port's glue, patches and source were
three places to look, and a tool walking one never saw the others. One
directory per component is the rule the rest of the tree is moving to;
`upstream/` keeps what the old split protected -- the vendoring tool
removes and recopies `upstream/` and nothing else, so `patches/` and
`glue/` beside it are never touched by a re-vendor. Chromium's and
Fuchsia's `third_party/<name>/` are the shape.

**Why moves go through `tools/dev/tree_move.py` and a table.** A
hand-done move of a directory referenced from the Makefile, `tools/`,
`docs/` and source misses references silently; the tool rewrites at a
path boundary and refuses to finish while an old root is still named.
`git mv` keeps `git log --follow` and `blame` working, so no history is
rewritten.


## The cross compiler's defaults are the tree's ABI flags, and its sysroot is a symlink in its prefix

**2026-11-08** (`docs/design/cc-design.md`, stage 1). `x86_64-saunaos-gcc`
with no flags compiles and links a program the way the Makefile builds
a static `/bin` program: `gcc/config/saunaos.h`'s specs add `-fpie
-mno-direct-extern-access -mstack-protector-guard=global
-ftls-model=local-exec -fstack-protector-strong`, `-mrelax-relocations=no`
to the assembler, and the link line `-n --gc-sections -T
saunaos.ld crt0.o <prog> -lgcc sys.o stack_chk.o sigtramp.o tls.o -lc
-lgcc` -- since 2026-11-17 the `-static` one: the default became the
dynamic `DYN_LINK` line ("The compiler links dynamically by default",
below). Each one is spelled `%{!other-form:...}` so a user's own flag
wins.

**Why defaults, not a wrapper script.** A program built with this
compiler links the same `libc.a` the tree built; a default that differs
from the tree's is an ABI break nothing reports (a `%fs:40` canary
against a libc whose guard is a global, a copy relocation against a libc
that reaches data through the GOT). The specs are the one place GCC
lets a target say that, and they travel with the driver to stage 3.
(2026-11-19: the guard became GCC's default `%fs:0x28` in the tree and
the specs alike, and `-ftrampoline-impl=heap` joined the defaults --
docs/decisions.md has both.)
`-fpie` is a CC1 default rather than `--enable-default-pie`, because the
latter also makes the DRIVER pass `-pie`, and the kernel loads only
`ET_EXEC`.

**Two of the tree's flags are deliberately NOT defaults.**
`-ffreestanding`: this is a hosted target with a C library. And
**`-mno-red-zone`**: nothing in ring 3 needs it -- the one thing that
writes below a user `%rsp` behind the program's back is signal delivery,
and `kernel/proc/signal.c` skips `SIGFRAME_RED_ZONE` (128 bytes) first.
The flag came into the userland line with the kernel's (it predates the
history import); mixing red-zone and no-red-zone code is safe, so the
compiler keeps the SysV default and the tree's objects keep theirs.

**Why the sysroot is a symlink.** GCC and ld are configured
`--with-sysroot=<prefix>/x86_64-saunaos/sysroot`, which, being under the
prefix, both resolve RELATIVE to their own binaries; that path is a
symlink to the checkout's `build/sysroot` (`make sdk`). An absolute
`--with-sysroot=<checkout>/build/sysroot` would bake one checkout's path
into the binaries (worktrees use another's `TOOLCHAIN=`), and
`--with-build-sysroot` alone would leave the installed compiler with no
default sysroot at all. The prefix itself is `toolchain/local/`, outside
`build/`, so `make clean` keeps a six-minute build and the symlink picks
up the next `make sdk`. Stage 3's compiler is configured with `/`; the
specs reach every path through `%R`, so they carry over unchanged.

## C++ runs on glibc's constructor order, registers its unwind tables from libc, and has POSIX threads

**2026-11-08** (`docs/design/cc-design.md`, stage 2). Constructors, destructors
and exception unwinding came in together, with `g++` and libstdc++ in
the cross toolchain. Four choices a later session would otherwise
re-argue.

**The order, and who runs what, is glibc's -- measured on the host's
2.44, not recalled.** An executable with a preinit array, a
constructor, a destructor and an `atexit` handler, linked against a
library with a constructor and destructor, reported its callers through
`dladdr()`: `ld.so` runs the preinit array and the library's
constructor, libc's `__libc_start_main` runs the executable's
constructor, and `ld.so`'s `_dl_fini` runs every destructor AFTER the
`atexit` handlers -- the executable's, then the library's. SaunaOS
keeps that order and that split with one move: `ld-toy.so` runs the
libraries' initialisers when libc asks (`ldso_api.h`'s `run_init`),
not before it jumps to the entry point, because a constructor may touch
`errno`, which is `__thread`, in a TLS block only the executable's crt0
installs. crt0 passes its own arrays' bounds to libc
(`userland/libs/libc/start.c`), since libc.so cannot see a hidden
symbol of the program that loaded it -- the handoff glibc's old
`__libc_csu_init` made. A library's dependencies are initialised first
by a depth-first walk of DT_NEEDED, which is what glibc's dependency
sort gives; reversing the breadth-first load order is the obvious
shortcut and gets a library named before its own dependency wrong
(`/tests/initfini_dyn_test` is that case). musl's code was not
available to check here, so nothing is claimed for it.

**The unwind tables are REGISTERED, by libc's start code -- not found
through `dl_iterate_phdr()`, and not registered by `crtbegin.o`.
SUPERSEDED 2026-11-17** by "The compiler links dynamically by default,
and libgcc FINDS unwind tables through dl_iterate_phdr()" (below): a
dynamic program's libgcc is out of libc.so's reach. As it stood: Linux
finds them through `dl_iterate_phdr()` and `PT_GNU_EH_FRAME`, but GCC
16's libgcc enables that path (`unwind-dw2-fde-dip.c`) for a fixed list
of systems -- glibc, Bionic, Linux, the BSDs, Solaris -- so SaunaOS
would need a line in libgcc's logic and in `crtstuff.c`, which
`cc-design.md`'s stop list forbids. Every other target takes the
registry, `__register_frame_info()`, which gcc's `crtbegin.o` calls --
and it cannot here: its call to the weak function is PC-relative, a
weak symbol nothing defines is address 0, and 0 is out of reach of an
image at `0x8000000000` (the first link failed on exactly that). So
`start.c` makes the call through the GOT, before any constructor, if
the program carries libgcc's unwinder at all; `link.ld` provides
`__eh_frame_start` and writes the zero-length entry `crtend.o` would
have; crt0 defines `__dso_handle`, which g++ passes to `__cxa_atexit`.
`dl_iterate_phdr()` is in tolibc and `ld-toy.so` anyway, for the code
that does walk program headers, and so that switching to the Linux path
later is a libgcc line rather than a libc job. What the registry costs:
a shared library's tables are not registered (no C++ `.so` exists yet),
and the first throw sorts the table once.

**The thread model is POSIX, not single.** SaunaOS programs are
threaded, and libstdc++ built `single` would make every `static` local's
guard, every `shared_ptr` count and the unwinder's object list
unsynchronised, and would have no `std::thread`, `std::mutex` or
`std::condition_variable` at all. The cost was tolibc's: pthread keys,
mutex types and recursive mutexes, rwlocks, `pthread_cond_timedwait`,
condition attributes, and deferred cancellation (libstdc++'s configure
test names `pthread_cancel`). `t-gthr-noweak` makes libgcc's references
to them strong, as they live in libc.a rather than a library a weak
reference could miss.

**libstdc++ lives in the toolchain's prefix, not the SDK and not the
disk.** GCC installs it under `toolchain/local/x86_64-saunaos/{lib,
include/c++}`, beside the compiler that uses it, and `make sdk`'s tree
-- which is replaced whole -- never holds it. It reaches the disk with
stage 3, when a `g++` runs there: before that it is tens of MB of
headers and archives nothing on the machine can read.

## The C++ runtime is a shared library by default, as on Linux

Chosen 2026-11-19. `x86_64-saunaos-g++` links `/lib/libstdc++.so.6` and
`/lib/libgcc_s.so.1` unless told `-static-libstdc++ -static-libgcc` (or
`-static`). Kept static, every C++ program carries its own copy of
libstdc++ and its own unwinder. That costs about 0.7 MB a program, and a
C++ plugin `dlopen()`ed into a C++ program brings a second runtime, with
its own exception globals and its own `std::call_once` state. One shared
runtime is what a large C++ port (a browser engine, Qt) assumes.

- **One unwinder, `libgcc_s.so.1`**, which `libstdc++.so.6` names: a
  throw crosses the program, the runtime and any C++ library through
  one registry. The driver knows it exists only through `t-slibgcc` in
  the target's tmake file (`toolchain/patches/gcc/0003`). Without it the
  specs say `-lgcc`, which with a shared libgcc no longer holds the
  unwinder.
- **On the image only while the toolchain has it**: the seed step copies
  both from the prefix into `/lib`, never under `NOGPL=1` (libstdc++ is
  GPL-3 with the runtime exception, which a NOGPL image keeps out
  anyway). A checkout without a toolchain builds no C++ program to need
  them.
- **The compiler on the machine stays `--disable-shared`.** It is linked
  `-static` by design (`docs/design/cc-design.md`, stage 3), and a program it
  builds links libstdc++ statically.

## The compiler links dynamically by default, and libgcc FINDS unwind tables through dl_iterate_phdr()

**2026-11-17** (`docs/design/cc-design.md`, "Dynamic by default"; asked for by
SDL in the SDK, `docs/design/sdl-design.md` stage 3). Two picks of the
maintainer's, the second forced by the first.

**Dynamic is the default, `-static` the way out** -- over a static
default with a SaunaOS-only flag asking for dynamic. `/bin`'s programs
are already dynamic (ld-toy), so the cross compiler was the odd one out,
and Linux, SerenityOS and Haiku all default dynamic: a build system that
knows nothing of SaunaOS gets the link the OS's own programs have, and
`pkg-config`/`sdl2-config` need no extra flag. sdl2-compat cannot work
any other way -- it `dlopen()`s `libSDL3.so.0`. A `-dev` symlink's job is
a linker script in `/usr/lib` (`INPUT(/lib/libc.so)`), which needs no
symlink on the disk and which ld resolves inside the sysroot when cross
linking.

**libgcc finds unwind tables through `dl_iterate_phdr()`, Linux's path,
and the registry is retired** -- over registering every loaded object's
tables from a preinit function in the program, which would have needed
no GCC patch. The registry broke the day the default went dynamic:
libgcc's archive hides its symbols, so `libc.so`'s start code -- whose
weak `__register_frame_info` used to bind inside a static program --
found nothing in a dynamic one, and the first `throw` terminated. A
program-side registration would cover the program and its load-time
libraries but never a library `dlopen()`ed later (sdl2-compat's
libSDL3, any plugin). The cost is one block in libgcc's
`unwind-dw2-fde-dip.c` (`toolchain/patches/gcc/0002`), the same per-OS
block Linux, the BSDs and Bionic each have -- the one exception to
`cc-design.md`'s stop line on GCC logic, taken knowingly. `dl_iterate_phdr()`
had been in tolibc and ld-toy since stage 2 for exactly this switch.

## tolibc's long double maths is the x87's, and its four special functions are double precision

C99's `<math.h>` is every function three times, and the `long double`
third is the odd one on x86-64: the type is the x87's 80-bit extended
format (a 64-bit mantissa), which no SSE instruction touches. libstdc++
needs all of it before `<cmath>` gets any of the C99 half
(`docs/design/cc-design.md`, stage 2), so "leave `long double` out" was not on
offer. Two shapes were:

- **Real 80-bit results.** glibc and musl both do this on x86-64. musl's
  `expl`, `logl`, `log1pl`, `atan2l`, `sqrtl`, `fmodl` and the rounding
  family are x87 assembly -- `f2xm1`, `fyl2x`, `fyl2xp1`, `fpatan`,
  `fsqrt`, `frndint`, `fprem` -- and its `sinl`, `lgammal`, `erfl` are C
  over long double with their own 80-bit coefficient sets (from OpenBSD
  and Cephes). (musl's shape stated from memory; its source is not on
  this host.)
- **The double function, widened**: `sinl(x)` as `sin((double)x)`. One
  line each, and about 2^11 ulp of the long double -- double precision,
  nothing more -- and wrong in RANGE, not just digits: `expl(11000)` is
  finite in long double and infinite through a double, `logl(1e4000)` is
  a number and `log(inf)` is not.

**tolibc does the first wherever the x87 has an instruction for the job,
and the second only for erfl, erfcl, lgammal and tgammal.** The x87
instructions are each about an ulp of the 64-bit mantissa; what the C
around them adds is getting the arguments to them exactly -- `expl`
reduces by `k*ln2` with ln 2 in two pieces before `f2xm1`, the logs take
`fyl2xp1` on `x - 1` near 1, and `powl` carries `log2(x)` as a double
long double from an atanh series so that `y*log2(x)`, up to 16,384 in
size, loses nothing before the final `2^f`. `sinl`, `cosl` and `tanl` are
NOT `fsin`/`fcos`/`fptan`, whose built-in reduction uses a 66-bit pi:
they use the same Payne-Hanek reduction as the double functions (2/pi
to 16,896 bits, generated from integers by `tools/gen/gen_libm_tables.py`)
and Taylor polynomials in long double, which on |x| <= pi/4 reach 2^-82
with ten terms. Measured against the host glibc
(`tools/tests/sweep/libc_diff.py --only math`): 1 to 3 ulp for every
one of them, the exact ones 0.

**The four special functions are the double ones because a real 80-bit
erf or lgamma is a fitted coefficient set per interval** -- no source
for one is on this host, fitting minimax rationals to 2^-64 is a project
of its own, and nothing in the tree asks for more than double precision
from them. They are not merely `(long double)erf((double)x)`, though:
past double's range they are long double arithmetic (erfc's asymptotic
tail beyond x = 26, Stirling for gamma past 171.6 and below -169), and
a long double argument is not rounded away -- `f(xd) + f'(xd)(x - xd)`,
with the digamma function for the gamma pair, which is what keeps
`lgammal(1 + 2^-63)` the tiny negative number it is and
`tgammal(-1 + 2^-64)` finite. Measured: 2^11 to 2^15 ulp of the long
double result. Replacing any of the four with a real 80-bit version is
local to `math_ld_special.c` and its bound in `MATH_BOUNDS`.

**The double functions are fdlibm's, and float is double rounded once.**
fdlibm's algorithms and coefficients are where glibc's and musl's
descend from, and they measure at 1 ulp of glibc for the elementary
functions (most of them equal to the bit), 2 for erfc and lgamma, 6 for
tgamma. Every float function is its double function rounded to float --
what glibc's own `expf`/`powf`/`sinf` do internally -- which measures 0
or 1 ulp against glibc's correctly rounded CORE-MATH float set. A
separate float polynomial set (musl's choice) would be faster and is a
second thing to get wrong. `fma`, `fmaf` and `fmal` are exact integer
arithmetic in every rounding mode, since x86-64's baseline has no FMA
instruction; the Dekker double-double shortcut is wrong in a
double-rounding corner near halfway cases, which is the corner an fma
exists for.

**What this costs on an emulator, said plainly**: the long double
transcendentals run on whatever computes `f2xm1`, `fyl2x` and `fpatan`
-- the guest's CPU, or the emulator's model of it, and an emulator that
computed them through a host double would make every `long double`
result double precision. `userland/tests/libm_test.c` checks a table of
them on the guest against the host's glibc at the same bounds as the
host harness, so a machine that disagrees fails there; QEMU 11.1's TCG
passes it (2026-11-08), and a break of about 8 ulp in `expl` turned it red.
Older QEMUs are the matrix's question, not measured here.

## The compiler on the machine is opt-in, staged as /usr, and never in a NOGPL image

**2026-11-08** (`docs/design/cc-design.md`, stage 3). GCC and binutils that run
ON SaunaOS are built by one target, `make native-toolchain`, into a
gitignored staged tree, `toolchain/native/usr`. The seed step copies it
to the image's `/usr` WHEN IT EXISTS and `NOGPL` is off; nothing else
builds it, so a default `make iso`, a clean clone and CI's build carry
no compiler. GNU make (stage 4, 2026-11-09) joins the same tree under
the same rules -- built by the same target, its own fetch row
(`native-make`, GPL-3, licence shown), never under `NOGPL=1` -- because
it is GPL-3 too and is only useful beside the compiler.

**What real systems do.** Debian and Fedora put the compiler in a package
the base install does not pull in (`build-essential`, `gcc`); FreeBSD
ships clang in base and builds it unless `WITHOUT_TOOLCHAIN`; SerenityOS
builds GCC as a port, installed on demand. SaunaOS has no package
manager, so the package's shape -- present only when asked for -- is a
build target and a directory, and the layout inside it is a
distribution's: `/usr/bin/{gcc,cc,...}`, `/usr/libexec/gcc/<target>/<ver>`,
libgcc and libstdc++ in `/usr/lib` beside the SDK, the C++ headers in
`/usr/include/c++`. The driver is `--prefix=/usr --with-sysroot=/`, so
the specs -- the cross compiler's, `gcc/config/saunaos.h` -- name the
same SDK paths on the machine that the host's sysroot has.

**Why opt-in rather than in every image.** It is 134 MiB on a system
of about 79 MiB without it, and -- the deciding reason -- an image
carrying it carries GPL-3 and LGPL-3 BINARIES. Publishing such an image
is distributing GCC, with the obligation to offer its source. A default
that did that would make every release a GPL distribution by accident.

**EXTRAS, NOGPL and the update server.**
- `EXTRAS=1` gates only the NETWORK: `make native-toolchain EXTRAS=1`
  fetches GMP, MPFR and MPC (the `native-toolchain` row, licence shown;
  GCC and binutils are the `toolchain` row's). Once built, the tree's
  EXISTENCE is the switch, as `toolchain/local` is for the cross
  compiler -- the build was the choice, and it is not re-asked at every
  `make iso`.
- `NOGPL=1` NEVER carries it: GCC and binutils are GPL-3, and the
  meaning of that build is "no GPL code". `/usr/bin` and `/usr/libexec`
  are mirrored exactly (`seed/exact`), so a NOGPL image made from a disk
  that had the compiler loses it rather than keeping a stale copy.
- **The update server serves what `seed/sync` holds.** Its `dev`
  channel is that tree live, and `--publish` snapshots it into `main`,
  so a checkout with `toolchain/native/` offers the compiler to every
  machine that updates from it -- the first such update moves about
  134 MB. That is a machine of one's own fetching from one's own build,
  not a publication, and it is left working. A build anyone else installs
  (a Release, an image handed on) should come from a checkout WITHOUT
  `toolchain/native/` -- which a clean clone and CI are -- or ship with
  its source offer: the image says what it carries
  (`/usr/share/licenses/native-toolchain.txt`, with GCC's, binutils' and
  the three libraries' licences beside it), and the corresponding source
  is the pinned tarballs plus `toolchain/patches/` and
  `tools/build/build_native_toolchain.sh`.

**Why the target runtime is COPIED, not rebuilt.** A Canadian cross can
build libgcc and libstdc++ again; they would be the same bytes as the
cross prefix's, built by the same GCC for the same target against the
same SDK, four minutes later. So only GMP, MPFR, MPC, binutils and GCC's
driver and compilers are built.

**`cc` and `c++` are hard links** of `gcc` and `g++` (2026-11-09): the
build script links them in the staging tree, and `tfs3_writer.py`'s
`sync` makes a link of every name the tree links (keyed by the host's
inode). They were copies, 5 MB of them, until the writer learned that.
System Update replaces a file by rename, which turns a link back into
two copies on an updated machine -- harmless, and the next image links
them again.

## A published build's source is served beside it, by the update server

**2026-11-09.** Once System Update gave out GCC, binutils and make
(GPL-3) beside NetSurf and DOOM (GPL-2), the image's `SOURCE` file was
the only offer of their source: a GitHub commit and the GNU tarballs'
upstream addresses. A licence sweep asked whether that was enough.

**What the licences ask.** GPL-2's section 3 counts source offered
"from the same place" as the binaries as distributing it; anything else
needs the source to accompany the binaries or a written offer good for
three years. GPL-3's 6(d) allows another server, but leaves the
distributor obliged to keep the source available as long as the
binaries are. A pointer to someone else's server satisfies neither
cleanly.

**What real systems do.** Debian publishes a source package beside
every binary one in the same archive; Fedora's koji keeps the SRPM with
each build; Android vendors publish kernel trees on their own sites.

**SaunaOS serves it from the update server**, at `<channel>/source/`:
a `git archive` of the build's commit -- which holds every vendored
port, the patches and the build scripts -- and the pinned upstream
release tarballs whenever the build carries the native toolchain, make
or ScummVM (decided by the licence notices the build staged, so the list cannot
disagree with what shipped). The tarballs are kept once and hard-linked
into each build. A build that carries GCC and cannot offer its tarball
is REFUSED at publish: the obligation is the point, so failing to meet
it fails loudly. `/dev` serves none: it is a working tree, not a
distribution. Declined: a written offer (a promise to keep for three
years, with nothing behind it) and a GitHub Release per build (the
releases are cut far less often than `main` is published).

## A removed optional component is a difference list, added back at the machine's own build

**2026-11-09.** The Software design (`docs/design/software-design.md`) lets a
machine remove DOOM, the web engine, the compiler, the demos -- files of
the one build the update server publishes. Three choices decided how
that state behaves, and each has an obvious alternative that breaks.

**The state is a DIFFERENCE list, not an installed list.**
`/var/lib/update/components` holds `removed <id>` lines. An installed
list would leave a component a LATER build introduces uninstalled on
every machine that had a list, since nothing would add it; a difference
list gets it by default, as a new Windows optional feature arrives
enabled, and keeps a removal across every update, as Fedora
Silverblue's `rpm-ostree override remove` does. `update` leaves a
removed component's lines alone -- by the server's `component=` tag, or
by the machine's own definitions when an older server sends none.

**Add fetches the machine's OWN build, never the channel's newest.**
ChromeOS installs a DLC only for the release the machine runs; a
component newer than the rest of the system would be two builds in one
machine, with an ABI between them nothing tested. So the server serves
`<channel>/builds/<commit>/` from its kept snapshots, and a machine
whose build was pruned is told to update first. Declined: adding from
the newest build and updating everything else at once, which is an
update by another name and takes the person somewhere they did not ask
to go.

**The definitions and icons stay in the base.** The plan put each
component's own `.component` file in its `Paths=`, so removing it left
nothing behind. Then a removed component could not be listed at all --
not by name, not by size, not offered back -- without asking the
network, and the state file's `removed doom` would name nothing. A few
hundred bytes each is the price of a list that works offline.

## SDL is SDL3 with sdl2-compat, built as an SDL "private platform"

**2026-11-17.** SaunaOS's platform layer for ported games and media
programs is SDL 3 (`/lib/libSDL3.so.0`), with sdl2-compat
(`/lib/libSDL2-2.0.so.0`) carrying SDL2's API over it. SDL is built
with `-DSDL_PLATFORM_PRIVATE`: our `SDL_build_config_private.h` in
place of a CMake config, and SaunaOS's own modules and drivers in
`userland/third_party/sdl3/glue/` under the names SDL looks up
(`PRIVATE_bootstrap`, `PRIVATEAUDIO_bootstrap`, `SDL_TIME_PRIVATE`,
`SDL_FILESYSTEM_PRIVATE`). `docs/design/sdl-design.md` has the stages.

**Why SDL3 and sdl2-compat, not SDL2 alone.** SDL2 is in maintenance;
new platform work is SDL3's, and sdl2-compat runs SDL2 programs on it
-- Linux distributions have begun shipping it in place of SDL2. One SDL
is ported and both APIs work. The price is a run-time `dlopen()` of
SDL3 by sdl2-compat, which ld-toy already does.

**Why a private platform, not a new upstream-style driver directory.**
SDL3 offers the hooks precisely so a platform outside its tree needs no
edits inside it -- consoles live this way. The vendored tree stays
upstream's and a re-vendor is a re-run of `tools/fetch/sdl_vendor.py`.
No host CMake either: the configuration is our header. The one thing
the hooks cannot reach is a patch (`sdl3/patches/`), applied to the
copy -- there is no host oracle to keep in step, unlike NetSurf's.

**Why the video driver sits on a uapp STEP API, not uapp on a
second thread or the raw window protocol.** SDL programs own their
loop (`SDL_PollEvent`), as X11 (`XPending`) and Win32 (`PeekMessage`)
programs do; `uapp_run()` owns it instead. Haiku's SDL driver bridges
that with a thread for its `BApplication`, which shares the surface
between two threads; speaking the window protocol directly, as SDL's
Wayland driver does, would repeat what the toolkit already does
(scaling, the window channel). Giving `uapp` open/pump/close lets the
toolkit keep that work, and any later port with its own loop uses the
same three calls. Each SDL window is a `uapp_window` of a no-toplevel
app (w16's shape), because a toplevel cannot be closed and reopened and
an SDL program's windows can.

**Why an SDL window that is not scale-aware is scaled SHARP BILINEAR.**
Most games draw a fixed size and do not ask for SDL's high pixel
density. At a fractional `display.scale` such a window can be shown
unscaled (sharp, but smaller than everything else -- KDE's "apply
scaling themselves" for X11 apps), smooth (Windows' and KWin/Mutter's
answer for a legacy client: soft pixel text), nearest (uneven: every
fourth pixel doubled at 125%) or sharp bilinear (nearest to the next
whole factor, then bilinear down -- what emulators default to). The
maintainer picked sharp bilinear from a canvas showing all four on a
real 125% window frame (2026-11-17). Coordinates are POINTS, macOS's
model, so the program's picture and its pointer agree at any scale.

**Why `-Bsymbolic` on libSDL3.** With the dynamic API layer off (it is
on a private platform), SDL3 calls its own functions by their public
names, and libSDL2 -- earlier in the search order -- exports the same
names with SDL2's meanings. Unbound, SDL3's video init called
sdl2-compat's `SDL_InitSubSystem`, read SDL2's 0 as failure, and failed
with no error. On Linux, SDL avoids it by routing internal calls
through `SDL_Foo_REAL`; here the link binds them inside the library.

**Why not a native ScummVM backend** (one `OSystem` class, as DOOM's
doomgeneric glue). Smaller for ScummVM alone, but DOSBox and every
other port would each need their own; SDL is that work once.

## ScummVM is fetched and cross-built, its libraries linked in, its data in the person's data folder

*2026-11-17, the maintainer's picks (`docs/design/sdl-design.md`, stage 4).*

**Fetched, not vendored, as GNU make is.** ScummVM's source is 212 MiB
compressed and every engine's code; the four engines built use a small
part, but a trimmed tree in git would be tens of MB of history to keep
current by hand. So the tarball is pinned (`tools/fetch/fetch_scummvm.py`,
the `scummvm` row of `fetch_extras.py`), our change is a patch directory,
and `make scummvm` builds into `toolchain/scummvm/`, outside `build/`, as
`make native-toolchain` does -- opt-in, carried to the image while it
exists, never under `NOGPL=1`. It is the first port built by
`x86_64-saunaos-g++` rather than the tree's freestanding gcc, which
cannot build C++: the cross compiler is what the SDK is for.

**zlib, libogg and libvorbis are static inside it**, not SDK libraries.
One program uses them; promoting them is a few lines in the SDK when
DOSBox or another port wants the same, and until then the base image
gains nothing. Linux distributions share them because hundreds of
programs link them; SaunaOS has one.

**The games live in the person's `$XDG_DATA_HOME/games/<id>/`**
(`/home/user/.local/share/games`), and `/usr/share/games` is looked in after
it. They were system data under `/usr/share/games`, Debian's place for a
game-data package, until file permissions were enforced (2026-11-25): the
card runs as the desktop's account, which cannot write `/usr`. The
maintainer's pick over asking an administrator for every download
(GNOME Software's polkit shape) and over handing `/usr/share/games` to
`user`: a download is the PERSON's, as Steam, Lutris and Flatpak keep
it, and a copy an administrator puts in `/usr/share` still counts
(`base/udatadir.h`, XDG's data-folder order). DOOM's IWADs and the
licences that come with a download moved the same way. Settings
and saves follow ScummVM's own POSIX rule -- `$XDG_CONFIG_HOME` and
`$XDG_DATA_HOME` -- which `/etc/environment` now sets under `/home`
rather than moving `HOME` from `/`: tosh's `~` and everything else that
reads `HOME` stay where they are, and a later port finds the same three
folders. The image ships them, because a program creates only its own
folder beneath them.

**The game-data card is the toolkit's, with the transfer passed in.**
`base/udatafetch.h` and `ui/uui_datacard.h` came out of DOOM's front when
ScummVM needed the same card. The download is `uhttp_download`, in
libhttp, which is not one of the four toolkit libraries (it links
libssl and libhash, and only programs that fetch link it); so the engine
takes it as a pointer rather than make libbase depend on TLS.

**ScummVM registers its own games** (`scummvm --add --path=DIR`): its
ini's format is ScummVM's, and a front that wrote it would break with
the next version's keys. A ScummVM already open writes its whole list
back at its next flush, so the patch that stops that losing a game is
in ScummVM's `flushToDisk()` (it keeps game sections another instance
added) rather than in the front: the same race hits ScummVM's own Add
Game in a second window, and only the writer can see it (2026-11-19).

## A boot-loader refresh never changes HOW a machine boots; adding UEFI is `--uefi`

`install --bootloader` (and System Update's "Update boot loader...", which
runs the same `base/ubootrefresh`) rewrites GRUB in place. It used to write
GRUB's EFI build to `/boot/EFI/BOOT/BOOTX64.EFI` on every run -- deliberately,
so the X99 could move from its VESA BIOS (1920x1200 at most) to its GOP
(2560x1440) without a reinstall.

**On 2026-11-23 that moved the ASUS to UEFI without anyone asking.** Its
firmware has CSM on and still PREFERS the removable-media loader once one
exists, and its GOP offers 800x600 where its VESA BIOS gives the panel's
1920x1080 -- measured with a one-shot boot that asked GOP for 1920x1080 by
name. The machine came back at 800x600 with GRUB's EFI console drawn over the
last frame, from a button whose promise was a newer GRUB, not a different
firmware path.

So a refresh REPLACES the boot paths a disk already has: the UEFI loader is
written when `/boot/EFI/BOOT/BOOTX64.EFI` exists or this boot came through
UEFI (`QUERY_FIRMWARE`), and otherwise the refresh says `no UEFI loader added`.
Adding one to a BIOS disk is the explicit `install --bootloader --uefi
confirm`, which is what the X99's move would be today; System Update never
offers it. `grub-install` behaves the same way on Linux: it installs for the
platform it is run on (`--target` defaults to the running firmware), and
adding the other is a separate, named run.

The full installer still writes both loaders onto a NEW disk: there is no
existing boot path to preserve, and a machine whose GOP is small is covered
by the Intel driver taking the panel's own size (`docs/conventions/kernel.md`,
the Intel display entry) -- on any other GPU, `bootcfg resolution` and
`videoinfo` are the remedy.

## No migration code for a machine nobody runs

**Decided 2026-11-25 by the maintainer**, while moving `user`'s home from
`/home` to `/home/user` (users stage D1): SaunaOS has no users outside
its own test machines, so a change to the disk's layout or a settings
file's format ships WITHOUT a one-time migration. The machines are
reflashed or given a fresh image, and the one machine whose disk is
carried forward -- the ASUS laptop -- is moved by hand, once, over
`tools/dev/remote.py`.

**What real systems do.** Debian's maintainer scripts and Fedora's
`%post` migrate an installed system's data across an upgrade, and keep
the code for about one release before dropping it (Debian supports an
upgrade only from the release before). Windows' setup migrates whole
profiles. Both have millions of installs they cannot reflash.

**Why not here.** The migrations already written -- `utf8migrate`
(Latin-1 names and files), `bootmigrate` (`/boot/boot` up to `/boot`),
the old setting names before the dotted ones, the lower-case personal
folders, the old window-size keys and Places formats -- each cost a
service or a fallback path, its tests, its docs and a place in the boot
order, for a disk state that existed on one laptop for a day. Each ran
once on the ASUS and then only ever answered "nothing to do". A public
`v0.x` release is a snapshot, not an upgrade promise.

**What is NOT a migration, and stays:** a fallback for booting an OLDER
KERNEL under today's userland -- libc's path for a kernel without
`SYS_STATX`, init's for one without `SPAWN_CREDS`. GRUB's fallback entry
(`kernel=previous`) boots `kernel.old` after a failed update on any
machine, so that pairing is live, not historical.

**Revisit** when someone other than the maintainer runs SaunaOS on a
disk they cannot reimage.

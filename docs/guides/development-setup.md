# Setting up another machine (or a fork)

Everything a build needs is in the repository. This is the part that is
NOT -- the packages, the two group memberships, the SSH key, and the one
step that fails silently.

It lived in `README.md` until 2026-09-07 and moved here when that file
became a front page rather than a manual. `CLAUDE.md` points at it by
title.

---

Everything that matters is in the repository — the build, the tools in
`tools/`, and the docs — so a clone plus the packages above builds and
tests. Three things are **not** in the clone, and one of them fails
silently. **`tools/dev/setup_machine.sh` does the steps below**, from
this machine over ssh (`push`) or on the new one (`setup`); what needs a
password it lists rather than asks.

```bash
# 1. Packages (Arch/CachyOS; see the table above for other distributions)
sudo pacman -S --needed base-devel nasm grub xorriso mtools qemu-full edk2-ovmf python

# Optional. None are needed to build; each removes a rederive cost and
# docs/tools.md explains what for. ccache is the one worth having first,
# because the gate starts with `make clean` every time (2.37s -> 0.40s).
sudo pacman -S --needed ccache bear ruff shellcheck github-cli python-pillow docker
# ...and give it room: the gate builds the tree twice (the NOGPL lane
# with other flags), the nightly worktree and build/hostui add more, and
# at ccache's default 5 GiB it evicts what the next gate needs (its
# NOGPL lane 59 s -> 91 s, 2026-12-19).
ccache -M 20G

# Optional: `make toolchain EXTRAS=1`, the x86_64-saunaos cross GCC
# (docs/design/cc-design.md). GCC links the HOST's GMP, MPFR and MPC rather than
# fetching them; texinfo, bison and flex only if the tarballs' prebuilt
# files go stale. Debian/Ubuntu: libgmp-dev libmpfr-dev libmpc-dev texinfo.
sudo pacman -S --needed gmp mpfr libmpc texinfo
# `make native-toolchain EXTRAS=1` (GCC ON SaunaOS, cc-design.md stage 3)
# needs nothing more: it FETCHES GMP, MPFR and MPC and builds them for
# SaunaOS, since the compiler on the machine links them in.

# 2. KVM, if you want tools/tests/manual/kvm_soak.py and the timing bugs TCG hides.
#    Docker is only for tools/runners/qemu_matrix.py.
sudo usermod -aG kvm "$USER"
sudo systemctl enable --now docker
sudo usermod -aG docker "$USER"
#    LOG OUT AND BACK IN -- group changes do not reach a running session.
#    Then: [ -w /dev/kvm ] && echo "KVM ok"

# 3. An SSH key, if you intend to push. (`gh auth login` can generate and
#    upload one for you instead -- choose SSH when it asks.)
ssh-keygen -t ed25519 -f ~/.ssh/github_key -C 'SaunaOS dev box'
cat >> ~/.ssh/config <<EOF

Host github.com
    HostName github.com
    User git
    IdentityFile ~/.ssh/github_key
    IdentitiesOnly yes
EOF
chmod 600 ~/.ssh/config ~/.ssh/github_key
cat ~/.ssh/github_key.pub     # add to GitHub -> Settings -> SSH keys
ssh -T git@github.com         # should greet you by name

# 4. Clone (substitute your fork's URL if you have one)
git clone git@github.com:eveningworks/saunaos.git
cd saunaos

# 5. THE COMMIT IDENTITY -- the step that fails silently.
#    It is per-repository, so the clone did NOT bring one, and commits
#    would use your GLOBAL identity: your real name and address. This
#    project scrubbed exactly that out of every prior commit with a
#    history rewrite, and nothing in git warns you beforehand.
git config --local user.name  'SaunaOS'
git config --local user.email 'noreply@saunaos.local'
#    On a fork, your own name and address are fine -- the point is that
#    it is a CHOICE rather than a leak. tools/runners/preflight.sh refuses to run
#    until SOME local identity is set, which is where the check lives
#    because .git/hooks is not cloned either.

# 6. Confirm the machine before trusting a result from it
bash tools/runners/preflight.sh                        # build + boot + both suites
python3 tools/runners/gui_regress.py --logs /tmp/gui   # every GUI tool, as one table

# 7. gh, only for releases and `gh workflow run` -- not for push
gh auth login                                  # choose SSH as the protocol

# 8. Optional: the update server, so SaunaOS machines can PULL builds
#    (docs/commands/update.md). A systemd USER service on port 8080:
#    /dev serves this checkout's latest `make iso`, /main the last
#    build you published, /release the one you promoted from it.
#    Open 8080 to your LAN in the firewall.
make iso && python3 tools/dev/update_server.py --publish
python3 tools/dev/update_server.py --install-service
curl -s localhost:8080/channels                # what a machine is offered
```

**What you do not copy.** `disk.img` is gitignored and reseeded by
`make iso`; `build/`, `saunaos.iso` and `compile_commands.json` are all
regenerated. Nothing needs a GitHub token in the environment — the whole
build and test path is offline, so you can work for a week without
authenticating and only need it to push.

**What you DO copy -- local-only, so no clone brings it:**

- **`local_info.txt`** at the checkout's root: this network's addresses,
  MACs and hostnames, and where the assets folder below is. It is NOT
  in `.gitignore` (the name would say what it hides), so on the new
  machine add it to the clone's `.git/info/exclude` before creating it,
  and the same for a `disk.img.bak`.
- **The Windows 3.11 reference folder** (the path `local_info.txt`
  names; `~/CodingProjects/SaunaOther` on the 2026-11 machine): the
  reference VM's disk (`ref/win311.img`, MS-DOS 6.22 + WfW 3.11), the
  install floppies and `scripts/compare/` (`win311vm.py`, `w16vm.py`,
  `w16diff.py`, `step.py`, `wb_walk.sh`) -- every w16 side-by-side
  needs it (docs/design/w16-design.md, "Comparing with real Windows 3.11").
  Copy the WHOLE folder: its scripts are local-only too. With only the
  install disks it can be rebuilt (the same section, "Rebuilding the
  reference").
- **Claude Code's user-level setup and its memory** (`~/.claude/` is per
  machine): `tools/dev/setup_machine.sh push <target>` copies them with
  `local_info.txt` (the folder above with `--assets DIR`) and runs these
  steps there (`docs/tools/dev.md`).
  The memory is a one-time copy, so work left open is still written in
  the docs: `docs/roadmap/roadmap.md`'s **NEXT** and its
  `docs/roadmap/roadmap-details.md` entry say where a feature stopped and
  which choice is still the maintainer's to make.

`scripts/compare/w16vm.py` finds the checkout as a sibling folder named
`toy-os` or `saunaos`; another name is one line at its top.

**On a dedicated box.** KVM wants bare metal rather than a nested VM —
`tools/tests/manual/kvm_soak.py` exists for what TCG cannot show. And the host's QEMU
version is a real variable: `tools/runners/qemu_matrix.py` exists because a
virtio-blk defect was invisible on one version and reproduced every time
on another, so keeping two machines on the same distribution means a
difference between them is your code rather than your toolchain.

## A Claude Code cloud session (Ubuntu 24.04)

The steps above are for the maintainer's bare-metal CachyOS box. A
session on claude.ai/code runs in a throwaway Ubuntu 24.04 container
instead, and differs in these ways:

- **Nothing is installed.** gcc, binutils, make, gdb, ruff and python3
  are there; nasm, QEMU and GRUB are not. Put this in the cloud
  environment's **Setup script** (network access `Trusted` reaches the
  Ubuntu mirrors and PyPI) so every session starts ready:

  ```bash
  #!/bin/bash
  set -e
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -qq -o Acquire::Retries=3
  apt-get install -y -qq -o Acquire::Retries=3 \
    nasm grub-pc-bin grub-efi-amd64-bin grub-common ovmf xorriso mtools libxkbcommon-tools \
    x11proto-dev qemu-system-x86 ccache shellcheck dosfstools
  python3 -m pip install -q --root-user-action=ignore pillow
  ```

  `x11proto-dev` is `keysymdef.h`, which names every keyboard letter
  past Latin-1; `tools/gen/gen_kbs.py` refuses to run without it (Arch:
  `xorgproto`, normally already there).

  `dosfstools` is `mkfs.fat` and `fsck.fat`: without it `fat32_test.py`
  and the two USB-stick tools skip rather than run.

- **Pillow comes from pip, not apt.** `python3` is a separate build in
  `/usr/local`, which cannot load apt's `python3-pil`; the gate's
  `genttf.py --check` fails on the import.
- **A cloud session commits as `Claude <noreply@anthropic.com>`**, the
  container's global identity, and SIGNS each commit with the session's
  SSH key (`commit.gpgsign` in its global config), which GitHub shows as
  Verified -- only while the committer is that address; under any other
  identity the same signature reads Unverified (docs/decisions/build.md).
  So the environment sets NO `GIT_AUTHOR_*`/`GIT_COMMITTER_*` variables
  (they override every config), and step 5 becomes:

  ```
  git config --local user.name 'Claude'
  git config --local user.email 'noreply@anthropic.com'
  ```

  `preflight.sh` wants a LOCAL identity and accepts either convention.
- **binutils is 2.42**, older than CachyOS's. It cannot link userland
  above 4 GiB unless GOT loads are left unrelaxed, which is what
  `-Wa,-mrelax-relocations=no` in `USERLAND_CFLAGS` is for; the
  Makefile comment beside it has the mechanism.
- **Everything runs TCG.** There is no `/dev/kvm` and no Docker daemon,
  so `kvm_soak.py`, `vm.py --kvm` and `qemu_matrix.py` cannot run, and
  the cloud box answers nothing about the two bug classes TCG hides.
  With four cores `gui_regress.py` runs two jobs at a time.
- **OpenSSL is 3.0**, which has no `openssl x509 -not_before` (3.4 added
  it), so `tools/dev/web_server.py` cannot make its expired test
  certificate and `browser_test.py` fails on the host before the guest is
  involved (measured 2026-11-06, twice). Not a SaunaOS failure.
- **Outbound HTTPS goes through a policy proxy**, which refuses
  ftp.gnu.org, sourceware.org and GitHub archive downloads. The normal
  build is offline and never notices; `EXTRAS=1` fetches from the
  network and has not been tried there.
- **The container is reclaimed when the session ends**, so unpushed work
  is lost. A session pushes to its own `claude/...` branch rather than
  `main`, and has no `gh`; **it then opens a pull request and merges it
  into `main` through the GitHub tools, every time** (standing
  instruction, 2026-11-07: "always commit, push and merge"). No other QEMU runs in
  the container, so the "ask the user to close their QEMU" rule in
  `CLAUDE.md` does not apply there.

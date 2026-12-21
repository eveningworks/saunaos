#!/usr/bin/env bash
# setup_machine.sh -- make another machine a SaunaOS development box like
# this one: docs/guides/development-setup.md's steps, plus the local-only
# files and the user-level Claude Code setup no clone carries.
#
#   setup_machine.sh push TARGET [--dest DIR] [--assets DIR] [--no-claude] [--dry-run]
#       Run HERE. Copies the local-only files and the Claude Code parts to
#       TARGET (anything `ssh` accepts), then runs `setup` there.
#       --dry-run lists what would be copied and changes nothing.
#   setup_machine.sh setup [--dest DIR] [--verify]
#       Run ON the machine being set up. Idempotent: each step checks
#       first, so a second run only does what the first could not.
#
# NOTHING PERSONAL IS WRITTEN HERE: the repo is public. Every address,
# account and path comes from the arguments or from $HOME at run time;
# the private files are copied, never named. A step that needs a password
# (sudo, GitHub's key page) is printed as a TODO instead of prompting, so
# `push` runs unattended over ssh.
#
# The memory is a ONE-TIME COPY: the two machines write their own from
# then on, and `push` again overwrites the target's with this machine's.
set -euo pipefail

REPO_HTTPS=https://github.com/eveningworks/saunaos.git
REPO_SSH=git@github.com:eveningworks/saunaos.git
PACKAGES=(base-devel nasm grub xorriso mtools qemu-full edk2-ovmf python dosfstools
          ccache python-pillow rsync nodejs npm)

die() { echo "setup_machine: $*" >&2; exit 2; }
usage() { sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

SRC_TREE=$(git -C "$(dirname "$0")" rev-parse --show-toplevel 2>/dev/null || true)
# Claude Code keys a project's memory by its path, every other character a dash.
project_key() { printf '%s' "$1" | sed 's/[^A-Za-z0-9]/-/g'; }

# --- setup: on the machine itself -------------------------------------------

TODO=()
todo() { TODO+=("$*"); }
have() { command -v "$1" >/dev/null 2>&1; }

setup() {
    local dest="$HOME/CodingProjects/saunaos" verify=0
    while [ $# -gt 0 ]; do
        case "$1" in
            --dest) dest=$2; shift 2 ;;
            --verify) verify=1; shift ;;
            -h|--help) usage ;;
            *) die "setup: unknown argument $1" ;;
        esac
    done

    echo "== packages"
    if have pacman; then
        local missing=()
        for p in "${PACKAGES[@]}"; do pacman -Qq "$p" >/dev/null 2>&1 || pacman -Qqg "$p" >/dev/null 2>&1 || missing+=("$p"); done
        if [ ${#missing[@]} -eq 0 ]; then echo "   all there"
        elif sudo -n true 2>/dev/null; then sudo pacman -S --needed --noconfirm "${missing[@]}"
        else todo "sudo pacman -S --needed ${missing[*]}"; echo "   missing: ${missing[*]}"
        fi
    else
        todo "install the packages of docs/guides/development-setup.md (not an Arch system)"
    fi
    [ -w /dev/kvm ] || todo "sudo usermod -aG kvm \"\$USER\"   (then log out and in; optional, for kvm_soak.py)"

    echo "== GitHub key"
    if grep -q 'successfully authenticated' <<<"$(ssh -o BatchMode=yes -o StrictHostKeyChecking=accept-new -T git@github.com 2>&1)"; then
        echo "   GitHub accepts this machine's key"
    else
        local key="$HOME/.ssh/github_saunaos"
        if [ ! -f "$key" ]; then
            mkdir -p "$HOME/.ssh" && chmod 700 "$HOME/.ssh"
            ssh-keygen -q -t ed25519 -N '' -f "$key" -C 'SaunaOS dev box'
            if ! grep -q '^Host github.com' "$HOME/.ssh/config" 2>/dev/null; then
                printf '\nHost github.com\n    HostName github.com\n    User git\n    IdentityFile %s\n    IdentitiesOnly yes\n' \
                    "$key" >> "$HOME/.ssh/config"
                chmod 600 "$HOME/.ssh/config"
            fi
        fi
        todo "add this key at GitHub -> Settings -> SSH keys, to push: $(cat "$key.pub" 2>/dev/null || echo "$key.pub")"
    fi

    echo "== clone at $dest"
    if [ -d "$dest/.git" ]; then
        echo "   there"
    else
        mkdir -p "$(dirname "$dest")"
        # Over HTTPS, as the repo is public: it needs no key yet. Pushing goes by ssh.
        git clone -q "$REPO_HTTPS" "$dest"
    fi
    git -C "$dest" remote set-url origin "$REPO_SSH"

    echo "== commit identity"
    # PER REPOSITORY, the step that fails silently (development-setup.md, step 5).
    git -C "$dest" config --local user.name SaunaOS
    git -C "$dest" config --local user.email noreply@saunaos.local
    # An account with no global identity is one made for this: give it the
    # project's, so a commit elsewhere on it cannot carry a real name either.
    if [ -z "$(git config --global user.email || true)" ]; then
        git config --global user.name SaunaOS
        git config --global user.email noreply@saunaos.local
        echo "   the account's global identity set to the project's too"
    fi

    echo "== ccache, trail"
    if have ccache; then ccache -M 20G >/dev/null; fi
    have trail || todo "npm install -g --prefix ~/.local @trailhq/trail-code   (the trail search skill)"
    have claude || todo "install Claude Code and sign in (claude.ai/code)"

    if [ $verify = 1 ]; then
        echo "== verify"
        (cd "$dest" && bash tools/runners/preflight.sh) || todo "preflight failed: read its log before trusting this machine"
    else
        todo "confirm the machine: cd $dest && make iso && make test   (preflight.sh for the full gate)"
    fi

    echo
    if [ ${#TODO[@]} -eq 0 ]; then echo "setup_machine: done, nothing left"; return 0; fi
    echo "setup_machine: left to do by hand:"
    for t in "${TODO[@]}"; do echo "  - $t"; done
}

# --- push: from here to the machine being set up ----------------------------

push() {
    [ $# -ge 1 ] || usage 2
    local target=$1; shift
    local dest="" assets="" claude=1 dry=0
    while [ $# -gt 0 ]; do
        case "$1" in
            --dest) dest=$2; shift 2 ;;
            --assets) assets=$2; shift 2 ;;
            --no-claude) claude=0; shift ;;
            --dry-run) dry=1; shift ;;
            -h|--help) usage ;;
            *) die "push: unknown argument $1" ;;
        esac
    done
    [ -n "$SRC_TREE" ] || die "push: run from inside a SaunaOS checkout"
    have rsync || die "push: rsync is needed here"
    ssh -o BatchMode=yes "$target" true || die "push: cannot reach $target by ssh without a password"
    ssh "$target" 'command -v rsync >/dev/null' ||
        die "push: $target has no rsync -- install it there first (sudo pacman -S rsync)"

    local rhome
    rhome=$(ssh "$target" 'printf %s "$HOME"')
    # The same place under the home as here, unless told otherwise.
    case "$SRC_TREE" in "$HOME"/*) : "${dest:=$rhome/${SRC_TREE#"$HOME"/}}" ;; esac
    [ -n "$dest" ] || die "push: this checkout is outside \$HOME; give --dest"
    # A destination given as ~/... arrives expanded by this shell; keep it the target's.
    dest=${dest/#$HOME\//$rhome/}

    local rs=(rsync -a --mkpath) script="$rhome/.cache/saunaos-setup/setup_machine.sh"
    [ $dry = 1 ] && rs+=(--dry-run --out-format='   would copy %n')
    # ssh joins its arguments into one command line: quote them for that shell.
    remote_setup() {
        if [ $dry = 1 ]; then echo "   would run: setup --dest $dest"; return; fi
        # shellcheck disable=SC2029  # expanded here on purpose, quoted for there
        ssh "$target" "bash $(printf %q "$script") setup --dest $(printf %q "$dest")"
    }
    echo "== setup on $target"
    "${rs[@]}" "$0" "$target:$script"
    remote_setup

    echo "== the checkout's local-only files"
    # What .git/info/exclude hides is this machine's (local_info.txt): the
    # file itself, then every FILE it matches. A matched directory is state
    # (worktrees with their disk images, trail's index) and is left behind.
    "${rs[@]}" "$SRC_TREE/.git/info/exclude" "$target:$dest/.git/info/exclude"
    local p
    while IFS= read -r p; do
        [ -f "$SRC_TREE/$p" ] && "${rs[@]}" "$SRC_TREE/$p" "$target:$dest/$p"
    done < <(git -C "$SRC_TREE" ls-files -o -i --directory --exclude-from=.git/info/exclude)
    [ -f "$SRC_TREE/.claude/settings.local.json" ] &&
        "${rs[@]}" "$SRC_TREE/.claude/settings.local.json" "$target:$dest/.claude/settings.local.json"
    [ -f "$HOME/.config/git/ignore" ] && ! ssh "$target" test -f "$rhome/.config/git/ignore" &&
        "${rs[@]}" "$HOME/.config/git/ignore" "$target:$rhome/.config/git/ignore"

    if [ -n "$assets" ]; then
        echo "== assets: $assets"
        local adest=${assets/#$HOME\//$rhome/}
        "${rs[@]}" --sparse --info=progress2 "${assets%/}/" "$target:$adest/"
    fi

    if [ $claude = 1 ]; then
        echo "== Claude Code: settings, skills, helpers, plugins, memory"
        local c="$HOME/.claude"
        [ -f "$c/settings.json" ] && "${rs[@]}" "$c/settings.json" "$target:$rhome/.claude/settings.json"
        [ -d "$c/helpers" ] && "${rs[@]}" "$c/helpers/" "$target:$rhome/.claude/helpers/"
        # synced/ is claude.ai's own copy, which the target fetches itself.
        [ -d "$c/skills" ] && "${rs[@]}" --exclude=/synced "$c/skills/" "$target:$rhome/.claude/skills/"
        [ -d "$c/plugins" ] && "${rs[@]}" --exclude=/synced --exclude=/.trash --exclude="/*-cache*.json" --exclude=/.last_inuse_sweep "$c/plugins/" "$target:$rhome/.claude/plugins/"
        # A plugin marketplace kept in a folder under the home goes too.
        local m
        while IFS= read -r m; do
            [ -d "$m" ] && "${rs[@]}" "$m/" "$target:${m/#$HOME\//$rhome/}/"
        done < <(python3 - "$c/settings.json" "$HOME" <<'EOF'
import json, sys
try: d = json.load(open(sys.argv[1]))
except Exception: sys.exit(0)
for v in d.get("extraKnownMarketplaces", {}).values():
    p = v.get("source", {}).get("path", "")
    if p.startswith(sys.argv[2] + "/"): print(p)
EOF
)
        local src_mem dst_mem
        src_mem="$c/projects/$(project_key "$SRC_TREE")/memory"
        dst_mem="$rhome/.claude/projects/$(project_key "$dest")/memory"
        [ -d "$src_mem" ] && "${rs[@]}" --delete "$src_mem/" "$target:$dst_mem/"
        if [ "$rhome" != "$HOME" ] && [ $dry = 0 ]; then
            # The settings and plugin lists name files by absolute path.
            # shellcheck disable=SC2029  # expanded here on purpose
            ssh "$target" "cd '$rhome/.claude' && for f in settings.json plugins/*.json; do
                [ -f \"\$f\" ] && sed -i 's#$HOME/#$rhome/#g' \"\$f\"; done; true"
        fi
    fi

    echo "== again, now the files are there"
    remote_setup
}

case "${1:-}" in
    push) shift; push "$@" ;;
    setup) shift; setup "$@" ;;
    -h|--help|"") usage ;;
    *) die "unknown mode $1 (push or setup)" ;;
esac

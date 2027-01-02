#!/usr/bin/env python3
"""Run the self-checking ring-3 diagnostics in /tests, as one pass/fail table.

WHY THIS EXISTS. `make test` runs the in-kernel KTESTs; `gui_regress.py`
runs the GUI tools. Between them sat a gap: the `/tests` binaries are
real ring-3 programs that check real things, and nothing ever ran them
except a person typing `run <name>` at a shell. `libc_test` was written
into exactly that gap -- it covers what a KTEST structurally cannot
reach (the C-name headers and kfmt.o being LINKABLE from ring 3, not the
k_* logic underneath, which has KTESTs already and would pass either
way) -- and it would have been checked once and then never again.

WHAT IT ASSERTS. Each entry names an exit code AND the output that must
appear. Both halves matter: a program that dies before printing anything
can still exit 0 through a path that never ran the checks, and a program
that prints "all checks passed" while returning non-zero is equally
wrong. `exit_test` is in here for a related reason -- its expected code
is 42, so a kernel that lost the exit code entirely and reported 0 for
everything would redden it while every other test stayed green.

THE EXCLUSIONS ARE THE INTERESTING PART, so they are listed in EXCLUDED
below with a reason each rather than silently omitted. The short version:
a test that deliberately faults, one that blocks forever on the serial
port, one that needs a windowed desktop, and one whose result depends on
being spawned by a parent are all things a "just run everything" harness
would report as failures of the code under test rather than of its own
assumptions. That is not hypothetical -- `pipe_test` exits 3 under `run`
(its waitpid finds no parent) and passes perfectly well under the KTEST
that spawns it properly.

Usage:
    python3 tools/tests/gate/usertest_run.py                 # against a copy of disk.img
    python3 tools/tests/gate/usertest_run.py -k libc         # only matching tests
    python3 tools/tests/gate/usertest_run.py --list          # what's in it, and what isn't
    python3 tools/tests/gate/usertest_run.py --instance 2    # alongside another VM
    python3 tools/tests/gate/usertest_run.py --shard 0/2 --instance 2   # half the tests, by time
    python3 tools/tests/gate/usertest_run.py --write-plan 3 plan.json   # what preflight shards by

Works against a COPY of disk.img by default (several of these write
files), so it never disturbs an image the user has a QEMU open on.
Exits 0 if every test passed, 1 otherwise, 2 if it could not run.
"""

# The ring-3 side of the same question. ktest runs INSIDE the kernel, so
# it cannot see whether a /tests binary still links and runs at all --
# which is exactly the gap libc_test was written into. Boots once more
# against a temporary copy of disk.img; see the tool's docstring for
# what it deliberately does NOT run and why.
RUNNER = {"covers": "ring-3 /tests diagnostics"}


import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from vm import parse_framed   # noqa: E402
from harness import copy_disk  # noqa: E402
from host_latency import shallow_idle  # noqa: E402
import test_history  # noqa: E402

REPO = toolpath.REPO
VM = toolpath.tool("vm.py")

# name -> (expected exit code, [substrings that must appear],
#          [substrings that must NOT appear])
#
# AN EXIT CODE OF None MEANS "SPAWN IT, AND JUDGE IT BY WHAT IT PRINTS".
# It dates from `run` being the legacy loader (no scheduler slot, so a
# test that blocked, slept, spawned, or reached the window server --
# ugfx_font_init() asks for the kernel's glyph tables through
# SYS_WIN_REQUEST -- measured nothing). `run` spawns a real process now,
# so a row's reason below that blames the legacy loader is HISTORY: the
# row stays spawned until someone re-measures it under `run`. A spawned
# test costs the exit code, so its own printed verdict has to carry the
# whole assertion -- which is what UTEST_VERDICT_FILE is for
# (userland/libs/base/utest.h).
#
# `None` for the two string lists means the harness's own epilogue,
# which every migrated test prints in one shape. State them only where a
# test deviates.
#
# A FORBIDDEN substring is matched only against lines the test itself
# printed -- lines carrying its own name -- never against everything the
# serial console said during the run. The kernel logs into the same
# stream, and "FAIL"/"FAILED" are words it uses for its own reasons
# (`atac: FLUSH FAILED` among them), so an unscoped match turns unrelated
# kernel noise into a failed test. That is not hypothetical: CI reported
# newsyscalls_test as FAILED on a run whose captured output ended with
# "all phases passed" and exit code 0.
TESTS = [
    ("libc_test", 0, None, None),
    # base/ustale.h: a program renamed over while it runs is stale -- what
    # the Updates page's stale section lists (proc_info's exe_ino).
    ("ustale_test", 0, None, None),
    # A setting DECLARED in /usr/share/settings, rather than
    # registered in kernel C (base/usetting_schema.h). It runs here and
    # not as a KTEST because the library it covers is ring 3's -- the
    # kernel has no way to reach it -- and the check that matters is
    # that the generation MOVES when ring 3 writes /etc, which is the
    # only thing making the desktop notice a change.
    ("usetting_test", 0, None, None),
    # A user-scoped setting layers $XDG_CONFIG_HOME/<file> over /etc's
    # (users stage D1b): routed writes and unsets, a machine key never
    # read from the person's file, no layer without XDG_CONFIG_HOME.
    ("usetting_scope_test", 0, None, None),
    # An app's own file by its bare name (users stage D1c): the person's
    # keys over /etc's, writes to ~/.config with its folders made, root's
    # to /etc; the state folder's root rule.
    ("uconf_own_test", 0, None, None),
    # What one setting costs, in syscalls (strace -c), against ceilings:
    # `config set` once walked the whole registry per name. SPAWNED: it
    # waits for its children.
    ("settingcost_test", None, None, None),
    # The GRUB menu reader and the one-shot environment block behind
    # `reboot --entry` (base/ubootmenu.h). Ring 3's library, so not a
    # KTEST; tools/tests/sweep/boot_entry_test.py proves GRUB honours what it writes.
    ("bootmenu_test", 0, None, None),
    # The editable grub.cfg model behind bootcfg and the Boot Manager
    # (base/ubootcfg.h), on fixtures; tools/tests/sweep/bootcfg_test.py is the real
    # /boot and the reboot into a trial.
    ("bootcfg_test", 0, None, None),
    # First-boot setup's boot words and marker, and the computer-name rule
    # (base/ufbs.h, base/uhostname.h); tools/tests/gui/fbs_test.py is the wizard.
    ("fbs_test", 0, None, None),
    # The install engine's plan and refusals on fixture disks
    # (base/uinstall.h); tools/tests/sweep/installer_test.py and install_test.py run
    # whole installs.
    ("uinstall_test", 0, None, None),
    # Disks' pending changes (base/udiskops.h) on fixture disks: order,
    # merging, removal. tools/tests/sweep/disks_test.py and disks_resize_test.py
    # queue and apply them on a real disk.
    ("udiskops_test", 0, None, None),
    # A FAT12 floppy image through the loop device and the FAT driver,
    # judged after the unmount by base/ufatimg.h -- a reader sharing no
    # code with the kernel's (kernel/fs/loop.c, fat_ops).
    ("loopmount_test", 0, None, None),
    # base/ulogset.h, the Log Viewer's lines: the merge, repeats, the
    # filter, and a saved file read back. tools/tests/gui/logview_test.py is the app.
    ("ulogset_test", 0, None, None),
    # base/uargs.h, the declared-table parser behind -h/--help.
    ("uargs_test", 0, None, None),
    # base/ucharset.h, Latin-1 <-> UTF-8 (a VNC viewer's cut text).
    ("ucharset_test", 0, None, None),
    # The controlling terminal: tcgetsid(), open("/dev/tty"), and the
    # hangup a session leader's exit and a closed master send. SPAWNED:
    # it starts sessions on ptys and waits for them.
    ("ctty_test", None, None, None),
    # SYS_FS_CHECK by path, and /bin/fsck's exit statuses. Spawned: it
    # spawns /bin/fsck and waits for it.
    ("fscheck_test", None, None, None),
    # A process mapping a device's register file and READING it --
    # stage 1 of docs/design/umdf-design.md. The KTESTs beside dev_bar_check()
    # cover every refusal and cannot cover this one: they run on the
    # kernel context, which has no address space to map into.
    #
    # SPAWNED (exit code None), from when `run` had no scheduler slot
    # and every SYS_DEV_MAP_BAR call came back EPERM, so the test
    # reported three refusals that never reached the code under test.
    ("devbar_test", None, None, None),
    # And stage 2: the claim, and the kernel letting go of a device it
    # was driving. SPAWNED as devbar_test is -- the claim is keyed to
    # the caller's address space.
    #
    # Its HDA leg needs a controller the default headless boot has no
    # reason to attach, so here it exercises the claim on an unbound
    # device and NOTES the skip; tools/tests/sweep/devclaim_test.py launches a
    # guest with one for the leg that proves the unbind.
    ("devclaim_test", None, None, None),
    # A read WITHOUT the fs lock racing a truncate that frees and reuses
    # its blocks (fslock stage 3), and five threads making files in one
    # folder. SPAWNED: it runs threads.
    ("fsrace_test", None, None, None),
    # Opens at once, each on its own description: the pool's claim was
    # a test and a later set. SPAWNED: it runs four threads. Evidence
    # only with interrupts on in syscalls (not at syscall_irq=off).
    ("fdrace_test", None, None, None),
    # A wake landing between a park's "was I woken?" and the park: a
    # waitpid() beside a zombie, a sync that waits out the disk deadline.
    # SPAWNED: it has children and a watchdog thread. Evidence only with
    # interrupts on in syscalls (not at syscall_irq=off).
    ("wakerace_test", None, None, None),
    # The interrupts-in-syscalls audit's windows, one test each (each
    # header says which). SPAWNED: children or threads. Evidence only with
    # interrupts on in syscalls (not at syscall_irq=off); readref_test's
    # window is open at the flag too.
    ("exitrace_test", None, None, None),
    ("grouprace_test", None, None, None),
    ("killrace_test", None, None, None),
    ("parkrace_test", None, None, None),
    ("readref_test", None, None, None),
    # A thread parked in read() when its process exits gives its file
    # back. SPAWNED: a child and a thread.
    ("holdexit_test", None, None, None),
    # A group exit with threads still faulting pages in on other cores:
    # evidence only at smp=run (its header). SPAWNED: children, threads.
    ("exitfault_test", None, None, None),
    # Threads faulting one page at once: evidence only at smp=run (its
    # header). SPAWNED: a child and threads.
    ("samepage_test", None, None, None),
    # A byte typed while the reader changes the terminal's mode keeps its
    # place: evidence only with several cores (its header). SPAWNED: a thread.
    ("ttyorder_test", None, None, None),
    # Two threads spawning at once, one of them holding its child stopped.
    # SPAWNED: threads and children.
    ("spawnhold_test", None, None, None),
    ("pagerace_test", None, None, None),
    # Audit area 6: a handler keeps the interrupted code's FPU state, and a
    # pending signal whose disposition went back to an ignoring SIG_DFL is
    # dropped. SPAWNED: each probe is a child.
    ("sigstate_test", None, None, None),
    # Delay accounting (abi/proc_info.h's delay_*_ns): the disk and the
    # runqueue fill, a sleep and a record-lock wait do not. SPAWNED: a
    # thread and a child.
    ("delay_test", None, None, None),
    # The io watch (PR_SET_IOWATCH): a watched thread's mount-lock takes
    # count, its getpid/clock/generation polls and other threads' do not.
    # SPAWNED: a thread.
    ("iowatch_test", None, None, None),
    # The syscall-boundary audit (2026-11-12): a RIP, RSP or FS_BASE from
    # ring 3 is a user address. SPAWNED: each probe is a child. The
    # sigreturn probe is evidence under KVM (--kvm), not TCG.
    ("canon_test", None, None, None),
    # The stack canary: random per exec (AT_RANDOM), the same at %fs:0x28,
    # in __stack_chk_guard and in a second thread, static and dynamic.
    # SPAWNED: children and a thread.
    ("canary_test", None, None, None),
    # ...and a /tmp file past ramfs's largest size is refused: an 8 TiB
    # offset spun the kernel forever. SPAWNED: each probe is a child.
    ("bigoff_test", None, None, None),
    # ...and what the kernel copies out, it wrote: proc_info, listdir,
    # gettime and query records carried kernel stack in their slack.
    ("leak_test", 0, None, None),
    # ...and mapping sizes are bounded and a read-only anonymous map is
    # charged to RLIMIT_DATA. SPAWNED: each probe is a child.
    ("mmlimit_test", None, None, None),
    # ...a zero-byte read or write moves nothing, and an ELF whose
    # segments share a page is refused. SPAWNED: it starts a child.
    ("zerolen_test", None, None, None),
    # ...an unveil entry holds whatever case a path is spelled in (FAT32's
    # /boot folds names). SPAWNED: the sandbox is a child's.
    ("unveilcase_test", None, None, None),
    # rename() to the same name in another case: on /tmp two names. FAT32
    # and exFAT, where it is one, are fat32_test.py's and exfat_hostcheck.py's.
    ("foldrename_test", None, None, None),
    # Two directory listings at once, each getting its own entries:
    # SYS_LISTDIR's state was global and a lister that waited with the
    # mount lock dropped got the other's. SPAWNED: it runs three threads.
    ("listrace_test", None, None, None),
    # And stage 3's primitive: the DMA buffer, which is what makes a
    # claimed device able to reach memory at all. SPAWNED for the same
    # reason as the two above, and it is the only check that a released
    # buffer's MAPPING goes with its frames -- a KTEST cannot see that,
    # because the kernel context has no address space to map into.
    ("devdma_test", None, None, None),
    # The ring-3 half of termkey: the encoder is shared source compiled
    # twice, and the KTESTs would pass whether or not ring 3 linked it.
    ("termkey_test", 0, None, None),
    # shellsetting_test is NOT here: it was written when `run` had no
    # scheduler slot, so its system() did not reach the spawned shell and
    # the marker never appeared. It is driven by a KTEST instead
    # (kernel/tty/tty_test.c), which spawns it
    # properly, the same arrangement pty_test and the dash tests have.
    # The argv VECTOR across a spawn (SPAWN_ARGV) and tosh's quoting on
    # top of it. SPAWNED (exit code None): it reads pipes its children
    # write.
    ("argv_test", None, None, None),
    # A path WITH SPACES handed to an app through uopen_spawn() and
    # uapp_spawn() arrives whole. SPAWNED: it waits for its children.
    ("spacepath_test", None, None, None),
    # base/udevice.c: the storage controller refuses to be disabled, and
    # the network card survives a disable/enable round trip. SPAWNED:
    # an unbind needs a scheduler slot.
    ("udevice_test", None, None, None),
    # fork() and exec(): SPAWNED (exit code None): it forks and its
    # children are the point.
    ("fork_test", None, None, None),
    # fcntl record locks between processes (kernel/fs/flock.c): a forked
    # child refused, F_GETLK naming the holder, F_SETLKW waiting, and the
    # locks gone on any close and at exit. SPAWNED: it forks.
    ("flock_test", None, None, None),
    # A negative priority read back, and a new process's level being its
    # parent's rather than whatever its reused slot last held. SPAWNED:
    # the second needs a real slot to reuse.
    ("prio_test", None, None, None),
    # RLIMIT_DATA: the heap and private writable mappings count, a
    # read-only one does not, only init raises a hard limit, and a child
    # is HELD to its parent's limit, not just told it. SPAWNED: it spawns.
    ("rlimit_test", None, None, None),
    # SPAWN_FD_LOG: a child's stdout landing in the application log,
    # tagged with the CHILD's name. SPAWNED (exit code None) because the
    # thing under test is a spawn -- it waits for two children.
    ("applog_test", None, None, None),
    # The UDP socket API, with no network at all: binding, the ephemeral
    # range, a port refused twice, and what each protocol will not
    # accept. What it CANNOT cover is a datagram reaching anything --
    # that needs a host at the far end, which is tools/tests/sweep/net_test.py's
    # phase 6. Given three arguments it becomes that client instead.
    #
    # SPAWNED (exit code None), because two of its checks are about
    # BLOCKING: a receive that must really wait out its timeout, and a
    # reused descriptor that must not have inherited a non-blocking
    # flag. It was written when `run` had no scheduler slot, so
    # both checks measured nothing there.
    ("udp_test", None, None, None),
    # The loopback, both ends of it: TCP, UDP and ping to 127.0.0.1 and to
    # the card's own address, a refused port, and a reader slower than the
    # sender's close. SPAWNED: it forks, and its receives block. Two of its
    # checks wait 3 and 4 s on purpose: that is the lateness under test.
    ("loopback_test", None, None, None),
    # Named shared memory across two processes, which is the only shape
    # that can see it working: one process mapping its own object twice
    # sees its own writes whether or not the frames are shared. SPAWNED
    # (exit code None) because it blocks in waitpid for /tests/shm_child.
    ("shm_test", None, None, None),
    # The sandbox (abi/sandbox_abi.h): pledge both ways per group, unveil's
    # ENOENT/EACCES and its narrowing, SPAWN_SANDBOX, the shm rules, and
    # the crash record a violation leaves. SPAWNED: every check runs in a
    # forked child so the one meant to die is the only one that does.
    ("sandbox_test", None, None, None),
    # Who a process is (abi/cred_abi.h): getuid and friends, SPAWN_CREDS
    # and who may use it, the identity through fork and spawn, proc_info's
    # ids, and the shipped /etc/passwd and /etc/group through <pwd.h> and
    # <grp.h>. SPAWNED: it waits for its children.
    ("cred_test", None, None, None),
    # File permissions (kernel/fsperm.h): the classes, search above a
    # path, the sticky bit, chmod and chown rights, the umask, access()
    # and root's exec rule, asked by a child started as 1000. SPAWNED.
    ("fileperm_test", None, None, None),
    # The directory-attribute cache (kernel/dirattr.h): a warm permission
    # walk takes no mount lock, and a chmod reaches the next walk. Asked
    # by a child started as 1000. SPAWNED.
    ("pathwalk_test", None, None, None),
    # What an identity may do (kernel/privilege.h): the admin rows need
    # euid 0, the seat's unmounts only under /media/ and /net/, the kill
    # rule, and an elevated spawn only on privd's grant, once and for one
    # exact command line. SPAWNED: it waits for its children.
    ("priv_test", None, None, None),
    # Who may change a setting (users D3b): the machine's root's alone --
    # the kernel's at SYS_SETTING, a declared one in libbase -- a person's
    # anyone's, a seat's the person at the machine's, asked of children
    # started as 1000 with and without the seat; privd's `settings` action
    # as root. SPAWNED: it waits for its children; changes nothing.
    ("machinesetting_test", None, None, None),
    # /etc and /var/lib root's (users D3b2a): a write of the desktop
    # account's own refused; display.scale, a program's volume and a sound
    # card's format through privd's seat rights, no prompt, a bad argument
    # refused; a theme and a share saved into the person's home (0600 in
    # 0700); `config register` and `service` refused up front. SPAWNED:
    # it waits for its children; removes what they made.
    ("etcfiles_test", None, None, None),
    # Passwords through privd (users D2a): set, check, change and remove,
    # who may ask about whose, a right password as sudo's consent, the
    # fail delay, /etc/shadow's owner and mode, and a libxcrypt hash
    # verifying. SPAWNED: it waits for its child; restores /etc/shadow.
    ("passwd_test", None, None, None),
    # /bin/login on a pty, as telnetd starts it (users D2c): -f with no
    # password is a shell at once, with one it asks, refuses a wrong one
    # and starts the shell AS the account. SPAWNED; removes its password.
    ("ttylogin_test", None, None, None),
    # People's accounts through privd (users D3a): added with a home from
    # /etc/skel and owned by the account, made an administrator and back,
    # renamed, a taken or bad name refused, one signed in not removed, the
    # files byte for byte as they were after the removal, a kept home given
    # back. SPAWNED: it waits for its child; restores passwd, group, shadow.
    ("accounts_test", None, None, None),
    # A futex parking and waking ACROSS two processes, through a shared
    # page. The KTESTs beside sys_futex_wait() cover key derivation and
    # every refusal and cannot cover this -- they run on the kernel
    # context, which has nobody to be woken by. SPAWNED (exit code None)
    # because both halves block: the child parks in the futex and the
    # parent in waitpid.
    ("futex_test", None, None, None),
    # ui/uvterm.h's reader thread parks on a futex while its ring is full
    # and every byte still arrives. SPAWNED: a thread, and a child on a pty.
    ("uvterm_park_test", None, None, None),
    # SYS_SLEEP returns, is never short, and -- in one-shot mode -- ends
    # on its deadline rather than on the next tick. SPAWNED: a sleep
    # parks (from when `run` had no slot to park in).
    ("sleep_test", None, None, None),
    # base/uduration.h against a hand-worked table, then /bin/sleep end to
    # end: never short, operands summed, junk refused. SPAWNED, since it
    # spawns /bin/sleep and waits for it.
    ("duration_test", None, None, None),
    # base/ubase64.h against RFC 4648's vectors; a short buffer is refused
    # untouched.
    ("base64_test", 0, None, None),
    # base/uclock.h: the clock's granularity is a real number, never 0.
    # Discriminates only on a `clocksource=pit` boot (the file says why).
    ("uclock_test", 0, None, None),
    # The syscalls that skip the kernel lock and the clock page: getpid
    # counted LOCKLESS (and, with kernel.lockless_syscalls off, as TAKES),
    # four threads told their own ids, page reads between syscall reads
    # and never behind another thread's, the page read-only. SPAWNED: it
    # forks a child to write the page.
    ("lockless_test", None, None, None),
    # read() and write() of a pipe without the kernel lock: counted
    # LOCKLESS (TAKES with kernel.lockless_syscalls off), a two-thread
    # ping-pong that parks both ends every round, several writers' records
    # whole and in order, a parked end told of EOF and EPIPE. SPAWNED:
    # its threads.
    ("lockless_rw_test", None, None, None),
    # base/ufileundo.h on real files under /home/user: each kind undone and
    # redone, a new record dropping the redo, a refused step failing
    # alone. SPAWNED: the copy and move engine is ufileop's.
    ("ufileundo_test", None, None, None),
    # base/ufileop.h on real files under /home/user: a copy, remove and move of a
    # tree with more folders than the walk's old fixed queue (64), a move
    # onto a file leaving nothing set aside; then the name checks --
    # ufileop_name_ok, uarchive_name_safe (zip-slip), ufind_name_has.
    ("ufileop_test", None, None, None),
    # base/urename.h: each rule against a hand-worked table, then the plan's
    # two refusals on real files. SPAWNED, as ufileundo_test.
    ("urename_test", None, None, None),
    # base/unametpl.h: file-name templates against a hand-worked table,
    # the refusals, and cleaning a window title into a name.
    ("unametpl_test", None, None, None),
    # base/ulaunch.h: what a double-click runs -- programs, an app, a
    # library, scripts with and without an interpreter or execute bit --
    # the argv per act, chmod a+x, and the policy's round trip.
    ("ulaunch_test", None, None, None),
    # /bin/head, tail and wc on pipes, against a hand-worked fixture.
    # SPAWNED: it spawns them and waits.
    ("textcmd_test", None, None, None),
    # The pipeline core (sort ... xargs) on pipes: the walk's post-order
    # visit (find -delete, du), the shell's lookup (which), spawning
    # (find -exec, xargs). SPAWNED: it spawns them and waits.
    ("pipecore_test", None, None, None),
    # sed, expr, od, grep and tput: some thirty scripts under /bin/sh, whose
    # output must be the one GNU's tools give. Spawned: it starts the shell.
    ("scripttools_test", None, None, None),
    # /bin/grep's flags against GNU grep 3.11's output: -r and the
    # globs over a fixture tree, a binary file, a 3 KB line, exit codes.
    # SPAWNED: it spawns grep and waits.
    ("grep_test", None, None, None),
    # /bin/chmod's octal and symbolic MODEs (base/umode.h), -R, -v/-c,
    # --reference, and mkdir -m, against GNU coreutils' results.
    # SPAWNED: it spawns them and waits.
    ("modecmd_test", None, None, None),
    # /bin/cp and mv with several sources, -n and -v, df PATH, tail -f over
    # two growing files, less past its old 256 KB -- each command's errors
    # on fd 2 and only there. SPAWNED: it spawns them and waits.
    ("filecmd_test", None, None, None),
    # less's `/` find as the bytes it paints, and cp -i's question, on a
    # pty. SPAWNED: it spawns them.
    ("ttycmd_test", None, None, None),
    # killall, pkill, pgrep, hexdump, uname, hostname, realpath, mktemp,
    # file and cal as children; watch and nohup on a pty. SPAWNED.
    ("smallcmd_test", None, None, None),
    # /bin/httpd -1 on a pipe: a folder's page lists every file, with names
    # up to 250 bytes; names that are HTML or mean something in a URL are
    # text on it, and each link opens its file. SPAWNED: it spawns it.
    ("httpd_test", None, None, None),
    # base/uappend.h, a text that grows as it is added to.
    ("uappend_test", 0, ["all checks passed"], None),
    # tar, gzip, gunzip, zip and unzip through tosh: GNU tar's archive in,
    # round trips with modes and dates, pipes, a zip added to, refusals.
    # SPAWNED: it spawns them.
    ("archivecmd_test", None, None, None),
    # base/ulru.h, the hash table + LRU list under ugfx's and uglyph's
    # glyph caches: find order, eviction, growth past 256 buckets.
    ("ulru_test", 0, ["all checks passed"], None),
    # The message channel two ring-3 processes talk over, which is shm
    # plus a futex plus a wakeword and no kernel support of its own.
    # SPAWNED (exit code None) because the server half PARKS -- and a
    # message waking it out of that park is the check the whole file
    # exists for.
    ("chan_test", None, None, None),
    # Tab completion's engine, built for ring 3. The KTESTs cover the
    # same source through the KERNEL shell's environment and would pass
    # whether or not a byte of it linked into libbase.a -- this is the
    # link, plus userland/libs/base/ucomplete.c's own filesystem hooks.
    ("complete_test", 0,
     None, None),
    # tosh's job table, grown past the eight it used to hold: ids stay
    # the lowest free, and a job's pointer survives the table growing.
    ("toshjobs_test", 0, None, None),
    # tosh's exit status: no `[exit N]` of the shell's own after a
    # failure, `$?` expanded by quoting rule, every line setting it.
    # Spawned: it spawns echo and grep through the shell.
    ("toshstatus_test", None, None, None),
    # tosh's language: ; && ||, $VAR and export/unset, NAME=value cmd,
    # globbing, aliases, comments, an rc file, subshells (`( list )`,
    # `a && b &`, a backgrounded builtin), and a 300-word line and a
    # seven-stage pipeline past the old caps. Spawned: it spawns echo,
    # cat, env, sleep and argv_test through the shell.
    ("toshlang_test", None, None, None),
    # Some seventy scripts, each run by /bin/tosh and by /bin/dash, whose
    # output and status must match. Spawned: it starts both shells.
    ("toshscript_test", None, None, None),
    # Subshells under job control: /bin/tosh on a pty, Ctrl-C and Ctrl-Z
    # on a `( list )`, fg, a group reading the terminal, `a && b &`.
    # Spawned: it spawns tosh, which spawns sleep and cat.
    ("toshsubshell_test", None, None, None),
    # The pager wraps again when its terminal is made wider: /bin/doc on a
    # pty. Spawned: it spawns doc.
    ("pagerwrap_test", None, None, None),
    # A folder path past 255 bytes: /bin/tosh on a pty inside it (prompt,
    # title, pwd, a bare ls, a program by a long path), ls -R, getcwd(NULL,
    # 0). Spawned: it spawns tosh, ls and rm.
    ("deeppath_test", None, None, None),
    # The Recycle Bin past its old fixed tables, on real files and the home
    # bin: a path past 255 bytes and a 250-byte name binned and restored
    # whole, and 520 items all listed and counted. Spawned: it spawns rm.
    ("listcaps_test", None, None, None),
    # The clipboard past its 64 KiB page: 2,000 paths and 1 MiB of text in
    # clipboardd's objects, a copier gone before the paste, a sandbox that
    # unveiled only shm:clipboard, and a replaced object unlinked.
    # Spawned: it spawns itself as the copier and the sandboxed paster.
    ("clipobj_test", None, None, None),
    # The clipboard is the session account's (SHM_USER): that account
    # pastes, another opens nothing and copies nothing, a picture lands
    # in its 0700 folder, and stopping clipboardd clears the page for a
    # root process still holding it. Spawned: it starts children as other
    # accounts and stops and starts clipboardd.
    ("clipacct_test", None, None, None),
    # Clipboard history (Super+V), clipboardd's half: copies kept newest
    # first and named, a repeat moved up, a restore (a large one from the
    # object held after the page moved on), CLIP_HIST_KEEP unpinned, a pin
    # a file that outlives clipboardd, Clear keeping pins, a pledged asker
    # refused. Spawned: it spawns itself pledged, and stops and starts
    # clipboardd.
    ("cliphist_test", None, None, None),
    # base/ugrow.h, the growable-array macro every ring-3 list uses: it
    # grows, and a request it cannot meet leaves the array as it was.
    ("ugrow_test", 0, None, None),
    # The checksum table, in the ring its only caller runs in.
    # tools/hostchecks/hash_hostcheck.py sweeps the same source far harder against
    # hashlib and zlib, and kernel/lib/kcrc_test.c covers the CRC in ring
    # 0 -- neither can see whether uhash.c LINKS into libhash.so, which is
    # what this is for. Same reason complete_test exists above.
    # SPAWNED (exit code None): it is a DYNAMIC binary -- the code it
    # checks is /lib/libhash.so. `run` loads dynamic executables now; the
    # row stays spawned like dyn_test and dynlibc_test.
    ("hash_test", None,
     None, None),
    # lib/ufind: the search filters' bands, and a contents match that
    # straddles the read's block boundary, on a short line and a long one.
    ("ufind_test", 0, None, None),
    # The audio decode path -- the half of media/usnd.h that needs no
    # sound card. Playback is judged on the HOST instead
    # (tools/tests/sweep/audio_test.py records what the device emitted), so these
    # two cover the library between them. Its fixtures are built byte by
    # byte rather than read from /usr/share/sounds: that is the only way
    # to construct a chunk between `fmt ` and `data`, a data chunk that
    # lies about its length, and a float WAV that must be refused as
    # UNPLAYABLE rather than as broken.
    ("usnd_test", 0,
     None, None),
    # The video decode path (media/uvid.h) over gen_video.py's fixtures:
    # tiny.avi's sound is a formula, checked exactly; tiny.mpg's pictures
    # against ffmpeg's own decode in tiny.yuv.
    ("uvid_test", 0,
     None, None),
    # base/uunicode.h, the Character Map's names: the three search forms,
    # UTF-8 both ways, blocks. tools/tests/gui/charmap_test.py is the app.
    ("uunicode_test", 0, None, None),
    # The MIDI codec and the SoundFont synth, over a bank and songs built
    # byte by byte -- a 1 kHz sine sample, so pitches and onsets are
    # exact. A REAL bank is judged against FluidSynth on the host
    # instead (tools/hostchecks/midi_hostcheck.py).
    ("midi_test", 0,
     None, None),
    # Error codes reaching ring 3. Its load-bearing check is that a full
    # descriptor table and a missing file are DIFFERENT answers, which
    # needs a process that has really run out of fds -- see the file.
    ("errno_test", 0,
     ["errno_test: all checks passed",
      "ENOENT and EMFILE are distinct: yes"], ["FAIL"]),
    ("fpu_test", 0, None, None),
    # tolibc's <regex.h>. The engine's own correctness is checked
    # against the SAME case table on the host, and against glibc as an
    # independent oracle (tools/hostchecks/regex_hostcheck.py) -- what this run
    # adds is the second compilation: ring 3, tolibc's malloc and
    # ctype, a 2 KiB frame budget. Same gap libc_test and
    # klineedit_test cover for their own shared sources.
    ("regex_test", 0,
     ["regex_test: all"], ["FAIL"]),
    # The shared line editor's SECOND compilation. Same gap libc_test
    # covers: klineedit.c has KTESTs, and they would pass whether or not
    # ring 3 could link a byte of it.
    ("klineedit_test", 0, None, None),
    # The /etc parser's SECOND compilation, and the same gap again:
    # etc_config.c has KTESTs over the identical shared case table, and
    # every one would pass whether or not libbase.a linked a byte of it
    # -- which is what /bin/netd and the File Manager read /etc through.
    ("etc_config_test", 0, None, None),
    # lib/uconf's cache: an unchanged file is not read again, a change
    # behind its back is seen. SPAWNED: the read count is its own
    # QUERY_PROCIO row, and `run` gives a process no row.
    ("uconf_cache_test", None, None, None),
    # lib/uhistory: a shell start reads only the history's tail, and a
    # history past its bound is trimmed to whole lines. SPAWNED, as above.
    ("uhist_test", None, None, None),
    ("append_test", None, None, None),
    # The monitor ring (SYS_PMON): a child's calls arrive in order with
    # their resolved paths and results; the monitor's own never do.
    ("pmon_test", None, None, None),
    # lib/rubberband: the desktop's and the File Manager's drag selection.
    # A KTEST until the module left the kernel, its bodies unchanged.
    ("rubberband_test", 0, None, None),
    # lib/usnap: where a desklet dragged on the desktop goes.
    ("usnap_test", 0, None, None),
    # lib/uargbatch: a long argument list split across spawns, each with the
    # environment within SPAWN_ARGS_MAX -- the desktop's Delete over a large
    # selection.
    ("uargbatch_test", 0, None, None),
    # lib/usiteperm: the Web Browser's per-site JavaScript choices, read
    # back from a fresh load of the file each time.
    ("usiteperm_test", 0, None, None),
    # The keyboard translator's SECOND compilation, on the shipped Finnish
    # layout: what the on-screen keyboard types with. input_test's KTESTs
    # pass whether or not ring 3 links a byte of it.
    ("keymap_test", 0, None, None),
    # strace's record ring: the program traces itself through a one-page
    # ring. SPAWNED, from when `run`'s process had no
    # slot to arm a trace from (strace_claim() refuses pid 0).
    ("tracering_test", None, None, None),
    # strace -f: two rings at once, a followed program's spawned, forked
    # and orphaned children in its ring, and none of them in an unfollowed
    # one. Spawned, for the same reason as tracering_test.
    ("tracefollow_test", None, None, None),
    # lib/utrace, the decoding half of /bin/strace, from records built in
    # the test -- every branch reachable without a trace.
    ("utrace_test", 0, None, None),
    # lib/uappentry: the one desktop-entry reader (Task Manager, Crash
    # Reports), against the shipped entries and hand-written ones.
    ("appentry_test", 0, None, None),
    # base/ucomponent: a definition with no Name= after the sort, and a
    # removal /boot's read-only mount stops part of the way.
    ("ucomponent_test", 0, None, None),
    # The SECOND BUILD of the formatter, not its logic -- the KTEST
    # beside it runs the identical cases in ring 0. What this pins is
    # that libc.a has the same kfmt at all, which is the gap a
    # kernel-only include in the shared half opens silently.
    ("kfmt_test", 0, None, None),
    # The UBSAN runtime's case table through libc's copy, and in a UBSAN=1
    # build one real overflow -- tools/tests/sweep/sanitize_run.py counts on it.
    ("ubsan_test", 0, None, None),
    # The TrueType rasterizer's ONLY test: userland/libs/media/ttf.c has been
    # ring 3's alone since the kernel stopped parsing fonts (f34019fc),
    # so no KTEST reaches it any more.
    # SKIPS ITSELF on an image built with no fonts, so it must not
    # require a pass line that only appears when there is a font.
    ("ttf_test", 0,
     ["ttf_test:"], ["FAIL"]),
    # THE RING-3 ATLAS AGAINST THE KERNEL'S, slot by slot. This is what
    # makes moving font rasterisation out of ring 0 checkable rather than
    # hoped for: one implementation compiled twice has to produce the
    # same bytes on both sides, and QUERY_FONTGLYPH is the kernel's own
    # hash to compare against. SKIPS ITSELF when no face is loaded, since
    # the baked tables are not built by that code path at all.
    ("font_atlas_test", 0,
     ["font_atlas_test:"], ["FAIL"]),
    ("newsyscalls_test", 0,
     ["newsyscalls_test: all phases passed"], ["FAILED"]),
    ("file_test", 0,
     ["filetest: round trip OK"], []),
    ("write_test", 0,
     ["Hello from ring 3"], []),
    ("random_test", 0, None, None),
    # Takes every byte SYS_SBRK will give (~14 MiB), writes an
    # address-derived pattern and reads it back, so it also asserts the
    # heap bound holds -- "sbrk refused" is a REQUIRED line, not an
    # incidental one. Adds about a second.
    ("memtest", 0,
     ["memtest: PASSED", "sbrk refused as expected"], ["FAIL", "MISMATCH"]),
    # The stack GROWS: ~1.6 MiB of recursion, verified on the way back
    # out. The old kernel mapped four pages eagerly and died on the
    # guard below them, so the depth line is the assertion -- see the
    # file's note on why no KTEST can cover this.
    ("stackgrow_test", 0, None, None),
    # A 4 MiB image, four times the ceiling userland/libs/rt/link.ld used to
    # ASSERT against, plus the aliasing check that ceiling existed to
    # make unnecessary. That it LINKS is half the test.
    ("bigimage_test", 0, None, None),
    ("guard_test", 0, None, None),
    # malloc/free in ring 3 -- the kernel's own allocator over sbrk.
    # Its coalescing and reuse checks are measured through sbrk(0), an
    # independent path from the allocator's own bookkeeping.
    ("malloc_test", 0, None, None),
    # SYS_GETDENTS: a 200- and a 255-byte name whole through readdir(),
    # ulistdir() and uwalk, the call's edges, and 300 long names paged.
    ("getdents_test", None, None, None),
    # mmap/munmap: the arena, file backing, MAP_FIXED, the split, and
    # the 16-region table bound. Address-derived patterns (memtest.c's
    # reason); the fault-fatal cases are deliberately absent here.
    # Spawned: SYS_MMAP needs a scheduler slot to own the mappings, which `run`
    # once lacked.
    ("mmap_test", None, None, None),
    # PR_SET_DUMPABLE: a quiet child's crash is recorded, flagged quiet (no
    # card) and writes no file; fork copies, exec resets, a sandbox refuses.
    ("dumpable_test", None, None, None),
    # The first DYNAMIC executable: /lib/ld-toy.so loads libhello.so,
    # applies every relocation class, and jumps to the real entry.
    # Spawned; it was spawned twice over when dynamic (PT_INTERP) was
    # something the legacy `run` loader refused.
    ("dyn_test", None, None, None),
    # tolibc AS the shared library: no libc.a in the binary at all.
    ("dynlibc_test", None, None, None),
    # Constructors, destructors and the exit list -- static, then dynamic
    # across two libraries. Each spawns ITSELF and compares the order its
    # child wrote, destructors included, which is why both are spawned.
    ("initfini_test", None, None, None),
    ("initfini_dyn_test", None, None, None),
    # Thread-local storage in shared libraries: the static block, the
    # DTV, a dlopen()ed library's blocks per thread, an initial-exec one
    # refused. Spawned: dynamic, and it creates threads.
    ("tls_dyn_test", None, None, None),
    # Two instances of a program share its code and a library's through
    # the image cache (kernel/mm/imgcache.c): the second adds no frame
    # and its rodata counts as SHARED. Spawned: dynamic, and it reads
    # its children's pipes.
    ("imgshare_test", None, None, None),
    # ...each run has its own stack, heap, mapping and library addresses.
    # SPAWNED: it starts itself eight times and compares.
    ("aslr_test", None, None, None),
    # ...zeroed static data takes no memory until it is touched, by the
    # program, by a system call or by a forked child. SPAWNED: it forks.
    ("bss_test", None, None, None),
    ("fsgen_test", 0, None, None),
    # lseek/fstat/O_APPEND. Its pattern is POSITION-DERIVED, so a seek
    # landing at the wrong offset reads the wrong letter -- a file of
    # identical bytes cannot tell a working seek from a dead one.
    ("seek_test", None, None, None),
    # fsync(2) from ring 3. The KTESTs beside `storage.sync` cover the
    # half that commits; this covers the half a PROGRAM sees -- the
    # descriptor lookup, the kind check and the errno on a bad fd, none
    # of which the kernel's own tests go near because they call
    # fs_sync_path() directly and never touch a descriptor table.
    ("fsync_test", None, None, None),
    # The C library's stream layer. Two of its required lines are load-
    # bearing and neither is the verdict: "atexit:BA" can only appear if
    # exit() ran the handlers in LIFO order AND flushed an unterminated
    # line after main() returned, which no assertion inside main() can
    # reach. The buffering check inside the file is the other one -- see
    # the test's own header.
    # Stage 3 of the C library. Two of its checks needed a second try to
    # become real: "zz" cannot catch a strtol that returns the
    # post-sign position for a failed parse (both pointers are equal for
    # that input), and nothing else in the file can see whether longjmp
    # restored rsp, because it also restores rbp. See the test's header.
    ("libc3_test", 0, None, None),
    # Stage 4: %f/%e/%g, strtod and math.h. Asserted as formatted TEXT
    # against literals, since that is the only thing a printf caller can
    # observe -- and the accuracy limit is real (printf_float.c), so
    # nothing here asserts a 17th significant digit.
    # THE STAGE 6 PROOF: cJSON, vendored byte for byte from upstream
    # (userland/third_party/cjson/upstream/), compiled against this C library. Every
    # other test here was written by somebody who knew what the library
    # supported; this one was written years before the OS existed. Its
    # value checks are load-bearing -- a broken strtod still produces
    # VALID JSON, so "it parsed" would measure nothing.
    ("cjson_test", 0, None, None),
    # SDL3 over tolibc with its dummy video and disk audio drivers -- the
    # renderer's pixels, the audio thread's samples and the glue's paths
    # read back (docs/design/sdl-design.md, stage 0) -- and SDL2's API through
    # sdl2-compat, which dlopen()s libSDL3 and binds it symbol by symbol.
    ("sdl3_test", 0, None, None),
    ("sdl2_test", 0, None, None),
    # base/upixscale.h: sharp bilinear scaling, SDL windows' picture at a
    # fractional display.scale -- whole factors exact, 1.25x's weights.
    ("pixscale_test", 0, None, None),
    # tolibc's <math.h> transcendentals, against values generated by the
    # host's Python rather than by running SaunaOS. 405 checks, including
    # identities -- but only where they are WELL CONDITIONED, which cost
    # two rewrites to get right (see the file).
    # The environment, and the only check that matters is the one no
    # single process can make: that a CHILD inherits. Spawned; the parent blocks
    # reading the child's pipe.
    ("env_test", None, None, None),
    ("libm_test", 0, None, None),
    ("libc4_test", 0, None, None),
    # Stage 5: time_t, struct tm, mktime, strftime. Every date is a
    # FIXED known one -- nothing asserts against the current clock, and
    # every expected value was checked against the host's Python
    # datetime rather than against the code under test.
    ("libc5_test", 0, None, None),
    # What the NetSurf port needed: iconv, inet_pton/ntop, realpath,
    # scandir, the POSIX clocks, strtof and the exact float maths. Every
    # expected value came from the host's Python (ipaddress, codecs).
    # SPAWNED: nanosleep() needs a scheduler slot, which `run` lacks.
    ("libc6_test", None, None, None),
    # The timezone conversion, which is libc's since the city database
    # left ring 0 (api/tz.h): the offset, the summer time rules and their
    # moments of change, mktime() around them. It WRITES `system.timezone` and puts it back,
    # including on a failed check -- a test that leaves a setting behind
    # changes the machine for every later tool.
    ("utz_test", 0, None, None),
    # The regional formats: setlocale() over /etc/locales, the locale's
    # strftime conversions, @modifier overrides and base/udate.h/unum.h.
    # It WRITES `locale.region`/`locale.time_format` and puts them back.
    ("locale_test", 0, None, None),
    # base/utags.h: ID3v2.2-2.4, ID3v1 and the MIDI track name, on tags
    # built byte by byte and on the music the image ships.
    ("tags_test", 0, None, None),
    # The ten POSIX headers the dash port needed. Exit code is the
    # failure count. It once ran on a loader with NO scheduler slot,
    # which is why times() must not fail without one; the check stays.
    ("posixhdr_test", 0, None, None),
    # The devices under /dev: opening each, stat, the listing, /dev/stdin.
    ("devnode_test", 0, None, None),
    # The empty path, a directory renamed over an empty one, link().
    ("fsposix_test", 0, None, None),
    ("stdio_test", 0,
     ["stdio_test: all checks passed", "atexit:BA"], ["FAIL"]),
    # SYS_QUERY from ring 3. Runs fine under `run`: it spawns nothing and
    # waits for nothing.
    ("query_test", 0, None, None),
    # The JPEG decoder in the ring it runs in. Its reference pixels are
    # LIBJPEG's, recorded by tools/gen/gen_imgdata.py -- a decoder compared
    # against its own output is self-consistent, which a decoder with a
    # wrong IDCT constant also is. The breadth (182 images across every
    # subsampling and quality) is tools/hostchecks/uimg_hostcheck.py's job; this one
    # proves the same .c file works on this heap, in a real process.
    ("uimg_test", 0, None, None),
    # One member of a .zip out to a file (base/uzip.h) -- DOOM's Freedoom
    # download unpacks through it. The archive is Python zipfile's, so the
    # reader is checked against another implementation's writer; then a
    # flipped byte, a stop and a missing member must all leave no file.
    ("uzip_test", 0, None, None),
    # The screensaver option descriptors, against the ones this image
    # actually ships -- a saver's options are a contract between a data
    # file and two programs that never see each other, and a parser
    # tested against strings written beside it keeps agreeing with
    # itself while a shipped descriptor drifts. Runs fine under `run`:
    # it reads and writes files and waits for nothing.
    ("usaver_test", 0, None, None),
    # Not a self-checker: it exists to prove an exit code survives the
    # round trip out of ring 3, so the CODE is the whole assertion.
    ("exit_test", 42, [], []),
]

# Deliberately not run here. Each line is a reason, not an apology --
# adding one of these without solving the reason would produce a red
# table that says nothing about the code under test.
EXCLUDED = [
    # NetSurf's headless front end: a DRIVER, not a self-checking test.
    # It reads monkey commands on stdin and prints what it would draw;
    # the browser plan's stage 1 compares that with the same NetSurf
    # built on the host (docs/design/browser-design.md).
    ("nsmonkey",         "a driver, not a test: it takes NetSurf monkey commands "
                          "on stdin; browser stage 1's host comparison runs it"),
    # The two BENCHMARKS. Both are real programs under /tests and both
    # report a timing number, which would make this gate flap for
    # reasons that have nothing to do with the code under test. They are
    # listed here rather than left unnamed because a program no runner
    # names is run when somebody types it, which is never -- cjson_bench
    # sat outside every runner until stdio_bench was added beside it.
    ("sdlwin_test",      "an SDL program for tools/tests/gui/sdl_window_test.py: it "
                          "opens a window and logs what SDL tells it, so it needs a "
                          "desktop and a test driving its input"),
    ("sdltone_test",     "plays a tone through SDL3's audio for tools/tests/sweep/"
                          "sdl_audio_test.py, which judges what the card emitted on the "
                          "host: it needs sound hardware and a recording"),
    ("sdl2tone_test",    "sdltone_test's SDL2 twin, for the same host-side test"),
    ("cjson_bench",      "a benchmark, not a test: a timing number would make the "
                          "gate flap. Run it with `spawn /tests/cjson_bench`"),
    ("stdio_bench",      "a benchmark, not a test: it measures what BUFSIZ should be "
                          "and reports throughput, which varies with the host. Run it "
                          "with `spawn /tests/stdio_bench` and read its log with "
                          "`cat /var/tmp/stdio_bench.log` -- it outlives a console "
                          "capture, which is why it writes one"),
    ("syscall_bench",    "a benchmark, not a test: a syscall, a context switch "
                          "and read/write by size; read a KVM run. "
                          "`tools/bench/sys_bench.py --kvm`"),
    ("fslat_bench",      "a benchmark, not a test: per-call fs latency, for "
                          "tools/tests/sweep/fs_isolation.py -- a timing number would make the gate flap"),
    ("ucrt_bench",       "a benchmark, not a test: the CRT effect per preset and pass; "
                          "`spawn /tests/ucrt_bench [W H [FRAMES]]`, read dmesg"),
    ("uglyph_bench",     "a benchmark, not a test: a page of text, first pass vs repaint; "
                          "`spawn /tests/uglyph_bench [PASSES]`, read dmesg"),
    ("widget_bench",     "a benchmark, not a test: the common controls, a list, a table and a menu in "
                          "a theme; `spawn /tests/widget_bench [FILE.theme]`, read dmesg"),
    ("uimg_bench",       "a benchmark, not a test: a decode beside a first touch, and a "
                          "thumbnail scale; `spawn /tests/uimg_bench FILE [REPS]`, read dmesg"),
    ("smallfile_bench",  "a benchmark, not a test: small files phase by phase with the block "
                          "counters (docs/design/pagecache-design.md); `spawn /tests/smallfile_bench [N [SIZE]]`"),
    ("crash_test",       "faults on purpose; the point is the kernel's recovery"),
    ("abortmsg_test",    "aborts on purpose; tools/tests/sweep/faulttest_run.py reads its report"),
    ("nx_test",          "faults on purpose (jumps into a data page) -- see faulttest_run.py"),
    ("stack_smash_test", "faults on purpose (trips the stack canary)"),
    ("canary_dyn_test",  "canary_test's dynamic half: it spawns this and compares the line it prints"),
    ("stackovf_test",    "runs off the stack on purpose; the assertion is the KERNEL's "
                          "report, not an exit code -- see its own top comment"),
    ("write_bad_test",   "hands the kernel a bad pointer on purpose"),
    ("thread_test",      "SYS_THREAD_CREATE needs the caller to hold a scheduler "
                          "slot (`run` gives it one now); "
                          "kernel/proc/thread_test.c spawns it and covers it"),
    ("waitany_test",     "wait-any needs a parent that waits; "
                          "drive it with `spawn /tests/waitany_test`"),
    ("orphan_test",      "abandons children on purpose and exits at once; the "
                          "assertion is whether INIT reaps them, which is the process "
                          "table before and after -- tools/tests/sweep/init_test.py"),
    ("pipefull_test",    "the writer must BLOCK on a full pipe; "
                          "kernel/proc/fd_test.c spawns it"),
    ("notready",         "never exits and never says anything -- it is init's "
                          "readiness-timeout fixture, not a test; "
                          "tools/tests/sweep/init_test.py stages it as a service"),
    ("pipedrain",        "the reading half of pipefull_test; on its own it waits "
                          "on a console that never reaches EOF"),
    ("catin",            "copies stdin to stdout; without a `<` it waits on the "
                          "console, which has no EOF"),
    ("cwd_test",         "its load-bearing check spawns /bin/mkdir with a bare name "
                          "and waits for it; "
                          "kernel/fs/cwd_test.c's KTEST spawns it properly"),
    ("fd_test",          "spawns a child and waits for it; "
                          "kernel/proc/fd_test.c's KTEST spawns it properly"),
    ("pipe_test",        "needs a parent to spawn it and reap it; exits 3 under `run`, "
                          "and kernel/proc/pipe_test.c's KTEST covers it properly"),
    ("posix_test",       "needs a procs[] slot of its own for the same reasons "
                          "signal_test does -- it spawns children, waits for them and "
                          "reads its own process group; "
                          "kernel/proc/signal_test.c spawns it, beside "
                          "signal_test, since it is the same syscall surface wearing "
                          "POSIX's names"),
    ("signal_test",      "needs a procs[] slot of its own; "
                          "kernel/proc/signal_test.c spawns it properly"),
    ("trace_test",       "needs a procs[] slot of its own: it SPAWNS a child and waits "
                          "for it; "
                          "kernel/proc/strace_test.c spawns it properly"),
    ("timer_bench",      "a MEASUREMENT with no verdict -- it prints numbers for "
                          "tools/bench/timer_bench.py to compare between builds, and "
                          "passes or fails nothing"),
    ("cputime_test",     "must be SCHEDULER-spawned to have a procs[] slot at all; "
                          "kernel/proc/cputime_test.c's KTEST spawns it properly "
                          "(`run` once gave it no procs[] slot, so nothing was billed to it)"),
    ("echo_test",        "blocks forever reading a serial port with nothing on the far end"),
    ("winclient",        "windowed TWP client -- tools/tests/gui/winclient_test.py"),
    ("uiclient",         "windowed ugfx client -- tools/tests/gui/uiclient_test.py"),
    ("hangclient",       "wedges on purpose -- tools/tests/gui/forcequit_test.py"),
    ("badpresent",       "windowed raw-protocol client, sleeps until killed -- "
                          "tools/tests/gui/bad_present_test.py"),
    ("event_test",       "waits on window events that only a desktop delivers"),
    ("counter_a",        "runs until descheduled; a scheduler fixture, not a checker"),
    ("counter_b",        "as counter_a"),
    ("spin_test",        "spins forever on purpose"),
    ("fpu_race",         "a scheduler fixture -- kernel/proc/sched_test.c asserts on it"),
    ("socket_test",      "needs a network peer"),
]

# A spawned test is waited for by READING ITS VERDICT, not by sleeping.
# Every utest program ends with exactly one of these two lines, so the
# artifact is guaranteed to arrive -- and asking for it repeatedly costs
# nothing when it is already there. The fixed 3-second sleep this
# replaced was a coin flip the moment a build changed the timing: under a
# TRAP gate (idt.c) it lost every time, and focusring_test was reported
# as failing while its own file said `all checks passed`.
VERDICT_DONE = ("all checks passed", "FAILED --")
# GENEROUS, because polling costs nothing when the answer is already
# there and this bound is a HANG GUARD rather than a budget. 15 s was
# too tight: argv_test spawns /bin/tosh several times and was still on
# its third check when the poll gave up, which reads exactly like a
# truncated verdict.
VERDICT_TIMEOUT_S = 90.0
VERDICT_POLL_S = 0.5
GONE_LOG_LINES = 80    # of the kernel log, when the guest went away under a test

EXIT_RE = re.compile(r"Exit code:\s*(-?\d+)")


def vm(args, *argv, check=True):
    cmd = [sys.executable, VM, "--disk", args.disk]
    if args.instance:
        cmd += ["--instance", str(args.instance)]
    if args.serial_log:
        cmd += ["--serial-log", args.serial_log]
    if argv and argv[0] == "start":
        cmd += ["--pci-fill", "1"]   # a device no driver has: devbar_test and devclaim_test claim it
    if args.kvm and argv and argv[0] == "start":
        cmd += ["--kvm"]   # a race's window is a function of speed: TCG hides some
    if args.cpus and argv and argv[0] == "start":
        cmd += ["--cpus", str(args.cpus)]   # an smp=run image schedules on the others
    if getattr(args, "cpu", None) and argv and argv[0] == "start":
        cmd += ["--cpu", args.cpu]   # `--kvm --cpu host,+invtsc`: the TSC clocksource
    cmd += list(argv)
    r = subprocess.run(cmd, cwd=REPO, capture_output=True, text=True)
    if check and r.returncode != 0:
        print(r.stdout + r.stderr, file=sys.stderr)
    return r


def guest_gone(args):
    """Whether QEMU has exited: with -no-reboot (vm.py) a guest that resets takes it along."""
    return "vm: not running" in vm(args, "status", check=False).stdout


def verdict_file(args, name):
    """The test's own verdict, polled until it terminates or the deadline.

    Waits on an ARTIFACT that must come to exist: every utest program
    ends with exactly one of VERDICT_DONE. There is deliberately no
    "the file is missing" shortcut -- the obvious one looked for "not
    found" in the reply and matched unrelated console text, which made
    the poll return on its FIRST read and reported passing tests as
    truncated. The deadline is the only way out while the guest lives; one
    that is GONE will never write a verdict (guest_gone(), asked only while
    there is none).
    """
    deadline = time.time() + VERDICT_TIMEOUT_S
    text = ""
    while True:
        text = read_verdict(args, name)
        if any(d in text for d in VERDICT_DONE) or time.time() >= deadline or guest_gone(args):
            return text
        time.sleep(VERDICT_POLL_S)


def read_verdict(args, name):
    """/tmp/<name>.out, read as ONE FRAME (vm.parse_framed()) so no
    kernel-log line can land inside it -- `cat` through the console tore
    verdict lines 4 runs in 25. Falls back to the raw reply when there is
    no frame, so a missing file still reads as missing."""
    b = vm(args, "exec", f"readfile /tmp/{name}.out", "--raw", "--label", check=False)
    raw = b.stdout + b.stderr
    framed = parse_framed(raw)
    return framed if framed is not None else raw


def run_one(args, name, spawned=False):
    if spawned:
        # Spawned, then dmesg'd: `spawn` returns as soon as the child
        # exists, so the child's own output is collected on the second
        # command rather than from the first. There is no exit code to
        # read -- see the TESTS table comment.
        a = vm(args, "exec", f"spawn /tests/{name}", "--label", check=False)
        # THE VERDICT IS READ BACK FROM A FILE, not from the console.
        # `spawn` returns as soon as the child exists, so its output
        # arrives while this harness is between commands -- where it is
        # dropped. Chaining `dmesg` onto the same exec collects the log
        # from BEFORE the test ran; sleeping and then asking collects it
        # from after the output was already discarded. Both were tried.
        # The test writes its own verdict to /tmp, which can be asked for
        # at any time -- waiting on the artifact rather than the timing.
        return None, a.stdout + a.stderr + verdict_file(args, name)
    r = vm(args, "exec", f"run {name}", "--label", check=False)
    out = r.stdout + r.stderr
    m = EXIT_RE.search(out)
    # NOT extended to this path, and that was MEASURED rather than
    # assumed: reading the verdict file here as well took the suite from
    # 1 failure in 4 runs to 3, because a `run` test's file is still
    # being written while the poll reads it and the partial content then
    # replaces a console line that was complete.
    return (m.group(1) if m else None), out


# Each test's seconds this run, for test_history (`--times usertest_run`)
# and for the next run's shards.
_TIMES = {}
_FAILED = []
DEFAULT_COST_S = 1.5   # a test with no recorded time yet


def costs(names, last=10):
    """Each test's median seconds over the last `last` PASSING runs that ran
    it (test_history), DEFAULT_COST_S for one never timed. A failed run's
    times are left out: a test at its verdict deadline is not its cost."""
    seen = {}
    rows = [r for r in test_history.load() if r.get("tool") == "usertest_run"
            and r.get("verdict") == "PASS" and r.get("timings")]
    for r in reversed(rows):
        for k, v in r["timings"].items():
            if k in names and len(seen.setdefault(k, [])) < last:
                seen[k].append(v)
    return {n: sorted(seen[n])[len(seen[n]) // 2] if seen.get(n) else DEFAULT_COST_S for n in names}


def plan(names, n):
    """`names` dealt into `n` shards by measured time: the longest first,
    each to the shard with the least so far (LPT, which GoogleTest's own
    round robin is not). Deterministic for one history."""
    cost = costs(set(names))
    shards, load = [[] for _ in range(n)], [0.0] * n
    for name in sorted(names, key=lambda x: (-cost[x], x)):
        i = min(range(n), key=lambda j: (load[j], j))
        shards[i].append(name)
        load[i] += cost[name]
    return shards, load


def run_all(args, selected, tmp):
    """Boots the guest and runs `selected`; None when it would not start."""
    try:
        if vm(args, "start").returncode != 0:
            print("usertest_run: could not start the VM")
            return None
        # A GUEST THAT CANNOT START A DYNAMIC PROGRAM fails every test at
        # its verdict deadline -- 123 x 90 s, a gate silent for three
        # hours (2026-11-11: every lookup in libc failed from boot). One
        # `ls` answers that at once, with the kernel's log.
        probe = vm(args, "exec", "ls /lib", check=False)
        said = probe.stdout + probe.stderr
        if "ld-toy:" in said or "exit 127" in said:
            log = vm(args, "exec", "rescue dmesg", check=False)
            lines = (log.stdout + log.stderr).splitlines()
            print("usertest_run: the guest cannot start a dynamic program -- stopping before the tests\n"
                  f"  ls /lib: {said.strip()[:200]!r}\n  the kernel log's first loader or mm lines:")
            for line in [l for l in lines if "ld-toy" in l or "> mm:" in l or "imgcache" in l][:12]:
                print(f"    {line}")
            return None
        results = []
        for name, want_code, want, forbid in selected:
            spawned = want_code is None
            # `None` means the harness's own epilogue (userland/libs/base/utest.h),
            # which every migrated test prints in one shape. A row states
            # its strings only where it deviates -- a test that reports
            # something else, or that must be judged on a second line as
            # well. That is what took this table from a per-test string
            # each to a handful of exceptions.
            if want is None:
                want = [f"{name}: all checks passed"]
            if forbid is None:
                forbid = ["FAIL"]
            t0 = time.time()
            code, out = run_one(args, name, spawned)
            _TIMES[name] = time.time() - t0
            problems = []
            if spawned:
                pass  # judged by its printed verdict alone
            elif code is None:
                problems.append("no exit code (did it hang?)")
            elif int(code) != want_code:
                problems.append(f"exit {code}, wanted {want_code}")
            for s in want:
                if s not in out:
                    problems.append(f"missing {s!r}")
            # Only the test's OWN lines -- see the TESTS table comment.
            mine = [l for l in out.splitlines() if name.split("_")[0] in l]
            # A scoped check that found no lines to scope to cannot fail,
            # which is indistinguishable from passing. Say so.
            if forbid and not mine:
                problems.append("no output lines carry this test's name -- "
                                "its forbidden-substring checks could not run")
            for s in forbid:
                hits = [l for l in mine if s in l]
                if hits:
                    # Quote the offending line. Printing only the tail of
                    # the output (below) hid it completely the one time
                    # this fired, which turned a one-line diagnosis into
                    # an investigation.
                    problems.append(f"saw {s!r} in: {hits[0].strip()[:80]}")
            # A DEAD GUEST ENDS THE RUN: every later test would only wait out its deadline (57 x 90 s,
            # silently). The kernel log is all that is left of it, so its end goes into the failure.
            if problems and guest_gone(args):
                with open(args.serial_log, errors="replace") as f:
                    last = f.read().splitlines()[-GONE_LOG_LINES:]
                left = len(selected) - len(results) - 1
                problems.insert(0, f"THE GUEST IS GONE: QEMU exited (a reset or a power-off) during "
                                   f"this test; {left} test(s) after it did not run")
                results.append((name, problems, out + "\n--- after the failure ---\n"
                                f"the kernel log's last {len(last)} lines:\n" + "\n".join(last)))
                return results
            # **ASK THE GUEST WHILE IT IS STILL THERE.** A failure here
            # used to be diagnosed afterwards, from the output alone,
            # against a machine that no longer existed -- which sent one
            # session chasing a hang that was never happening. The three
            # questions worth having are whether the test is still a
            # process, what the verdict file really holds, and what the
            # kernel said; all three are one command each, and only on a
            # failure.
            if problems:
                post = vm(args, "exec", "ps", "--label", check=False)
                whole = vm(args, "exec", f"readfile /tmp/{name}.out", "--raw",
                           "--label", check=False)
                # `rescue dmesg`, the kernel's own: /bin/dmesg is a dynamic
                # program, and a broken loader is a failure worth logging.
                log = vm(args, "exec", "rescue dmesg", "--label", check=False)
                out += ("\n--- after the failure ---\n"
                        + post.stdout + post.stderr
                        + whole.stdout + whole.stderr
                        + "\n".join((log.stdout + log.stderr).splitlines()[-150:]))
            results.append((name, problems, out))
        # NO TEST MAY TAKE A SLEEPING LOCK FROM A CONTEXT THAT CANNOT SLEEP.
        # kmutex_lock() logs such a take on entry (Linux's might_sleep());
        # it only HANGS when the holder happens to be asleep, so a run
        # that passed is no evidence. `run` once loaded tests on the
        # kernel's own context (pid 0, no slot) and logged 8 a run.
        log = vm(args, "exec", "dmesg", "--label", check=False)
        atomic = [l.strip() for l in (log.stdout + log.stderr).splitlines()
                  if "taken from atomic context" in l]
        results.append(("atomic_context", [f"{len(atomic)} kmutex take(s) from atomic context, "
                                           f"first: {atomic[0][:110]}"] if atomic else [],
                        "\n".join(atomic)))
    finally:
        vm(args, "stop", check=False)
        if tmp:
            os.unlink(tmp.name)
    return results


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--disk", default=None,
                    help="image to boot (default: a temporary copy of disk.img)")
    ap.add_argument("--instance", type=int, default=0,
                    help="vm.py slot, for running alongside another VM")
    ap.add_argument("--kvm", action="store_true",
                    help="boot the guest under KVM (vm.py --kvm): the gate runs TCG, "
                         "which hides speed-dependent races")
    ap.add_argument("--cpu", default=None, metavar="MODEL",
                    help="QEMU -cpu model (vm.py --cpu). With --kvm, `host,+invtsc` gives "
                         "the guest an invariant TSC, so the TSC is its clocksource and "
                         "ring 3 reads the clock page -- QEMU withholds invtsc otherwise")
    ap.add_argument("--cpus", type=int, default=0, metavar="N",
                    help="vCPUs (vm.py --cpus; default 1) -- the suite's programs run on "
                         "all of them (smp=run, the default)")
    ap.add_argument("--serial-log", default=None, metavar="PATH",
                    help="copy the guest's serial output to PATH (vm.py's own "
                         "flag) -- the only record left when the emulator itself hangs")
    ap.add_argument("--transcript", default=None, metavar="PATH",
                    help="write every test's captured output to PATH, passed or "
                         "not -- a program's own console output is NOT on the serial log")
    ap.add_argument("-k", metavar="SUBSTR", default="",
                    help="only tests whose name contains SUBSTR")
    ap.add_argument("--shard", default=None, metavar="I/N",
                    help="run the Ith (0-based) of N shards on a guest of its own -- GoogleTest's "
                         "GTEST_SHARD_INDEX/TOTAL_SHARDS, but dealt by each test's measured time "
                         "(test_history), so the shards end together; preflight runs three at once. "
                         "So no test may rely on one before it: each shard boots a fresh image")
    ap.add_argument("--plan", default=None, metavar="FILE",
                    help="with --shard: take the shards from FILE (--write-plan) rather than "
                         "from the history now -- what several shards started at once must share, "
                         "or a test could land in two or none")
    ap.add_argument("--write-plan", nargs=2, default=None, metavar=("N", "FILE"),
                    help="write the N-shard plan for the selected tests to FILE and exit")
    ap.add_argument("--list", action="store_true",
                    help="print what is run and what is deliberately not")
    args = ap.parse_args()

    if args.list:
        print("Run by this tool:")
        for name, code, want, _ in TESTS:
            note = f"exit {code}" + (f", expects {want[0]!r}" if want else "")
            print(f"  {name:<18} {note}")
        print("\nDeliberately NOT run:")
        for name, why in EXCLUDED:
            print(f"  {name:<18} {why}")
        return 0

    selected = [t for t in TESTS if args.k in t[0]]
    if args.shard:
        try:
            i, n = (int(v) for v in args.shard.split("/"))
            if not 0 <= i < n:
                raise ValueError
        except ValueError:
            print(f"usertest_run: --shard takes I/N with 0 <= I < N, not {args.shard!r}")
            return 2
        names = [t[0] for t in selected]
        if args.plan:
            with open(args.plan) as f:
                shards = json.load(f)["shards"]
            # The plan must cover exactly what this run selects: a test added since would be
            # in no shard, silently.
            planned = [x for sh in shards for x in sh]
            if len(shards) != n or sorted(planned) != sorted(names):
                print(f"usertest_run: {args.plan} is not a {n}-shard plan of these tests -- write it again")
                return 2
        else:
            shards, _ = plan(names, n)
        mine = set(shards[i])
        selected = [t for t in selected if t[0] in mine]
        if not selected:
            print(f"usertest_run: shard {i}/{n} has no tests")
            return 2
    if not selected:
        print(f"usertest_run: no test matches -k {args.k!r}")
        return 2
    if args.write_plan:
        shards, load = plan([t[0] for t in selected], int(args.write_plan[0]))
        with open(args.write_plan[1], "w") as f:
            json.dump({"shards": shards, "seconds": [round(x, 1) for x in load]}, f)
        print("usertest_run: plan " + ", ".join(f"{len(sh)} tests ~{x:.0f}s" for sh, x in zip(shards, load)))
        return 0

    tmp = None
    if not args.disk:
        src = os.path.join(REPO, "disk.img")
        if not os.path.exists(src):
            print("usertest_run: no disk.img -- run `make iso` first")
            return 2
        # A copy, not the real image: several of these write files, and
        # the user may have their own QEMU holding a write lock on it.
        tmp = tempfile.NamedTemporaryFile(suffix=".img", delete=False)
        tmp.close()
        copy_disk(src, tmp.name)
        args.disk = tmp.name

    # ALWAYS LOGGED: a guest that resets leaves nothing else to read (run_all()).
    own_log = None
    if not args.serial_log:
        fd, own_log = tempfile.mkstemp(prefix="usertest.", suffix=".serial")
        os.close(fd)
        args.serial_log = own_log

    # sleep_test times deadlines; host_latency.py says why.
    try:
        with shallow_idle("usertest_run"):
            results = run_all(args, selected, tmp)
    finally:
        if own_log:
            os.unlink(own_log)
    if results is None:
        return 2

    if args.transcript:
        with open(args.transcript, "w") as f:
            for name, _problems, out in results:
                f.write(f"=== {name}\n{out}\n")

    failed = 0
    print()
    for name, problems, out in results:
        if problems:
            failed += 1
            _FAILED.append(name)
            print(f"  FAIL  {name:<18} {'; '.join(problems)}")
            # The test's OWN lines first, all of them: a self-checking
            # binary says which phase failed, and that line is usually
            # nowhere near the end of the output. Printing only the tail
            # hid it completely on a CI failure and turned "which phase?"
            # into a second round trip.
            own = [l for l in out.splitlines() if name.split("_")[0] in l]
            for line in own[-20:]:
                print(f"          | {line}")
            # **AND THE DIAGNOSTICS, WHICH USED TO BE COLLECTED AND THEN
            # THROWN AWAY.** The block above filters to lines carrying
            # the test's NAME, which is right for its own verdict and
            # wrong for everything the failure path just asked the guest:
            # `ps`, the verdict file and dmesg mention the test's name
            # hardly at all, so a stall that needed the PROCESS TABLE to
            # diagnose printed four lines of "exit() called by ring-3
            # process" instead. The whole point of asking was to keep
            # the evidence from a machine that is about to be torn down.
            marker = "--- after the failure ---"
            if marker in out:
                for line in out[out.index(marker):].splitlines():
                    print(f"          . {line}")
            else:
                tail = [l for l in out.strip().splitlines()[-4:] if l not in own]
                for line in tail:
                    print(f"          . {line}")
        else:
            print(f"  ok    {name}")
    total = len(results)
    print(f"\nusertest_run: {total - failed}/{total} passed"
          f"{'' if not failed else f', {failed} FAILED'}")
    return 1 if failed else 0


def recorded():
    """main(), recorded in the local test history with each test's time --
    what the next run's shards are dealt by."""
    started = time.time()
    with test_history.capture() as printed:
        rc = main()
    if _TIMES:
        test_history.record("usertest_run", "PASS" if rc == 0 else "FAIL", rc=rc,
                            duration=time.time() - started, timings=_TIMES, failures=_FAILED,
                            log_text="".join(printed))
    return rc


if __name__ == "__main__":
    sys.exit(recorded())

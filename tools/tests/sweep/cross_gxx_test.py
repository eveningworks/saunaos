#!/usr/bin/env python3
"""The host's x86_64-saunaos-g++ builds a C++ program that runs on SaunaOS.

docs/design/cc-design.md, stage 2's exit criterion: a C++ program cross-built with NO
flags runs on a guest, and its output matches the host g++'s build of the same
source LINE FOR LINE -- a global whose constructor prints (and destructor
prints at exit), exceptions thrown across two functions and across two
translation units, std::string, std::vector, std::map, std::unique_ptr, a
virtual call, iostream, std::thread with a mutex, and <cmath>'s C99 half
(std::round, std::cbrt, std::hypot, std::lround, the float and long double
overloads) -- which libstdc++ has only when tolibc's <math.h> is ALL of C99.
The default build names the SHARED runtime (/lib/libstdc++.so.6 and
libgcc_s.so.1), and the same program built -static-libstdc++ -static-libgcc
and -static must match too. A second program does `import std` (-std=c++23 -fmodules
--compile-std-module), which needs the same, and must match the host too.
And every header in the sysroot compiles as C++ on its own, and a C++
program calling into libbase, libmedia and libui -- a window opened, drawn
and closed -- runs on the guest, and so does Counter written over the C++
layer (uixx/app.hpp, docs/design/uixx-design.md) and the layer's other examples:
clicks and keys reach the C++ lambdas behind them, and Notes opens and
answers its About box.

WHAT A BROKEN VERSION WOULD STILL PASS, and what is asserted instead:
  - "it links" passes a program whose constructors never run (the stage-1
    runtime): the global's constructor line is the FIRST line compared, and its
    destructor's -- printed after main() has returned -- is the last;
  - "it prints" passes a program that terminates at the first throw (no unwind
    tables, or none registered): every throw is caught and printed, one in the
    other translation unit, and the run must reach the destructor's line;
  - "the line count matches" passes reordered output: the comparison is line for
    line, in order;
  - "it throws" passes a libc built with no unwind tables, which the tree's
    other C code is (Makefile, -fno-asynchronous-unwind-tables): a throw out
    of a qsort() comparator must cross libc's frame to its catch.

  python3 tools/tests/sweep/cross_gxx_test.py [--instance N] [--toolchain DIR]
  python3 tools/tests/sweep/cross_gxx_test.py --positive-control eh_frame
      # links with a copy of saunaos-dyn.ld that discards .eh_frame: must FAIL
  python3 tools/tests/sweep/cross_gxx_test.py --positive-control init_array
      # ... that keeps no .init_array: must FAIL
  python3 tools/tests/sweep/cross_gxx_test.py --positive-control libc_eh_frame
      # a -static link whose saunaos.ld discards libc.a's tables only: must FAIL

A SKIP (exit 77) without a toolchain, or one built before C++ (stage 1):
`make toolchain EXTRAS=1`. Boots its own guest, on a COPY of disk.img.
"""

RUNNER = {"covers": "x86_64-saunaos-g++'s default build runs C++ on a guest and matches the host's output",
          "needs": ["cross_gcc", "no x86_64-saunaos toolchain -- `make toolchain EXTRAS=1`"]}

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../lib"))
import toolpath  # noqa: E402,F401 -- every tools/ folder on sys.path
from harness import Results, copy_disk, poll  # noqa: E402

REPO = toolpath.REPO
TARGET = "x86_64-saunaos"
GUEST_BIN = "/tmp/cxx_hello"
GUEST_OUT = "/tmp/cxx_hello.out"
UIXX_EXAMPLES_DIR = os.path.join(REPO, "userland/libs/uixx/examples")
END = "cxx: global destroyed"

SHARED_H = r"""
#include <stdexcept>
#include <string>
struct tu_error : std::runtime_error {
    int code;
    tu_error(const std::string &what, int c) : std::runtime_error(what), code(c) {}
};
void tu_throw(int code);          // thrower.cpp
int tu_rethrow(int code);         // thrower.cpp: catches, adds, rethrows
"""

THROWER = r"""
#include "shared.h"
void tu_throw(int code) {
    if (code > 0) throw tu_error("from the other unit", code);
}
int tu_rethrow(int code) {
    try {
        tu_throw(code);
    } catch (tu_error &e) {
        e.code += 1000;
        throw;
    }
    return 0;
}
"""

MAIN = r"""
#include "shared.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <typeinfo>
#include <vector>

struct Global {
    std::string name;
    Global() : name("the global") { std::cout << "cxx: global constructed: " << name << std::endl; }
    ~Global() { std::cout << "cxx: global destroyed" << std::endl; }
};
static Global g_global;

struct Shape {
    virtual ~Shape() {}
    virtual double area() const = 0;
    virtual const char *kind() const { return "shape"; }
};
struct Rect : Shape {
    double w, h;
    Rect(double w_, double h_) : w(w_), h(h_) {}
    double area() const override { return w * h; }
    const char *kind() const override { return "rect"; }
};
struct Square : Rect {
    explicit Square(double s) : Rect(s, s) {}
    const char *kind() const override { return "square"; }
};

struct Noisy {
    int id;
    explicit Noisy(int i) : id(i) { std::cout << "cxx: noisy " << id << " made" << std::endl; }
    ~Noisy() { std::cout << "cxx: noisy " << id << " freed" << std::endl; }
};

static int depth2(int n) {
    Noisy guard(n);           // destroyed by the unwind
    if (n == 2) throw std::runtime_error("two levels down");
    return n;
}
static int depth1(int n) { return depth2(n) + 1; }

int main() {
    std::cout << "cxx: main starts" << std::endl;

    // A throw across two functions, unwinding a destructor on the way.
    try {
        depth1(2);
        std::cout << "cxx: no throw?" << std::endl;
    } catch (const std::exception &e) {
        std::cout << "cxx: caught: " << e.what() << std::endl;
    }

    // Across translation units, by base class, and rethrown.
    try {
        tu_throw(7);
    } catch (const std::runtime_error &e) {
        const tu_error *te = dynamic_cast<const tu_error *>(&e);
        std::cout << "cxx: caught across units: " << e.what() << " code "
                  << (te ? te->code : -1) << std::endl;
    }
    try {
        tu_rethrow(5);
    } catch (tu_error &e) {
        std::cout << "cxx: rethrown: " << e.code << std::endl;
    }
    try {
        throw 42;
    } catch (...) {
        std::cout << "cxx: catch-all" << std::endl;
    }

    // Through a C library frame: out of qsort()'s comparator.
    {
        int arr[] = {3, 1, 2};
        try {
            std::qsort(arr, 3, sizeof arr[0], [](const void *, const void *) -> int { throw 99; });
            std::cout << "cxx: qsort did not throw?" << std::endl;
        } catch (int e) {
            std::cout << "cxx: thrown through qsort: " << e << std::endl;
        }
    }

    // std::string
    std::string s = "Sauna";
    s += "OS";
    s.insert(0, "hello ");
    std::cout << "cxx: string: " << s << " (" << s.size() << ") find " << s.find("OS")
              << " upper " << (char)toupper(s[6]) << std::endl;

    // std::vector + algorithm + a lambda
    std::vector<int> v = {5, 3, 9, 1, 7};
    for (int i = 0; i < 1000; i++) v.push_back(i % 13);
    std::sort(v.begin(), v.end(), [](int a, int b) { return a > b; });
    long sum = 0;
    for (int x : v) sum += x;
    std::cout << "cxx: vector: " << v.size() << " first " << v.front() << " last "
              << v.back() << " sum " << sum << std::endl;

    // std::map, in key order
    std::map<std::string, int> m;
    for (const char *w : {"pear", "apple", "fig", "apple", "kiwi", "fig", "apple"}) m[w]++;
    std::ostringstream os;
    for (const auto &kv : m) os << kv.first << "=" << kv.second << " ";
    std::cout << "cxx: map: " << os.str() << std::endl;

    // std::unique_ptr, and a virtual call through the base
    {
        std::vector<std::unique_ptr<Shape>> shapes;
        shapes.push_back(std::make_unique<Rect>(2.0, 3.5));
        shapes.push_back(std::make_unique<Square>(4.0));
        for (const auto &sh : shapes)
            std::cout << "cxx: virtual: " << sh->kind() << " area " << sh->area() << std::endl;
        std::unique_ptr<Noisy> owned(new Noisy(9));
        std::unique_ptr<Noisy> moved = std::move(owned);
        std::cout << "cxx: unique_ptr: moved " << (owned ? "kept" : "empty") << " -> "
                  << moved->id << std::endl;
    }
    std::cout << "cxx: typeid: " << typeid(Square).name() << std::endl;

    // iostream formatting
    std::cout << "cxx: format: " << std::setw(6) << 42 << "|" << std::hex << 255 << std::dec
              << "|" << std::setprecision(4) << 3.14159265 << "|" << std::boolalpha << true
              << std::endl;

    // std::thread, std::mutex, std::atomic
    {
        std::mutex mu;
        long counter = 0;
        std::atomic<int> started{0};
        std::vector<std::thread> ts;
        for (int t = 0; t < 4; t++)
            ts.emplace_back([&] {
                started++;
                for (int i = 0; i < 2500; i++) {
                    std::lock_guard<std::mutex> lk(mu);
                    counter++;
                }
            });
        for (auto &t : ts) t.join();
        std::cout << "cxx: threads: " << started.load() << " ran, counter " << counter << std::endl;
    }

    // <cmath>'s C99 half, which libstdc++ only has when libc's <math.h>
    // has ALL of C99 -- and its float and long double overloads, whose
    // sizeof says which one was called. Printed at precisions both libms
    // agree on to the digit (glibc's cbrt(27) is 3.0000000000000004).
    {
        volatile double a = 2.5, b = 27.0, c = 3.0, d = 4.0, e = -2.5, h = 0.5;
        volatile float f = 2.5f, g = 8.0f;
        volatile long double l = 2.0L;
        std::cout << std::setprecision(6) << "cxx: cmath: round " << std::round(a) << " "
                  << std::round(e) << " cbrt " << std::cbrt(b) << " hypot " << std::hypot(c, d)
                  << " lround " << std::lround(e) << " tgamma " << std::tgamma(c + 2)
                  << " erf " << std::erf(h) << " expm1 " << std::expm1(h * 1e-9) << std::endl;
        std::cout << "cxx: cmath float: round " << std::round(f) << " cbrt " << std::cbrt(g)
                  << " hypot " << std::hypot(3.0f, (float)d) << " sizeof " << sizeof(std::round(f))
                  << std::endl;
        // Printed as doubles: tolibc's printf has no %Lg yet, which
        // iostream's long double output calls (docs/roadmap/roadmap.md). ulp(1) is
        // 2^-63, a 64-bit mantissa's, which no double function could give.
        std::cout << std::setprecision(17) << "cxx: cmath long double: sqrt "
                  << (double)std::sqrt(l) << " ulp(1) " << (double)(std::nextafter(1.0L, l) - 1.0L)
                  << " exp " << std::setprecision(15) << (double)std::exp(l) << " sizeof "
                  << sizeof(std::cbrt(l)) << std::setprecision(6) << std::endl;
    }

    std::printf("cxx: printf still works: %d\n", 17);
    std::fflush(stdout);
    std::cout << "cxx: main returns" << std::endl;
    return 0;
}
"""

# `import std` -- the C++23 standard library module, which libstdc++
# builds only when <cmath>'s C99 half exists (its std.cc exports those
# names unconditionally; configured without them, the installed module
# source is EMPTY and the import fails).
MODULE = r"""
import std;

int main() {
    std::vector<double> v{2.5, -2.5, 27.0};
    std::cout << "cxx: import std: round " << std::round(v[0]) << " " << std::round(v[1])
              << " cbrt " << std::cbrt(v[2]) << " lround " << std::lround(v[1]) << std::endl;
    std::cout << "cxx: import std: " << std::format("{:>6}|{:.3f}", 42, std::hypot(3.0, 4.0))
              << std::endl;
    return 0;
}
"""

# THE TOOLKIT FROM C++: one call into each of its four libraries and the
# kernel's shared lib, through the SDK's headers and -l flags. A header
# missing its extern "C" fails the LINK (every call mangled); one that is
# not C++ fails the compile. The window is real: on_draw must run.
TOOLKIT = r"""
#include <cstdio>
#include <string>
#include <kpath.h>
#include <base/ufiletype.h>
#include <media/uimg.h>
#include <ui/uapp.h>
#include <ui/ugfx.h>

static const unsigned char BMP[] = { @BMP@ };
static bool g_drawn;

int main() {
    char buf[64];
    k_path_join("/home/user", "notes.txt", buf, sizeof buf);
    std::printf("cxx: path %s\n", std::string(buf).c_str());
    std::printf("cxx: type %s\n", ufiletype_name("photo.jpg", 0));
    struct uimg im = {};
    int rc = uimg_decode(BMP, sizeof BMP, &im);
    std::printf("cxx: image %d %dx%d %08x %08x\n", rc, im.w, im.h,
                im.px ? (unsigned)im.px[0] : 0u, im.px ? (unsigned)im.px[1] : 0u);
    uimg_free(&im);
    std::printf("cxx: desktop %d\n", uapp_has_desktop());
    uapp_desc desc{};
    desc.title = "C++ toolkit";
    desc.w = 240;
    desc.h = 120;
    desc.on_draw = [](struct uapp *, struct uapp_draw *d) {
        struct ugfx_surface *s = uapp_surface(d);
        ugfx_fill_rect(s, 0, 0, s->w, s->h, 0xFF2C7A3D);
        g_drawn = true;
    };
    struct uapp *app = nullptr;
    if (!uapp_open(&app, &desc)) {
        std::printf("cxx: no window\n");
        return 1;
    }
    for (int i = 0; i < 100 && !g_drawn; i++)
        uapp_pump(app, 100);
    std::printf("cxx: window drawn %d\n", g_drawn ? 1 : 0);
    std::printf("cxx: closed %d\n", uapp_close(app));
    return 0;
}
"""
TOOLKIT_WANT = ["cxx: path /home/user/notes.txt", "cxx: type JPEG image",
                "cxx: image 0 2x1 ffff0000 ff0000ff", "cxx: desktop 1",
                "cxx: window drawn 1", "cxx: closed 0"]


def bmp_2x1():
    """A 24-bit 2x1 BMP, red then blue: the bytes uimg_decode is handed."""
    row = bytes([0, 0, 255, 255, 0, 0, 0, 0])          # BGR red, BGR blue, pad to 4
    dib = (40).to_bytes(4, "little") + (2).to_bytes(4, "little") + (1).to_bytes(4, "little") \
        + (1).to_bytes(2, "little") + (24).to_bytes(2, "little") + bytes(4) \
        + len(row).to_bytes(4, "little") + bytes(16)
    size = 14 + len(dib) + len(row)
    head = b"BM" + size.to_bytes(4, "little") + bytes(4) + (14 + len(dib)).to_bytes(4, "little")
    return head + dib + row


# The two breaks the control can make, as edits to a copy of saunaos.ld.
# Each break edits the script ITS build links with: the default is dynamic
# (saunaos-dyn.ld); libc.a's tables exist only in a -static link (saunaos.ld) --
# a dynamic program's libc tables are libc.so's, found by its PT_GNU_EH_FRAME.
BREAKS = {
    "eh_frame": ("saunaos-dyn.ld", [], "    .eh_frame : {\n",
                 "    /DISCARD/ : { *(.eh_frame) }\n    .eh_frame : {\n"),
    "libc_eh_frame": ("saunaos.ld", ["-static"], "    .eh_frame : {\n",
                      "    /DISCARD/ : { *libc.a:*(.eh_frame) }\n    .eh_frame : {\n"),
    "init_array": ("saunaos-dyn.ld", [], "        KEEP(*(.init_array))\n        PROVIDE_HIDDEN(__init_array_end = .);",
                   "        PROVIDE_HIDDEN(__init_array_end = .);"),
}


def clean_lines(text):
    return [ln.rstrip() for ln in text.splitlines() if ln.startswith("cxx:")]


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__)
    ap.add_argument("--instance", type=int, default=6, metavar="N",
                    help="the VM slot (vm.py's numbering; default 6)")
    ap.add_argument("--toolchain", default=os.environ.get("TOOLCHAIN", "toolchain/local"),
                    help="the prefix holding bin/x86_64-saunaos-g++ (default: $TOOLCHAIN "
                         "or toolchain/local)")
    ap.add_argument("--disk", default="disk.img", help="the image to boot a COPY of")
    ap.add_argument("--kvm", action="store_true")
    ap.add_argument("--positive-control", choices=sorted(BREAKS),
                    help="link with a script that loses this section: must fail")
    args = ap.parse_args()

    prefix = os.path.join(REPO, args.toolchain)
    gxx = os.path.join(prefix, "bin", f"{TARGET}-g++")
    if not os.access(gxx, os.X_OK):
        print(f"cross_gxx_test: SKIP -- no {gxx}; `make toolchain EXTRAS=1` builds it")
        return 77
    tmp = tempfile.mkdtemp(prefix="cross_gxx-")
    try:
        return run(args, gxx, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# The C++ layer's examples (docs/design/uixx-design.md), each spawned on the guest:
# (source directory, window title, the names its widget map must report,
# then steps). A step clicks a named widget, sends a key code, waits for a
# window by title, or waits for a log line -- which comes from a lambda the
# input reached, and no drawing fakes. Notes' About box is a window of its
# own: the host harness refuses one, so it is opened here.
KEY_F1, KEY_ENTER = 0xF79A, 0x0A
UIXX_EXAMPLES = [
    ("counter", "Counter", {"label", "bar", "add", "reset"},
     [("click", "add"), ("click", "add"), ("log", "counter: count 2")]),
    ("widgets", "Widgets", {"name", "hidden", "dark", "size", "quality", "recent", "progress", "reset"},
     [("click", "hidden"), ("log", "widgets: hidden 1")]),
    ("notes", "Notes", {"menu", "tabs", "text"},
     [("click", "text"), ("key", KEY_F1), ("log", "notes: about shown 1"), ("window", "About Notes"),
      ("key", KEY_ENTER), ("log", "notes: about answered 0")]),
]


def example_on_guest(res, vm, exe, title, names, steps):
    guest = f"{GUEST_BIN}_{os.path.basename(exe)}"
    vm("put", exe, guest)
    vm("exec", "--raw", f"gui spawn {guest}")

    def last_json(command):
        for line in reversed(vm("exec", "--raw", command).splitlines()):
            try:
                return json.loads(line)
            except ValueError:
                continue
        return {}

    def widgets():
        return {w["name"]: w for w in last_json(f"gui widgets {title} --json").get("widgets", [])}

    got = poll(lambda: (lambda w: w if names <= set(w) else None)(widgets()), 60) or {}
    if not res.check(f"{title}++'s window reports its widgets by name ({', '.join(sorted(names))})",
                     names <= set(got), f"got {sorted(got)}"):
        return
    done = []
    for kind, arg in steps:
        if kind == "click":
            c = got[arg]
            vm("exec", "--raw", f"gui click {c['screen']['x'] + c['w'] // 2} {c['screen']['y'] + c['h'] // 2}")
            done.append(f"click {arg}")
        elif kind == "key":
            vm("exec", "--raw", f"gui key {arg:#x}")
            done.append(f"key {arg:#x}")
        elif kind == "window":
            up = poll(lambda: any(w.get("title") == arg for w in last_json("gui windows --json").get("windows", [])), 30)
            if not res.check(f"{title}++: after {', '.join(done)}, a window titled {arg!r} opens", bool(up)):
                return
        else:
            log = poll(lambda: (lambda t: t if arg in t else None)(vm("exec", "dmesg")), 30) or ""
            prefix = arg.split(":")[0] + ":"
            if not res.check(f"{title}++: {', '.join(done)} reach its C++ handler (`{arg}` in the log)",
                             arg in log, "\n".join(l for l in log.splitlines() if prefix in l)[-600:]):
                return


def run(args, gxx, tmp):
    res = Results()
    for name, text in (("shared.h", SHARED_H), ("thrower.cpp", THROWER), ("main.cpp", MAIN)):
        with open(os.path.join(tmp, name), "w") as f:
            f.write(text)
    srcs = [os.path.join(tmp, "main.cpp"), os.path.join(tmp, "thrower.cpp")]
    sysroot = os.path.join(REPO, "build", "sysroot")
    extra = []
    if os.path.realpath(os.path.join(os.path.dirname(gxx), "..")) != os.path.realpath(
            os.path.join(REPO, "toolchain", "local")):
        extra = [f"--sysroot={sysroot}"]
    broken = []
    if args.positive_control:
        name, flags, old, new = BREAKS[args.positive_control]
        with open(os.path.join(sysroot, "usr/lib", name)) as f:
            script = f.read()
        if script.count(old) != 1:
            print(f"cross_gxx_test: the control's edit no longer matches {name}: {old!r}")
            return 2
        bad = os.path.join(tmp, "broken.ld")
        with open(bad, "w") as f:
            f.write(script.replace(old, new))
        broken = ["-T", bad, *flags]
        print(f"cross_gxx_test: POSITIVE CONTROL -- {args.positive_control} lost from the "
              "link; must FAIL")

    # 1. The thread model the libraries were built for.
    v = subprocess.run([gxx, *extra, "-v"], capture_output=True, text=True)
    res.check("g++ reports the POSIX thread model", "Thread model: posix" in v.stderr,
              v.stderr.strip()[-200:])

    # 2. Every header the SDK ships compiles as C++ on its own: extern "C"
    # around it, no C-only keyword, no C++ keyword as a name -- libc's and
    # the toolkit's (base/ net/ media/ ui/ saunaos/; their LINKAGE is
    # cxx_headers_hostcheck.py's). SDL's are not ours (its other platforms'
    # config headers are not meant to compile here), and are checked
    # through SDL.h below.
    inc = os.path.join(sysroot, "usr/include")
    bad = []
    headers = sorted(os.path.relpath(os.path.join(d, f), inc)
                     for d, dirs, files in os.walk(inc)
                     if os.path.relpath(d, inc).split(os.sep)[0] not in
                     ("SDL2", "SDL3")
                     for f in files if f.endswith(".h"))
    for h in headers:
        r = subprocess.run([gxx, *extra, "-std=c++17", "-Wall", "-fsyntax-only", "-x", "c++", "-"],
                           input=f"#include <{h}>\nint main() {{ return 0; }}\n",
                           capture_output=True, text=True)
        if r.returncode or r.stderr.strip():
            bad.append(f"{h}: {r.stderr.strip().splitlines()[0] if r.stderr.strip() else r.returncode}")
    res.check(f"every SDK header compiles as C++ ({len(headers)})",
              bool(headers) and not bad, "\n    ".join(bad)[:1200])
    # SDL as a C++ port includes it: SDL3's way, and SDL2's through the
    # flags sdl2-config gives (an `=` path, the sysroot's).
    for name, include, flags in (("SDL3", "<SDL3/SDL.h>", []),
                                 ("SDL2", '"SDL.h"', ["-I=/usr/include/SDL2", "-D_REENTRANT"])):
        r = subprocess.run([gxx, *extra, *flags, "-std=c++17", "-Wall", "-fsyntax-only", "-x", "c++", "-"],
                           input=f"#include {include}\nint main() {{ return 0; }}\n",
                           capture_output=True, text=True)
        res.check(f"{name}'s SDL.h compiles as C++ from the SDK", r.returncode == 0 and not r.stderr.strip(),
                  r.stderr.strip()[:600])

    # 3. The build, with no flags but the language level.
    exe = os.path.join(tmp, "cxx_hello")
    cc = subprocess.run([gxx, *extra, *broken, "-std=c++17", "-O2", *srcs, "-o", exe],
                        capture_output=True, text=True)
    if not res.check("`x86_64-saunaos-g++ -O2 main.cpp thrower.cpp` links", cc.returncode == 0,
                     (cc.stdout + cc.stderr).strip()[:800]):
        return res.finish("cross_gxx_test")
    size = os.path.getsize(exe)
    strip = shutil.which(f"{TARGET}-strip", path=os.path.dirname(gxx)) or "strip"
    stripped = os.path.join(tmp, "cxx_hello.stripped")
    subprocess.run([strip, "-o", stripped, exe], check=False)
    print(f"cross_gxx_test: binary {size} bytes, {os.path.getsize(stripped) if os.path.exists(stripped) else 0} stripped")
    # The same program -static: its throws go through libc.a's tables, found
    # by libc.a's own dl_iterate_phdr. Not under a control, whose break is
    # the default build's.
    static_exe = os.path.join(tmp, "cxx_hello_static")
    st = None
    if not args.positive_control:
        st = subprocess.run([gxx, *extra, "-std=c++17", "-O2", "-static", *srcs, "-o", static_exe],
                            capture_output=True, text=True)
        res.check("`x86_64-saunaos-g++ -static` links it too", st.returncode == 0,
                  (st.stdout + st.stderr).strip()[:800])
    # The C++ runtime is SHARED by default, as on Linux: the program names
    # /lib's libstdc++.so.6 and libgcc_s.so.1, which the seed step put there.
    # -static-libstdc++ -static-libgcc is the opt-out, and runs too.
    dyn = subprocess.run(["readelf", "-dW", exe], capture_output=True, text=True).stdout
    needed = re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", dyn)
    res.check("the default build needs the shared C++ runtime (libstdc++.so.6, libgcc_s.so.1)",
              "libstdc++.so.6" in needed and "libgcc_s.so.1" in needed, f"NEEDED: {needed}")
    selfc_exe = os.path.join(tmp, "cxx_hello_selfcontained")
    sc = None
    if not args.positive_control:
        sc = subprocess.run([gxx, *extra, "-std=c++17", "-O2", "-static-libstdc++", "-static-libgcc",
                             *srcs, "-o", selfc_exe], capture_output=True, text=True)
        scdyn = subprocess.run(["readelf", "-dW", selfc_exe], capture_output=True, text=True).stdout \
            if sc.returncode == 0 else ""
        res.check("`-static-libstdc++ -static-libgcc` links it with no C++ runtime library needed",
                  sc.returncode == 0 and "libstdc++" not in scdyn and "libgcc_s" not in scdyn,
                  (sc.stdout + sc.stderr).strip()[:800])
    sections = subprocess.run(["readelf", "-SW", exe], capture_output=True, text=True).stdout
    res.check("the binary keeps .eh_frame and .init_array",
              bool(re.search(r"\.eh_frame\s", sections)) and ".init_array" in sections
              or bool(args.positive_control))

    # 3b. `import std`, which needs the C99 <cmath>: built here, run below.
    mod_exe = os.path.join(tmp, "cxx_import_std")
    with open(os.path.join(tmp, "import_std.cpp"), "w") as f:
        f.write(MODULE)
    mb = subprocess.run([gxx, *extra, "-std=c++23", "-fmodules", "--compile-std-module", "-O2",
                         "import_std.cpp", "-o", mod_exe], cwd=tmp, capture_output=True, text=True)
    res.check("`x86_64-saunaos-g++ -std=c++23 -fmodules --compile-std-module` builds `import std`",
              mb.returncode == 0, (mb.stdout + mb.stderr).strip()[:800])
    host_mod = os.path.join(tmp, "host-mod")
    os.makedirs(host_mod, exist_ok=True)
    with open(os.path.join(host_mod, "import_std.cpp"), "w") as f:
        f.write(MODULE)
    subprocess.run(["g++", "-std=c++23", "-fmodules", "--compile-std-module", "-O2", "import_std.cpp",
                    "-o", "mod"], cwd=host_mod, check=True)
    want_mod = clean_lines(subprocess.run([os.path.join(host_mod, "mod")], capture_output=True,
                                          text=True).stdout)

    # 3c. The toolkit from C++: built here, run below.
    tk_exe = os.path.join(tmp, "cxx_toolkit")
    with open(os.path.join(tmp, "toolkit.cpp"), "w") as f:
        f.write(TOOLKIT.replace("@BMP@", ", ".join(str(b) for b in bmp_2x1())))
    tb = subprocess.run([gxx, *extra, "-std=c++17", "-O2", "-Wall", "toolkit.cpp", "-o", tk_exe,
                         "-lui", "-lmedia", "-lnet", "-lbase"], cwd=tmp, capture_output=True, text=True)
    res.check("a C++ program using base, media, ui and the kernel lib compiles and links",
              tb.returncode == 0 and not tb.stderr.strip(), (tb.stdout + tb.stderr).strip()[:1200])

    # 3d. The C++ layer over the toolkit (docs/design/uixx-design.md): Counter from
    # the SDK's uixx/ headers, built here, clicked on the guest below. The
    # host's uitest case (counterxx_app) tests what it does; this, that the
    # SDK carries the layer and its window works on the real compositor.
    uixx_built = []
    for name, *rest in UIXX_EXAMPLES:
        ex_exe = os.path.join(tmp, f"{name}xx")
        src = os.path.join(UIXX_EXAMPLES_DIR, name, f"{name}.cpp")
        cb = subprocess.run([gxx, *extra, "-std=c++20", "-O2", "-Wall", "-Wextra", src, "-o", ex_exe,
                             "-lui", "-lmedia", "-lnet", "-lbase"], cwd=tmp, capture_output=True, text=True)
        if res.check(f"the {name} example over the SDK's uixx/app.hpp compiles and links with no warning",
                     cb.returncode == 0 and not cb.stderr.strip(), (cb.stdout + cb.stderr).strip()[:1200]):
            uixx_built.append((ex_exe, *rest))

    # 4. The oracle: the same source, the host's plain g++, run here.
    host_exe = os.path.join(tmp, "cxx_hello-host")
    subprocess.run(["g++", "-std=c++17", "-O2", "-pthread", *srcs, "-o", host_exe], check=True)
    want = clean_lines(subprocess.run([host_exe], capture_output=True, text=True).stdout)
    res.check(f"the host build ends at the destructor's line ({len(want)} lines)",
              bool(want) and want[-1] == END)

    # 5. On the guest.
    disk = copy_disk(args.disk, os.path.join(tmp, "disk.img"), cwd=REPO)

    def vm(*argv, timeout=180):
        r = subprocess.run([sys.executable, toolpath.tool("vm.py"), "--instance", str(args.instance),
                            "--disk", disk, *(["--kvm"] if args.kvm else []), *argv],
                           cwd=REPO, capture_output=True, text=True, timeout=timeout)
        return r.stdout + r.stderr

    vm("stop")
    if not res.check("the guest came up", "ready" in vm("start", timeout=300)):
        return res.finish("cross_gxx_test")
    try:
        runs = [("", exe)]
        if st is not None and st.returncode == 0:
            runs.append(("-static: ", static_exe))
        if sc is not None and sc.returncode == 0:
            runs.append(("-static-libstdc++: ", selfc_exe))
        for label, binary in runs:
            out = vm("put", binary, GUEST_BIN)
            res.check(f"{label}the binary is copied in", "fail" not in out.lower(), out.strip()[:300])
            vm("exec", f"rm {GUEST_OUT}")
            vm("exec", f"spawn /bin/tosh -c {GUEST_BIN} > {GUEST_OUT}")

            def read():
                return clean_lines(vm("exec", f"cat {GUEST_OUT}"))

            got = poll(lambda: (lambda lines: lines if END in lines else None)(read()), 60) or read()
            res.check(f"{label}it runs on the guest to the global's destructor, after main", END in got,
                      f"got {len(got)} lines")
            pad = max(len(want), len(got))
            diff = [f"    host: {w!r}\n    test: {g!r}"
                    for w, g in zip(want + [""] * pad, got + [""] * pad) if w != g]
            res.check(f"{label}its output matches the host build's, line for line ({len(want)} lines)",
                      got == want, "\n".join(diff)[:2000])
        if mb.returncode == 0:
            vm("put", mod_exe, GUEST_BIN + "_mod")
            vm("exec", f"rm {GUEST_OUT}_mod")
            vm("exec", f"spawn /bin/tosh -c {GUEST_BIN}_mod > {GUEST_OUT}_mod")
            gm = poll(lambda: (lambda lines: lines if len(lines) >= len(want_mod) else None)(
                clean_lines(vm("exec", f"cat {GUEST_OUT}_mod"))), 60) or []
            res.check(f"`import std`'s program matches the host's, line for line ({len(want_mod)} lines)",
                      bool(want_mod) and gm == want_mod, f"    host: {want_mod!r}\n    test: {gm!r}")
        if tb.returncode == 0:
            vm("put", tk_exe, GUEST_BIN + "_tk")
            vm("exec", f"rm {GUEST_OUT}_tk")
            vm("exec", f"spawn /bin/tosh -c {GUEST_BIN}_tk > {GUEST_OUT}_tk")
            gt = poll(lambda: (lambda lines: lines if any(x.startswith("cxx: closed") for x in lines)
                               else None)(clean_lines(vm("exec", f"cat {GUEST_OUT}_tk"))), 60) \
                or clean_lines(vm("exec", f"cat {GUEST_OUT}_tk"))
            res.check("the toolkit program runs on the guest: a path, a file type, a decoded "
                      "image, a window drawn and closed", gt == TOOLKIT_WANT,
                      f"    want: {TOOLKIT_WANT!r}\n    got:  {gt!r}")
        for ex_exe, *rest in uixx_built:
            example_on_guest(res, vm, ex_exe, *rest)
    finally:
        vm("stop")
    return res.finish("cross_gxx_test")


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Prove a view refactor moved no pixel: Scope's views drawn from fixed data, before and after.

ScopeViewDump (tools/render-harness, its own target, never a suite) draws each view from
fixed data on one thread and writes PNGs to the folder in PIXDUMP, so two builds' pictures
differ only where their drawing does. ScopeShots can't prove this: its renders change from
run to run.

  view_dump.py dump OUT                 build ScopeViewDump and write its pictures to OUT
  view_dump.py diff BEFORE AFTER        list every picture that differs (exit 1 if any)
  view_dump.py prove [--base REF]       dump with Source/ as at REF (default origin/main),
                                        then as in the working tree, and diff the two

prove swaps the Source/ files that differ from REF for REF's, builds and dumps, puts the
working tree's back (whatever happens), builds and dumps again. The dump itself is always
the working tree's tools/tests/view_dump.cpp, so REF needs the test seams it calls.

Pictures are compared in RGB. Pillow's getbbox() on an RGBA image looks only at alpha, so
an RGBA comparison calls every change "identical".
"""
import argparse
import dataclasses
import os
import shutil
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.path.join(REPO, "tools", "render-harness", "build")
TARGET = "ScopeViewDump"
SOURCE = "Source"


class DumpError(Exception):
    pass


@dataclasses.dataclass(frozen=True)
class Difference:
    name: str
    before_size: tuple | None   # None: the picture is missing on that side
    after_size: tuple | None
    box: tuple | None           # (left, top, right, bottom) of the changed pixels
    pixels: int                 # pixels with any channel changed

    def __str__(self):
        if self.before_size is None or self.after_size is None:
            return f"{self.name}: only {'after' if self.before_size is None else 'before'}"
        if self.before_size != self.after_size:
            return f"{self.name}: size {self.before_size} -> {self.after_size}"
        return f"{self.name}: {self.pixels} pixels in {self.box}"


def _pillow():
    try:
        from PIL import Image, ImageChops
    except ImportError:
        raise DumpError("Pillow is needed to compare pictures: python -m pip install pillow")
    return Image, ImageChops


def compare(before_path, after_path, name):
    """The Difference between two pictures, or None when every pixel's RGB is the same."""
    Image, ImageChops = _pillow()
    with Image.open(before_path) as a, Image.open(after_path) as b:
        a, b = a.convert("RGB"), b.convert("RGB")
        if a.size != b.size:
            return Difference(name, a.size, b.size, None, 0)
        diff = ImageChops.difference(a, b)
        box = diff.getbbox()
        if box is None:
            return None
        # A pixel counts when any channel moved: each band to 0 or 255, then the brightest.
        r, g, bl = (band.point(lambda v: 255 if v else 0) for band in diff.split())
        changed = ImageChops.lighter(ImageChops.lighter(r, g), bl)
        return Difference(name, a.size, b.size, box, changed.histogram()[255])


def compare_folders(before, after):
    """Every picture that differs between two dump folders, by name."""
    names = sorted({n for d in (before, after) for n in os.listdir(d) if n.endswith(".png")})
    out = []
    for n in names:
        a, b = os.path.join(before, n), os.path.join(after, n)
        if not os.path.isfile(a) or not os.path.isfile(b):
            out.append(Difference(n, None if not os.path.isfile(a) else (), None if not os.path.isfile(b) else (), None, 0))
            continue
        d = compare(a, b, n)
        if d is not None:
            out.append(d)
    return out


def _cmake(explicit):
    found = explicit or os.environ.get("CMAKE") or shutil.which("cmake")
    if not found:
        raise DumpError("cmake isn't on PATH: pass --cmake or set CMAKE")
    return found


def dump(out, cmake, config="Release"):
    """Build ScopeViewDump and write its pictures to out (emptied first)."""
    subprocess.run([cmake, "--build", BUILD, "--config", config, "--parallel", "--target", TARGET], check=True)
    exe = os.path.join(BUILD, f"{TARGET}_artefacts", config, TARGET + (".exe" if os.name == "nt" else ""))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    env = dict(os.environ, PIXDUMP=os.path.abspath(out))
    subprocess.run([exe], check=True, env=env)
    if not any(n.endswith(".png") for n in os.listdir(out)):
        raise DumpError(f"{TARGET} wrote no pictures to {out}")


def _git(*args):
    return subprocess.run(["git", "-C", REPO, *args], check=True, capture_output=True, text=True).stdout


def changed_sources(base):
    """Source/ files that differ from base in the working tree, untracked ones included."""
    tracked = _git("diff", "--name-only", base, "--", SOURCE).split()
    untracked = _git("ls-files", "--others", "--exclude-standard", "--", SOURCE).split()
    return sorted(set(tracked) | set(untracked))


def _at_base(base, path):
    """The file's bytes at base, or None when it isn't there."""
    r = subprocess.run(["git", "-C", REPO, "show", f"{base}:{path}"], capture_output=True)
    return r.stdout if r.returncode == 0 else None


def _write(path, data):
    full = os.path.join(REPO, path)
    if data is None:
        if os.path.exists(full):
            os.remove(full)
        return
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "wb") as f:
        f.write(data)


def prove(base, out, cmake):
    """Dump with Source/ at base, then as it is; the differences between the two."""
    files = changed_sources(base)
    print(f"{len(files)} Source/ files differ from {base}")
    mine = {}
    for p in files:
        full = os.path.join(REPO, p)
        mine[p] = open(full, "rb").read() if os.path.isfile(full) else None
    try:
        for p in files:
            _write(p, _at_base(base, p))
        dump(os.path.join(out, "before"), cmake)
    finally:
        for p, data in mine.items():
            _write(p, data)
    dump(os.path.join(out, "after"), cmake)
    return compare_folders(os.path.join(out, "before"), os.path.join(out, "after"))


def report(diffs, total_from):
    count = len([n for n in os.listdir(total_from) if n.endswith(".png")])
    for d in diffs:
        print(d)
    print(f"{len(diffs)} of {count} pictures differ" if diffs else f"all {count} pictures are identical")
    return 1 if diffs else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cmake", help="cmake to build with (default: CMAKE, then PATH)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("dump")
    d.add_argument("out")
    c = sub.add_parser("diff")
    c.add_argument("before")
    c.add_argument("after")
    p = sub.add_parser("prove")
    p.add_argument("--base", default="origin/main")
    p.add_argument("--out", default=None, help="where the pictures go (default: a new temporary folder)")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "dump":
            dump(a.out, _cmake(a.cmake))
            return 0
        if a.cmd == "diff":
            return report(compare_folders(a.before, a.after), a.after)
        out = a.out or tempfile.mkdtemp(prefix="view-dump-")
        diffs = prove(a.base, out, _cmake(a.cmake))
        print(f"pictures: {out}")
        return report(diffs, os.path.join(out, "after"))
    except (DumpError, subprocess.CalledProcessError) as e:
        print(f"view_dump: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())

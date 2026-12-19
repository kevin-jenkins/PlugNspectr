#!/usr/bin/env python3
"""Prove a view refactor moved no pixel: Scope's views drawn from fixed data, before and after.

ScopeViewDump (tools/render-harness, its own target, never a suite) draws each view from
fixed data on one thread and writes PNGs to the folder in PIXDUMP, so two builds' pictures
differ only where their drawing does. ScopeShots can't prove this: its renders change from
run to run.

  view_dump.py dump OUT                 build ScopeViewDump and write its pictures to OUT
  view_dump.py diff BEFORE AFTER        list every picture that differs (exit 1 if any)
  view_dump.py prove [--base REF]       dump with the sources as at REF (default origin/main),
                                        then as in the working tree, and diff the two
  view_dump.py restore                  put back what a stopped prove left swapped

prove sets the files under Source/, theme/ and Resources/ that differ from REF to REF's,
builds and dumps, puts the working tree's back, builds and dumps again. Your copies are
backed up on disk first (tools/render-harness/build/view-dump-backup) and each is put back
on its own; a file you save during the base build is kept as saved. If a run is stopped
partway, view_dump.py restore puts the backed-up files back. The dump itself is always
the working tree's tools/tests/view_dump.cpp, so REF needs the test seams it calls.

Pictures are compared in RGB. Pillow's getbbox() on an RGBA image looks only at alpha, so
an RGBA comparison calls every change "identical".
"""
from __future__ import annotations

import argparse
import dataclasses
import json
import os
import shutil
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.path.join(REPO, "tools", "render-harness", "build")
TARGET = "ScopeViewDump"
# What prove sets to the base: the plugin's sources and what they build in (theme, art).
SWAPPED = ("Source", "theme", "Resources")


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
    for d in (before, after):
        if not os.path.isdir(d):
            raise DumpError(f"{d} isn't a folder of pictures")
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
    if not os.path.isfile(os.path.join(BUILD, "CMakeCache.txt")):
        raise DumpError(f"{BUILD} isn't configured: cmake -S tools/render-harness -B tools/render-harness/build")
    subprocess.run([cmake, "--build", BUILD, "--config", config, "--parallel", "--target", TARGET], check=True)
    exe = os.path.join(BUILD, f"{TARGET}_artefacts", config, TARGET + (".exe" if os.name == "nt" else ""))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    env = dict(os.environ, PIXDUMP=os.path.abspath(out))
    subprocess.run([exe], check=True, env=env)
    if not any(n.endswith(".png") for n in os.listdir(out)):
        raise DumpError(f"{TARGET} wrote no pictures to {out}")


def _git(repo, *args):
    return subprocess.run(["git", "-C", repo, *args], check=True, capture_output=True).stdout


def changed_files(repo, base):
    """Files under SWAPPED that differ from base in the working tree, untracked ones included.
    No rename detection: a moved file is its old path and its new one."""
    paths = ["--", *SWAPPED]
    tracked = _git(repo, "diff", "-z", "--no-renames", "--name-only", base, *paths).split(b"\0")
    untracked = _git(repo, "ls-files", "-z", "--others", "--exclude-standard", *paths).split(b"\0")
    return sorted({p.decode() for p in tracked + untracked if p})


def at_base(repo, base, path):
    """The file's bytes at base, or None when it isn't there."""
    r = subprocess.run(["git", "-C", repo, "show", f"{base}:{path}"], capture_output=True)
    return r.stdout if r.returncode == 0 else None


def read(repo, path):
    full = os.path.join(repo, path)
    if not os.path.isfile(full):
        return None
    with open(full, "rb") as f:
        return f.read()


def write(repo, path, data):
    """Put data at path, or remove the file when data is None."""
    full = os.path.join(repo, path)
    if data is None:
        if os.path.exists(full):
            os.remove(full)
        return
    os.makedirs(os.path.dirname(full), exist_ok=True)
    with open(full, "wb") as f:
        f.write(data)


@dataclasses.dataclass
class Swap:
    """The working tree's files set aside while the base's stand in for them. The working
    copies are in `backup` on disk (MANIFEST lists them) until every one is back."""
    repo: str
    backup: str
    mine: dict      # path -> the working tree's bytes, or None when it had no such file
    theirs: dict    # path -> what was put there for the base build

    MANIFEST = "manifest.json"


def backup_dir(repo):
    return os.path.join(repo, "tools", "render-harness", "build", "view-dump-backup")


def swap_in_base(repo, base):
    """Back up the working tree's changed files, then put the base's in their place."""
    files = changed_files(repo, base)
    backup = backup_dir(repo)
    if os.path.exists(os.path.join(backup, Swap.MANIFEST)):
        raise DumpError(f"an earlier run's backup is still in {backup}: run 'view_dump.py restore' first")
    shutil.rmtree(backup, ignore_errors=True)
    os.makedirs(backup)
    mine = {p: read(repo, p) for p in files}
    for n, p in enumerate(files):
        if mine[p] is not None:
            with open(os.path.join(backup, str(n)), "wb") as f:
                f.write(mine[p])
    with open(os.path.join(backup, Swap.MANIFEST), "w", encoding="utf-8") as f:
        json.dump([[p, mine[p] is not None] for p in files], f)
    swap = Swap(repo, backup, mine, {})
    try:
        for p in files:
            swap.theirs[p] = at_base(repo, base, p)
            write(repo, p, swap.theirs[p])
    except BaseException:
        put_back(swap)
        raise
    return swap


def put_back(swap):
    """Every file back as the working tree had it. A file changed since the swap (saved
    during the build) is left as it is and named. Each file is tried on its own; the backup
    is removed only when all are back."""
    failed, kept = [], []
    for p, data in swap.mine.items():
        try:
            if p in swap.theirs and read(swap.repo, p) != swap.theirs[p]:
                kept.append(p)
                continue
            write(swap.repo, p, data)
        except OSError as e:
            failed.append(f"{p}: {e}")
    if failed:
        raise DumpError(f"couldn't put back {len(failed)} files; your copies are in {swap.backup}:\n  "
                        + "\n  ".join(failed) + "\nrun 'view_dump.py restore' once they're free")
    shutil.rmtree(swap.backup, ignore_errors=True)
    return kept


def restore(repo):
    """After a run that was stopped: every backed-up file back in the working tree."""
    backup = backup_dir(repo)
    manifest = os.path.join(backup, Swap.MANIFEST)
    if not os.path.isfile(manifest):
        return "nothing to restore"
    with open(manifest, encoding="utf-8") as f:
        entries = json.load(f)
    mine = {}
    for n, (p, existed) in enumerate(entries):
        mine[p] = None
        if existed:
            with open(os.path.join(backup, str(n)), "rb") as f:
                mine[p] = f.read()
    put_back(Swap(repo, backup, mine, {}))
    return f"restored {len(entries)} files"


def prove(base, out, run_dump, repo=REPO):
    """Dump with the swapped folders at base, then as they are; the differences, and the files
    saved during the base build (left as saved)."""
    if subprocess.run(["git", "-C", repo, "rev-parse", "--verify", "--quiet", base + "^{commit}"],
                      capture_output=True).returncode != 0:
        raise DumpError(f"{base} isn't a commit")
    swap = swap_in_base(repo, base)
    print(f"{len(swap.mine)} files under {', '.join(SWAPPED)} differ from {base}; "
          f"don't edit them or push until the base build is done (copies in {swap.backup})")
    try:
        run_dump(os.path.join(out, "before"))
    finally:
        kept = put_back(swap)
    for p in kept:
        print(f"warning: {p} changed during the base build; left as saved, not put back", file=sys.stderr)
    run_dump(os.path.join(out, "after"))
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
    sub.add_parser("restore", help="put back the files a stopped prove left swapped")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "dump":
            dump(a.out, _cmake(a.cmake))
            return 0
        if a.cmd == "diff":
            return report(compare_folders(a.before, a.after), a.after)
        if a.cmd == "restore":
            print(restore(REPO))
            return 0
        cmake = _cmake(a.cmake)
        out = a.out or tempfile.mkdtemp(prefix="view-dump-")
        diffs = prove(a.base, out, lambda folder: dump(folder, cmake))
        print(f"pictures: {out}")
        return report(diffs, os.path.join(out, "after"))
    except (DumpError, subprocess.CalledProcessError, OSError) as e:
        print(f"view_dump: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())

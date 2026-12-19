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
backed up on disk first (view-dump-backup in the repository's git folder) and each is put
back on its own; a file you save during the base build is kept as saved, and the backup is
then kept beside it. If a run is stopped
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
import time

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
    """Put data at path, or remove the file when data is None. The bytes go to a temporary
    file beside it first and replace it in one step, so a cut-off write never leaves half a
    file."""
    full = os.path.join(repo, path)
    if data is None:
        if os.path.exists(full):
            os.remove(full)
        return
    os.makedirs(os.path.dirname(full), exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(full), prefix=".view-dump-")
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(data)
        _keep_mode(tmp, full)
        os.replace(tmp, full)
    except BaseException:
        if os.path.exists(tmp):
            os.remove(tmp)
        raise


def _keep_mode(tmp, full):
    """The replacement gets the file's own permissions, or the usual ones for a new file
    (mkstemp makes it readable by its owner only)."""
    if os.path.exists(full):
        shutil.copymode(full, tmp)
    else:
        umask = os.umask(0)
        os.umask(umask)
        os.chmod(tmp, 0o666 & ~umask)


@dataclasses.dataclass
class Swap:
    """The working tree's files set aside while the base's stand in for them. On disk in
    `backup` until every one is back: each file's working copy (n.mine) and what was put in
    its place (n.base), listed in MANIFEST."""
    repo: str
    backup: str
    files: list     # paths, in MANIFEST order
    mine: dict      # path -> the working tree's bytes, or None when it had no such file
    theirs: dict    # path -> what the swap put there, or None when it removed the file

    MANIFEST = "manifest.json"


def backup_dir(repo):
    """In the repository's git folder: never committed, and not lost with the build folder."""
    git_dir = _git(repo, "rev-parse", "--absolute-git-dir").decode().strip()
    return os.path.join(os.path.normpath(git_dir), "view-dump-backup")


def _save(path, data):
    if data is not None:
        with open(path, "wb") as f:
            f.write(data)


def _load(path, present):
    if not present:
        return None
    with open(path, "rb") as f:
        return f.read()


def save_backup(swap):
    os.makedirs(swap.backup, exist_ok=True)
    entries = []
    for n, p in enumerate(swap.files):
        _save(os.path.join(swap.backup, f"{n}.mine"), swap.mine[p])
        _save(os.path.join(swap.backup, f"{n}.base"), swap.theirs[p])
        entries.append({"path": p, "mine": swap.mine[p] is not None, "base": swap.theirs[p] is not None})
    # Written last, and in one step: a backup without a whole manifest was never used.
    write(swap.backup, Swap.MANIFEST, json.dumps(entries).encode("utf-8"))


def load_backup(repo, backup):
    try:
        with open(os.path.join(backup, Swap.MANIFEST), encoding="utf-8") as f:
            entries = json.load(f)
    except ValueError as e:
        raise DumpError(f"the backup's manifest in {backup} can't be read ({e}); "
                        f"its files are there to copy back by hand")
    swap = Swap(repo, backup, [], {}, {})
    for n, e in enumerate(entries):
        swap.files.append(e["path"])
        swap.mine[e["path"]] = _load(os.path.join(backup, f"{n}.mine"), e["mine"])
        swap.theirs[e["path"]] = _load(os.path.join(backup, f"{n}.base"), e["base"])
    return swap


def swap_in_base(repo, base):
    """Back up the working tree's changed files and the base's, then put the base's in place."""
    backup = backup_dir(repo)
    if os.path.exists(os.path.join(backup, Swap.MANIFEST)):
        raise DumpError(f"an earlier run's backup is still in {backup}: run 'view_dump.py restore' first")
    shutil.rmtree(backup, ignore_errors=True)
    files = changed_files(repo, base)
    swap = Swap(repo, backup, files, {p: read(repo, p) for p in files}, {p: at_base(repo, base, p) for p in files})
    save_backup(swap)
    try:
        for p in files:
            write(repo, p, swap.theirs[p])
    except BaseException:
        put_back(swap)
        raise
    return swap


def put_back(swap):
    """Every file back as the working tree had it. A file that is neither the base's nor the
    working tree's (saved during the build) is left as it is; the backup then moves aside,
    to a folder of its own, so the version from before the swap isn't lost. Each file is
    tried on its own; nothing is removed until all are back. The kept files, and where the
    backup went (None when removed)."""
    failed, kept = [], []
    for p in swap.files:
        try:
            now = read(swap.repo, p)
            if now not in (swap.theirs[p], swap.mine[p]):
                kept.append(p)
                continue
            write(swap.repo, p, swap.mine[p])
        except OSError as e:
            failed.append(f"{p}: {e}")
    if failed:
        raise DumpError(f"couldn't put back {len(failed)} files; your copies are in {swap.backup}:\n  "
                        + "\n  ".join(failed) + "\nrun 'view_dump.py restore' once they're free")
    if kept:
        aside = swap.backup + "-kept-" + time.strftime("%Y%m%d-%H%M%S")
        os.replace(swap.backup, aside)
        return kept, aside
    shutil.rmtree(swap.backup, ignore_errors=True)
    return kept, None


def warn_kept(kept, aside):
    for p in kept:
        print(f"warning: {p} changed while the base was in place; left as it is. "
              f"Your version from before the run is in {aside}", file=sys.stderr)


def restore(repo):
    """After a run that was stopped: every backed-up file back in the working tree, unless
    it has changed since (then kept, as put_back does)."""
    backup = backup_dir(repo)
    if not os.path.isfile(os.path.join(backup, Swap.MANIFEST)):
        return "nothing to restore"
    swap = load_backup(repo, backup)
    kept, aside = put_back(swap)
    warn_kept(kept, aside)
    return f"restored {len(swap.files) - len(kept)} files" + (f", kept {len(kept)} changed since" if kept else "")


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
        kept, aside = put_back(swap)
        warn_kept(kept, aside)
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

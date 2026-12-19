"""Tests for view_dump.py's comparison: python tools/tests/test_view_dump.py (needs Pillow)."""
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import view_dump as vd  # noqa: E402
from PIL import Image  # noqa: E402


class Folders:
    """Two dump folders holding the same picture, to change one side of."""
    def __init__(self, size=(40, 30)):
        self.tmp = tempfile.TemporaryDirectory()
        self.before = os.path.join(self.tmp.name, "before")
        self.after = os.path.join(self.tmp.name, "after")
        os.makedirs(self.before)
        os.makedirs(self.after)
        self.image = Image.new("RGBA", size, (20, 30, 40, 255))
        for d in (self.before, self.after):
            self.image.save(os.path.join(d, "view.png"))

    def save_after(self, image, name="view.png"):
        image.save(os.path.join(self.after, name))

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.tmp.cleanup()


class Compare(unittest.TestCase):
    def test_the_same_pictures_differ_nowhere(self):
        with Folders() as f:
            self.assertEqual(vd.compare_folders(f.before, f.after), [])

    def test_one_pixel_one_channel_one_step_is_found_with_its_place(self):
        with Folders() as f:
            img = f.image.copy()
            img.putpixel((7, 5), (20, 30, 41, 255))
            f.save_after(img)
            [d] = vd.compare_folders(f.before, f.after)
            self.assertEqual(d.name, "view.png")
            self.assertEqual(d.pixels, 1)
            self.assertEqual(d.box, (7, 5, 8, 6))

    def test_a_change_in_alpha_alone_is_not_a_difference(self):
        with Folders() as f:
            img = f.image.copy()
            img.putpixel((7, 5), (20, 30, 40, 128))
            f.save_after(img)
            self.assertEqual(vd.compare_folders(f.before, f.after), [])

    def test_a_region_counts_every_pixel_in_it(self):
        with Folders() as f:
            img = f.image.copy()
            for x in range(10, 14):
                for y in range(3, 6):
                    img.putpixel((x, y), (200, 30, 40, 255))
            f.save_after(img)
            [d] = vd.compare_folders(f.before, f.after)
            self.assertEqual((d.pixels, d.box), (12, (10, 3, 14, 6)))

    def test_a_new_size_or_a_missing_picture_differs(self):
        with Folders() as f:
            f.save_after(Image.new("RGBA", (41, 30), (20, 30, 40, 255)))
            f.save_after(f.image, "extra.png")
            diffs = {d.name: d for d in vd.compare_folders(f.before, f.after)}
            self.assertEqual(sorted(diffs), ["extra.png", "view.png"])
            self.assertEqual(str(diffs["view.png"]), "view.png: size (40, 30) -> (41, 30)")
            self.assertEqual(str(diffs["extra.png"]), "extra.png: only after")

    def test_diff_exits_1_on_a_difference_and_0_on_none(self):
        with Folders() as f:
            self.assertEqual(vd.main(["diff", f.before, f.after]), 0)
            img = f.image.copy()
            img.putpixel((0, 0), (21, 30, 40, 255))
            f.save_after(img)
            self.assertEqual(vd.main(["diff", f.before, f.after]), 1)


class TempRepo:
    """A git repository with one commit: Source/a.cpp, Source/b.cpp, theme/t.json."""
    def __init__(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = self.tmp.name
        self.git("init", "-q")
        self.git("config", "user.email", "t@example.com")
        self.git("config", "user.name", "t")
        self.git("config", "core.autocrlf", "false")
        for p, text in (("Source/a.cpp", b"a base\r\n"), ("Source/b.cpp", b"b base\n"), ("theme/t.json", b"{}\n")):
            self.put(p, text)
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "base")

    def git(self, *args):
        subprocess.run(["git", "-C", self.dir, *args], check=True, capture_output=True)

    def put(self, path, data):
        vd.write(self.dir, path, data)

    def get(self, path):
        return vd.read(self.dir, path)

    def tree(self):
        out = {}
        for root, _, files in os.walk(self.dir):
            if ".git" in root.split(os.sep) or "build" in root.split(os.sep):
                continue
            for f in files:
                p = os.path.relpath(os.path.join(root, f), self.dir).replace(os.sep, "/")
                out[p] = self.get(p)
        return out

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.tmp.cleanup()


def edit(r):
    """Uncommitted work: an edit, a new file, a deleted one, a rename, a theme change."""
    r.put("Source/a.cpp", b"a mine\r\n")
    r.put("Source/new.cpp", b"new\n")
    r.git("mv", "Source/b.cpp", "Source/moved.cpp")
    r.put("theme/t.json", b'{"x": 1}\n')


class Prove(unittest.TestCase):
    BASE = {"Source/a.cpp": b"a base\r\n", "Source/b.cpp": b"b base\n", "theme/t.json": b"{}\n"}

    def test_the_base_build_sees_the_base_and_the_work_comes_back_byte_for_byte(self):
        with TempRepo() as r:
            edit(r)
            mine = r.tree()
            seen = {}
            def dump(folder):
                seen[os.path.basename(folder)] = r.tree()
                os.makedirs(folder)
            vd.prove("HEAD", os.path.join(r.dir, "out"), dump, repo=r.dir)
            self.assertEqual({k: v for k, v in seen["before"].items() if not k.startswith("out/")}, self.BASE)
            self.assertEqual({k: v for k, v in seen["after"].items() if not k.startswith("out/")}, mine)
            self.assertEqual({k: v for k, v in r.tree().items() if not k.startswith("out/")}, mine)
            self.assertFalse(os.path.exists(vd.backup_dir(r.dir)))

    def test_a_failing_base_build_still_puts_the_work_back(self):
        with TempRepo() as r:
            edit(r)
            mine = r.tree()
            def dump(folder):
                raise vd.DumpError("build failed")
            with self.assertRaises(vd.DumpError):
                vd.prove("HEAD", os.path.join(r.dir, "out"), dump, repo=r.dir)
            self.assertEqual(r.tree(), mine)

    def test_a_file_saved_during_the_base_build_is_kept_as_saved(self):
        with TempRepo() as r:
            edit(r)
            def dump(folder):
                if folder.endswith("before"):
                    r.put("Source/a.cpp", b"saved while building\n")
                os.makedirs(folder)
            vd.prove("HEAD", os.path.join(r.dir, "out"), dump, repo=r.dir)
            self.assertEqual(r.get("Source/a.cpp"), b"saved while building\n")
            self.assertEqual(r.get("Source/new.cpp"), b"new\n")
            # The version from before the run isn't lost: the backup is kept aside.
            [aside] = [d for d in os.listdir(os.path.dirname(vd.backup_dir(r.dir))) if d.startswith("view-dump-backup-kept-")]
            swap = vd.load_backup(r.dir, os.path.join(os.path.dirname(vd.backup_dir(r.dir)), aside))
            self.assertEqual(swap.mine["Source/a.cpp"], b"a mine\r\n")
            self.assertFalse(os.path.exists(vd.backup_dir(r.dir)))   # the next prove can start

    def test_a_stopped_run_is_put_back_by_restore_and_blocks_the_next_prove(self):
        with TempRepo() as r:
            edit(r)
            mine = r.tree()
            vd.swap_in_base(r.dir, "HEAD")   # stopped here: the base is in the tree
            self.assertEqual(r.get("Source/a.cpp"), b"a base\r\n")
            with self.assertRaisesRegex(vd.DumpError, "restore"):
                vd.prove("HEAD", os.path.join(r.dir, "out"), lambda f: None, repo=r.dir)
            self.assertEqual(vd.restore(r.dir), "restored 5 files")
            self.assertEqual(r.tree(), mine)
            self.assertEqual(vd.restore(r.dir), "nothing to restore")

    def test_a_write_cut_off_during_the_swap_leaves_no_half_file_and_puts_all_back(self):
        with TempRepo() as r:
            edit(r)
            mine = r.tree()
            real, calls = os.replace, []
            def failing(src, dst):
                calls.append(dst)
                if len(calls) == 2:
                    raise KeyboardInterrupt
                real(src, dst)
            os.replace = failing
            try:
                with self.assertRaises(KeyboardInterrupt):
                    vd.swap_in_base(r.dir, "HEAD")
            finally:
                os.replace = real
            self.assertEqual(r.tree(), mine)
            self.assertFalse(os.path.exists(vd.backup_dir(r.dir)))

    def test_restore_keeps_work_redone_after_a_stopped_run(self):
        with TempRepo() as r:
            edit(r)
            vd.swap_in_base(r.dir, "HEAD")              # stopped here
            r.put("Source/a.cpp", b"redone\n")          # the work done again over the base
            self.assertEqual(vd.restore(r.dir), "restored 4 files, kept 1 changed since")
            self.assertEqual(r.get("Source/a.cpp"), b"redone\n")
            self.assertEqual(r.get("Source/new.cpp"), b"new\n")

    def test_a_replaced_file_keeps_its_permissions(self):
        with TempRepo() as r:
            path = os.path.join(r.dir, "Source/a.cpp")
            os.chmod(path, 0o644)
            before = os.stat(path).st_mode
            vd.write(r.dir, "Source/a.cpp", b"x")
            self.assertEqual(os.stat(path).st_mode, before)

    def test_a_damaged_manifest_is_a_plain_error(self):
        with TempRepo() as r:
            os.makedirs(vd.backup_dir(r.dir))
            with open(os.path.join(vd.backup_dir(r.dir), vd.Swap.MANIFEST), "w") as f:
                f.write("[{")
            with self.assertRaisesRegex(vd.DumpError, "can't be read"):
                vd.restore(r.dir)

    def test_the_backup_is_in_the_git_folder_not_the_build_folder(self):
        with TempRepo() as r:
            real = lambda p: os.path.normcase(os.path.realpath(p))
            self.assertEqual(real(os.path.dirname(vd.backup_dir(r.dir))), real(os.path.join(r.dir, ".git")))

    def test_a_base_that_isnt_a_commit_touches_nothing(self):
        with TempRepo() as r:
            edit(r)
            mine = r.tree()
            with self.assertRaisesRegex(vd.DumpError, "isn't a commit"):
                vd.prove("no-such-ref", os.path.join(r.dir, "out"), lambda f: None, repo=r.dir)
            self.assertEqual(r.tree(), mine)


if __name__ == "__main__":
    unittest.main()

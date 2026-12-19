"""Tests for view_dump.py's comparison: python tools/tests/test_view_dump.py (needs Pillow)."""
import os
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


if __name__ == "__main__":
    unittest.main()

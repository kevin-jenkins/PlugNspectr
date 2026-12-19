"""Tests for scope_feed.py: python3 packaging/test_scope_feed.py (as a file, not -m unittest,
where a "packaging" module installed from PyPI would be imported instead of this folder)."""
import hashlib
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scope_feed as sf  # noqa: E402

NOTES = "https://github.com/kevin-jenkins/biltroy-scope/releases/tag/v2.0.0"


class Folder:
    def __init__(self, version="2.0.0", skip=(), empty=()):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = self.tmp.name
        self.data = {}
        for platform, name in sf.file_names(version).items():
            if platform in skip:
                continue
            body = b"" if platform in empty else f"{platform} bytes".encode()
            with open(os.path.join(self.dir, name), "wb") as f:
                f.write(body)
            self.data[name] = body

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.tmp.cleanup()


def worker_feed_file(feed, platform):
    """The site Worker's feedFile (worker/downloads.js), in Python, for the contract."""
    v = feed.get("version")
    if not isinstance(v, str) or not sf.VERSION.match(v):
        raise ValueError("version")
    if not isinstance(feed.get("files"), list):
        raise ValueError("files")
    name = sf.PLATFORMS[platform].format(v=v)
    if not any(isinstance(f, dict) and f.get("platform") == platform and f.get("name") == name
               for f in feed["files"]):
        raise ValueError(platform)
    return v, name


def worker_file_url(platform, version, name):
    """The site Worker's fileUrl (worker/downloads.js, PRODUCTS.scope.fromGithub), in Python:
    where its /dl link sends each platform, which the feed's url must name."""
    if platform == "windows-x64":
        return f"https://github.com/kevin-jenkins/biltroy-scope/releases/download/v{version}/{name}"
    return f"https://download.biltroyaudio.com/scope/{version}/{name}"


class MakeFeed(unittest.TestCase):
    def test_feed_meets_the_worker_contract_for_every_platform(self):
        with Folder() as d:
            feed, _ = sf.make_feed("2.0.0", NOTES, d.dir)
            for platform in ("macos", "macos-zip", "windows-x64"):
                self.assertEqual(worker_feed_file(feed, platform)[0], "2.0.0")

    def test_urls_checksums_and_sizes_match_the_files(self):
        with Folder() as d:
            feed, sums = sf.make_feed("2.0.0", NOTES, d.dir)
            for f in feed["files"]:
                body = d.data[f["name"]]
                self.assertEqual(f["url"], worker_file_url(f["platform"], "2.0.0", f["name"]))
                self.assertEqual(f["sha256"], hashlib.sha256(body).hexdigest())
                self.assertEqual(f["size"], len(body))
                self.assertIn(f"{f['sha256']}  {f['name']}\n", sums)
            self.assertEqual(len(sums.splitlines()), 3)
            self.assertEqual(feed["notes"], NOTES)
            self.assertEqual(feed["page"], "https://biltroyaudio.com/scope")

    def test_windows_url_is_the_github_release_asset_and_macos_stays_on_the_download_host(self):
        with Folder("2.0.2") as d:
            feed, _ = sf.make_feed("2.0.2", NOTES, d.dir)
            urls = {f["platform"]: f["url"] for f in feed["files"]}
            self.assertEqual(urls["windows-x64"], "https://github.com/kevin-jenkins/biltroy-scope/releases/download/"
                                                  "v2.0.2/BiltroyScope-2.0.2-Windows-x64.zip")
            self.assertEqual(urls["macos"], "https://download.biltroyaudio.com/scope/2.0.2/BiltroyScope-2.0.2-macOS.pkg")
            self.assertEqual(urls["macos-zip"], "https://download.biltroyaudio.com/scope/2.0.2/BiltroyScope-2.0.2-macOS.zip")

    def test_the_github_platforms_are_named_ones_of_the_feed(self):
        # A named set, like the Worker's fromGithub.platforms: every member is a platform
        # the feed lists, and only those listed are sent from GitHub (no prefix match).
        self.assertTrue(sf.GITHUB_PLATFORMS <= set(sf.PLATFORMS))
        self.assertEqual(sf.file_url("windows-x64-other", "2.0.2", "f.zip"),
                         "https://download.biltroyaudio.com/scope/2.0.2/f.zip")

    def test_names_match_the_release_files(self):
        self.assertEqual(sf.file_names("2.0.0"), {
            "macos": "BiltroyScope-2.0.0-macOS.pkg",
            "macos-zip": "BiltroyScope-2.0.0-macOS.zip",
            "windows-x64": "BiltroyScope-2.0.0-Windows-x64.zip",
        })

    def test_a_missing_file_is_refused(self):
        with Folder(skip=("windows-x64",)) as d:
            with self.assertRaisesRegex(sf.FeedError, "Windows-x64.zip is missing"):
                sf.make_feed("2.0.0", NOTES, d.dir)

    def test_an_empty_file_is_refused(self):
        with Folder(empty=("macos",)) as d:
            with self.assertRaisesRegex(sf.FeedError, "empty"):
                sf.make_feed("2.0.0", NOTES, d.dir)

    def test_bad_versions_are_refused(self):
        for v in ("2.0", "v2.0.0", "02.0.0", "2.0.0-beta", "12345.0.0", "", None):
            with self.assertRaises(sf.FeedError, msg=repr(v)):
                sf.check_version(v)

    def test_notes_must_be_https(self):
        with Folder() as d:
            with self.assertRaises(sf.FeedError):
                sf.make_feed("2.0.0", "http://example.com", d.dir)

    def test_the_cli_writes_both_files(self):
        with Folder() as d:
            self.assertEqual(sf.main(["make", "--version", "2.0.0", "--notes", NOTES, "--dir", d.dir]), 0)
            with open(os.path.join(d.dir, "latest.json"), encoding="utf-8") as f:
                self.assertEqual(json.load(f)["version"], "2.0.0")
            with open(os.path.join(d.dir, "SHA256SUMS"), encoding="utf-8") as f:
                self.assertEqual(len(f.read().splitlines()), 3)


class Guard(unittest.TestCase):
    def test_first_release(self):
        self.assertIn("no live feed", sf.guard(None, "2.0.0"))

    def test_same_and_newer_pass(self):
        sf.guard('{"version": "2.0.0"}', "2.0.0")
        sf.guard('{"version": "2.0.0"}', "2.0.1")
        sf.guard('{"version": "2.9.0"}', "2.10.0")  # numbers, not text

    def test_never_backwards(self):
        with self.assertRaisesRegex(sf.FeedError, "never goes back"):
            sf.guard('{"version": "2.1.0"}', "2.0.9")

    def test_an_unreadable_live_feed_stops_it(self):
        for text in ("not json", "{}", '{"version": "two"}', "[]"):
            with self.assertRaises(sf.FeedError, msg=text):
                sf.guard(text, "2.0.0")


if __name__ == "__main__":
    unittest.main()

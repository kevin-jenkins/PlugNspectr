#!/usr/bin/env python3
"""Biltroy Scope's download feed: scope/latest.json and SHA256SUMS on download.biltroyaudio.com.

The site's /dl/scope/latest/<platform> links (biltroyaudio.com, worker/downloads.js,
feedFile) read latest.json and redirect to the file it names. Their contract:

  "version"  three numbers, like "2.0.0"
  "files"    a list holding {"platform": p, "name": n} for each platform, where n is the
             release file's name for that version (file_names below, the same names as the
             Worker's PRODUCTS.scope.files and packaging/make-release*, make-installer.ps1.)

The rest (notes, page, url, sha256, size) is for people and for Scope's update check. Each
url is where the Worker's /dl link sends that platform (worker/downloads.js, fileUrl):
the GitHub release for the platforms in GITHUB_PLATFORMS, DOWNLOAD_HOST for the rest.
publish-downloads.yml's Live step checks each redirect against it.

  scope_feed.py make  --version V --notes URL --dir D   writes D/latest.json and D/SHA256SUMS
  scope_feed.py guard LIVE V                            refuses to put V over a newer feed
                                                        (LIVE is the live latest.json or "-")
  scope_feed.py names V                                 prints V's release files, one a line
"""
import argparse
import hashlib
import json
import os
import re
import sys

DOWNLOAD_HOST = "https://download.biltroyaudio.com"
PAGE = "https://biltroyaudio.com/scope"
# Platforms sent from Scope's GitHub release instead of DOWNLOAD_HOST: browsers block the
# Windows files from our download domain. This set must match the site Worker's
# PRODUCTS.scope.fromGithub.platforms (biltroyaudio.com, worker/downloads.js) exactly, by
# name, platform for platform: a platform added to PLATFORMS and served from GitHub goes in
# both, or publish-downloads.yml's Live check fails on it.
GITHUB_RELEASE = "https://github.com/kevin-jenkins/biltroy-scope/releases/download"
GITHUB_PLATFORMS = frozenset({"windows-x64", "windows-x64-zip"})
PRODUCT = "scope"
# platform -> the release file's name for a version (the Worker's PRODUCTS.scope.files).
# From FIRST_INSTALLER, the Windows button (windows-x64) is the signed installer and the zip
# is beside it (windows-x64-zip); before, windows-x64 is the zip, as the feeds already
# published name it (a replace re-publishes an older version's feed).
FIRST_INSTALLER = (2, 0, 2)
PLATFORMS = {
    "macos": "BiltroyScope-{v}-macOS.pkg",
    "macos-zip": "BiltroyScope-{v}-macOS.zip",
    "windows-x64": "BiltroyScope-{v}-Windows-x64-Setup.exe",
    "windows-x64-zip": "BiltroyScope-{v}-Windows-x64.zip",
}
BEFORE_INSTALLER = {
    "macos": PLATFORMS["macos"],
    "macos-zip": PLATFORMS["macos-zip"],
    "windows-x64": PLATFORMS["windows-x64-zip"],
}
# The Worker's VERSION: no leading zeros, at most four digits a part.
VERSION = re.compile(r"^(?:0|[1-9]\d{0,3})(?:\.(?:0|[1-9]\d{0,3})){2}$")


class FeedError(Exception):
    pass


def check_version(v):
    if not isinstance(v, str) or not VERSION.match(v):
        raise FeedError(f"version {v!r} is not three numbers like 2.0.0")
    return v


def version_key(v):
    return tuple(int(p) for p in check_version(v).split("."))


def platforms(version):
    """platform -> name pattern for this version's release."""
    return PLATFORMS if version_key(version) >= FIRST_INSTALLER else BEFORE_INSTALLER


def file_names(version):
    return {p: n.format(v=version) for p, n in platforms(version).items()}


def file_url(platform, version, name):
    """Where the site's /dl link sends this platform's file (the Worker's fileUrl)."""
    if platform in GITHUB_PLATFORMS:
        return f"{GITHUB_RELEASE}/v{version}/{name}"
    return f"{DOWNLOAD_HOST}/{PRODUCT}/{version}/{name}"


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def make_feed(version, notes, folder):
    """(feed dict, SHA256SUMS text) for the release files in folder."""
    if not notes.startswith("https://"):
        raise FeedError(f"the notes link {notes!r} is not https")
    files, sums = [], []
    for platform, name in file_names(version).items():
        path = os.path.join(folder, name)
        if not os.path.isfile(path):
            raise FeedError(f"{name} is missing from {folder}")
        size = os.path.getsize(path)
        if size == 0:
            raise FeedError(f"{name} is empty")
        digest = sha256_of(path)
        files.append({
            "platform": platform,
            "name": name,
            "url": file_url(platform, version, name),
            "sha256": digest,
            "size": size,
        })
        sums.append(f"{digest}  {name}\n")
    feed = {"version": version, "notes": notes, "page": PAGE, "files": files}
    return feed, "".join(sums)


def guard(live_text, version):
    """Raise if the live feed names a newer version than this one. The same version again
    is a re-run finishing its own publish; no live feed (None) is the first release."""
    new = version_key(version)
    if live_text is None:
        return "no live feed yet"
    try:
        live = json.loads(live_text)["version"]
        old = version_key(live)
    except (ValueError, KeyError, TypeError, FeedError) as e:
        raise FeedError(f"the live latest.json can't be read ({e}); fix it by hand first")
    if old > new:
        raise FeedError(f"the live feed is {live}, newer than {version}: a feed never goes back")
    return f"live feed {live} -> {version}"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    m = sub.add_parser("make")
    m.add_argument("--version", required=True)
    m.add_argument("--notes", required=True)
    m.add_argument("--dir", required=True)
    g = sub.add_parser("guard")
    g.add_argument("live", help='the live latest.json, or "-" when there is none')
    g.add_argument("version")
    n = sub.add_parser("names")
    n.add_argument("version")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "make":
            feed, sums = make_feed(a.version, a.notes, a.dir)
            with open(os.path.join(a.dir, "latest.json"), "w", encoding="utf-8", newline="\n") as f:
                json.dump(feed, f, indent=2)
                f.write("\n")
            with open(os.path.join(a.dir, "SHA256SUMS"), "w", encoding="utf-8", newline="\n") as f:
                f.write(sums)
            print(sums, end="")
        elif a.cmd == "names":
            print("\n".join(file_names(a.version).values()))
        else:
            text = None
            if a.live != "-":
                with open(a.live, encoding="utf-8") as f:
                    text = f.read()
            print(guard(text, a.version))
    except FeedError as e:
        print(f"::error::{e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

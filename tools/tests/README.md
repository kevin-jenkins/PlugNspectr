# Biltroy Scope unit tests

Deterministic [doctest](https://github.com/doctest/doctest) suites that validate
the measurement DSP against closed-form references, and the editor and views
through Scope's own window. Two console executables, built from the same
sources that ship in Biltroy Scope, the way the plugin builds them (Scope's IPC
segment, Pre and Post in one binary):

| Target            | Covers |
|-------------------|--------|
| `ScopeTests`   | Post's engines: Linear (mag/phase/group-delay/latency/coherence; selectable FFT size, narrow-bell and air-shelf accuracy to 20 kHz; two-curve L/R and M/S with crosstalk), Dynamics transfer, Attack/Release envelope, THD sweep, Harmonics (noise floor, coherent averaging, closed-form harmonic levels), L/R/Mid/Side derivation + RMS, the shared-memory ABI guard, saved state (round trip, foreign data, newer versions); Pre's stimulus generators (sine tone, white noise, level ramp, level step, THD log sweep) and saved state; Scope's role detection, wrapper, theme and frame. |
| `ScopeUiTests` | Scope's editor, frame and dock; Post's tabs and views inside it (`post_ui.h`): saved state through a real window (set up, close, save, load into a fresh processor, reopen), Null, THD+N, the THD sweep, and the shared plot. |

`ScopeTests` is **editor-free**: `SCOPE_HEADLESS_TESTS` stubs out `createEditor`.
The PlugNspectr 1.x Pre and Post plugins, and their own suites, are retired.

## Run

```powershell
pwsh tools/tests/run-tests.ps1
```

The same script runs on macOS with PowerShell 7 (`pwsh`); pass `-JuceDir` for
your JUCE checkout, set `JUCE_DIR`, or tell the pre-push hook once per clone
with `git config scope.juceDir /path/to/JUCE` (a GUI git client doesn't read your
shell profile). CI runs it on `main` once per batch of merged PRs, by hand,
on Windows and on Apple Silicon (`macos-15`); it doesn't run per pull request.

Or manually (the targets live in the render-harness CMake project):

```powershell
cmake -S tools/render-harness -B tools/render-harness/build -DCMAKE_BUILD_TYPE=Release
cmake --build tools/render-harness/build --config Release --target ScopeTests ScopeUiTests
./tools/render-harness/build/ScopeTests_artefacts/Release/ScopeTests.exe
./tools/render-harness/build/ScopeUiTests_artefacts/Release/ScopeUiTests.exe
```

On macOS the binaries have no `.exe`.

After the suites, `run-tests.ps1` runs the packaging scripts' Python tests,
`packaging/test_*.py` (the download feed, the signature check and the Windows
installer), so it needs Python 3 on `PATH`. `test_installer.py` runs only on
Windows, and compiles the installer only where Inno Setup 6 is installed.

Each exe returns a non-zero exit code on failure (doctest), so it gates CI.

The script also builds RenderHarness and ScopeShots and runs a quick
ScopeShots smoke test: two screenshots on generated music, checked for their
size.

## Proving a view refactor moved no pixel (view_dump.py)

A refactor of a view's drawing should change no pixel, and ScopeShots can't show that: its
renders vary from run to run (the link state, the goniometer, live curves). `ScopeViewDump` draws
each view from fixed data on one thread through its test seams, at two sizes, plus the alias scan,
SMPTE and the CPU readout through the real window. So two builds' pictures differ only where their
drawing does. It's its own target, never built or run by the suites, the pre-push hook or CI.

One command proves the working tree against main:

```powershell
python tools/tests/view_dump.py prove --base origin/main
```

`prove` sets the files under `Source/`, `theme/` and `Resources/` that differ from the base to
the base's, builds and dumps, puts yours back, builds and dumps again. Then it lists every picture
that differs, with the changed region and the number of pixels, and exits 1 if any differ.
Changes elsewhere (the CMake files, `tools/`) aren't set back, so they aren't part of the proof.
It needs Pillow (`python -m pip install pillow`) and `cmake` on `PATH`, or `--cmake`. The dump is
always your `tools/tests/view_dump.cpp`, so the base needs the test seams it calls.

Your files are copied to `view-dump-backup` in the repository's git folder before anything is
swapped (it survives deleting the build folder), each file is replaced in one step, and each is
put back on its own. While the base builds, don't edit those files or push: the pre-push hook
builds in the same folder, from the base's sources. A file you save meanwhile is kept as saved
and named in a warning, and the backup is kept beside it (`view-dump-backup-kept-<time>`), so
your version from before the run isn't lost. If a run is stopped partway, `view_dump.py restore`
puts the backed-up files back, keeping any you have changed since, and `prove` won't start again
until it has. A process killed in the middle of writing a file can leave a `.view-dump-*` temporary
file beside it; delete it rather than commit it. Kept backups stay until you delete them.

What it reports, on this repository:

```
> view_dump.py prove --base HEAD          (nothing changed)
all 62 pictures are identical

> view_dump.py prove --base 630cc20       (before the Stereo grid move and the CPU bar)
cpu_high_1280.png: 8722 pixels in (17, 18, 500, 80)
...
scan_done.png: 2159 pixels in (640, 6, 769, 38)      (Match off by default since then)
stereo_1000.png: 19965 pixels in (9, 20, 724, 590)
...
18 of 62 pictures differ
```

`dump OUT` and `diff BEFORE AFTER` do the halves by hand. The comparison is in RGB: Pillow's
`getbbox()` on an RGBA image looks only at alpha, so an RGBA comparison calls every change
identical. `python tools/tests/test_view_dump.py` checks that a single one-step change in one
channel of one pixel is found, with its place, and that a change in alpha alone isn't. It also
checks, on a scratch repository, that `prove`'s base build sees the base, and that the working
tree comes back byte for byte: after renames and new files, after a failed build or a write cut
off partway, and through `restore`, which keeps work redone since. A replaced file keeps its
permissions, and a damaged backup manifest is a plain error. When a new
view or state needs proving, add a case to `view_dump.cpp` that feeds it fixed data and saves
it.

## Release screenshots (ScopeShots)

The README's hero and the manual's screenshots come from `ScopeShots`, which
runs two real Scopes around a small built-in plugin and saves Scope's own
windows as PNGs. Re-render them for each release:

```powershell
cmake --build tools/render-harness/build --config Release --target ScopeShots
& tools\render-harness\build\ScopeShots_artefacts\Release\ScopeShots.exe shots --program mix.flac --guitar guitar.wav
```

The music stays out of the repository; without `--program` and `--guitar` it
plays generated material. The shots, the options and the timings are in
[tools/render-harness/README.md](../render-harness/README.md#scopeshots).

## Run automatically before every push

A tracked pre-push hook (`.githooks/pre-push`) runs both suites and blocks the
push if anything fails. Enable it once per clone:

```powershell
powershell -File tools/tests/install-hooks.ps1   # sets core.hooksPath -> .githooks
```

Bypass a single push with `git push --no-verify`. (Git's `core.hooksPath` is a
local setting, so each clone opts in once — `.git/hooks` itself isn't tracked.)

## Adding tests

Add a `test_*.cpp` under `tools/tests/`, list it in the relevant target in
`tools/render-harness/CMakeLists.txt`, and use the `inject*Block()` / `get*()`
seams (Post) or the `setTestCommand()` seam (Pre). Shared helpers (sample rate,
block size, bin/deg) are in `helpers.h`.

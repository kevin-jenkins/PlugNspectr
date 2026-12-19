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

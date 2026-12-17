# PlugNspectr unit tests

Deterministic [doctest](https://github.com/doctest/doctest) suites that validate
the measurement DSP against closed-form references — no DAW, no shared memory.
Three console executables, built from the same plugin sources that ship in
the VST3s:

| Target         | Covers |
|----------------|--------|
| `PnsTests`     | Post engines: Linear (mag/phase/group-delay/latency/coherence; selectable FFT size, narrow-bell and air-shelf accuracy to 20 kHz; two-curve L/R and M/S with crosstalk), Dynamics transfer, Attack/Release envelope, THD sweep, Harmonics (noise floor, coherent averaging, closed-form harmonic levels), L/R/Mid/Side derivation + RMS, the shared-memory ABI guard, and saved state (round trip, foreign data, newer versions). |
| `PnsTestsPre`  | Pre stimulus generators: sine tone, white noise, level ramp, level step, THD log sweep; Pre's saved state. |
| `PnsTestsUi`   | Saved state through the real Post editor: set up an editor, close it, save, load into a fresh processor, reopen, and check tab, tone, EQ settings and frozen curves come back. |

`PnsTests` and `PnsTestsPre` are **editor-free**: they compile only `PluginProcessor.cpp`
(`PNS_HEADLESS_TESTS` stubs out `createEditor`), so they need neither
`PluginEditor.cpp`, the Projucer-generated `BinaryData`, nor JUCE's GUI modules
beyond what `juce_audio_utils` pulls in.

## Run

```powershell
pwsh tools/tests/run-tests.ps1
```

The same script runs on macOS with PowerShell 7 (`pwsh`); pass `-JuceDir` for
your JUCE checkout, set `JUCE_DIR`, or tell the pre-push hook once per clone
with `git config pns.juceDir /path/to/JUCE` (a GUI git client doesn't read your
shell profile). CI runs it on `main` once per batch of merged PRs, by hand,
on Windows and on Apple Silicon (`macos-15`); it doesn't run per pull request.

Or manually (the targets live in the render-harness CMake project):

```powershell
cmake -S tools/render-harness -B tools/render-harness/build -DCMAKE_BUILD_TYPE=Release
cmake --build tools/render-harness/build --config Release --target PnsTests PnsTestsPre PnsTestsUi PnsTestsScope PnsTestsScopeUi
./tools/render-harness/build/PnsTests_artefacts/Release/PnsTests.exe
./tools/render-harness/build/PnsTestsPre_artefacts/Release/PnsTestsPre.exe
./tools/render-harness/build/PnsTestsUi_artefacts/Release/PnsTestsUi.exe
./tools/render-harness/build/PnsTestsScope_artefacts/Release/PnsTestsScope.exe
./tools/render-harness/build/PnsTestsScopeUi_artefacts/Release/PnsTestsScopeUi.exe
```

On macOS the binaries have no `.exe`.

Each exe returns a non-zero exit code on failure (doctest), so it gates CI.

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
seams (Post) or the `setTestCmdBlock()` seam (Pre). Shared helpers (sample rate,
block size, bin/deg) are in `helpers.h`.

> The legacy `linear` / `dyntest` / `envtest` / `thdtest` modes in the render
> harness (`tools/render-harness/Main.cpp`) print the same numbers but don't
> assert — these doctest cases supersede them for gating.

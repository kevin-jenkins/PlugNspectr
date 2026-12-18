# Test build and render harness

The CMake project that builds Biltroy Scope's test suites and its render
harness, beside the plugin build. The suites, what they cover and how to run
them are in [tools/tests/README.md](../tests/README.md).

```powershell
cmake -S tools/render-harness -B tools/render-harness/build -DJUCE_DIR="C:/Program Files/JUCE"
cmake --build tools/render-harness/build --config Release --target PnsTestsScope PnsTestsScopeUi RenderHarness ScopeShots
```

## RenderHarness

The end-to-end check with rendered audio. It drives Post's processor through
its test seam (no DAW, no live Pre), shows the result in Scope's window
(Scope's frame over the Post processor, `tools/tests/post_ui.h`), and writes PNG
frames or prints the measured numbers. Run it from any working folder: frames
are written to `./frames`.

| Mode | What it does |
|---|---|
| `linear`, `dyntest`, `envtest` | Print EQ curve, compression and attack/release numbers against closed-form references |
| `transport-test` | Arm Measure, stop the transport, check the test signal stops |
| `dynamics [frames] [grDb]` (default) | A swelling ~-42 dBFS signal with fixed gain reduction, as frames |
| `spectrum-render`, `stereo-render`, `osc-render`, `linear-render`, `linear-ms-render`, `linear-eq-render`, `transfer-render`, `envelope-render`, `dynamics-bypass`, `dynamics-switch` | Frames of one tab under a synthetic signal |
| `program-render <tab> <audio> <comp\|sat\|eq\|wide\|tone> <seconds> <start> <out.png>` | A real recording through a small built-in "plugin"; `<tab>` is `tone`, `dynamics`, `waveform`, `stereo`, `harmonics` or `null` |
| `distortion-render <out.png>` | One Distortion sweep through a saturator |

```powershell
& tools\render-harness\build\RenderHarness_artefacts\Release\RenderHarness.exe linear
```

## ScopeShots

The screenshots for the README and the manual. Unlike RenderHarness it runs
Scope as a host does: one Scope before a small built-in "plugin" and one after
it, each through its real `processBlock`, with a play head that says the
transport is running. The two take their roles by themselves, Pre plays the
test signals the Post window asks for, and every plot is what the engines
measured. The windows are Scope's own editors at their default size, in the
standard colors, driven by clicking their buttons. Its segment names are its
own, so it never meets a Scope a running host has open.

```powershell
& tools\render-harness\build\ScopeShots_artefacts\Release\ScopeShots.exe <out folder> [--program <file> [--program-start <s>]] [--guitar <file> [--guitar-start <s>]] [--quick] [shot ...]
```

With no shot names it renders them all, one PNG each: `tone`, `dynamics`,
`waveform`, `out-vs-in`, `stereo`, `null`, `harmonics`, `smpte`, `eq-curve`,
`stored-curves`, `measuring-amber`, `by-level`, `compression`,
`attack-release`, `distortion`, `pre-panel`, `about`, `compare-before`,
`compare-after`, `compare-after-unmatched` (Before / After, the last with
Match off), `social` (1200 x 630), and
`hero-tone`, `hero-dynamics`, `hero-null`, `hero-stereo` at 2x. A full run
plays about four minutes of audio in real time.

The music is not in the repository. `--program` is the mix most shots play
(40 s of it, from `--program-start`) and `--guitar` the guitar the Waveform
shots play (20 s). Leave either out and the shots play material generated
here: a band loop for the program, plucked strings for the guitar. The
release screenshots used a mix from 95 s in and a guitar from 20 s:

```powershell
& tools\render-harness\build\ScopeShots_artefacts\Release\ScopeShots.exe shots --program mix.flac --program-start 95 --guitar guitar.wav --guitar-start 20
```

`--quick` plays a tenth as long: the windows are right but the measurements
thin. The test run uses it as a smoke test (`social` and `pre-panel`, checked
for their size and that they aren't blank), so the program builds and runs
between releases.

The PlugNspectr 1.x Post standalone app went with the 1.x plugins
(kevin-jenkins/biltroy-bench-backlog#118).

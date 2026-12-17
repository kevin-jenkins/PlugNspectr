# Test build and render harness

The CMake project that builds Biltroy Scope's test suites and its render
harness, beside the plugin build. The suites, what they cover and how to run
them are in [tools/tests/README.md](../tests/README.md).

```powershell
cmake -S tools/render-harness -B tools/render-harness/build -DJUCE_DIR="C:/Program Files/JUCE"
cmake --build tools/render-harness/build --config Release --target PnsTestsScope PnsTestsScopeUi RenderHarness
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

The PlugNspectr 1.x Post standalone app went with the 1.x plugins
(kevin-jenkins/biltroy-bench-backlog#118).

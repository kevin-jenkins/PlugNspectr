# Biltroy Scope
### by Biltroy Audio

[![Latest release](https://img.shields.io/github/v/release/kevin-jenkins/biltroy-scope?sort=semver)](https://github.com/kevin-jenkins/biltroy-scope/releases/latest)
[![License: AGPL v3](https://img.shields.io/badge/license-AGPLv3-blue.svg)](LICENSE)
![Platform](https://img.shields.io/badge/platform-Windows%20%C2%B7%20macOS-lightgrey)
![Format](https://img.shields.io/badge/format-VST3%20%C2%B7%20AU%20%C2%B7%20AAX-9cf)

Biltroy Scope shows what a plugin, or a whole chain of them, does to your audio. Put one Scope
before the plugin and one after it, and Scope compares the two: frequency response and phase,
distortion and aliasing, compression curve and timing, stereo width and mono safety, and what
the plugin adds or takes away. It's free, open source (AGPLv3), and runs as VST3 and AAX on
Windows and VST3, AU and AAX on macOS.

**[Download Biltroy Scope](https://biltroyaudio.com/scope)** · [Manual](https://www.biltroyaudio.com/scope/manual) · [Release notes](https://github.com/kevin-jenkins/biltroy-scope/releases)

<img src="docs/screenshots/hero.png" width="900" alt="Biltroy Scope — the Stereo tab showing a widener on a mix: stereo width and mono safety by frequency, and the goniometer" />

## What it does

Scope is one plugin that you insert twice, on the same track or bus. Each copy takes a role from
its place in the chain:

| Role | Where | What it does |
|---|---|---|
| **Pre** | Before the plugin (or chain) you want to see | Passes your audio through, or plays a test signal when Post asks for one. |
| **Post** | After it | Compares what went in with what came out, and shows the results. |

Its ten tabs come in two kinds:

- **LISTEN** tabs read your own music as it plays: **Tone** (spectrum), **Dynamics** (level and
  gain reduction), **Waveform** (shape and clipping), **Stereo** (width and mono safety by
  frequency) and **Null** (what changed, as Post minus Pre).
- **TEST** tabs have Pre play a known signal through the plugin and measure its response:
  **Harmonics** (THD, THD+N, aliasing and IMD), **EQ Curve** (level and phase response),
  **Compression** (the static transfer curve), **Attack / Release** (the gain-reduction envelope)
  and **Distortion** (THD against frequency).

Because the test signals run through the real chain in your DAW, you measure the plugin exactly
as it's set up in your session.

## Download

Get the latest release from [biltroyaudio.com/scope](https://biltroyaudio.com/scope), or from this
repository's [releases page](https://github.com/kevin-jenkins/biltroy-scope/releases/latest), which
mirrors it.

- **Windows 10 or later, x64:** VST3 and AAX, as a signed installer
  (`BiltroyScope-<version>-Windows-x64-Setup.exe`) or a `.zip` to copy by hand.
- **macOS 11 or later, Apple Silicon and Intel:** VST3, AU and AAX, as a signed and notarized
  `.pkg` or `.zip`.
- **Hosts:** any VST3 host (developed and tested on Cubase 15 Pro), any AU host on macOS (such as
  Logic Pro), and Pro Tools through AAX. The macOS build passes
  [pluginval](https://github.com/Tracktion/pluginval) and Apple's `auval`, but hasn't yet been
  checked in every Mac DAW.
- **Sample rates:** 44.1 kHz to 192 kHz.

The [manual](https://www.biltroyaudio.com/scope/manual) covers installing, setting up the pair in
your host, and reading every tab. Scope replaces the PlugNspectr Pre and Post plugins; PlugNspectr
1.3.0 stays on the [releases page](https://github.com/kevin-jenkins/biltroy-scope/releases/tag/v1.3.0)
for projects that use it, and runs side by side with Scope.

## How it works

Pre copies the audio it sends into shared memory, and Post reads that copy beside its own input,
which is your plugin's output. Post can ask Pre to play a test signal through the same channel.
Both Scopes must be on the same track or bus.

- **Finding the roles.** On **Auto**, the two Scopes work out which runs first while audio plays.
  Each Scope's role switch can also set its role by hand, for hosts that don't show the order.
- **Lining up.** Many plugins delay the audio. Post measures that delay from the audio itself,
  to the sample, and lines Pre up with Post before it compares them.
- **One pair at a time.** Only one Scope pair runs in a project; any further Scope passes audio
  through untouched and says it isn't in use.
- **Setup guidance.** If Post hears no heartbeat from Pre within 500 ms, it shows what to check
  instead of a graph.
- **Update check.** Once a day, while a Scope window is open, Scope fetches a small version file
  from download.biltroyaudio.com to see whether a newer release is out. It sends no ID and
  nothing about your music; the [privacy page](https://www.biltroyaudio.com/privacy) lists what
  the request carries. **Don't check** in the About box turns it off.

[docs/measurements.md](docs/measurements.md) describes each tab's measurement in detail: the
stimulus, the FFT sizes and windows, the thresholds and what each readout means.

## Architecture

```mermaid
flowchart TB
    subgraph chain["Your track's inserts (DAW audio thread)"]
        direction LR
        pre["<b>Biltroy Scope</b><br/>Pre role<br/><i>your audio or a test signal</i>"]
        plug["<b>Your plugin</b><br/>or chain"]
        post["<b>Biltroy Scope</b><br/>Post role<br/><i>measurement engines</i>"]
        pre --> plug --> post
    end

    shm[("<b>Shared memory</b><br/>Pre's audio → Post<br/>Post's commands → Pre<br/><i>lock-free, never waits</i>")]
    role[("<b>Role segment</b><br/>who ran first?")]
    pre <--> shm
    shm <--> post
    pre <-.-> role
    role <-.-> post

    ui["<b>Scope window</b> (UI thread, 60 fps)<br/>Live: Tone · Dynamics · Waveform · Stereo · Null<br/>Measure: Harmonics · EQ Curve · Compression · Attack/Release · Distortion"]
    post ==> ui
```

- **One plugin, two roles.** You insert Biltroy Scope before and after the plugin you want to see. In each audio cycle the host runs the earlier insert first, so the two instances vote through a small role segment and lock as Pre and Post. You can also set the role by hand.
- **Pre** passes your audio through, or plays the test signal the Post side asks for. It copies what it sends into shared memory.
- **Post** reads Pre's copy beside its own input, lines the two up for the plugin's delay, and runs the measurement engines on the pair. Each engine (Tone, Dynamics, Harmonics, EQ Curve, Distortion and the others) lives in its own class.
- **Shared memory** carries audio from Pre to Post and commands from Post to Pre. It uses lock-free sequence locks and heartbeats, so the audio thread never allocates, locks or waits.
- **The window** belongs to the Post instance and redraws at 60 fps on the UI thread. It only draws results and forwards your clicks; the measuring happens in the engines. The Pre instance shows a small panel: linked or not, what it's sending, and its input level.

### Key technical details

| Detail | Value |
|---|---|
| Shared segment | `BiltroyScopeIPC` + `scope::kLayoutVersion` (PlugNspectr used `PlugNspectrIPC`, so 1.x and Scope pairs share a project) — one segment carrying audio (Pre→Post) + commands (Post→Pre) |
| IPC sync | Lock-free seqlocks + atomic heartbeats (wait-free audio thread); Win32 file mapping / POSIX `shm` |
| Plugin ID | `BScp` (manufacturer `Bilt`); PlugNspectr 1.x Pre / Post were `BNSP` / `BNSQ` |
| Spectrum FFT | 2048-point, Hann window (order 11) |
| EQ Curve FFT | 16,384-point by default, 32,768 or 65,536 selectable; 50 % overlap; 20 Hz to 20 kHz |
| Distortion | One exponential sine sweep (1, 2 or 4 s), 20 Hz to a quarter of the sample rate |
| Harmonics FFT | 32,768-point at 48 kHz (bins of 1.5 Hz or finer at any rate), 7-term Blackman-Harris, 16-frame coherent average, double precision |
| Latency measurement | PHAT cross-correlation of the Pre→Post impulse |
| Spectrum smoothing | Exponential moving average (0.6 / 0.85 / 0.95) |
| Target frame rate | 60 fps |
| Heartbeat timeout | 500 ms |
| Largest host buffer | 32,768 samples (analyzed in 4096-sample pieces) |
| Pre instances | One active Pre; extras go idle and pass audio through |
| Plugin delay | Measured from the audio and compensated on Dynamics, Waveform, Null, EQ Curve, Compression and Attack / Release |
| Settings file | `%APPDATA%\Biltroy Audio\Biltroy Scope.settings` (Windows), `~/Library/Application Support/Biltroy Audio/Biltroy Scope.settings` (macOS), `~/.config/Biltroy Audio/Biltroy Scope.settings` (Linux): your defaults, color choice and update check |

## Build from source

You need [JUCE](https://juce.com) 8 (CI builds with 8.0.12; used under its AGPLv3 option), CMake 3.22 or later, and
Visual Studio 2022 or later (C++ desktop development and the Windows 10/11 SDK) on Windows, or
Xcode 15 or later on macOS.

The top-level `CMakeLists.txt` builds Biltroy Scope for the current OS: VST3 and AAX everywhere,
and AU on macOS, where the binary is universal (arm64 and x86_64).

```bash
cmake -B build -DJUCE_DIR="/path/to/JUCE" -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
# -> build/BiltroyScope_artefacts/Release/{VST3,AAX,AU}/...
```

On Windows, the release build and its packaging use the same CMake project:

```powershell
powershell -File packaging/build-release.ps1 -JuceDir C:\path\to\JUCE
powershell -File packaging/make-release.ps1 -Version 2.0.2
powershell -File packaging/make-installer.ps1 -Version 2.0.2
```

`build-release.ps1` builds the VST3 (and the AAX with `-Aax`) into `build-release/`.
`make-release.ps1` checks the bundle's version and VST3 class ID and makes the release zip, and
`make-installer.ps1` makes the installer from the same bundle with
[Inno Setup 6](https://jrsoftware.org/isinfo.php). On
macOS, `packaging/make-release-macos.sh` does the same for the zip and `.pkg`. The AAX builds
unsigned, so only Pro Tools Developer loads a local build; [docs/aax-signing.md](docs/aax-signing.md)
explains how release builds are signed. [docs/releasing.md](docs/releasing.md) covers the release
workflows.

## Tests

`tools/tests/` holds [doctest](https://github.com/doctest/doctest) suites that check the
measurement DSP against closed-form references, and Scope's window and views through a real
editor. `tools/render-harness/` is the CMake project that builds them, along with
**RenderHarness**, which drives Post's processor end to end with rendered audio (see
[tools/render-harness/README.md](tools/render-harness/README.md)). To build and run the suites:

```powershell
powershell -File tools/tests/run-tests.ps1 -JuceDir C:\path\to\JUCE
```

On macOS, run the same script with PowerShell 7 (`brew install powershell`):
`pwsh tools/tests/run-tests.ps1 -JuceDir /path/to/JUCE`. A tracked pre-push hook runs the suites
before every push; enable it once per clone with
`powershell -File tools/tests/install-hooks.ps1`. [tools/tests/README.md](tools/tests/README.md)
has the details.

## Contributing

Bug reports, questions and pull requests are welcome. [CONTRIBUTING.md](CONTRIBUTING.md) explains
how to build, test and send a change, and what a pull request is held to. Please follow the
[Code of Conduct](CODE_OF_CONDUCT.md), and report security problems privately as
[SECURITY.md](SECURITY.md) describes.

Next on the list is a linear-versus-minimum-phase readout for EQ Curve.

Each release's changes are in its [release notes](https://github.com/kevin-jenkins/biltroy-scope/releases)
(also in [docs/release-notes/](docs/release-notes/)).

## License

Biltroy Scope is free software: you can redistribute it and/or modify it under the terms of the
**GNU Affero General Public License v3.0** as published by the Free Software Foundation. See
[LICENSE](LICENSE) for the full text.

Biltroy Scope is built with the [JUCE](https://juce.com) framework, whose modules are used here
under their **AGPLv3** open-source option, which is why this project is AGPLv3 rather than GPLv3.
JUCE is © Raw Material Software Limited.

© 2026 Biltroy Audio

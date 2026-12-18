# Contributing to Biltroy Scope

Thanks for your interest in Biltroy Scope. Bug reports, questions about a measurement and pull
requests are all welcome. This page covers how to build Scope, how to run its tests, and what
a pull request is held to.

By taking part you agree to follow the [Code of Conduct](CODE_OF_CONDUCT.md). To report a
security problem, follow [SECURITY.md](SECURITY.md) instead of opening a public issue.

## Reporting a bug or asking for a feature

Open an [issue](https://github.com/kevin-jenkins/biltroy-scope/issues/new/choose) and pick the
bug report, feature request or question form. For a bug, the host and its version, your OS, Scope's
version and the plugin format matter most: Scope's behavior depends on how the host runs the
two Scopes, so a report without them is hard to reproduce. Scope's version is in its About box
(the **ⓘ** at the top right).

For how to use Scope, see the [manual](https://www.biltroyaudio.com/scope/manual).

## Building

You need [JUCE](https://juce.com) 8 (CI builds with 8.0.12), CMake 3.22 or later on your `PATH`,
and a C++17 compiler: Visual Studio 2022 or later on Windows, Xcode 15 or later on macOS. On
Windows, a Developer PowerShell for Visual Studio puts its CMake on the `PATH`.

The CMake build works on both platforms and builds VST3 and AAX, plus AU on macOS:

```bash
cmake -B build -DJUCE_DIR="/path/to/JUCE" -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
# -> build/BiltroyScope_artefacts/Release/{VST3,AAX,AU}/...
```

On Windows, `packaging/build-release.ps1` runs the same build the way a release does
(VST3, x64, Release, into `build-release/`; add `-Aax` for the AAX):

```powershell
powershell -File packaging/build-release.ps1 -JuceDir C:\path\to\JUCE
```

The AAX builds unsigned, so only Pro Tools Developer loads a local build. See the
[README](README.md#building-from-source) for more.

## Running the tests

The unit suites are [doctest](https://github.com/doctest/doctest) executables in `tools/tests/`,
built by the CMake project in `tools/render-harness/`. One script configures, builds and runs
them:

```powershell
powershell -File tools/tests/run-tests.ps1 -JuceDir C:\path\to\JUCE
```

On macOS, run the same script with PowerShell 7 (`brew install powershell`):
`pwsh tools/tests/run-tests.ps1 -JuceDir /path/to/JUCE`.

CI doesn't run on pull requests, so please run the suites before you push. The repository has
a pre-push hook that runs them for you. Enable it once per clone, and tell it where JUCE is:

```powershell
powershell -File tools/tests/install-hooks.ps1
git config pns.juceDir C:/path/to/JUCE
```

[tools/tests/README.md](tools/tests/README.md) explains the suites, how to run one by hand, and
how to add a test.

## Pull requests

Open an issue first for anything bigger than a small fix, so we can agree on the approach
before you spend time on it. Then:

1. Branch from `main` and keep the pull request to one change.
2. Add tests (see below) and run the suites.
3. Open the pull request and fill in the template: what changed, why, and how you tested it.

Every pull request is reviewed before it merges, against the rules below. Merged changes are
squashed into one commit on `main`.

### What a pull request is held to

Scope measures audio for people who trust its numbers, so the code is held to a few rules.

- **Small functions.** Each function does one job and fits on a screen (about 50 lines). A
  function that runs several stages in a row becomes one function per stage.
- **One job per class and file.** Each measurement engine (Linear, Dynamics, Harmonics, THD,
  Null, the sweep) has its own class and file, apart from the processor that feeds it audio,
  the shared memory between the two Scopes, and the saved state.
- **Keep the layers apart.** Measurement code doesn't know about the window, shared memory or
  saved state. Window code draws and passes on clicks; it does no measuring. The audio thread
  never allocates memory, takes a lock or waits for the window.
- **Typed data.** Use structs, enums and classes with named fields. `juce::var`, `ValueTree`
  properties and raw shared-memory bytes appear only where data is saved or crosses between the
  two Scopes.
- **Pass dependencies in.** An engine takes its input and settings through a narrow interface,
  so it can be tested on its own. No new globals or singletons beyond what JUCE needs.
- **Name every constant once.** Thresholds, frequencies, IDs and version numbers are defined in
  one place with a name, not repeated as bare numbers or strings.
- **Plain code.** Prefer RAII, value types, `std::` algorithms and JUCE's own classes. Don't
  add an abstraction until a second use or a test needs it.
- **Follow the patterns already here.** A new tab, engine, control or test copies the shape of
  the nearest existing one.
- **Leave it better.** If you change code that breaks these rules, split it up in a separate
  pull request first. That commit must change no numbers: every suite passes unchanged.

### Tests

Every change comes with tests at each level it touches:

- **Unit:** each new measurement, generator or rule, checked against a closed-form reference,
  with its edge cases (sample rates, block sizes, silence, clipping) and error paths. Use the
  test seams rather than a DAW: the `inject*Block()` functions feed audio to the Scope after the
  plugin, and `setTestCommand()` sends a test-signal command to the Scope before it.
- **UI:** a tab or control is tested through the real editor in `PnsTestsScopeUi`: what it
  shows, how it responds, and that its settings survive saving and reopening.
- **Integration:** where parts meet, such as the two Scopes talking over shared memory, saved state across
  versions, and the processor run end to end on rendered audio.

A test must fail without your change. For a bug fix, write the failing test first. A refactor
or a docs change adds no tests, but the existing suites must still pass.

If something can only be checked by hand (a particular host's behavior, a listening test), say
so in the pull request and why it can't be automated.

### Text and style

- User-facing text (the plugin's UI, the README, the manual) is in American English: color,
  analyze, behavior.
- Write commit messages that say what changed and why.

## License

Biltroy Scope is licensed under the [GNU Affero General Public License v3.0](LICENSE).

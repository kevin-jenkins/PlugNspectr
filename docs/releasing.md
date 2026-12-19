# Releasing Biltroy Scope

How a release is built, checked and published from this repository. For building Scope yourself,
see [Build from source](../README.md#build-from-source).

## The batch check

CI doesn't run on every pull request. Each change is tested locally (the pre-push hook runs both
suites and builds RenderHarness) before it merges into `main`. After a batch of merges, the full
check runs once on `main`, by hand:

```bash
gh workflow run "Unit tests" --ref main          # Windows suites and the release build
gh workflow run "macOS unit tests" --ref main    # Apple Silicon
```

A failure is fixed on `main` before the next batch. Rebase a pull request on `main` and let the
pre-push hook run before merging it, so what merges is what was tested. Releases are tagged only from a `main` commit
whose batch check passed: the release workflows fail on a tag unless both `Unit tests` and
`macOS unit tests` succeeded on `main` at that exact commit (`packaging/require-batch-pass.sh`).

## Version and tag

Release tags can't be moved or deleted, so bump `project(... VERSION ...)` in `CMakeLists.txt`
and merge that before you push the tag `v<version>`. The release workflows fail at once on a tag
that doesn't match.

## macOS

The **macOS release** workflow (`.github/workflows/macos.yml`) runs on a version tag or by hand
(`gh workflow run "macOS release" -f version=<version>`). It builds universal (arm64 and x86_64)
VST3 and AU in Release, then runs `packaging/make-release-macos.sh`, the macOS twin of
`make-release.ps1`. The script checks each bundle's version, that it is universal, its VST3 class
ID and its AU codes, and makes `BiltroyScope-<version>-macOS.zip` and `.pkg`. The workflow then
installs the `.pkg` on the runner, checks that the plugin landed in
`/Library/Audio/Plug-Ins/{VST3,Components}`, and validates the installed AU with `auval -v` and
the VST3 and AU with [pluginval](https://github.com/Tracktion/pluginval) at strictness 7. The zip
and `.pkg` are the run's artifact, kept 90 days. They hold no AAX (see below).

Signing needs six Actions secrets: `MACOS_CERT_APP_P12`, `MACOS_CERT_INSTALLER_P12`,
`MACOS_CERT_PASSWORD`, `MACOS_NOTARY_KEY`, `MACOS_NOTARY_KEY_ID` and `MACOS_NOTARY_ISSUER` (see
`packaging/macos/import_signing.sh`). With them, each bundle is signed with a Developer ID
Application certificate (hardened runtime, timestamp), the `.pkg` with a Developer ID Installer
certificate, and the `.pkg` is notarized and stapled.

- Keep the secrets in the `macos-release` environment (Settings → Environments), with deployment
  rules for the branch `main` and the tag pattern `v*`. Don't keep repository-level copies: a
  dispatch from another branch runs that branch's copy of the workflow, which could read them.
  Only `main` and tags sign.
- Without the secrets the artifacts are unsigned and the run warns. Once the secrets are in, set
  the repository variable `MACOS_REQUIRE_SIGNING` to `1`, so a run without them fails.

The plugin supports macOS 11 and later (`CMAKE_OSX_DEPLOYMENT_TARGET`), and the script checks
every binary against it.

## Windows

The **Windows release** workflow (`.github/workflows/windows.yml`) runs on the same version tag,
or by hand (`gh workflow run "Windows release"`): dispatch it on `main` before tagging. It runs
`packaging/build-release.ps1` and `packaging/make-release.ps1`, so every source file CI compiles
is in the release too, and runs pluginval at strictness 7 on the VST3. Its artifact is
`BiltroyScope-<version>-Windows-x64.zip`. The batch check runs both scripts as well, so a source
file the plugin target misses fails it.

The main Windows download is an installer, `BiltroyScope-<version>-Windows-x64-Setup.exe`, made by
`packaging/make-installer.ps1` with Inno Setup 6 (`packaging/installer.iss`); the zip stays beside
it for copying by hand. The installer runs as administrator and installs for all users: the VST3
in `C:\Program Files\Common Files\VST3`, and the AAX in
`C:\Program Files\Common Files\Avid\Audio\Plug-Ins`, Avid's folder, whether or not Pro Tools is
installed yet. Each format is a component, both ticked on a first install; an upgrade keeps the
choice. It installs over a copy put there by hand from a zip, and removes files an older build
left in the bundles. A DAW holding the plugin stops it before anything changes. Its uninstaller
removes both bundles; a DAW holding either stops it too. Apps shows it as Biltroy Scope, by Biltroy Audio LLC, at its version.

The published installer is signed, and so is its uninstaller, in two compiles:
`make-installer.ps1 -SignedUninstallerDir <folder>` stops with exit 8 once Inno Setup has written
the unsigned uninstaller there; sign that file in place and run the same command again.
`-RequireSigned` refuses a VST3 that isn't signed yet. `packaging/installer_test.ps1` installs,
upgrades and uninstalls a setup for real and checks each step; it puts back a Scope already
installed on the machine. `packaging/test_installer.py` checks the script and the installer
without installing anything, and runs with the other suites. The batch check (`Unit tests`) runs
`packaging/installer-rehearsal.ps1`: the signed release's installer steps end to end, with a
throwaway certificate in place of the release's signing service. The `Windows release` workflow
makes the unsigned installer and runs `installer_test.ps1` on it, and uploads only the zip.

## AAX

Neither release workflow's artifact holds the AAX: the Windows workflow doesn't build it, and the
macOS one compiles it unsigned (so a source file the AAX target misses fails there) but packages
without it. The packages that are published, with a signed AAX, are made with the signing scripts
(`make-release.ps1 -Aax <signed bundle> -RequireAax`, and `make-release-macos.sh` with
`AAX_BUNDLE` and `REQUIRE_AAX=1`) and attached to the GitHub release draft. The AAX is signed with
PACE's wraptool and the platform's signature in one run; [aax-signing.md](aax-signing.md) explains how
release builds are signed and lists the scripts and their settings.

## Downloads

When a release is published, the **Publish downloads** workflow
(`.github/workflows/publish-downloads.yml`) copies its files to download.biltroyaudio.com and
updates the feed Scope's update check reads (`packaging/scope_feed.py`). From 2.0.2 the feed's
`windows-x64` file, the site's Windows button, is the installer, and `windows-x64-zip` is the zip;
before, `windows-x64` is the zip. The GitHub release gets a `SHA256SUMS` file too, and it is where
the site's Windows downloads come from: browsers block the Windows zip from
download.biltroyaudio.com, so the site sends both Windows files from the release, and the feed's
`url` for each names the release asset. The macOS files come from download.biltroyaudio.com.

A released file is never overwritten, with one exception: a Windows zip whose binaries were
Authenticode-signed after it was released. Once the release's copy has been replaced, run the
workflow with `replace` naming that zip, straight away: Windows downloads come from the release,
so from the moment its copy changes until the run finishes, the feed's checksum for it is the old
one.

```
gh workflow run publish-downloads.yml --ref main -f version=2.0.1 -f replace=BiltroyScope-2.0.1-Windows-x64.zip
```

Before writing anything, the workflow checks two things. Every other file must already match
what is on the download site. The new zip must be the old one with only signatures added
(`packaging/signed_only.py`). If both hold, it copies the zip, `SHA256SUMS` and the feed over the
old ones. A replaced file isn't served as immutable, so caches ask for it again. If a replace
stops partway, run it again with the same `replace`: it finishes the files the first run didn't.

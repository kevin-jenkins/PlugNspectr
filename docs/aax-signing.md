# Signing the AAX build (Windows and macOS)

Pro Tools loads only AAX plugins. Retail Pro Tools loads only AAX plugins signed with
PACE's tools; Pro Tools Developer loads unsigned ones. Biltroy Scope builds an AAX on
Windows and macOS (`CMakeLists.txt`, from JUCE's bundled AAX SDK). A release signs it with
PACE's signature and the platform's own in **one** wraptool run:

- **PACE's**, from the iLok, as Biltroy Audio LLC. The wrap configuration is "Biltroy
  Scope AAX", `7F4DDF80-F9DB-11F1-B210-00505692C25A`, Signing Only, so nobody needs an iLok
  or a license to run the plugin.
- **Windows**: Authenticode through Azure Artifact Signing, timestamped by Microsoft.
- **macOS**: the Developer ID Application certificate (hardened runtime, secure
  timestamp), then Apple's notarization, stapled.

Nothing codesigns or Authenticode-signs the AAX after wraptool. That would replace the
signature wraptool wrapped, and Pro Tools would refuse the plugin. The packaging scripts
copy the AAX as given and check that it is unchanged:

- Windows: the Authenticode signature, and the DLL's bytes inside the zip.
- macOS: the CDHash inside the `.pkg`.

| Script | What it does |
|---|---|
| `packaging/build-release.ps1 -Aax` | Builds the Windows VST3 and AAX (it installs nothing), and writes `<bundle>.built-from` ("&lt;commit&gt; clean" or "dirty") |
| `packaging/aax/sign-aax.ps1` | Windows: signs a copy of that build into `build-release\signed\`. It first checks that the build is this commit's, from a clean tree, at the project's version, and unsigned |
| `packaging/aax/sign_aax.sh` | macOS: builds the universal AAX (arm64 and x86_64) from the checkout, then signs, notarizes and staples it into `dist/aax/` |
| `packaging/make-release.ps1 -Aax <bundle> -RequireAax` | Puts the signed AAX in the Windows zip |
| `AAX_BUNDLE=<bundle> REQUIRE_AAX=1 packaging/make-release-macos.sh` | Puts the signed AAX in the macOS zip and `.pkg`. The team ID is `SIGN_PLUGIN`'s, or `EXPECTED_TEAM_ID` |

The AAX installs in the standard AAX folders; Pro Tools looks nowhere else.

- **Windows:** `C:\Program Files\Common Files\Avid\Audio\Plug-Ins\Biltroy Scope.aaxplugin`
- **macOS:** `/Library/Application Support/Avid/Audio/Plug-Ins/Biltroy Scope.aaxplugin`. The `.pkg`'s component is `com.biltroyaudio.biltroyscope.aax`.

The Windows test workflow (`build-release.ps1 -Aax`) and the macOS release build compile the
AAX unsigned, so a source file the AAX target misses fails there. The release workflows
package without it. Only the steps below put a signed AAX in a package.

## One-time setup on the signing machine

- PACE's AAX Code Signing Tools 6 (wraptool), with the account's password stored once by
  `wraptool sync`, which also syncs Scope's wrap configuration.
- The iLok, holding the PACE licenses and the signing certificate (iLok License Manager >
  the iLok > Synchronize).
- **Windows:**
  - the Azure CLI, signed in (`az login`) as a user with "Artifact Signing Certificate
    Profile Signer" on the certificate profile;
  - Microsoft's Artifact Signing client (its dlib);
  - `signtool.exe` from the Windows SDK;
  - Visual Studio's C++ tools and CMake.
- **macOS:**
  - Xcode's command line tools;
  - `cmake` and `ninja` (brew);
  - the Developer ID Application `.p12`;
  - an App Store Connect API key (`.p8`) for notarization.

The scripts have no defaults for the signing settings. Give each one as a parameter or an
environment variable:

| Setting | Windows (`sign-aax.ps1`) | macOS (`sign_aax.sh`) |
|---|---|---|
| PACE account | `-Account` or `PACE_ACCOUNT` | `PACE_ACCOUNT` |
| Artifact Signing endpoint, account and certificate profile | `-SigningEndpoint`, `-SigningAccount`, `-SigningProfile`, or `SIGNING_ENDPOINT`, `SIGNING_ACCOUNT`, `SIGNING_PROFILE` | |
| The certificate's subject, as Windows shows the signer | `-WindowsSigner` or `SIGNING_SUBJECT` | |
| Developer ID and notary key | | `--p12`, `--notary-key`, `--key-id`, `--issuer` |

A missing setting stops the script before it builds or signs anything. So does a wrap
configuration that is not Scope's.

## Windows

In a clean checkout of the release's commit, with the iLok plugged in:

    powershell -File packaging\build-release.ps1 -Aax
    powershell -File packaging\aax\sign-aax.ps1
    powershell -File packaging\make-release.ps1 -Version <version> -OutDir dist -Aax "build-release\signed\Biltroy Scope.aaxplugin" -RequireAax

A build that is not this commit's, or not clean, signs only with `-AllowStale`, into
`build-release\signed-trial\`, which `make-release.ps1` refuses.

`sign-aax.ps1` ends with `Signed: ...\build-release\signed\Biltroy Scope.aaxplugin`. Its
output shows:

- PACE "Biltroy Audio LLC", verified by `wraptool verify`;
- the Authenticode signature valid and timestamped.

`make-release.ps1` writes `dist\BiltroyScope-<version>-Windows-x64.zip`, with the VST3,
the AAX and INSTALL.txt.

## macOS

In a clean checkout of the release's commit, with JUCE 8.0.12 at `JUCE/` and the iLok
plugged in:

    git clone -q --depth 1 --branch 8.0.12 https://github.com/juce-framework/JUCE.git JUCE
    PACE_ACCOUNT=<account> packaging/aax/sign_aax.sh --p12 <Developer ID Application .p12> \
        --notary-key <AuthKey_XXXXXXXXXX.p8> --key-id <XXXXXXXXXX> --issuer <issuer uuid>

It asks for the `.p12`'s password in macOS's own dialog. It ends with
`Signed: dist/aax/Biltroy Scope.aaxplugin`, notarized and stapled.

Then build the release package with it, as the macOS release workflow does, adding the AAX:

    cmake -B build -DJUCE_DIR="$PWD/JUCE" -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release --parallel "$(sysctl -n hw.ncpu)"
    AAX_BUNDLE="$PWD/dist/aax/Biltroy Scope.aaxplugin" REQUIRE_AAX=1 \
        SIGN_PLUGIN="Developer ID Application: ..." SIGN_PKG="Developer ID Installer: ..." \
        packaging/make-release-macos.sh <version> dist build
    NOTARY_KEY=... NOTARY_KEY_ID=... NOTARY_ISSUER=... packaging/macos/notarize.sh dist/BiltroyScope-<version>-macOS.pkg

## Avid's validator

### Windows (the unsigned build)

From the validator's `DigiShell\DTT` folder:

    ..\ruby_dist\bin\ruby.exe sources\bin\runsuite.rb --script ValidatorRunAllTests -a "pi_path=<folder holding Biltroy Scope.aaxplugin>" -a "out_path=<results folder>" -a result_format=json

Run with validator 2024.6.

**Pass:**
- describe validation;
- load/unload;
- the page-table automation list;
- the parameter tests and traversals;
- the AudioSuite and S6 information.

**Fail, because of the validator package, not the plugin:**
- `info.productids`, `info.support.general` and `test.data_model` stop with "Could NOT find
  specified bundle: Trim.aaxplugin" or "LoadUnloadFail.aaxplugin". These are Avid's sample
  plugins, which the package lacks.
- `test.page_table.load` stops with "Failed to load page tables library". JUCE ships no
  control-surface page tables.

**Cancelled:** `test.cycle_counts`, which applies only to AAX DSP (HDX).

**Warnings:**
- the category is None (Pro Tools has no analyzer category);
- JUCE's algorithm context has gaps between fields.

### macOS

Use the validator's macOS arm64 package. First run
`xattr -dr com.apple.quarantine <validator folder>`, then, from its `DigiShell/DTT` folder:

    ../ruby_dist/bin/ruby sources/bin/runsuite.rb --script ValidatorRunAllTests -a "pi_path=<folder holding Biltroy Scope.aaxplugin>" -a "out_path=<results folder>" -a result_format=json

## Checking it in Pro Tools

Check it unsigned in Pro Tools Developer, and signed in retail Pro Tools, on both
platforms. Insert Scope before and after a plugin on one track, then check that:

- each instance takes its role from the order (Pre first, Post after);
- the manual role override and a saved session restore as they do in VST3 and AU;
- the two instances find each other;
- Scope measures the plugin end to end.

Known in Pro Tools: JUCE's AAX wrapper reports no host time, so while the transport is
stopped two Scopes have no clock to compare and stay undecided. They take their roles at
the first Play and keep them after Stop. The manual role override works at any time.

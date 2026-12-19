# Signing the AAX build

Pro Tools loads only AAX plugins, and retail Pro Tools loads only AAX plugins signed with
PACE's tools. Pro Tools Developer loads unsigned ones. Biltroy Scope builds an AAX on
Windows and macOS (`CMakeLists.txt`, from JUCE's bundled AAX SDK), and a build from source
is unsigned, so it loads in Pro Tools Developer only.

Release builds are signed. One wraptool run adds PACE's signature, as Biltroy Audio LLC, and
the platform's own: Authenticode on Windows, and Developer ID with Apple's notarization on
macOS. The signature is "Signing Only", so nobody needs an iLok or a license to run the
plugin. Signing needs Biltroy Audio's iLok and accounts, so only a release does it.

Nothing signs the AAX again after wraptool: that would replace the signature wraptool
wrapped, and Pro Tools would refuse the plugin. The packaging scripts copy the AAX as given
and check that it is unchanged: on Windows its Authenticode signature and the DLL's bytes
inside the zip, on macOS its CDHash inside the `.pkg`.

| Script | What it does |
|---|---|
| `packaging/build-release.ps1 -Aax` | Builds the Windows VST3 and AAX (it installs nothing), and writes `<bundle>.built-from` ("&lt;commit&gt; clean" or "dirty") |
| `packaging/aax/sign-aax.ps1` | Windows: signs a copy of that build into `build-release\signed\`. It first checks that the build is this commit's, from a clean tree, at the project's version, and unsigned |
| `packaging/aax/sign_aax.sh` | macOS: builds the universal AAX (arm64 and x86_64) from the checkout, then signs, notarizes and staples it into `dist/aax/` |
| `packaging/make-release.ps1 -Aax <bundle> -RequireAax` | Puts the signed AAX in the Windows zip |
| `packaging/make-installer.ps1 -Aax <bundle> -RequireAax` | Puts the signed AAX in the Windows installer |
| `AAX_BUNDLE=<bundle> REQUIRE_AAX=1 packaging/make-release-macos.sh` | Puts the signed AAX in the macOS zip and `.pkg`. The team ID is `SIGN_PLUGIN`'s, or `EXPECTED_TEAM_ID` |

The signing scripts have no defaults for the signing accounts. Each account setting is a
parameter or an environment variable, and a missing one stops the script before it builds or
signs anything:

| Setting | Windows (`sign-aax.ps1`) | macOS (`sign_aax.sh`) |
|---|---|---|
| PACE account | `-Account` or `PACE_ACCOUNT` | `PACE_ACCOUNT` |
| Artifact Signing endpoint, account and certificate profile | `-SigningEndpoint`, `-SigningAccount`, `-SigningProfile`, or `SIGNING_ENDPOINT`, `SIGNING_ACCOUNT`, `SIGNING_PROFILE` | |
| The certificate's subject, as Windows shows the signer | `-WindowsSigner` or `SIGNING_SUBJECT` | |
| Developer ID and notary key | | `--p12`, `--notary-key`, `--key-id`, `--issuer` |

Two settings have defaults, which a fork signing under its own PACE account overrides:

| Setting | Windows (`sign-aax.ps1`) | macOS (`sign_aax.sh`) | Default |
|---|---|---|---|
| PACE wrap configuration (a GUID, not a secret: signing needs the iLok and the account) | `-WrapConfig` | `WRAP_CONFIG` | Biltroy Scope's |
| The signer `wraptool verify` must show | `-Publisher` | `PUBLISHER` | `Biltroy Audio LLC` |

Each script's header comment describes its other options: signing another build, a trial run
from an uncommitted tree (which the packaging scripts refuse), and running without anyone at
the Mac.

The AAX installs in the standard AAX folders; Pro Tools looks nowhere else.

- **Windows:** `C:\Program Files\Common Files\Avid\Audio\Plug-Ins\Biltroy Scope.aaxplugin`
- **macOS:** `/Library/Application Support/Avid/Audio/Plug-Ins/Biltroy Scope.aaxplugin`. The
  `.pkg`'s component is `com.biltroyaudio.biltroyscope.aax`.

The Windows test workflow (`build-release.ps1 -Aax`) and the macOS release build compile the
AAX unsigned, so a source file the AAX target misses fails there.

In Pro Tools, JUCE's AAX wrapper reports no host time, so while the transport is stopped two
Scopes have no clock to compare and stay undecided. They take their roles at the first Play
and keep them after Stop. The manual role override works at any time.

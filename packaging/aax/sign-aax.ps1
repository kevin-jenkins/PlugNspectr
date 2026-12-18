# Sign Biltroy Scope's Windows AAX build for Pro Tools: PACE's signature and the Windows
# (Authenticode) signature, in one wraptool run.
#
#   powershell -File packaging\build-release.ps1 -Aax    # the build, and its .built-from record
#   powershell -File packaging\aax\sign-aax.ps1           # a signed copy in build-release\signed\
#   ... sign-aax.ps1 -AllowStale                          # a trial: into build-release\signed-trial\
#   ... sign-aax.ps1 -Plugin <x.aaxplugin>                # signs a copy of another build
#   ... sign-aax.ps1 -Plugin <x> -InPlace                 # replaces that bundle with its signed copy
#
# The signing happens on a staging copy; the destination is replaced only after both
# signatures verify, so a failed run leaves the destination as it was. A build older than
# the checkout's last commit is refused (-AllowStale signs it anyway), and so is an input
# that already carries either signature.
#
# Retail Pro Tools loads only PACE-signed AAX plugins (Pro Tools Developer loads unsigned ones,
# which is why the build itself needs none of this). The signature is "Signing Only": nobody
# needs an iLok or a license to RUN the plug-in; only signing needs one.
#
# NEEDS, ON THIS MACHINE (docs/aax-signing.md lists the signing settings):
#   - Scope's wrap configuration synced to wraptool (`wraptool sync`);
#   - the iLok USB with the PACE Tools / Eden Tools / PACE Central Access licenses and the
#     signing certificate (iLok License Manager > the iLok > Synchronize puts it there);
#   - PACE's AAX Code Signing Tools 6 (wraptool), with the account password stored once;
#   - the Azure CLI signed in (`az login`) as a user with "Artifact Signing Certificate Profile
#     Signer" on the certificate profile, and Microsoft's Artifact Signing client (its dlib);
#   - signtool.exe from the Windows SDK.
#
# WHY A STAND-IN FOR SIGNTOOL. On Windows wraptool makes the Authenticode signature itself by
# running `signtool sign /sha1 <thumbprint> /t <timestamp url> "<file>"`, and it refuses to
# sign at all without a certificate thumbprint (--signid) or a .pfx (--keyfile). Azure
# Artifact Signing has neither: Microsoft holds the certificate and issues it per signing. So
# wraptool gets a placeholder thumbprint and, as its signtool, a small .cmd written here that
# keeps only the file (the last argument) and signs it through Azure, timestamped by
# Microsoft. wraptool tries four timestamp servers in turn when its signtool fails; the
# stand-in ignores the URL, so a failure is a real Azure failure, and --timestampretry stops
# wraptool repeating it for ten minutes.
#
# OTHER WRAPTOOL FACTS this relies on (wraptool 6.0.2):
#   - `sign` works in place only: --out must equal --in, so a copy is made first.
#   - It needs PACE_FUSION_HOME, which its installer sets machine-wide; a shell opened before
#     the install lacks it, so it is read from the machine environment here.
#   - `verify` on Windows wants the DLL inside the bundle, not the bundle folder.
[CmdletBinding()]
param(
    [string]$Plugin = "",
    [string]$OutDir = "",
    [switch]$InPlace,
    [switch]$AllowStale,
    # PACE Central > CONFIGURE > Wrap Configuration "Biltroy Scope AAX" (Signing Only).
    # Not a secret: it names the configuration; the iLok and its account sign. Never another
    # product's: that would sign Scope as that product. Upper-case hex, as PACE Central shows it.
    [string]$WrapConfig = "7F4DDF80-F9DB-11F1-B210-00505692C25A",
    # The signing settings have no defaults: each comes from its parameter or, failing that,
    # its environment variable (in brackets), and a missing one stops the run before anything.
    [string]$Account = $env:PACE_ACCOUNT,                # PACE account name    (PACE_ACCOUNT)
    [string]$SigningEndpoint = $env:SIGNING_ENDPOINT,    # Azure Artifact Signing (SIGNING_ENDPOINT,
    [string]$SigningAccount = $env:SIGNING_ACCOUNT,      #   SIGNING_ACCOUNT,
    [string]$SigningProfile = $env:SIGNING_PROFILE,      #   SIGNING_PROFILE)
    [string]$Publisher = "Biltroy Audio LLC",            # PACE's signer, as wraptool verify shows it
    # The certificate profile's validated identity, as Windows shows the signer (SIGNING_SUBJECT).
    [string]$WindowsSigner = $env:SIGNING_SUBJECT
)
# Not "Stop": Windows PowerShell turns a native tool's stderr into errors under it, and az,
# wraptool and signtool all write there on success. Every step checks its own result.
$ErrorActionPreference = "Continue"
$PSDefaultParameterValues = @{ "Copy-Item:ErrorAction" = "Stop"; "New-Item:ErrorAction" = "Stop";
                               "Remove-Item:ErrorAction" = "Stop"; "Set-Content:ErrorAction" = "Stop" }
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
# What the AAX is built from: a change here since the build means the build is not this commit's.
$sources = @("BiltroyScope", "PlugNspectrPre", "PlugNspectrPost", "theme", "CMakeLists.txt")

function Fail([string]$why) { Write-Host "sign-aax: $why" -ForegroundColor Red; exit 1 }

# Scope's own wrap configuration, or nothing: an empty or malformed GUID stops here.
if ($WrapConfig -cnotmatch '^[0-9A-F]{8}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{12}$') {
    Fail "-WrapConfig '$WrapConfig' is not a wrap configuration GUID (Biltroy Scope AAX's: 7F4DDF80-F9DB-11F1-B210-00505692C25A)."
}
# A wrap configuration known not to be Scope's (one that may be synced on the same machine),
# compared by its SHA-256 (an identifier, not a secret: signing needs the PACE account).
$wcHash = -join ([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::ASCII.GetBytes($WrapConfig.ToUpperInvariant())) | ForEach-Object { $_.ToString("x2") })
if ($wcHash -eq "7fa2217bc4bb1d0969a55945a407000918ee5bc97b0c85c6966c482b51a7347d") { Fail "-WrapConfig is another product's, not Biltroy Scope's." }
$missing = @()
foreach ($s in @(@("Account", "PACE_ACCOUNT"), @("SigningEndpoint", "SIGNING_ENDPOINT"), @("SigningAccount", "SIGNING_ACCOUNT"),
                 @("SigningProfile", "SIGNING_PROFILE"), @("WindowsSigner", "SIGNING_SUBJECT"))) {
    if ([string]::IsNullOrWhiteSpace((Get-Variable -Name $s[0] -ValueOnly))) { $missing += "-$($s[0]) (or `$env:$($s[1]))" }
}
if ($missing.Count) { Fail ("missing signing settings: " + ($missing -join ", ") + ". docs/aax-signing.md lists them.") }

# --- the tools ---------------------------------------------------------------------------
$fusion = [Environment]::GetEnvironmentVariable("PACE_FUSION_HOME", "Machine")
if (-not $fusion) { $fusion = $env:PACE_FUSION_HOME }
if (-not $fusion) { Fail "PACE_FUSION_HOME is not set: install PACE's AAX Code Signing Tools (wraptool)." }
$env:PACE_FUSION_HOME = $fusion
$wraptool = Join-Path $fusion "bin\wraptool.exe"
if (-not (Test-Path $wraptool)) { Fail "wraptool not found at $wraptool" }

$signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue |
    Sort-Object { [version]($_.Directory.Parent.Name) } | Select-Object -Last 1 -ExpandProperty FullName
if (-not $signtool) { Fail "signtool.exe not found: install the Windows SDK." }

$dlib = Join-Path $env:LOCALAPPDATA "Microsoft\MicrosoftArtifactSigningClientTools\Azure.CodeSigning.Dlib.dll"
if (-not (Test-Path $dlib)) { Fail "Azure.CodeSigning.Dlib.dll not found: winget install Microsoft.Azure.ArtifactSigningClientTools" }

# The dlib signs in as the Azure CLI's user, so az must be on PATH for signtool's process.
if (-not (Get-Command az -ErrorAction SilentlyContinue)) {
    $azDir = "$env:ProgramFiles\Microsoft SDKs\Azure\CLI2\wbin"
    if (-not (Test-Path "$azDir\az.cmd")) { Fail "Azure CLI not found: winget install Microsoft.AzureCLI" }
    $env:PATH = "$azDir;$env:PATH"
}
$who = az account show --query user.name -o tsv 2>$null
if ($LASTEXITCODE -ne 0 -or -not $who) { Fail "the Azure CLI is not signed in: run az login" }

# --- the bundle ----------------------------------------------------------------------------
if (-not $Plugin) { $Plugin = Join-Path $repo "build-release\BiltroyScope_artefacts\Release\AAX\Biltroy Scope.aaxplugin" }
if (-not (Test-Path $Plugin -PathType Container)) { Fail "no AAX bundle at $Plugin (build with packaging\build-release.ps1 -Aax)" }
$Plugin = (Resolve-Path $Plugin).Path
$leaf = Split-Path $Plugin -Leaf
function InnerDll([string]$b) {
    Get-ChildItem (Join-Path $b "Contents\x64") -File -Filter *.aaxplugin -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty FullName
}
$srcDll = InnerDll $Plugin
if (-not $srcDll) { Fail "no DLL in $Plugin\Contents\x64" }

# Everything that can refuse the input runs before anything is copied or deleted.
if ((Get-AuthenticodeSignature $srcDll).Status -ne "NotSigned") { Fail "$srcDll already has a Windows signature: sign a fresh build." }
& $wraptool verify --in $srcDll *> $null
if ($LASTEXITCODE -eq 0) { Fail "$srcDll already has a PACE signature: sign a fresh build." }

# Only a build of the commit checked out, from a clean tree: build-release.ps1 -Aax writes the
# commit it built from beside the bundle (<bundle>.built-from: "<sha> clean|dirty"). Times
# can't say this: a pull brings commits older than the build, and a build without -Aax leaves
# the old AAX and its record behind. Anything unknown is refused, not skipped.
$built = (Get-Item $srcDll).LastWriteTime
$version = (Get-Item $srcDll).VersionInfo.FileVersion
# The release's version, as the VST3's: CMakeLists.txt's project(... VERSION).
$project = (Select-String -Path (Join-Path $repo "CMakeLists.txt") -Pattern '^project\(PlugNspectr VERSION ([0-9.]+)' |
            Select-Object -First 1).Matches.Groups[1].Value
if (-not $project) { Fail "cannot read the project version from CMakeLists.txt." }
if ($version -ne $project) { Fail "$srcDll is file version '$version', not the project's ${project}: rebuild it." }
if (-not $AllowStale) {
    $record = "$Plugin.built-from"
    if (-not (Test-Path $record)) { Fail "no ${record}: build it with packaging\build-release.ps1 -Aax (or -AllowStale)." }
    $builtSha, $state = (Get-Content $record -TotalCount 1).Trim() -split " "
    $headSha = git -C $repo rev-parse HEAD 2>$null
    if ($LASTEXITCODE -ne 0 -or -not $headSha) { Fail "cannot read this checkout's commit with git (or -AllowStale)." }
    if ($builtSha -ne $headSha) { Fail "the AAX was built from $builtSha, but $headSha is checked out: packaging\build-release.ps1 -Aax first (or -AllowStale)." }
    if ($state -ne "clean") { Fail "the AAX was built with uncommitted changes in $($sources -join ', ') (or -AllowStale)." }
    $now = git -C $repo status --porcelain -- @sources 2>$null
    if ($LASTEXITCODE -ne 0 -or $now) { Fail "$($sources -join ', ') has uncommitted changes since the build (or -AllowStale)." }
}

$recordLine = if ($AllowStale) { "$(git -C $repo rev-parse HEAD 2>$null) stale" } else { (Get-Content -LiteralPath "$Plugin.built-from" -TotalCount 1).Trim() }
if ($InPlace) {
    $dest = $Plugin
} else {
    # A trial (-AllowStale: not this commit's, or not clean) never lands where a release
    # packages from.
    if (-not $OutDir) { $OutDir = Join-Path $repo $(if ($AllowStale) { "build-release\signed-trial" } else { "build-release\signed" }) }
    New-Item -ItemType Directory -Force $OutDir | Out-Null
    $dest = Join-Path (Resolve-Path $OutDir).Path $leaf
}
# The staging copy sits beside the destination (same volume, so the final move is a rename).
# A run killed outright (window closed, reboot) skips its cleanup; its leftovers go now, so a
# half-signed bundle never waits beside the real one.
# A run killed between moving the old bundle aside and moving the new one in leaves only
# the .old- copy: that is put back, not deleted.
$destDir = Split-Path $dest -Parent
$leftovers = @(Get-ChildItem $destDir -Directory -Force -ErrorAction SilentlyContinue |
               Where-Object { $_.Name -match '^\.(signing|old)-[0-9a-f]{32}$' })
$orphan = $leftovers | Where-Object { $_.Name -like ".old-*" } | Sort-Object LastWriteTime | Select-Object -Last 1
if ($orphan -and -not (Test-Path $dest)) {
    try { Rename-Item -LiteralPath $orphan.FullName -NewName $leaf -ErrorAction Stop }
    catch { Fail "$dest is missing and its previous copy $($orphan.FullName) could not be put back." }
    Write-Host "sign-aax: put back $dest from an interrupted run" -ForegroundColor Yellow
}
$leftovers | Where-Object { Test-Path -LiteralPath $_.FullName } |
    ForEach-Object { Remove-Item -LiteralPath $_.FullName -Recurse -Force -ErrorAction SilentlyContinue }
$stage = Join-Path $destDir (".signing-" + [guid]::NewGuid().ToString("N"))
$work = Join-Path ([IO.Path]::GetTempPath()) ("sign-aax-" + [guid]::NewGuid().ToString("N"))
try {
    New-Item -ItemType Directory $stage, $work | Out-Null
    $bundle = Join-Path $stage $leaf
    Copy-Item $Plugin $bundle -Recurse
    $dll = InnerDll $bundle

    # --- the stand-in for signtool ---------------------------------------------------------
    $metadata = Join-Path $work "metadata.json"
    @{ Endpoint = $SigningEndpoint; CodeSigningAccountName = $SigningAccount; CertificateProfileName = $SigningProfile
       # Only the Azure CLI's sign-in: the dlib would otherwise try every credential type in turn.
       ExcludeCredentials = @("ManagedIdentityCredential", "EnvironmentCredential", "WorkloadIdentityCredential",
                              "SharedTokenCacheCredential", "VisualStudioCredential", "VisualStudioCodeCredential",
                              "AzurePowerShellCredential", "AzureDeveloperCliCredential", "InteractiveBrowserCredential")
    } | ConvertTo-Json | Set-Content -Encoding ascii $metadata

    # cmd needs CRLF line endings (a goto can miss its label without them), and %~dp0 would
    # move with shift, so nothing after the loop uses it.
    $standIn = Join-Path $work "azsigntool.cmd"
    $cmd = @(
        '@echo off',
        'rem wraptool runs: <this> sign /sha1 "<thumbprint>" /t <url> "<file>"; the file is last.',
        'setlocal',
        'set "FILE="',
        ':next',
        'if "%~1"=="" goto run',
        'set "FILE=%~1"',
        'shift',
        'goto next',
        ':run',
        "`"$signtool`" sign /fd SHA256 /tr http://timestamp.acs.microsoft.com /td SHA256 /dlib `"$dlib`" /dmdf `"$metadata`" `"%FILE%`"",
        'exit /b %ERRORLEVEL%'
    )
    [IO.File]::WriteAllText($standIn, (($cmd -join "`r`n") + "`r`n"), [Text.Encoding]::ASCII)

    Write-Host "Signing $Plugin (file version $version, built $built)"
    Write-Host "  PACE: account $Account, wrap config $WrapConfig; Windows: Azure $SigningAccount/$SigningProfile as $who"
    & $wraptool sign --verbose --account $Account --wcguid $WrapConfig `
        --signid 0000000000000000000000000000000000000000 --signtool $standIn --timestampretry 0 `
        --in $bundle
    if ($LASTEXITCODE -ne 0) {
        Fail ("wraptool sign failed (exit $LASTEXITCODE); nothing was replaced. Is the iLok plugged in? Is az " +
              "still signed in (az login)? Is the signing certificate on the iLok, and wraptool's password stored?")
    }

    # --- check both signatures -------------------------------------------------------------
    $verify = & $wraptool verify --in $dll 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0 -or $verify -notmatch "(?m)^\s*Signer name:\s+$([regex]::Escape($Publisher))\s*$") {
        Write-Host $verify
        Fail "the PACE signature did not verify as $Publisher; nothing was replaced."
    }
    $auth = Get-AuthenticodeSignature $dll
    if ($auth.Status -ne "Valid") { Fail "the Windows signature is $($auth.Status): $($auth.StatusMessage); nothing was replaced." }
    if (-not $auth.TimeStamperCertificate) { Fail "the Windows signature has no timestamp; nothing was replaced." }
    $signer = $auth.SignerCertificate.GetNameInfo("SimpleName", $false)
    if ($signer -ne $WindowsSigner) { Fail "the Windows signature is by '$signer', not '$WindowsSigner'; nothing was replaced." }

    # --- put it in place -------------------------------------------------------------------
    # Renames only, so no step leaves a half-deleted bundle: the old one moves aside, the
    # signed one moves in, and the old one is deleted last. If the move in fails (a scanner
    # or a DAW holding a file), the old one moves back.
    $old = Join-Path $destDir (".old-" + [guid]::NewGuid().ToString("N"))
    $hadDest = Test-Path $dest
    if ($hadDest) {
        try { Rename-Item -LiteralPath $dest -NewName (Split-Path $old -Leaf) -ErrorAction Stop }
        catch { Fail "could not move $dest aside ($($_.Exception.Message)); nothing was replaced." }
    }
    try {
        Move-Item -LiteralPath $bundle -Destination $dest -ErrorAction Stop
    } catch {
        $why = $_.Exception.Message
        if ($hadDest) {
            try { Rename-Item -LiteralPath $old -NewName $leaf -ErrorAction Stop }
            catch { Fail "could not put the signed bundle in place ($why), nor the previous one back: it is at $old." }
        }
        Fail "could not put the signed bundle in place ($why); nothing was replaced."
    }
    # What it was built from goes with it (make-release.ps1 checks it): the build's record
    # ($recordLine, read before anything moved: with -InPlace it is this very file), or
    # "<sha> stale" for a trial, which no release packages.
    [IO.File]::WriteAllText("$dest.built-from", "$recordLine`n", [Text.Encoding]::ASCII)
    if ($hadDest) {
        Remove-Item -LiteralPath $old -Recurse -Force -ErrorAction SilentlyContinue
        if (Test-Path $old) { Write-Host "sign-aax: the previous bundle could not be deleted: $old (the next run removes it)" -ForegroundColor Yellow }
    }
} finally {
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Host ""
Write-Host "Signed: $dest" -ForegroundColor Green
Write-Host "  PACE:    $Publisher (verified by wraptool)"
Write-Host "  Windows: $signer, timestamped by Microsoft"
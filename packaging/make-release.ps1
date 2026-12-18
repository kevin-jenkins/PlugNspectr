<#
    make-release.ps1 - package a Biltroy Scope release zip (Windows).

    Builds are NOT run here. Build with CMake first, then:

        powershell -File packaging/build-release.ps1
        powershell -File packaging/make-release.ps1 -Version 1.4.0

    Takes the bundles from the CMake build (-BuildDir, default build-release),
    the build CI also compiles. Refuses to package if a bundle's
    moduleinfo.json or file version differs from -Version, or if its VST3
    class ID differs from the released one.

    Produces <OutDir>/BiltroyScope-<Version>-Windows-x64.zip containing the
    Biltroy Scope VST3 bundle plus
    INSTALL.txt, rendered from packaging/INSTALL.txt.

    -Aax <path to Biltroy Scope.aaxplugin> adds the Pro Tools plugin, as given:
    the bundle packaging/aax/sign-aax.ps1 signed (PACE and Authenticode in one
    wraptool run). It is never signed here, which would replace the signature
    wraptool wrapped. It is refused unless its DLL's Authenticode signature is
    valid and timestamped and its file version is -Version. PACE's own signature
    can be checked only where wraptool is installed (sign-aax.ps1 did).
    -RequireAax (a release) refuses to package without -Aax.

    The license wording lives in that tracked template - never inline here and
    never hand-typed at release time - so it cannot silently drift out of sync
    with LICENSE (which is exactly how the zips shipped a stale "GPLv3" line).

    Kept ASCII-only on purpose: Windows PowerShell 5.1 reads BOM-less scripts
    as ANSI, so non-ASCII punctuation here becomes a parse error.
#>
param(
    [Parameter(Mandatory = $true)][string] $Version,
    [string] $OutDir = $env:TEMP,
    [string] $BuildDir = 'build-release',
    [string] $Aax = '',
    [switch] $RequireAax
)

$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not [System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $repoRoot $BuildDir }
$name     = "BiltroyScope-$Version-Windows-x64"
$stageDir = Join-Path ([System.IO.Path]::GetTempPath()) "scope-pkg-$Version"
$staging  = Join-Path $stageDir $name
$zipPath  = Join-Path $OutDir "$name.zip"

# Each bundle and its released VST3 class ID. A different ID makes hosts
# treat it as a different plugin, and existing projects lose their
# instances. Biltroy Scope (BScp) has a plain VST3 ID. The macOS twin,
# make-release-macos.sh, checks the same.
$bundles = @(
    @{ Target = 'BiltroyScope';    Product = 'Biltroy Scope';   Cid = 'ABCDEF019182FAEB42696C7442536370' }
)

# ---- The signed AAX, checked before anything is staged ------------------
if ($RequireAax -and -not $Aax) { throw "-RequireAax and no -Aax: a release carries the signed AAX" }
# Given but empty is a broken variable in the caller, never "no AAX".
if ($PSBoundParameters.ContainsKey('Aax') -and [string]::IsNullOrWhiteSpace($Aax)) { throw "-Aax is empty: give the signed bundle's path, or leave -Aax out" }
if ($Aax) {
    if (-not (Test-Path -LiteralPath $Aax -PathType Container)) { throw "-Aax: no bundle at $Aax" }
    $Aax = (Resolve-Path -LiteralPath $Aax).Path
    if ((Split-Path $Aax -Leaf) -ne 'Biltroy Scope.aaxplugin') { throw "-Aax must be 'Biltroy Scope.aaxplugin', not '$(Split-Path $Aax -Leaf)'" }
    $aaxDll = Join-Path $Aax 'Contents\x64\Biltroy Scope.aaxplugin'
    if (-not (Test-Path -LiteralPath $aaxDll -PathType Leaf)) { throw "-Aax has no DLL at $aaxDll" }
    $sig = Get-AuthenticodeSignature -LiteralPath $aaxDll
    if ($sig.Status -ne 'Valid') { throw "the AAX's Authenticode signature is $($sig.Status) - sign it with packaging/aax/sign-aax.ps1" }
    if (-not $sig.TimeStamperCertificate) { throw "the AAX's Authenticode signature has no timestamp" }
    $aaxVer = (Get-Item -LiteralPath $aaxDll).VersionInfo.FileVersion
    if ($aaxVer -ne $Version) { throw "the AAX is file version $aaxVer, not $Version" }
    if ($Aax -match '\\signed-trial\\') { throw "-Aax is a trial (sign-aax.ps1 -AllowStale): not for a release" }
    # sign-aax.ps1 leaves the build's record beside the signed bundle: when it is there, the
    # AAX must be this checkout's commit, built clean (as the VST3 packaged with it).
    $record = "$Aax.built-from"
    if (Test-Path -LiteralPath $record) {
        $builtSha, $state = (Get-Content -LiteralPath $record -TotalCount 1).Trim() -split ' '
        $head = (git -C $PSScriptRoot rev-parse HEAD 2>$null)
        if ($builtSha -ne $head -or $state -ne 'clean') { throw "the AAX was built from '$builtSha $state', not this checkout's $head, clean" }
        Write-Host "AAX built from $builtSha (clean), this checkout's commit"
    } elseif ($RequireAax) {
        throw "no $record beside the AAX: a release packages only an AAX whose commit it can check (sign-aax.ps1 writes it)"
    } else {
        Write-Host "AAX: no .built-from beside it; its commit is the caller's to vouch for"
    }
    Write-Host "AAX: $Aax (Authenticode $($sig.SignerCertificate.GetNameInfo('SimpleName', $false)), file version $aaxVer)"
} else {
    Write-Host "AAX: not included"
}

# ---- Stage the built VST3 bundles ---------------------------------------
if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
New-Item -ItemType Directory -Force $staging | Out-Null

foreach ($b in $bundles) {
    $p = $b.Product
    $bundle = Join-Path $BuildDir "$($b.Target)_artefacts\Release\VST3\$p.vst3"
    if (-not (Test-Path $bundle)) {
        throw "Missing $p.vst3 - build first (packaging/build-release.ps1). Looked in: $bundle"
    }

    # Refuse to ship a bundle that reports a different version than the one
    # being released: hosts read moduleinfo.json, Windows reads the binary's
    # file version. Both drifted unnoticed to 1.0.0 in every release up to 1.0.3.
    $info = Join-Path $bundle 'Contents\Resources\moduleinfo.json'
    if (-not (Test-Path $info)) {
        throw "$p.vst3 has no moduleinfo.json - build with packaging/build-release.ps1"
    }
    $json    = Get-Content $info -Raw
    $infoVer = ($json | Select-String '"Version":\s*"([^"]+)"').Matches[0].Groups[1].Value
    $binVer  = (Get-Item (Join-Path $bundle "Contents\x86_64-win\$p.vst3")).VersionInfo.FileVersion
    if ($infoVer -ne $Version -or $binVer -ne $Version) {
        throw "$p reports moduleinfo $infoVer / file version $binVer, not $Version - bump project(... VERSION) in CMakeLists.txt and rebuild"
    }

    $cid = ($json | Select-String '"CID":\s*"([0-9A-F]+)"').Matches[0].Groups[1].Value
    if ($cid -ne $b.Cid) {
        throw "$p has VST3 class ID $cid, not the released $($b.Cid) - existing projects would not find it. Check JUCE_VST3_CAN_REPLACE_VST2 and the plugin codes"
    }

    Copy-Item $bundle (Join-Path $staging "$p.vst3") -Recurse
}
if ($Aax) { Copy-Item -LiteralPath $Aax (Join-Path $staging 'Biltroy Scope.aaxplugin') -Recurse }

# ---- Render INSTALL.txt from the tracked template -----------------------
$template = Join-Path $repoRoot 'packaging\INSTALL.txt'
if (-not (Test-Path $template)) { throw "Missing template: $template" }
# Lines marked {AAX} are kept (unmarked) only when the AAX is in the zip.
$formats = if ($Aax) { 'VST3 and AAX' } else { 'VST3' }
$text = (Get-Content $template -Raw).Replace('{VERSION}', $Version).Replace('{FORMATS}', $formats)
$text = if ($Aax) { $text -replace '(?m)^\{AAX\}', '' } else { $text -replace '(?m)^\{AAX\}.*(\r?\n|$)', '' }
if ($text -match '\{[A-Z_]+\}') { throw "INSTALL.txt still has a placeholder: $($Matches[0])" }
$text | Set-Content (Join-Path $staging 'INSTALL.txt') -Encoding utf8 -NoNewline

# ---- Zip ----------------------------------------------------------------
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
# Entries are added one by one with '/' separators. Compress-Archive and
# ZipFile.CreateFromDirectory both write backslashes under Windows
# PowerShell 5.1, which other unzip tools mis-extract. The zip holds one
# folder, $name, as before.
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::Open($zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    $root = (Get-Item $staging).FullName   # the same form FullName below uses
    foreach ($f in Get-ChildItem $root -Recurse -File) {
        $rel = $name + '/' + $f.FullName.Substring($root.Length + 1).Replace('\', '/')
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $f.FullName, $rel,
            [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
    }
} finally { $zip.Dispose() }
Remove-Item $stageDir -Recurse -Force

# Every entry inside $name/ and '/'-separated, as unzip tools expect.
Add-Type -AssemblyName System.IO.Compression
$zip = [System.IO.Compression.ZipFile]::OpenRead($zipPath)
try {
    $bad = @($zip.Entries | Where-Object { $_.FullName.Contains('\') -or -not $_.FullName.StartsWith("$name/") })
    if ($bad.Count -gt 0) { throw "Zip entry not under $name/ with '/' separators: $($bad[0].FullName)" }
} finally { $zip.Dispose() }

# The AAX in the zip is the one given, byte for byte (Authenticode lives inside the DLL).
if ($Aax) {
    $zip = [System.IO.Compression.ZipFile]::OpenRead($zipPath)
    try {
        $entry = $zip.GetEntry("$name/Biltroy Scope.aaxplugin/Contents/x64/Biltroy Scope.aaxplugin")
        if (-not $entry) { throw "the zip has no AAX DLL" }
        $sha = [Security.Cryptography.SHA256]::Create()
        $st = $entry.Open()
        try { $inZip = [BitConverter]::ToString($sha.ComputeHash($st)) } finally { $st.Dispose() }
        $given = (Get-FileHash -LiteralPath $aaxDll -Algorithm SHA256).Hash
        if (($inZip -replace '-', '') -ne $given) { throw "the AAX DLL in the zip differs from the one given" }
    } finally { $zip.Dispose() }
    Write-Host "AAX in the zip: the signed DLL as given"
}

$mb = [math]::Round((Get-Item $zipPath).Length / 1MB, 2)
Write-Host "Created $zipPath ($mb MB)"

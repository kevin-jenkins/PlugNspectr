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

. (Join-Path $PSScriptRoot 'release-checks.ps1')

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not [System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $repoRoot $BuildDir }
$name     = Get-ZipBaseName $Version
$stageDir = Join-Path ([System.IO.Path]::GetTempPath()) "scope-pkg-$Version"
$staging  = Join-Path $stageDir $name
$zipPath  = Join-Path $OutDir "$name.zip"

# ---- The signed AAX, checked before anything is staged ------------------
$Aax = Resolve-AaxArgument $Aax $PSBoundParameters.ContainsKey('Aax') $RequireAax.IsPresent $Version
if ($Aax) { $aaxDll = Get-AaxDll $Aax }

# ---- Stage the built VST3 bundle ----------------------------------------
if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
New-Item -ItemType Directory -Force $staging | Out-Null

$bundle = Join-Path $BuildDir 'BiltroyScope_artefacts\Release\VST3\Biltroy Scope.vst3'
Assert-Vst3Bundle $bundle $Version
Copy-Item $bundle (Join-Path $staging 'Biltroy Scope.vst3') -Recurse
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

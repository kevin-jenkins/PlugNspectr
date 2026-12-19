<#
    make-installer.ps1 - build the Biltroy Scope Windows installer (Inno Setup).

    Builds are NOT run here. Build with CMake first, then:

        powershell -File packaging/build-release.ps1
        powershell -File packaging/make-installer.ps1 -Version 2.0.2

    Produces <OutDir>/BiltroyScope-<Version>-Windows-x64-Setup.exe from
    packaging/installer.iss: an elevated, machine-wide setup that puts the VST3
    in C:\Program Files\Common Files\VST3 and, with -Aax, the AAX in
    C:\Program Files\Common Files\Avid\Audio\Plug-Ins (each a component, both
    ticked on a first install). Unsigned here: the release signs the setup
    (and, with -SignedUninstallerDir, its uninstaller).

    The VST3 bundle is the CMake build's (-BuildDir, default build-release),
    checked as make-release.ps1 checks it (version, class ID). -Aax and
    -RequireAax are make-release.ps1's: the bundle sign-aax.ps1 signed, packed
    as given.

    -RequireSigned (a release): the VST3's DLL must already carry a valid,
    timestamped Authenticode signature, and -SignedUninstallerDir must be given.

    -SignedUninstallerDir <folder>: the uninstaller is signed too, in two runs.
    The first stops with exit 8 after Inno Setup writes the unsigned
    uninstaller, uninst-<version>-<hash>.e32, into the folder; sign that file
    (keeping its name), then run the same command again, which puts the signed
    one in the installer.

    Needs Inno Setup 6.3 or later (ISCC.exe): found on the PATH, in its default
    install folders, or via -Iscc.

    Exit codes: 0 built; 8 waiting for the uninstaller's signature; 1 any other
    failure (the message says which).

    Kept ASCII-only on purpose: Windows PowerShell 5.1 reads BOM-less scripts
    as ANSI, so non-ASCII punctuation here becomes a parse error.
#>
param(
    [Parameter(Mandatory = $true)][string] $Version,
    [string] $OutDir = $env:TEMP,
    [string] $BuildDir = 'build-release',
    [string] $Aax = '',
    [switch] $RequireAax,
    [switch] $RequireSigned,
    [string] $SignedUninstallerDir = '',
    [string] $Iscc = ''
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'release-checks.ps1')

# Inno Setup reads a relative path against the script's folder: every path is made absolute.
function Get-FullPath([string] $Path) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path) }

function Find-Iscc([string] $Given) {
    if ($Given) {
        if (-not (Test-Path -LiteralPath $Given -PathType Leaf)) { throw "-Iscc: no compiler at $Given" }
        return (Get-FullPath $Given)
    }
    $found = Get-Command iscc -ErrorAction SilentlyContinue
    if ($found) { return $found.Source }
    foreach ($c in @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
                     "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
                     "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe")) {
        if (Test-Path -LiteralPath $c) { return $c }
    }
    throw "Inno Setup 6 (ISCC.exe) not found. Install it (winget install JRSoftware.InnoSetup) or pass -Iscc."
}

# The bundle's manifest: every file by its path inside the bundle, one per line, ASCII. The
# installer deletes what an older build left in the bundle that this one does not ship. An
# empty bundle or a non-ASCII name stops the build (the installer reads the list as ASCII).
function Write-Manifest([string] $Bundle, [string] $File) {
    $base = (Resolve-Path -LiteralPath $Bundle).ProviderPath.TrimEnd('\')
    # .NET lists each file as $base plus its path inside it. Get-ChildItem -Recurse would
    # give long names under a base given by its short 8.3 name, a different length.
    $rel = @([IO.Directory]::EnumerateFiles($base, '*', [IO.SearchOption]::AllDirectories) | ForEach-Object { $_.Substring($base.Length + 1) } | Sort-Object)
    if ($rel.Count -eq 0) { throw "No files in the bundle $base" }
    $odd = @($rel | Where-Object { $_ -match '[^\x20-\x7E]' })
    if ($odd) { throw "A file name the manifest cannot hold (not ASCII): $($odd[0])" }
    [IO.File]::WriteAllLines($File, [string[]]$rel, [Text.Encoding]::ASCII)
}

# The unsigned uninstallers Inno Setup left in Dir for their signature. (A .NET read of the
# embedded signature: Get-AuthenticodeSignature can fail to load when this runs under
# Windows PowerShell started from PowerShell 7.)
function Get-UnsignedUninstallers([string] $Dir) {
    @(Get-ChildItem -LiteralPath $Dir -Filter 'uninst-*.e32' -ErrorAction SilentlyContinue | Where-Object {
        try { [Security.Cryptography.X509Certificates.X509Certificate]::CreateFromSignedFile($_.FullName) | Out-Null; $false }
        catch { $true }
    })
}

# ---- What goes in, checked before anything is compiled -------------------
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not [IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $repoRoot $BuildDir }
$OutDir = Get-FullPath $OutDir
$name   = Get-InstallerBaseName $Version
$setup  = Join-Path $OutDir "$name.exe"

$vst3 = Join-Path $BuildDir 'BiltroyScope_artefacts\Release\VST3\Biltroy Scope.vst3'
Assert-Vst3Bundle $vst3 $Version
$vst3 = (Resolve-Path -LiteralPath $vst3).Path
if ($RequireSigned) {
    if (-not $SignedUninstallerDir) { throw "-RequireSigned and no -SignedUninstallerDir: a release signs the uninstaller too" }
    $sig = Assert-Signed (Join-Path $vst3 'Contents\x86_64-win\Biltroy Scope.vst3') 'the VST3'
    Write-Host "VST3: Authenticode $($sig.SignerCertificate.GetNameInfo('SimpleName', $false))"
}
$Aax = Resolve-AaxArgument $Aax $PSBoundParameters.ContainsKey('Aax') $RequireAax.IsPresent $Version
$compiler = Find-Iscc $Iscc

# ---- The defines installer.iss needs ------------------------------------
$work = Join-Path ([IO.Path]::GetTempPath()) "scope-installer-$Version"
if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
New-Item -ItemType Directory -Force $work, $OutDir | Out-Null
$defs = @("/DAppVersion=$Version", "/DOutputName=$name", "/DOutDir=$OutDir", "/DVst3Dir=$vst3")
Write-Manifest $vst3 (Join-Path $work 'vst3-manifest.txt')
$defs += "/DVst3Manifest=$(Join-Path $work 'vst3-manifest.txt')"
if ($Aax) {
    Write-Manifest $Aax (Join-Path $work 'aax-manifest.txt')
    $defs += @("/DAaxDir=$Aax", "/DAaxManifest=$(Join-Path $work 'aax-manifest.txt')")
}
if ($SignedUninstallerDir) {
    $SignedUninstallerDir = Get-FullPath $SignedUninstallerDir
    New-Item -ItemType Directory -Force $SignedUninstallerDir | Out-Null
    $defs += "/DSignedUninstallerDir=$SignedUninstallerDir"
}

# ---- Compile ------------------------------------------------------------
if (Test-Path -LiteralPath $setup) { Remove-Item -LiteralPath $setup -Force }
& $compiler /Q @defs (Join-Path $PSScriptRoot 'installer.iss')
$code = $LASTEXITCODE
Remove-Item -LiteralPath $work -Recurse -Force
if ($code -ne 0 -and $SignedUninstallerDir) {
    # Stopped for the signature: exactly one unsigned uninstaller waiting.
    $waiting = Get-UnsignedUninstallers $SignedUninstallerDir
    if ($waiting.Count -eq 1) {
        Write-Host "Sign the uninstaller, then run this again: $($waiting[0].FullName)"
        exit 8
    }
}
if ($code -ne 0) { throw "ISCC failed ($code)" }
if (-not (Test-Path -LiteralPath $setup)) { throw "ISCC made no $setup" }
$mb = [math]::Round((Get-Item -LiteralPath $setup).Length / 1MB, 2)
Write-Host "Created $setup ($mb MB)"

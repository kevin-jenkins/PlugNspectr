<#
    installer_test.ps1 - install, upgrade and uninstall the Biltroy Scope setup on THIS
    machine, for real, and check each step. From an elevated 64-bit PowerShell:

        powershell -File packaging/installer_test.ps1 -Setup <BiltroyScope-<v>-Windows-x64-Setup.exe> [-Aax] [-RequireSigned]

    The release runs it on a fresh hosted runner. On a developer's machine, a Biltroy Scope
    already installed (from a zip, or by this setup) is moved aside first and put back at the
    end, whatever happens; the machine must not have this setup's uninstall entry already.

    The steps:
      1. over a copy installed by hand from a zip (a bundle holding a file this build does
         not ship): silent, the defaults. The bundles land in Common Files, at the setup's
         version; the stale file is pruned; Apps shows the name, version and publisher.
      2. an upgrade while the installed VST3 binary is held open (a DAW): refused, non-zero,
         nothing touched.
      3. with -Aax, an upgrade with the AAX unticked: its bundle goes. The next upgrade with
         no choice given keeps it unticked; ticking it again brings it back.
      4. the uninstall: both bundles, the setup's folder and the uninstall entry go; the
         shared VST3 folder and the other plugins in it stay.

    -Aax: the setup was built with -Aax. -RequireSigned (the release): the installed
    binaries and the installed uninstaller must carry valid Authenticode signatures.

    Exit codes: 0 every check passed; 1 a check failed; 2 it could not start.

    Kept ASCII-only on purpose: Windows PowerShell 5.1 reads BOM-less scripts
    as ANSI, so non-ASCII punctuation here becomes a parse error.
#>
param(
    [Parameter(Mandatory = $true)][string] $Setup,
    [switch] $Aax,
    [switch] $RequireSigned
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'release-checks.ps1')

$Setup = (Resolve-Path -LiteralPath $Setup).Path
$leaf = Split-Path -Leaf $Setup
if ($leaf -notmatch '^BiltroyScope-(\d+\.\d+\.\d+)-Windows-x64-Setup\.exe$' -or $leaf -ne "$(Get-InstallerBaseName $Matches[1]).exe") {
    Write-Host "Not a BiltroyScope-<version>-Windows-x64-Setup.exe: $Setup"; exit 2
}
$version = $Matches[1]
if (-not [Environment]::Is64BitProcess) { Write-Host "Run this from 64-bit PowerShell (it reads the 64-bit Common Files and registry)."; exit 2 }
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { Write-Host "Run this from an elevated PowerShell: the setup installs for all users."; exit 2 }

$common   = [Environment]::GetFolderPath('CommonProgramFiles')
$vst3Dir  = Join-Path $common 'VST3'
$vst3     = Join-Path $vst3Dir 'Biltroy Scope.vst3'
$aaxDir   = Join-Path $common 'Avid\Audio\Plug-Ins'
$aax      = Join-Path $aaxDir 'Biltroy Scope.aaxplugin'
$vst3Dll  = Join-Path $vst3 'Contents\x86_64-win\Biltroy Scope.vst3'
$aaxDll   = Get-AaxDll $aax
$appDir   = Join-Path $env:ProgramFiles 'Biltroy Scope'
$uninstKey = 'Registry::HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\{B8E1D2DE-47ED-48AE-9AA0-03BBAB143900}_is1'
$work     = Join-Path ([IO.Path]::GetTempPath()) ("scope-installer-test-" + [Guid]::NewGuid().ToString('N'))
$aside    = Join-Path $work 'aside'
$script:failed = 0
$script:run = 0

function Check([bool] $Ok, [string] $What) {
    if ($Ok) { Write-Host "  ok    $What" } else { Write-Host "  FAIL  $What"; $script:failed++ }
}

# The setup, silent, with these extra arguments: its exit code. Its log goes to $work.
function Invoke-Setup([string[]] $Extra) {
    $script:run++
    $log = Join-Path $work "setup-$($script:run).log"
    $p = Start-Process -FilePath $Setup -Wait -PassThru -ArgumentList (@('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
        '/NOCLOSEAPPLICATIONS', "/LOG=`"$log`"") + $Extra)
    return $p.ExitCode
}

# The uninstaller, silent. It hands over to a copy of itself and returns at once, so this
# waits for the uninstall entry to go (two minutes at most).
function Invoke-Uninstall {
    $p = Start-Process -FilePath (Join-Path $appDir 'unins000.exe') -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
    for ($i = 0; $i -lt 240 -and (Test-Path -LiteralPath $uninstKey); $i++) { Start-Sleep -Milliseconds 500 }
    for ($i = 0; $i -lt 20 -and (Test-Path -LiteralPath $appDir); $i++) { Start-Sleep -Milliseconds 500 }
    return $p.ExitCode
}

function Get-Hashes([string] $Dir) {
    if (-not (Test-Path -LiteralPath $Dir)) { return '' }
    (Get-ChildItem -LiteralPath $Dir -Recurse -File | Sort-Object FullName | ForEach-Object {
        "$($_.FullName)=$((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash)" }) -join "`n"
}

function Test-Signed([string] $File) {
    $s = Get-AuthenticodeSignature -LiteralPath $File
    return ($s.Status -eq 'Valid' -and $null -ne $s.TimeStamperCertificate)
}

# --- Before: this machine's own Biltroy Scope moved aside, a zip install in its place ------
function Move-Aside {
    New-Item -ItemType Directory -Force $aside | Out-Null
    foreach ($b in @(@{ Path = $vst3; Name = 'vst3' }, @{ Path = $aax; Name = 'aax' })) {
        if (Test-Path -LiteralPath $b.Path) {
            Move-Item -LiteralPath $b.Path -Destination (Join-Path $aside $b.Name)
            Write-Host "Moved aside for the test: $($b.Path)"
        }
    }
}

function Restore-Aside {
    foreach ($b in @(@{ Path = $vst3; Name = 'vst3' }, @{ Path = $aax; Name = 'aax' })) {
        $kept = Join-Path $aside $b.Name
        if (Test-Path -LiteralPath $kept) {
            if (Test-Path -LiteralPath $b.Path) { Remove-Item -LiteralPath $b.Path -Recurse -Force }
            New-Item -ItemType Directory -Force (Split-Path $b.Path) | Out-Null
            Move-Item -LiteralPath $kept -Destination $b.Path
            Write-Host "Put back: $($b.Path)"
        }
    }
}

# A copy "installed by hand from a zip" of an older build: a bundle holding a file this
# build does not ship, and an old binary.
function New-ZipInstall([string] $Bundle, [string] $BinaryRel) {
    New-Item -ItemType Directory -Force (Join-Path $Bundle 'Contents\Resources'), (Split-Path (Join-Path $Bundle $BinaryRel)) | Out-Null
    Set-Content -LiteralPath (Join-Path $Bundle 'Contents\Resources\stale-from-an-older-build.txt') -Value 'old'
    Set-Content -LiteralPath (Join-Path $Bundle $BinaryRel) -Value 'an older build'
}

# --- The steps -----------------------------------------------------------------------------
function Step-FirstInstall {
    Write-Host "1. Over a copy installed from a zip, the defaults"
    New-ZipInstall $vst3 'Contents\x86_64-win\Biltroy Scope.vst3'
    if ($Aax) { New-ZipInstall $aax 'Contents\x64\Biltroy Scope.aaxplugin' }
    Check ((Invoke-Setup @()) -eq 0) 'the setup succeeds'
    Check ((Get-Item -LiteralPath $vst3Dll).VersionInfo.FileVersion -eq $version) "the VST3 is $version"
    Check (-not (Test-Path -LiteralPath (Join-Path $vst3 'Contents\Resources\stale-from-an-older-build.txt'))) 'the VST3 lost the older build''s file'
    Check (Test-Path -LiteralPath (Join-Path $vst3 'Contents\Resources\moduleinfo.json')) 'the VST3 has its moduleinfo.json'
    if ($Aax) {
        Check ((Get-Item -LiteralPath $aaxDll).VersionInfo.FileVersion -eq $version) "the AAX is $version"
        Check (-not (Test-Path -LiteralPath (Join-Path $aax 'Contents\Resources\stale-from-an-older-build.txt'))) 'the AAX lost the older build''s file'
    } else {
        Check (-not (Test-Path -LiteralPath $aax)) 'no AAX'
    }
    $entry = Get-ItemProperty -LiteralPath $uninstKey -ErrorAction SilentlyContinue
    Check ($null -ne $entry) 'Apps lists it'
    if ($entry) {
        Check ($entry.DisplayName -eq 'Biltroy Scope') "Apps names it '$($entry.DisplayName)'"
        Check ($entry.DisplayVersion -eq $version) "Apps shows version $($entry.DisplayVersion)"
        Check ($entry.Publisher -eq 'Biltroy Audio LLC') "Apps shows publisher '$($entry.Publisher)'"
    }
    Check (Test-Path -LiteralPath (Join-Path $appDir 'LICENSE.txt')) 'the license is in the setup''s folder'
    if ($RequireSigned) {
        Check (Test-Signed $vst3Dll) 'the installed VST3 is signed and timestamped'
        if ($Aax) { Check (Test-Signed $aaxDll) 'the installed AAX is signed and timestamped' }
        Check (Test-Signed (Join-Path $appDir 'unins000.exe')) 'the installed uninstaller is signed and timestamped'
    }
}

function Step-HeldBinary {
    Write-Host "2. An upgrade while a DAW holds the VST3"
    $before = (Get-Hashes $vst3) + (Get-Hashes $aax)
    $held = [IO.File]::Open($vst3Dll, 'Open', 'Read', 'Read')
    try { $code = Invoke-Setup @() } finally { $held.Dispose() }
    Check ($code -ne 0) "the setup refuses (exit $code)"
    Check (((Get-Hashes $vst3) + (Get-Hashes $aax)) -eq $before) 'nothing was touched'
}

function Step-UntickAax {
    Write-Host "3. An upgrade with the AAX unticked, then one with no choice given, then ticked again"
    Check ((Invoke-Setup @('/COMPONENTS=vst3')) -eq 0) 'the setup succeeds (VST3 only)'
    Check (-not (Test-Path -LiteralPath $aax)) 'the AAX is removed'
    Check (Test-Path -LiteralPath $vst3Dll) 'the VST3 stays'
    Check ((Invoke-Setup @()) -eq 0) 'the setup succeeds (no choice given)'
    Check (-not (Test-Path -LiteralPath $aax)) 'the AAX stays unticked'
    Check ((Invoke-Setup @('/COMPONENTS=vst3,aax')) -eq 0) 'the setup succeeds (both)'
    Check ((Get-Item -LiteralPath $aaxDll).VersionInfo.FileVersion -eq $version) 'the AAX is back'
}

function Step-Uninstall {
    Write-Host "4. The uninstall"
    $other = Join-Path $vst3Dir 'Scope installer test - another plugin.vst3'
    New-Item -ItemType Directory -Force $other | Out-Null
    try {
        Check ((Invoke-Uninstall) -eq 0) 'the uninstaller succeeds'
        Check (-not (Test-Path -LiteralPath $vst3)) 'the VST3 is gone'
        Check (-not (Test-Path -LiteralPath $aax)) 'the AAX is gone'
        Check (-not (Test-Path -LiteralPath $uninstKey)) 'Apps no longer lists it'
        Check (-not (Test-Path -LiteralPath $appDir)) 'the setup''s folder is gone'
        Check (Test-Path -LiteralPath $other) 'another plugin in the VST3 folder stays'
    } finally { Remove-Item -LiteralPath $other -Recurse -Force -ErrorAction SilentlyContinue }
}

# --- Run -----------------------------------------------------------------------------------
if (Test-Path -LiteralPath $uninstKey) { Write-Host "This setup is installed here already: uninstall it from Apps first."; exit 2 }
New-Item -ItemType Directory -Force $work | Out-Null
try {
    Move-Aside
    Step-FirstInstall
    Step-HeldBinary
    if ($Aax) { Step-UntickAax }
    Step-Uninstall
} catch {
    Write-Host "  FAIL  $($_.Exception.Message)"; $script:failed++
} finally {
    # Whatever happened: no test install left behind, and this machine's own copy back.
    if (Test-Path -LiteralPath $uninstKey) { Invoke-Uninstall | Out-Null }
    foreach ($b in @($vst3, $aax)) { if (Test-Path -LiteralPath $b) { Remove-Item -LiteralPath $b -Recurse -Force } }
    Restore-Aside
}
if ($script:failed) {
    Write-Host "$($script:failed) check(s) FAILED. The setup's logs: $work"
    exit 1
}
Remove-Item -LiteralPath $work -Recurse -Force
Write-Host "Every check passed."
exit 0

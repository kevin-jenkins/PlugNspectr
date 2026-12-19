<#
    installer_test.ps1 - install, upgrade and uninstall the Biltroy Scope setup on THIS
    machine, for real, and check each step. From an elevated 64-bit PowerShell:

        powershell -File packaging/installer_test.ps1 -Setup <BiltroyScope-<v>-Windows-x64-Setup.exe> [-Aax] [-RequireSigned]

    The release runs it on a fresh hosted runner. On a developer's machine, a Biltroy Scope
    already installed (from a zip, or by this setup) is moved aside first (to a folder in
    Common Files that no host scans) and put back at the end, whatever happens; nothing the
    test did not install is ever deleted. A DAW holding it stops the test before anything changes. The machine must not
    have this setup's uninstall entry already.

    The steps:
      1. over a copy installed by hand from a zip (a bundle holding a file this build does
         not ship): silent, the defaults. The bundles land in Common Files, at the setup's
         version; the stale file is pruned; Apps shows the name, version and publisher.
      2. while a DAW holds a plugin binary: an upgrade (and, with -Aax, an upgrade that
         unticks the held AAX) and the uninstall are refused, nothing touched.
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
$common   = [Environment]::GetFolderPath('CommonProgramFiles')
$vst3Dir  = Join-Path $common 'VST3'
$vst3     = Join-Path $vst3Dir 'Biltroy Scope.vst3'
$aaxDir   = Join-Path $common 'Avid\Audio\Plug-Ins'
$aaxBundle = Join-Path $aaxDir 'Biltroy Scope.aaxplugin'
$vst3Dll  = Join-Path $vst3 'Contents\x86_64-win\Biltroy Scope.vst3'
$aaxDll   = Get-AaxDll $aaxBundle
$appDir   = Join-Path $env:ProgramFiles 'Biltroy Scope'
$uninstKey = 'Registry::HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\{B8E1D2DE-47ED-48AE-9AA0-03BBAB143900}_is1'
$runId    = [Guid]::NewGuid().ToString('N')
$work     = Join-Path ([IO.Path]::GetTempPath()) "scope-installer-test-$runId"
$asideDir = Join-Path $common "Biltroy Scope installer test aside $runId"

$script:asideOf = [ordered]@{}   # this machine's own bundle -> where it waits during the test
$script:cleared = $false         # true once every own bundle is out of the way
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

# The uninstaller, silent. It hands over to a copy of itself (_iu*.tmp) and returns at once,
# so this waits for that copy, then for the uninstall entry to go (two minutes at most;
# -Refused: ten seconds, the entry is meant to stay).
function Invoke-Uninstall([switch] $Refused) {
    $p = Start-Process -FilePath (Join-Path $appDir 'unins000.exe') -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
    Start-Sleep -Milliseconds 500
    for ($i = 0; $i -lt 240 -and (Get-Process -ErrorAction SilentlyContinue | Where-Object ProcessName -like '_iu*'); $i++) { Start-Sleep -Milliseconds 500 }
    $tries = if ($Refused) { 20 } else { 240 }
    for ($i = 0; $i -lt $tries -and (Test-Path -LiteralPath $uninstKey); $i++) { Start-Sleep -Milliseconds 500 }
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
# Into a folder in Common Files (the same drive, so a rename) outside the plugin folders, so
# no host finds a second copy. A held bundle cannot be moved: the test stops there, before
# anything is installed.
function Move-Aside {
    foreach ($b in $vst3, $aaxBundle) {
        if (Test-Path -LiteralPath $b) {
            $to = Join-Path $asideDir (Split-Path -Leaf $b)
            New-Item -ItemType Directory -Force $asideDir | Out-Null
            try { Move-Item -LiteralPath $b -Destination $to }
            catch { throw "could not move $b aside (close any DAW using it): $($_.Exception.Message)" }
            $script:asideOf[$b] = $to
            Write-Host "Moved aside for the test: $b -> $to"
        }
    }
    $script:cleared = $true
}

# The test's own install gone: only once this machine's bundles were out of the way, so
# nothing else is ever deleted.
function Remove-TestInstall {
    if (Test-Path -LiteralPath $uninstKey) { Invoke-Uninstall | Out-Null }
    foreach ($b in $vst3, $aaxBundle) {
        if (Test-Path -LiteralPath $b) {
            try { Remove-Item -LiteralPath $b -Recurse -Force }
            catch { Write-Host "  FAIL  the test's $b could not be removed: $($_.Exception.Message)"; $script:failed++ }
        }
    }
}

function Restore-Aside {
    foreach ($b in @($script:asideOf.Keys)) {
        $from = $script:asideOf[$b]
        try {
            if (Test-Path -LiteralPath $b) { throw "$b is in the way" }
            New-Item -ItemType Directory -Force (Split-Path $b) | Out-Null
            Move-Item -LiteralPath $from -Destination $b
            Write-Host "Put back: $b"
        } catch { Write-Host "  FAIL  not put back, it is still at $from : $($_.Exception.Message)"; $script:failed++ }
    }
    if ((Test-Path -LiteralPath $asideDir) -and -not (Get-ChildItem -LiteralPath $asideDir -Force)) { Remove-Item -LiteralPath $asideDir }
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
    if ($Aax) { New-ZipInstall $aaxBundle 'Contents\x64\Biltroy Scope.aaxplugin' }
    Check ((Invoke-Setup @()) -eq 0) 'the setup succeeds'
    Check ((Get-Item -LiteralPath $vst3Dll).VersionInfo.FileVersion -eq $version) "the VST3 is $version"
    Check (-not (Test-Path -LiteralPath (Join-Path $vst3 'Contents\Resources\stale-from-an-older-build.txt'))) 'the VST3 lost the older build''s file'
    Check (Test-Path -LiteralPath (Join-Path $vst3 'Contents\Resources\moduleinfo.json')) 'the VST3 has its moduleinfo.json'
    if ($Aax) {
        Check ((Get-Item -LiteralPath $aaxDll).VersionInfo.FileVersion -eq $version) "the AAX is $version"
        Check (-not (Test-Path -LiteralPath (Join-Path $aaxBundle 'Contents\Resources\stale-from-an-older-build.txt'))) 'the AAX lost the older build''s file'
    } else {
        Check (-not (Test-Path -LiteralPath $aaxBundle)) 'no AAX'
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

# A DLL mapped the way a host's LoadLibrary leaves it: no open file handle, only the mapped
# image (which refuses a write open and allows a read open). As an image resource, so none
# of the plugin's code runs.
Add-Type -Namespace ScopeInstallerTest -Name Kernel32 -MemberDefinition @'
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern IntPtr LoadLibraryExW(string fileName, IntPtr file, uint flags);
[DllImport("kernel32.dll")]
public static extern bool FreeLibrary(IntPtr module);
'@
$LoadLibraryAsImageResource = 0x20

# While a DAW holds $Dll (loaded, as above): $Action runs, and nothing in either bundle
# changes.
function Test-WhileHeld([string] $Dll, [scriptblock] $Action) {
    $before = (Get-Hashes $vst3) + (Get-Hashes $aaxBundle)
    $held = [ScopeInstallerTest.Kernel32]::LoadLibraryExW($Dll, [IntPtr]::Zero, $LoadLibraryAsImageResource)
    if ($held -eq [IntPtr]::Zero) { throw "could not load $Dll to hold it (error $([Runtime.InteropServices.Marshal]::GetLastWin32Error()))" }
    try { & $Action } finally { [ScopeInstallerTest.Kernel32]::FreeLibrary($held) | Out-Null }
    Check (((Get-Hashes $vst3) + (Get-Hashes $aaxBundle)) -eq $before) 'nothing was touched'
}

function Step-HeldBinary {
    Write-Host "2. While a DAW holds a plugin: an upgrade, an upgrade unticking it, the uninstall"
    Test-WhileHeld $vst3Dll { $code = Invoke-Setup @(); Check ($code -ne 0) "the upgrade refuses (exit $code)" }
    if ($Aax) {
        Test-WhileHeld $aaxDll { $code = Invoke-Setup @('/COMPONENTS=vst3'); Check ($code -ne 0) "the upgrade unticking the held AAX refuses (exit $code)" }
    }
    Test-WhileHeld $vst3Dll { Invoke-Uninstall -Refused | Out-Null; Check (Test-Path -LiteralPath $uninstKey) 'the uninstall refuses: Apps still lists it' }
}

function Step-UntickAax {
    Write-Host "3. An upgrade with the AAX unticked, then one with no choice given, then ticked again"
    Check ((Invoke-Setup @('/COMPONENTS=vst3')) -eq 0) 'the setup succeeds (VST3 only)'
    Check (-not (Test-Path -LiteralPath $aaxBundle)) 'the AAX is removed'
    Check (Test-Path -LiteralPath $vst3Dll) 'the VST3 stays'
    Check ((Invoke-Setup @()) -eq 0) 'the setup succeeds (no choice given)'
    Check (-not (Test-Path -LiteralPath $aaxBundle)) 'the AAX stays unticked'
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
        Check (-not (Test-Path -LiteralPath $aaxBundle)) 'the AAX is gone'
        Check (-not (Test-Path -LiteralPath $uninstKey)) 'Apps no longer lists it'
        Check (-not (Test-Path -LiteralPath $appDir)) 'the setup''s folder is gone'
        Check (Test-Path -LiteralPath $other) 'another plugin in the VST3 folder stays'
    } finally { Remove-Item -LiteralPath $other -Recurse -Force -ErrorAction SilentlyContinue }
}

# --- Run -----------------------------------------------------------------------------------
# Checked here, after every definition above has run: test_installer.py runs this script
# without elevation, so a mistake anywhere above shows there.
if (-not [Environment]::Is64BitProcess) { Write-Host "Run this from 64-bit PowerShell (it reads the 64-bit Common Files and registry)."; exit 2 }
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { Write-Host "Run this from an elevated PowerShell: the setup installs for all users."; exit 2 }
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
    if ($script:cleared) { Remove-TestInstall }
    Restore-Aside
}
if ($script:failed) {
    Write-Host "$($script:failed) check(s) FAILED. The setup's logs: $work"
    exit 1
}
Remove-Item -LiteralPath $work -Recurse -Force
Write-Host "Every check passed."
exit 0

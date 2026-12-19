<#
    release-checks.ps1 - what make-release.ps1 and make-installer.ps1 both check, and the
    Windows release files' names. Dot-source it:  . (Join-Path $PSScriptRoot 'release-checks.ps1')

    Kept ASCII-only on purpose: Windows PowerShell 5.1 reads BOM-less scripts
    as ANSI, so non-ASCII punctuation here becomes a parse error.
#>

# The Windows release files, without their extensions (scope_feed.py PLATFORMS names the
# same files for the download feed).
function Get-ZipBaseName([string] $Version) { "BiltroyScope-$Version-Windows-x64" }
function Get-InstallerBaseName([string] $Version) { "BiltroyScope-$Version-Windows-x64-Setup" }

# Biltroy Scope's released VST3 class ID. A different ID makes hosts treat it as a different
# plugin, and existing projects lose their instances. The macOS twin,
# make-release-macos.sh, checks the same.
$ScopeVst3Cid = 'ABCDEF019182FAEB42696C7442536370'

# The built VST3 bundle at $Bundle: refuses one that reports a version other than $Version
# (hosts read moduleinfo.json, Windows reads the binary's file version; both drifted
# unnoticed to 1.0.0 in every release up to 1.0.3) or another class ID.
function Assert-Vst3Bundle([string] $Bundle, [string] $Version) {
    $p = 'Biltroy Scope'
    if (-not (Test-Path -LiteralPath $Bundle)) {
        throw "Missing $p.vst3 - build first (packaging/build-release.ps1). Looked in: $Bundle"
    }
    $info = Join-Path $Bundle 'Contents\Resources\moduleinfo.json'
    if (-not (Test-Path -LiteralPath $info)) {
        throw "$p.vst3 has no moduleinfo.json - build with packaging/build-release.ps1"
    }
    $json    = Get-Content -LiteralPath $info -Raw
    $infoVer = ($json | Select-String '"Version":\s*"([^"]+)"').Matches[0].Groups[1].Value
    $binVer  = (Get-Item -LiteralPath (Join-Path $Bundle "Contents\x86_64-win\$p.vst3")).VersionInfo.FileVersion
    if ($infoVer -ne $Version -or $binVer -ne $Version) {
        throw "$p reports moduleinfo $infoVer / file version $binVer, not $Version - bump project(... VERSION) in CMakeLists.txt and rebuild"
    }
    $cid = ($json | Select-String '"CID":\s*"([0-9A-F]+)"').Matches[0].Groups[1].Value
    if ($cid -ne $ScopeVst3Cid) {
        throw "$p has VST3 class ID $cid, not the released $ScopeVst3Cid - existing projects would not find it. Check JUCE_VST3_CAN_REPLACE_VST2 and the plugin codes"
    }
}

# $File's Authenticode signature: valid and timestamped, or a throw naming $What.
function Assert-Signed([string] $File, [string] $What) {
    $sig = Get-AuthenticodeSignature -LiteralPath $File
    if ($sig.Status -ne 'Valid') { throw "$What's Authenticode signature is $($sig.Status)" }
    if (-not $sig.TimeStamperCertificate) { throw "$What's Authenticode signature has no timestamp" }
    return $sig
}

# The AAX DLL inside a bundle.
function Get-AaxDll([string] $Aax) { Join-Path $Aax 'Contents\x64\Biltroy Scope.aaxplugin' }

# The signed AAX bundle given as -Aax: the bundle packaging/aax/sign-aax.ps1 signed (PACE and
# Authenticode in one wraptool run), never signed again. Refused unless its DLL's
# Authenticode signature is valid and timestamped and its file version is $Version. When
# sign-aax.ps1's build record is beside it, it must name $Head, built clean. Returns the
# bundle's full path.
function Assert-SignedAax([string] $Aax, [string] $Version, [string] $Head, [bool] $RequireRecord) {
    if (-not (Test-Path -LiteralPath $Aax -PathType Container)) { throw "-Aax: no bundle at $Aax" }
    $Aax = (Resolve-Path -LiteralPath $Aax).Path
    if ((Split-Path $Aax -Leaf) -ne 'Biltroy Scope.aaxplugin') { throw "-Aax must be 'Biltroy Scope.aaxplugin', not '$(Split-Path $Aax -Leaf)'" }
    $aaxDll = Get-AaxDll $Aax
    if (-not (Test-Path -LiteralPath $aaxDll -PathType Leaf)) { throw "-Aax has no DLL at $aaxDll" }
    $sig = Get-AuthenticodeSignature -LiteralPath $aaxDll
    if ($sig.Status -ne 'Valid') { throw "the AAX's Authenticode signature is $($sig.Status) - sign it with packaging/aax/sign-aax.ps1" }
    if (-not $sig.TimeStamperCertificate) { throw "the AAX's Authenticode signature has no timestamp" }
    $aaxVer = (Get-Item -LiteralPath $aaxDll).VersionInfo.FileVersion
    if ($aaxVer -ne $Version) { throw "the AAX is file version $aaxVer, not $Version" }
    if ($Aax -match '\\signed-trial\\') { throw "-Aax is a trial (sign-aax.ps1 -AllowStale): not for a release" }
    $record = "$Aax.built-from"
    if (Test-Path -LiteralPath $record) {
        $builtSha, $state = (Get-Content -LiteralPath $record -TotalCount 1).Trim() -split ' '
        if ($builtSha -ne $Head -or $state -ne 'clean') { throw "the AAX was built from '$builtSha $state', not this checkout's $Head, clean" }
        Write-Host "AAX built from $builtSha (clean), this checkout's commit"
    } elseif ($RequireRecord) {
        throw "no $record beside the AAX: a release packages only an AAX whose commit it can check (sign-aax.ps1 writes it)"
    } else {
        Write-Host "AAX: no .built-from beside it; its commit is the caller's to vouch for"
    }
    Write-Host "AAX: $Aax (Authenticode $($sig.SignerCertificate.GetNameInfo('SimpleName', $false)), file version $aaxVer)"
    return $Aax
}

# -Aax and -RequireAax as both scripts take them: '' when no AAX is packaged, else the
# checked bundle's full path.
function Resolve-AaxArgument([string] $Aax, [bool] $AaxGiven, [bool] $RequireAax, [string] $Version) {
    if ($RequireAax -and -not $Aax) { throw "-RequireAax and no -Aax: a release carries the signed AAX" }
    # Given but empty is a broken variable in the caller, never "no AAX".
    if ($AaxGiven -and [string]::IsNullOrWhiteSpace($Aax)) { throw "-Aax is empty: give the signed bundle's path, or leave -Aax out" }
    if (-not $Aax) { Write-Host "AAX: not included"; return '' }
    $head = (git -C $PSScriptRoot rev-parse HEAD 2>$null)
    return Assert-SignedAax $Aax $Version $head $RequireAax
}

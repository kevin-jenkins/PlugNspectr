<#
    installer-rehearsal.ps1 - the release's installer steps, end to end, on a CI runner,
    with a throwaway certificate in place of the release's signing service:

      1. sign the built VST3 and AAX DLLs (the release gets them signed);
      2. make-installer.ps1 -RequireAax -RequireSigned -SignedUninstallerDir: the first
         compile stops with exit 8 once Inno Setup has written the uninstaller;
      3. sign the uninstaller (copied to a .exe name, signed, put back, as the release does);
      4. the second compile, with the signed uninstaller inside;
      5. installer_test.ps1 -Aax -RequireSigned: install, upgrade, uninstall;
      6. sign the setup and check its signature.

    Only the signer differs from the release: here a self-signed certificate, trusted on this
    machine for the run and removed at the end, with a public timestamp. So it runs only on a
    throwaway runner (GITHUB_ACTIONS), as administrator.

        powershell -File packaging/installer-rehearsal.ps1 -Version 2.0.2

    Takes the bundles from build-release.ps1 -Aax (-BuildDir, default build-release).
    Exit codes: 0 every step passed; 1 a step failed (the message says which).

    Kept ASCII-only on purpose: Windows PowerShell 5.1 reads BOM-less scripts
    as ANSI, so non-ASCII punctuation here becomes a parse error.
#>
param(
    [Parameter(Mandatory = $true)][string] $Version,
    [string] $BuildDir = 'build-release',
    [string] $OutDir = '',
    [string] $TimestampServer = 'http://timestamp.digicert.com'
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'release-checks.ps1')

if ($env:GITHUB_ACTIONS -ne 'true') { throw "CI only: it trusts a throwaway certificate machine-wide for the run" }
if (-not $OutDir) { $OutDir = Join-Path $env:RUNNER_TEMP 'installer-rehearsal' }
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not [IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $repoRoot $BuildDir }
$release = Join-Path $BuildDir 'BiltroyScope_artefacts\Release'
$aax     = Join-Path $release 'AAX\Biltroy Scope.aaxplugin'
$unins   = Join-Path $OutDir 'uninstaller'
$setup   = Join-Path $OutDir "$(Get-InstallerBaseName $Version).exe"

# A code-signing certificate trusted on this machine for the run.
function New-TrustedCertificate {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=Biltroy Scope CI rehearsal' -CertStoreLocation Cert:\LocalMachine\My
    foreach ($store in 'Root', 'TrustedPublisher') {
        $s = New-Object Security.Cryptography.X509Certificates.X509Store($store, 'LocalMachine')
        $s.Open('ReadWrite'); $s.Add($cert); $s.Close()
    }
    return $cert
}

function Remove-TrustedCertificate($Cert) {
    foreach ($store in 'My', 'Root', 'TrustedPublisher') {
        $s = New-Object Security.Cryptography.X509Certificates.X509Store($store, 'LocalMachine')
        $s.Open('ReadWrite'); $s.Remove($Cert); $s.Close()
    }
}

# Sign a PE file whatever its extension (Authenticode picks the format by extension, so a
# copy named .exe is signed and put back), then check it as the release does.
function Set-Signature([string] $File, $Cert) {
    $tmp = Join-Path $OutDir 'signing.exe'
    Copy-Item -LiteralPath $File -Destination $tmp -Force
    $r = Set-AuthenticodeSignature -FilePath $tmp -Certificate $Cert -TimestampServer $TimestampServer -HashAlgorithm SHA256
    if ($r.Status -ne 'Valid') { throw "signing $File failed: $($r.Status) $($r.StatusMessage)" }
    Copy-Item -LiteralPath $tmp -Destination $File -Force
    Remove-Item -LiteralPath $tmp -Force
    Assert-Signed $File $File | Out-Null
    Write-Host "signed: $File"
}

function Invoke-MakeInstaller {
    powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'make-installer.ps1') -Version $Version `
        -BuildDir $BuildDir -OutDir $OutDir -Aax $aax -RequireAax -RequireSigned -SignedUninstallerDir $unins
    return $LASTEXITCODE
}

New-Item -ItemType Directory -Force $OutDir | Out-Null
$cert = New-TrustedCertificate
try {
    Write-Host "1. The VST3 and the AAX, signed"
    Set-Signature (Join-Path $release 'VST3\Biltroy Scope.vst3\Contents\x86_64-win\Biltroy Scope.vst3') $cert
    Set-Signature (Get-AaxDll $aax) $cert

    Write-Host "2. The first compile stops for the uninstaller's signature"
    $code = Invoke-MakeInstaller
    if ($code -ne 8) { throw "the first compile ended with exit $code, not 8" }
    $e32 = @(Get-ChildItem -LiteralPath $unins -Filter 'uninst-*.e32')
    if ($e32.Count -ne 1) { throw "$($e32.Count) uninstallers in $unins, 1 expected" }

    Write-Host "3. The uninstaller, signed"
    Set-Signature $e32[0].FullName $cert

    Write-Host "4. The second compile, with the signed uninstaller"
    $code = Invoke-MakeInstaller
    if ($code -ne 0) { throw "the second compile ended with exit $code" }

    Write-Host "5. Install, upgrade and uninstall"
    powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'installer_test.ps1') -Setup $setup -Aax -RequireSigned
    if ($LASTEXITCODE -ne 0) { throw "installer_test.ps1 failed (exit $LASTEXITCODE)" }

    Write-Host "6. The setup, signed"
    Set-Signature $setup $cert
} finally {
    Remove-TrustedCertificate $cert
}
Write-Host "The installer rehearsal passed: $setup"

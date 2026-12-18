<#
    build-release.ps1 - build the Windows release plugins with CMake.

        powershell -File packaging/build-release.ps1 [-JuceDir C:\path\to\JUCE] [-BuildDir build-release] [-Aax]

    Then package with make-release.ps1 (same -BuildDir).

    Builds Biltroy Scope (VST3, Release, x64); with -Aax the AAX too (unsigned:
    packaging/aax/sign-aax.ps1 signs it), and beside it <bundle>.built-from, the
    commit it was built from and whether the plugin's sources were clean
    ("<sha> clean|dirty"), which sign-aax.ps1 checks against its checkout
    from the top-level CMakeLists.txt: the same source lists CI compiles and
    the macOS release uses.

    -JuceDir defaults to $env:JUCE_DIR, then `git config scope.juceDir` (or its old name, pns.juceDir), then
    the CMake default (C:/Program Files/JUCE).

    Fails if a bundle comes out without its VST3 manifest (moduleinfo.json).

    Kept ASCII-only on purpose: Windows PowerShell 5.1 reads BOM-less scripts
    as ANSI, so non-ASCII punctuation here becomes a parse error.
#>
param(
    [string] $JuceDir = $env:JUCE_DIR,
    [string] $BuildDir = 'build-release',
    [switch] $Aax
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not [System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $repoRoot $BuildDir }

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $cmake = & $vswhere -latest -find 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe' |
            Select-Object -First 1
    }
}
if (-not $cmake) { throw "cmake not found - install it or Visual Studio's CMake component" }

if (-not $JuceDir) { $JuceDir = & git -C $repoRoot config --get scope.juceDir }
if (-not $JuceDir) { $JuceDir = & git -C $repoRoot config --get pns.juceDir }   # its old name
$cfg = @('-S', $repoRoot, '-B', $BuildDir, '-A', 'x64')
if ($JuceDir) {
    if (-not (Test-Path (Join-Path $JuceDir 'CMakeLists.txt'))) { throw "No JUCE checkout at $JuceDir" }
    $cfg += "-DJUCE_DIR=$((Resolve-Path $JuceDir).Path -replace '\\','/')"
}

& $cmake @cfg
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }

$bundles = @(
    @{ Target = 'BiltroyScope';    Product = 'Biltroy Scope' }
)
# Remove the last build's bundles first, so a target that fails to build
# can't leave an older bundle behind for make-release.ps1 to package.
foreach ($b in $bundles) {
    $old = Join-Path $BuildDir "$($b.Target)_artefacts\Release\VST3\$($b.Product).vst3"
    if (Test-Path $old) { Remove-Item $old -Recurse -Force }
    $old = Join-Path $BuildDir "$($b.Target)_artefacts\Release\AAX\$($b.Product).aaxplugin"
    foreach ($o in @($old, "$old.built-from")) { if (Test-Path $o) { Remove-Item $o -Recurse -Force } }
}

# The commit the AAX is built from, read before the build: a commit made while it
# builds must not be recorded as this build's.
$sources = @('Source', 'Resources', 'theme', 'CMakeLists.txt')
if ($Aax) {
    $sha = & git -C $repoRoot rev-parse HEAD
    if ($LASTEXITCODE -ne 0 -or -not $sha) { throw "cannot read the commit with git: the AAX needs its .built-from record" }
    $dirty = & git -C $repoRoot status --porcelain -- @sources
    if ($LASTEXITCODE -ne 0) { throw "git status failed: the AAX needs its .built-from record" }
    $state = if ($dirty) { 'dirty' } else { 'clean' }
}

$targets = @('BiltroyScope_VST3')
if ($Aax) { $targets += 'BiltroyScope_AAX' }
& $cmake --build $BuildDir --config Release --parallel --target @targets
if ($LASTEXITCODE -ne 0) { throw "Release build failed" }

foreach ($b in $bundles) {
    $info = Join-Path $BuildDir "$($b.Target)_artefacts\Release\VST3\$($b.Product).vst3\Contents\Resources\moduleinfo.json"
    if (-not (Test-Path $info)) { throw "$($b.Product) built but has no moduleinfo.json - the VST3 manifest step did not run" }
    $ver = ((Get-Content $info -Raw) | Select-String '"Version":\s*"([^"]+)"').Matches[0].Groups[1].Value
    Write-Host "$($b.Product) OK - moduleinfo.json Version $ver"
    if ($Aax) {
        $aaxBundle = Join-Path $BuildDir "$($b.Target)_artefacts\Release\AAX\$($b.Product).aaxplugin"
        $dll = Join-Path $aaxBundle "Contents\x64\$($b.Product).aaxplugin"
        if (-not (Test-Path $dll -PathType Leaf)) { throw "$($b.Product) AAX built but has no $dll" }
        $fv = (Get-Item $dll).VersionInfo.FileVersion
        if ($fv -ne $ver) { throw "$($b.Product) AAX is file version $fv, the VST3 $ver" }
        # ASCII, one line, as sign-aax.ps1 reads it.
        [IO.File]::WriteAllText("$aaxBundle.built-from", "$sha $state`n", [Text.Encoding]::ASCII)
        Write-Host "$($b.Product) AAX OK - file version $fv, built from $sha ($state)"
    }
}

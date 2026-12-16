<#
    build-release.ps1 - build the Windows release plugins with CMake.

        powershell -File packaging/build-release.ps1 [-JuceDir C:\path\to\JUCE] [-BuildDir build-release]

    Then package with make-release.ps1 (same -BuildDir).

    Builds PlugNspectr Pre and Post and Biltroy Scope (VST3, Release, x64)
    from the top-level CMakeLists.txt: the same source lists CI compiles and
    the macOS release uses. The committed Projucer .sln/.vcxproj are not used
    for releases: they list their sources by hand and fell behind CMake
    (PostTabs.cpp and Plot.cpp were missing), so a release built from them
    could fail to link while CI was green.

    -JuceDir defaults to $env:JUCE_DIR, then `git config pns.juceDir`, then
    the CMake default (C:/Program Files/JUCE).

    Fails if a bundle comes out without its VST3 manifest (moduleinfo.json).

    Kept ASCII-only on purpose: Windows PowerShell 5.1 reads BOM-less scripts
    as ANSI, so non-ASCII punctuation here becomes a parse error.
#>
param(
    [string] $JuceDir = $env:JUCE_DIR,
    [string] $BuildDir = 'build-release'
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

if (-not $JuceDir) { $JuceDir = & git -C $repoRoot config --get pns.juceDir }
$cfg = @('-S', $repoRoot, '-B', $BuildDir, '-A', 'x64')
if ($JuceDir) {
    if (-not (Test-Path (Join-Path $JuceDir 'CMakeLists.txt'))) { throw "No JUCE checkout at $JuceDir" }
    $cfg += "-DJUCE_DIR=$((Resolve-Path $JuceDir).Path -replace '\\','/')"
}

& $cmake @cfg
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }

$bundles = @(
    @{ Target = 'PlugNspectrPre';  Product = 'PlugNspectrPre' },
    @{ Target = 'PlugNspectrPost'; Product = 'PlugNspectrPost' },
    @{ Target = 'BiltroyScope';    Product = 'Biltroy Scope' }
)
# Remove the last build's bundles first, so a target that fails to build
# can't leave an older bundle behind for make-release.ps1 to package.
foreach ($b in $bundles) {
    $old = Join-Path $BuildDir "$($b.Target)_artefacts\Release\VST3\$($b.Product).vst3"
    if (Test-Path $old) { Remove-Item $old -Recurse -Force }
}

$targets = @('PlugNspectrPre_VST3', 'PlugNspectrPost_VST3', 'BiltroyScope_VST3')
& $cmake --build $BuildDir --config Release --parallel --target @targets
if ($LASTEXITCODE -ne 0) { throw "Release build failed" }

foreach ($b in $bundles) {
    $info = Join-Path $BuildDir "$($b.Target)_artefacts\Release\VST3\$($b.Product).vst3\Contents\Resources\moduleinfo.json"
    if (-not (Test-Path $info)) { throw "$($b.Product) built but has no moduleinfo.json - the VST3 manifest step did not run" }
    $ver = ((Get-Content $info -Raw) | Select-String '"Version":\s*"([^"]+)"').Matches[0].Groups[1].Value
    Write-Host "$($b.Product) OK - moduleinfo.json Version $ver"
}

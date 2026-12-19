# Configure, build, and run the Biltroy Scope unit tests (doctest).
# Usage:  powershell -File tools/tests/run-tests.ps1   (Windows, run from anywhere)
#         pwsh tools/tests/run-tests.ps1               (macOS, or Windows with PowerShell 7)
#         ... -JuceDir C:\path\to\JUCE
# -JuceDir defaults to $env:JUCE_DIR, then to the CMake cache value
# (C:\Program Files\JUCE on a fresh build folder). CI passes a pinned checkout.
# On a Mac, tell the pre-push hook once per clone:
#   git config scope.juceDir /path/to/JUCE   (pns.juceDir, its old name, still works)

param([string]$JuceDir = $env:JUCE_DIR)

$onWindows = $env:OS -eq 'Windows_NT'

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake -and $onWindows) { $cmake = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" }
if (-not $cmake) { Write-Host "cmake not found on PATH" -ForegroundColor Red; exit 1 }

$src = Join-Path $PSScriptRoot "../render-harness"
$bld = Join-Path $src "build"
$suites = @("ScopeTests", "ScopeUiTests")   # the Scope build: the only one that ships

# Release either way: multi-config generators (Visual Studio, Xcode) take it
# from --config and ignore this; single-config ones (Makefiles, Ninja) build
# the type set here.
$cfgArgs = @("-S", $src, "-B", $bld, "-DCMAKE_BUILD_TYPE=Release")
$cache = Join-Path $bld "CMakeCache.txt"
if (-not $JuceDir -and -not $onWindows -and -not (Test-Path $cache)) {
    Write-Host "Where is JUCE? Pass -JuceDir, set JUCE_DIR, or run: git config scope.juceDir /path/to/JUCE" -ForegroundColor Red
    exit 1
}
if ($JuceDir) {
    if (-not (Test-Path (Join-Path $JuceDir "CMakeLists.txt"))) { Write-Host "No JUCE checkout at $JuceDir" -ForegroundColor Red; exit 1 }
    $cfgArgs += "-DJUCE_DIR=$((Resolve-Path $JuceDir).Path -replace '\\','/')"
}

# Output is kept quiet on success and printed in full on failure, so a broken
# build is readable in the CI log as well as at the pre-push prompt.
$log = & $cmake @cfgArgs 2>&1
if ($LASTEXITCODE -ne 0) { $log | Write-Host; Write-Host "CMake configure failed" -ForegroundColor Red; exit 1 }

# A job count, not a bare --parallel: Makefiles read that as "no limit".
$buildArgs = @("--build", $bld, "--config", "Release", "--parallel", [Environment]::ProcessorCount, "--target") + $suites + @("RenderHarness", "ScopeShots")
# Make stops at the first failing target; -k carries on, so one (costly) macOS
# CI run reports every compile error. Make only: Ninja and Xcode read -k otherwise.
$generator = Select-String -Path $cache -Pattern '^CMAKE_GENERATOR:INTERNAL=(.*)$' |
             ForEach-Object { $_.Matches[0].Groups[1].Value } | Select-Object -First 1
if ($generator -eq "Unix Makefiles") { $buildArgs += @("--", "-k") }
$log = & $cmake @buildArgs 2>&1
if ($LASTEXITCODE -ne 0) { $log | Write-Host; Write-Host "Build failed" -ForegroundColor Red; exit 1 }

# Run the Release binaries just built, never a stale Debug or older one that
# an earlier configuration left in the same build folder.
$exeName = if ($onWindows) { "{0}.exe" } else { "{0}" }
$fail = 0
foreach ($t in $suites) {
    Write-Host "`n=== $t ===" -ForegroundColor Cyan
    $exe = Join-Path $bld ("{0}_artefacts/Release/$exeName" -f $t)
    if (-not (Test-Path $exe -PathType Leaf)) { Write-Host "$exe not found" -ForegroundColor Red; $fail = 1; continue }
    & $exe
    if ($LASTEXITCODE -ne 0) { $fail = 1 }
}

# ScopeShots, the release screenshots (tools/render-harness/README.md): a
# quick run of two shots on its generated music must write each window at
# the size the shot asks for (social is not the window's default size), and
# not blank (a one-color PNG of either size is a few kB at most; the shots
# are about three times the minimum), so the program can't rot between
# releases.
Write-Host "`n=== ScopeShots (smoke) ===" -ForegroundColor Cyan
$shots = Join-Path $bld ("ScopeShots_artefacts/Release/$exeName" -f "ScopeShots")
$shotDir = Join-Path ([IO.Path]::GetTempPath()) ("scopeshots-" + [Guid]::NewGuid().ToString("N"))
if (-not (Test-Path $shots -PathType Leaf)) { Write-Host "$shots not found" -ForegroundColor Red; $fail = 1 }
else {
    & $shots $shotDir --quick social pre-panel
    if ($LASTEXITCODE -ne 0) { Write-Host "ScopeShots failed" -ForegroundColor Red; $fail = 1 }
    foreach ($s in @(@{ Name = "social"; W = 1200; H = 630; Min = 40KB }, @{ Name = "pre-panel"; W = 440; H = 380; Min = 8KB })) {
        $png = Join-Path $shotDir "$($s.Name).png"
        if (-not (Test-Path $png -PathType Leaf)) { Write-Host "no $png" -ForegroundColor Red; $fail = 1; continue }
        # A PNG's size is in its IHDR chunk: big-endian width and height at
        # bytes 16 and 20. [int] first: Windows PowerShell shifts a byte as a byte.
        $bytes = [IO.File]::ReadAllBytes($png)
        $be = { param($i) ([int]$bytes[$i] -shl 24) -bor ([int]$bytes[$i + 1] -shl 16) -bor ([int]$bytes[$i + 2] -shl 8) -bor [int]$bytes[$i + 3] }
        $w = & $be 16
        $ht = & $be 20
        $kb = [math]::Round($bytes.Length / 1024)
        if ($w -eq $s.W -and $ht -eq $s.H -and $bytes.Length -ge $s.Min) { Write-Host "$($s.Name).png: $w x $ht, $kb kB" }
        else { Write-Host "$($s.Name).png is $w x $ht, $kb kB (want $($s.W) x $($s.H), at least $($s.Min / 1KB) kB)" -ForegroundColor Red; $fail = 1 }
    }
    Remove-Item -Recurse -Force -LiteralPath $shotDir -ErrorAction SilentlyContinue
}

# The packaging scripts' tests (packaging/test_*.py: the download feed, the signature
# check and the Windows installer). Run as files: "-m unittest packaging..." would import
# the PyPI "packaging" module where it is installed. test_installer.py skips off Windows.
Write-Host "`n=== Packaging tests ===" -ForegroundColor Cyan
$python = @("python3", "python") | ForEach-Object { Get-Command $_ -ErrorAction SilentlyContinue } |
          Where-Object { $_.Source -notlike "*\WindowsApps\*" } | Select-Object -First 1
if (-not $python) { Write-Host "Python 3 not found on PATH (the packaging tests need it)" -ForegroundColor Red; $fail = 1 }
else {
    foreach ($t in Get-ChildItem (Join-Path $PSScriptRoot "../../packaging") -Filter "test_*.py" | Sort-Object Name) {
        Write-Host $t.Name
        & $python.Source $t.FullName
        if ($LASTEXITCODE -ne 0) { Write-Host "$($t.Name) failed" -ForegroundColor Red; $fail = 1 }
    }
}
exit $fail

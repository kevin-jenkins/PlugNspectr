# Configure, build, and run the PlugNspectr unit tests (doctest).
# Usage:  powershell -File tools/tests/run-tests.ps1   (run from anywhere)
#         powershell -File tools/tests/run-tests.ps1 -JuceDir C:\path\to\JUCE
# -JuceDir defaults to the CMake cache value (C:\Program Files\JUCE on a fresh
# build folder). CI passes a pinned checkout.

param([string]$JuceDir = "")

$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) { $cmake = "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" }

$src = Join-Path $PSScriptRoot "..\render-harness"
$bld = Join-Path $src "build"

$cfgArgs = @("-S", $src, "-B", $bld)
if ($JuceDir) {
    if (-not (Test-Path (Join-Path $JuceDir "CMakeLists.txt"))) { Write-Host "No JUCE checkout at $JuceDir" -ForegroundColor Red; exit 1 }
    $cfgArgs +="-DJUCE_DIR=$((Resolve-Path $JuceDir).Path -replace '\\','/')"
}

# Output is kept quiet on success and printed in full on failure, so a broken
# build is readable in the CI log as well as at the pre-push prompt.
$log = & $cmake @cfgArgs 2>&1
if ($LASTEXITCODE -ne 0) { $log | Write-Host; Write-Host "CMake configure failed" -ForegroundColor Red; exit 1 }

$log = & $cmake --build $bld --config Release --parallel --target PnsTests PnsTestsPre PnsTestsUi PnsTestsScope PnsTestsScopeUi RenderHarness 2>&1
if ($LASTEXITCODE -ne 0) { $log | Write-Host; Write-Host "Build failed" -ForegroundColor Red; exit 1 }

$fail = 0
foreach ($t in @("PnsTests", "PnsTestsPre", "PnsTestsUi", "PnsTestsScope", "PnsTestsScopeUi")) {
    Write-Host "`n=== $t ===" -ForegroundColor Cyan
    $exe = Get-ChildItem $bld -Recurse -Filter "$t.exe" | Select-Object -First 1
    if (-not $exe) { Write-Host "$t.exe not found" -ForegroundColor Red; $fail = 1; continue }
    & $exe.FullName
    if ($LASTEXITCODE -ne 0) { $fail = 1 }
}
exit $fail

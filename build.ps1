$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $Root "build"
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$CommonFlags = @(
    "-std=c++20",
    "-O2",
    "-Wall",
    "-Wextra",
    "-DUNICODE",
    "-D_UNICODE",
    "-D_WIN32_WINNT=0x0A00",
    "-DWINVER=0x0A00",
    "-DNTDDI_VERSION=0x0A000005"
)

Write-Host "[1/5] Building and running core unit tests..."
$TestExe = Join-Path $BuildDir "test_core.exe"
& g++ @CommonFlags `
    (Join-Path $Root "tests\test_core.cpp") `
    (Join-Path $Root "src\wheel_math.cpp") `
    (Join-Path $Root "src\sound_synth.cpp") `
    (Join-Path $Root "src\pinned_store.cpp") `
    (Join-Path $Root "src\window_enum.cpp") `
    (Join-Path $Root "installer\install_ops.cpp") `
    -static -static-libgcc -static-libstdc++ `
    -ldwmapi -lole32 -lshell32 -lpsapi -lversion -luuid -lgdi32 -luser32 -ladvapi32 `
    -o $TestExe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $TestExe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[2/5] Building standalone alt-tab-wheel.exe..."
$AppExe = Join-Path $BuildDir "alt-tab-wheel.exe"
$Sources = @(
    (Join-Path $Root "src\guids.cpp"),
    (Join-Path $Root "src\wheel_math.cpp"),
    (Join-Path $Root "src\sound_synth.cpp"),
    (Join-Path $Root "src\pinned_store.cpp"),
    (Join-Path $Root "src\audio_engine.cpp"),
    (Join-Path $Root "src\window_enum.cpp"),
    (Join-Path $Root "src\renderer.cpp"),
    (Join-Path $Root "src\app.cpp"),
    (Join-Path $Root "src\main.cpp")
)

$LinkFlags = @(
    "-mwindows",
    "-municode",
    "-static",
    "-static-libgcc",
    "-static-libstdc++",
    "-ld3d11",
    "-ldxgi",
    "-ld2d1",
    "-ldwrite",
    "-ldcomp",
    "-ldwmapi",
    "-ldsound",
    "-lole32",
    "-lshell32",
    "-lpsapi",
    "-lversion",
    "-luuid",
    "-ldxguid",
    "-lgdi32",
    "-luser32",
    "-ladvapi32"
)

& g++ @CommonFlags @Sources @LinkFlags -o $AppExe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[3/5] Running app smoke test..."
$SmokeOut = & $AppExe --smoke-test 2>&1 | Out-String
$SmokeCode = $LASTEXITCODE
Write-Host $SmokeOut.Trim()
if ($SmokeCode -ne 0) { exit $SmokeCode }

Write-Host "[4/5] Building single-file AltTabWheel-Setup.exe..."
$ResObj = Join-Path $BuildDir "installer_res.o"
Push-Location $Root
try {
    & windres -i "installer/installer.rc" -o "build/installer_res.o" -O coff
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} finally {
    Pop-Location
}

$SetupExe = Join-Path $BuildDir "AltTabWheel-Setup.exe"
$SetupLink = @(
    "-mwindows",
    "-municode",
    "-static",
    "-static-libgcc",
    "-static-libstdc++",
    "-lcomctl32",
    "-lole32",
    "-lshell32",
    "-luuid",
    "-ladvapi32",
    "-luser32",
    "-lgdi32"
)

& g++ @CommonFlags `
    (Join-Path $Root "installer\install_ops.cpp") `
    (Join-Path $Root "installer\installer_main.cpp") `
    $ResObj `
    @SetupLink `
    -o $SetupExe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[5/5] Running installer smoke test..."
$SetupSmokeOut = & $SetupExe --smoke-test 2>&1 | Out-String
$SetupSmokeCode = $LASTEXITCODE
Write-Host $SetupSmokeOut.Trim()
if ($SetupSmokeCode -ne 0) { exit $SetupSmokeCode }

$ReleaseDir = Join-Path $Root "release"
New-Item -ItemType Directory -Force -Path $ReleaseDir | Out-Null
$ReleaseSetup = Join-Path $ReleaseDir "AltTabWheel-Setup.exe"
Copy-Item -Force $SetupExe $ReleaseSetup

Write-Host "Build complete: $AppExe"
Write-Host "Installer ready: $SetupExe"
Write-Host "Release synced: $ReleaseSetup"

# EUM Emulator - Windows build script (MSVC 2022 + Qt 6.5).
# Usage: powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Config Release
param(
    [ValidateSet("Debug", "Release")]
    [string]$Config = "Release",
    [string]$QtDir = $env:QT_ROOT,
    [switch]$SkipTests
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build"

function Find-VsDevShell {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw "vswhere not found: install Visual Studio 2022 with the C++ workload." }
    $path = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
                        -property installationPath
    if (-not $path) { throw "MSVC x64 toolset not found." }
    return (Join-Path $path "Common7\Tools\Microsoft.VisualStudio.DevShell.dll")
}

Write-Host "[1/4] entering Visual Studio developer shell" -ForegroundColor Cyan
Import-Module (Find-VsDevShell)
Enter-VsDevShell -VsInstallPath (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent (Get-Module -ListAvailable Microsoft.VisualStudio.DevShell | Select-Object -First 1).Path))) -SkipAutomaticLocation -DevCmdArguments "-arch=x64"

Write-Host "[2/4] configuring" -ForegroundColor Cyan
$cmakeArgs = @(
    "-S", $root, "-B", $build, "-G", "Ninja",
    "-DCMAKE_BUILD_TYPE=$Config",
    "-DEUM_SANITIZE=OFF"
)
if ($QtDir) { $cmakeArgs += "-DCMAKE_PREFIX_PATH=$QtDir" }
cmake @cmakeArgs

Write-Host "[3/4] building" -ForegroundColor Cyan
cmake --build $build --config $Config

if (-not $SkipTests) {
    Write-Host "[4/4] running tests" -ForegroundColor Cyan
    & (Join-Path $build "core\eum_tests.exe")
    if ($LASTEXITCODE -ne 0) { throw "core tests failed" }
}

Write-Host "done -> $build" -ForegroundColor Green

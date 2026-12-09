# EUM Emulator - packaging: stage binaries + Qt, sign, then build the installer.
# Usage: powershell -File scripts/package.ps1 -Version 0.1.0 [-Sign]
param(
    [string]$Version = "0.1.0",
    [switch]$Sign,
    [string]$CertThumbprint = $env:EUM_CERT_THUMBPRINT,
    [string]$TimestampUrl = "http://timestamp.digicert.com"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build"
$dist = Join-Path $root "dist"
$app = Join-Path $dist "app"

Remove-Item $dist -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $app, (Join-Path $dist "licenses"), (Join-Path $app "qemu") | Out-Null

Write-Host "[1/4] staging binaries" -ForegroundColor Cyan
Copy-Item (Join-Path $build "ui\$Version\eum_ui.exe") $app -ErrorAction SilentlyContinue
Copy-Item (Join-Path $build "core\eum.exe") $app

# Qt runtime: use windeployqt so we only ship the modules actually imported.
$windeploy = Join-Path $env:QT_ROOT "bin\windeployqt.exe"
if (Test-Path $windeploy) {
    & $windeploy --release --no-translations --no-system-d3d-compiler --no-opengl-sw `
                 --no-quick-import (Join-Path $app "eum_ui.exe")
} else {
    Write-Warning "windeployqt not found; Qt DLLs must be copied manually."
}

Write-Host "[2/4] staging QEMU + licenses + GPL source offer" -ForegroundColor Cyan
Copy-Item (Join-Path $root "dist-qemu\*") (Join-Path $app "qemu") -Recurse
Copy-Item (Join-Path $root "THIRD_PARTY_LICENSES.md") (Join-Path $dist "licenses")
Copy-Item (Join-Path $root "LICENSE") (Join-Path $dist "licenses\EUM-LICENSE.txt")
# GPLv2 compliance: the exact source tarball must sit next to the binary.
Copy-Item (Join-Path $root "dist-source\eum-qemu-src-$Version.tar.xz") (Join-Path $dist "licenses") -ErrorAction SilentlyContinue

Write-Host "[3/4] signing" -ForegroundColor Cyan
if ($Sign) {
    if (-not $CertThumbprint) { throw "Set -CertThumbprint or EUM_CERT_THUMBPRINT to sign." }
    $signtool = (Get-Command signtool.exe -ErrorAction SilentlyContinue).Source
    if (-not $signtool) { throw "signtool.exe not found (Windows SDK)." }
    Get-ChildItem $app -Recurse -Include *.exe, *.dll | ForEach-Object {
        & $signtool sign /sha1 $CertThumbprint /fd SHA256 /tr $TimestampUrl /td SHA256 $_.FullName
        if ($LASTEXITCODE -ne 0) { throw "signing failed for $($_.Name)" }
    }
    # Verify: a partially signed bundle is worse than an unsigned one.
    Get-ChildItem $app -Recurse -Include *.exe, *.dll | ForEach-Object {
        & $signtool verify /pa /q $_.FullName
        if ($LASTEXITCODE -ne 0) { throw "signature verification failed for $($_.Name)" }
    }
}

Write-Host "[4/4] building installer" -ForegroundColor Cyan
& makensis /DVERSION=$Version "/DOUTDIR=$dist" (Join-Path $root "installer\eum.nsi")
if ($LASTEXITCODE -ne 0) { throw "makensis failed" }
if ($Sign) {
    & signtool sign /sha1 $CertThumbprint /fd SHA256 /tr $TimestampUrl /td SHA256 `
        (Join-Path $dist "eum-setup-$Version.exe")
}

$size = "{0:N1} GB" -f ((Get-ChildItem $dist -Recurse | Measure-Object Length -Sum).Sum / 1GB)
Write-Host "installer ready: $dist\eum-setup-$Version.exe ($size)" -ForegroundColor Green
if (([double]($size -replace "[^\d\.]", "")) -gt 1.5) {
    Write-Warning "Installer is over the 1.5 GB budget - trim the system image first (docs/03)."
}

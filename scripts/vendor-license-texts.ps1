# EUM Emulator - vendor the canonical license texts that must ship with the
# installer. Run once before the first release and commit the results.
# (This repo was initialised without network access to the license hosts, which
# is why LICENSE currently carries the short-form notice plus the URL.)
param([string]$OutDir = "licenses-text")

$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$targets = @(
    @{ Url = "https://www.apache.org/licenses/LICENSE-2.0.txt";                 File = "LICENSE-APACHE-2.0.txt" },
    @{ Url = "https://www.gnu.org/licenses/old-licenses/gpl-2.0.txt";           File = "LICENSE-GPL-2.0.txt" },
    @{ Url = "https://www.gnu.org/licenses/lgpl-3.0.txt";                       File = "LICENSE-LGPL-3.0.txt" },
    @{ Url = "https://opensource.org/license/bsd-3-clause";                     File = "LICENSE-BSD-3-Clause.txt" },
    @{ Url = "https://opensource.org/license/mit";                              File = "LICENSE-MIT.txt" }
)

foreach ($t in $targets) {
    $dest = Join-Path $OutDir $t.File
    Write-Host "fetching $($t.File)"
    Invoke-WebRequest -Uri $t.Url -OutFile $dest -UseBasicParsing
    # Sanity check: a license file shorter than 400 bytes is a failed download page.
    if ((Get-Item $dest).Length -lt 400) { throw "$($t.File) looks truncated" }
}

Write-Host "done. Copy $OutDir into dist/licenses/ before packaging (see scripts/package.ps1)."

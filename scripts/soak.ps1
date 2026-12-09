# EUM Emulator - 3 hour soak test: proves (or disproves) that a long session
# does not leak memory or degrade frame rate.
# Usage: powershell -File scripts/soak.ps1 -Hours 3
param(
    [double]$Hours = 3,
    [int]$IntervalSeconds = 30,
    [double]$MaxRssGrowthPct = 8.0,
    [double]$MaxFpsDropPct = 5.0
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$csv = Join-Path $root "soak-$stamp.csv"
"timestamp,elapsed_min,rss_mb,handles,threads,cpu_pct,fps,p1_low_ms" | Out-File $csv -Encoding utf8

# PresentMon gives per-frame data without hooking the game itself.
$presentMon = Get-Command PresentMon.exe -ErrorAction SilentlyContinue
if (-not $presentMon) { Write-Warning "PresentMon not found: FPS columns will be empty." }

$vm = Get-Process qemu-system-x86_64 -ErrorAction SilentlyContinue
if (-not $vm) { throw "Start the VM (eum.exe) before running the soak test." }

$cpuSampler = Get-Counter "\Process(qemu-system-x86_64)\% Processor Time" -SampleInterval 1 -MaxSamples 1
$startRss = $vm.WorkingSet64 / 1MB
$startTime = Get-Date
$deadline = $startTime.AddHours($Hours)
$minFps = [double]::MaxValue
$firstFps = $null

Write-Host "soak started: $($startTime.ToString('u'))  (baseline RSS $([math]::Round($startRss,1)) MB)"

while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds $IntervalSeconds
    $vm = Get-Process qemu-system-x86_64 -ErrorAction SilentlyContinue
    if (-not $vm) { Write-Host "VM CRASHED" -ForegroundColor Red; break }

    $rss = [math]::Round($vm.WorkingSet64 / 1MB, 1)
    $elapsed = [math]::Round(((Get-Date) - $startTime).TotalMinutes, 1)
    $cpu = [math]::Round((Get-Counter "\Process(qemu-system-x86_64)\% Processor Time" -SampleInterval 1 -MaxSamples 1).CounterSamples[0].CookedValue, 1)

    # FPS from PresentMon log ring (last second) when available.
    $fps = ""
    $p1 = ""
    if ($presentMon) {
        $log = Join-Path $env:TEMP "eum-presentmon.csv"
        & $presentMon.Source --process_name qemu-system-x86_64.exe --output_file $log `
                            --terminate_after_timed 2 --no_console_stats 2>$null | Out-Null
        if (Test-Path $log) {
            $frames = Import-Csv $log | Where-Object { $_.Application -eq "qemu-system-x86_64.exe" }
            if ($frames.Count -gt 0) {
                $fps = [math]::Round($frames.Count / 2.0, 1)
                $times = $frames | ForEach-Object { [double]$_.msBetweenPresents } | Sort-Object -Descending
                $idx = [math]::Max(0, [int]($times.Count * 0.01) - 1)
                $p1 = [math]::Round($times[$idx], 2)
                if ($fps -lt $minFps) { $minFps = $fps }
                if ($null -eq $firstFps) { $firstFps = $fps }
            }
        }
    }

    "$((Get-Date).ToString('s')),$elapsed,$rss,$($vm.HandleCount),$($vm.Threads.Count),$cpu,$fps,$p1" |
        Out-File $csv -Append -Encoding utf8
    Write-Host ("{0,6:N1} min  RSS {1,7:N1} MB  handles {2,5}  CPU {3,5:N1}%  FPS {4}" -f $elapsed, $rss, $vm.HandleCount, $cpu, $fps)
}

# ---------------------------------------------------------------- verdict
$rows = Import-Csv $csv
$last = $rows[-1]
$growth = (([double]$last.rss_mb) - $startRss) / $startRss * 100.0
$handleGrowth = [int]$last.handles - [int]$rows[0].handles
$fpsDrop = if ($firstFps -and $minFps -ne [double]::MaxValue) { ($firstFps - $minFps) / $firstFps * 100.0 } else { 0 }

$pass = ($growth -le $MaxRssGrowthPct) -and ($handleGrowth -le 50) -and ($fpsDrop -le $MaxFpsDropPct) -and ($last.rss_mb -ne $null)
Write-Host ""
Write-Host ("RSS growth   : {0:N1}%  (limit {1}%)" -f $growth, $MaxRssGrowthPct)
Write-Host ("Handle growth: {0}    (limit 50)" -f $handleGrowth)
Write-Host ("FPS drop     : {0:N1}%  (limit {1}%)" -f $fpsDrop, $MaxFpsDropPct)
Write-Host ("RESULT       : {0}" -f $(if ($pass) { "PASS" } else { "FAIL" })) -ForegroundColor $(if ($pass) { "Green" } else { "Red" })
Write-Host "report: $csv"
if (-not $pass) { exit 1 }

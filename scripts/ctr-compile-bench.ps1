# Times a C compiler over the C that 3dsrecomp generated for a 3DS game (docs/CTR_RUNTIME.md, "Measured").
# Reads the generated folder, writes objects to -Out; never commit either.
#
#   scripts/ctr-compile-bench.ps1 -Src <port\code> -Out <objects> -Compiler gcc -Flags '-O1','-ffp-contract=off','-w' -Jobs 11
#   scripts/ctr-compile-bench.ps1 -Src <port\code> -Out <objects> -Compiler <tcc.exe> -Flags '-B<tccdir>','-w' -Jobs 1
#
# Prints one line per file (seconds, peak working set) and a summary: wall time, sum of per-file times,
# the slowest file, the largest single-process peak and the largest sum of working sets at one time.
# Each compiler runs at below-normal priority.
param(
    [Parameter(Mandatory)][string]$Src,
    [Parameter(Mandatory)][string]$Out,
    [Parameter(Mandatory)][string]$Compiler,
    [string[]]$Flags = @(),
    [int]$Jobs = 1,
    [string]$Filter = '*.c',
    [switch]$PerFile,
    # the process that does the work when -Compiler is a driver: cc1 for gcc
    [string]$Child = ''
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$files = @(Get-ChildItem $Src -Filter $Filter | Sort-Object Length -Descending)  # biggest first: better packing
$queue = [System.Collections.Generic.Queue[object]]::new([object[]]$files)
$running = @()
$results = @()
$peakTotal = 0
$childPeak = 0
$failed = 0
$clock = [Diagnostics.Stopwatch]::StartNew()
while ($queue.Count -gt 0 -or $running.Count -gt 0) {
    while ($running.Count -lt $Jobs -and $queue.Count -gt 0) {
        $f = $queue.Dequeue()
        $obj = Join-Path $Out ($f.BaseName + '.o')
        $psi = [Diagnostics.ProcessStartInfo]::new($Compiler)
        $psi.Arguments = (@($Flags) + @('-c', "`"$($f.FullName)`"", '-o', "`"$obj`"")) -join ' '
        $psi.UseShellExecute = $false
        $psi.RedirectStandardError = $true
        $psi.WorkingDirectory = $Src
        $p = [Diagnostics.Process]::Start($psi)
        try { $p.PriorityClass = 'BelowNormal' } catch {}
        $err = $p.StandardError.ReadToEndAsync()
        $running += [pscustomobject]@{ P = $p; File = $f; Start = $clock.Elapsed.TotalSeconds; Peak = 0; Err = $err }
    }
    Start-Sleep -Milliseconds 20
    $now = 0
    $still = @()
    foreach ($r in $running) {
        if (-not $r.P.HasExited) {
            try { $r.P.Refresh(); $r.Peak = [Math]::Max($r.Peak, $r.P.PeakWorkingSet64); $now += $r.P.WorkingSet64 } catch {}
            $still += $r
            continue
        }
        $r.P.WaitForExit()
        $secs = $clock.Elapsed.TotalSeconds - $r.Start
        if ($r.P.ExitCode -ne 0) { $failed++; Write-Host "FAIL $($r.File.Name): $($r.Err.Result.Split("`n")[0])" }
        $results += [pscustomobject]@{ File = $r.File.Name; MB = [Math]::Round($r.File.Length / 1MB, 2); Seconds = [Math]::Round($secs, 2); PeakMB = [Math]::Round($r.Peak / 1MB) }
    }
    $running = $still
    if ($Child) {
        # shortcut: counts every $Child on the PC, so run nothing else that starts one meanwhile
        $now = 0
        foreach ($c in @(Get-Process -Name $Child -ErrorAction SilentlyContinue)) {
            try { $childPeak = [Math]::Max($childPeak, $c.PeakWorkingSet64); $now += $c.WorkingSet64 } catch {}
        }
    }
    $peakTotal = [Math]::Max($peakTotal, $now)
}
$wall = $clock.Elapsed.TotalSeconds
if ($PerFile) { $results | Sort-Object Seconds -Descending | Format-Table -AutoSize | Out-String -Width 200 | Write-Host }
$slow = $results | Sort-Object Seconds -Descending | Select-Object -First 1
$big = ($results | Measure-Object PeakMB -Maximum).Maximum
if ($Child) { $big = [Math]::Round($childPeak / 1MB) }
"files {0}, failed {1}, jobs {2}, wall {3:N1} s, sum of per-file {4:N1} s, slowest {5} {6} s, peak one process {7} MB, peak all at once {8:N0} MB" -f `
    $results.Count, $failed, $Jobs, $wall, ($results | Measure-Object Seconds -Sum).Sum, $slow.File, $slow.Seconds, $big, ($peakTotal / 1MB)

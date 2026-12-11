# Runs the fuzz programs (tests/fuzz): every reader of outside text gets inputs grown from its seeds,
# under AddressSanitizer, at most 10 seconds and 2 GB per input.
#
#   tools\fuzz.ps1 -Seconds 30          every target once for 30 seconds, side by side; fails on a find (test.ps1 -Fuzz)
#   tools\fuzz.ps1 -Hours 8             keeps them running for hours on 8 threads; a target that finds something starts again
#   tools\fuzz.ps1 -Hours 8 -Jobs 4     on fewer threads: the targets take turns
#
# It builds into "<STRATA_BUILD_DIR>-fuzz" first (see studio.ps1). A target starts from tests/fuzz/seeds/<Key>,
# tests/fuzz/finds/<Key> and the apps' own files of its kind. A find (a crash, an exception that is not the reader's
# refusal, an input over the caps) is saved to tests/fuzz/finds/<Key>/: git keeps it and strata_tests replays it on
# every check from then on. What the runs grow is kept in tests/fuzz/corpus/<Key>/, which git ignores. The ids of the
# programs it started are in <build>-fuzz/fuzz-pids.txt, so a run can be stopped from outside.
param([int]$Seconds = 0, [double]$Hours = 0, [int]$Jobs = 8)

. (Join-Path $PSScriptRoot "studio.ps1")
if ($Seconds -le 0 -and $Hours -le 0) { Write-Host "usage: tools\fuzz.ps1 -Seconds <n> | -Hours <n> [-Jobs <n>]"; exit 1 }
$out = "$build-fuzz"
if (-not (Build $latest $root $out "-DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_COMPILER=cl -DSTRATA_FUZZ=ON")) {
    Write-Host "error: the fuzz build failed"
    exit 1
}
$fuzz = Join-Path $root "tests\fuzz"
$targets = @(Get-ChildItem (Join-Path $out "fuzz_*.exe") | ForEach-Object { $_.BaseName.Substring(5) } | Sort-Object)
if ($targets.Count -eq 0) { Write-Host "error: no fuzz program was built"; exit 1 }
# The apps' own files are seeds for the targets that read files of their kind.
$appSeeds = @{ DataXml = @("apps\*\data\*.xml", "apps\*\views\*.xml"); DataCsv = @("apps\*\data\*.csv"); Po = @("apps\*\i18n\*.po", "apps\*\i18n\*.pot") }
$deadline = if ($Hours -gt 0) { (Get-Date).AddHours($Hours) } else { $null }
$pids = Join-Path $out "fuzz-pids.txt"
Set-Content -Path $pids -Value @() -Encoding ascii

# Starts one target for `For` seconds; its output goes to <build>-fuzz/fuzz-<Key>.log.
function Start-Target([string]$Key, [int]$For) {
    $corpus = Join-Path $fuzz "corpus\$Key"
    $finds = Join-Path $fuzz "finds\$Key"
    New-Item -ItemType Directory -Force $corpus, $finds | Out-Null
    foreach ($pattern in $appSeeds[$Key]) {
        foreach ($file in Get-ChildItem (Join-Path $root $pattern) -ErrorAction SilentlyContinue) {
            $to = Join-Path $corpus "app-$($file.Directory.Parent.Name)-$($file.Name)"
            if (-not (Test-Path $to)) { Copy-Item $file.FullName $to }
        }
    }
    $folders = @($corpus, (Join-Path $fuzz "seeds\$Key"), $finds) | Where-Object { Test-Path $_ }
    $arguments = @("-max_total_time=$For", "-timeout=10", "-rss_limit_mb=2048", "-malloc_limit_mb=1024", "-max_len=65536", "-print_final_stats=1",
        "`"-artifact_prefix=$($finds -replace '\\', '/')/`"") + ($folders | ForEach-Object { "`"$_`"" })
    $log = Join-Path $out "fuzz-$Key.log"
    $process = Start-Process -FilePath (Join-Path $out "fuzz_$Key.exe") -ArgumentList $arguments -WorkingDirectory $out -NoNewWindow -PassThru -RedirectStandardError $log -RedirectStandardOutput "$log.out"
    $null = $process.Handle # keeps the exit code readable once it ends
    Add-Content -Path $pids -Value $process.Id -Encoding ascii
    return @{ Key = $Key; Process = $process; Log = $log }
}

$queue = [System.Collections.Queue]::new()
$targets | ForEach-Object { $queue.Enqueue($_) }
$running = @()
$found = @()
while ($true) {
    while ($running.Count -lt $Jobs -and $queue.Count -gt 0) {
        # A long run restarts each target at least every hour, so what it grew is merged and a find is looked at.
        $for = if ($deadline) { [int][Math]::Min(3600, ($deadline - (Get-Date)).TotalSeconds) } else { $Seconds }
        if ($for -lt 5) { $queue.Clear(); break }
        $running += Start-Target $queue.Dequeue() $for
    }
    if ($running.Count -eq 0) { break }
    Start-Sleep -Seconds 1
    foreach ($run in @($running)) {
        if (-not $run.Process.HasExited) { continue }
        $running = @($running | Where-Object { $_.Key -ne $run.Key })
        $run.Process.WaitForExit()
        $text = Get-Content $run.Log -ErrorAction SilentlyContinue
        $units = ($text | Select-String -Pattern "stat::number_of_executed_units: (\d+)" | Select-Object -Last 1)
        $done = if ($units) { "$($units.Matches[0].Groups[1].Value) inputs" } else { "no count" }
        if ($run.Process.ExitCode -ne 0) {
            $found += $run.Key
            $why = $text | Select-String -Pattern "strata fuzz: FOUND|ERROR: AddressSanitizer|ERROR: libFuzzer|SUMMARY:|deadly signal|uncaught" | Select-Object -First 3 | ForEach-Object { $_.Line.Trim() }
            $saved = $text | Select-String -Pattern "Test unit written to (.*)" | Select-Object -Last 1
            Write-Host "FIND in $($run.Key) ($done): $($why -join ' | ')"
            if ($saved) { Write-Host "  saved: $($saved.Matches[0].Groups[1].Value.Trim())" }
            Write-Host "  log: $($run.Log)"
        } else {
            Write-Host "fuzz $($run.Key): $done, nothing found"
        }
        if ($deadline -and (Get-Date) -lt $deadline) { $queue.Enqueue($run.Key) }
    }
}
if ($found.Count -gt 0) {
    Write-Host "fuzz: $($found.Count) find(s): $($found -join ', ')"
    exit 1
}
Write-Host "fuzz: $($targets.Count) targets, nothing found"

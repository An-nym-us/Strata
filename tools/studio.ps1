# What the build scripts share (dot-sourced by test.ps1 and fuzz.ps1): where Visual Studio is,
# and building one folder with it. Sets $root, $build, $latest and $others.

$root = Split-Path -Parent $PSScriptRoot
$build = if ($env:STRATA_BUILD_DIR) { $env:STRATA_BUILD_DIR } else { Join-Path $root "build" }
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { Write-Host "error: Visual Studio was not found"; exit 1 }
# -all: one that was updated and waits for the computer to be started again counts too; its compiler works.
$latest = & $vswhere -all -latest -prerelease -products * -property installationPath
$others = @(& $vswhere -all -prerelease -products * -property installationPath | Where-Object { $_ -ne $latest })

# Configures (the first time) and builds $Source into $Out with one Visual Studio; prints the errors when it fails.
function Build([string]$Studio, [string]$Source, [string]$Out, [string]$Options) {
    $env:STRATA_CMAKE_ARGS = $Options
    $log = & (Join-Path $PSScriptRoot "build.bat") (Join-Path $Studio "VC\Auxiliary\Build\vcvars64.bat") $Source $Out 2>&1
    if ($LASTEXITCODE -eq 0) { return $true }
    # A line written to stderr comes as an error record; an empty one would print as its type name.
    $lines = @($log | ForEach-Object { if ($_ -is [System.Management.Automation.ErrorRecord]) { $_.Exception.Message } else { "$_" } })
    $from = $lines | Select-String -Pattern "^CMake Error" | Select-Object -First 1
    if ($from) { # the configure step stopped: its message spans several lines, all shown
        $lines[($from.LineNumber - 1)..([Math]::Min($lines.Count, $from.LineNumber + 15) - 1)] | ForEach-Object { Write-Host "  $_" }
    } else {
        $lines | Select-String -Pattern "error|warning|FAILED" | Select-Object -First 30 | ForEach-Object { Write-Host "  $($_.Line)" }
    }
    return $false
}

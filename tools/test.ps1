# Builds Strata and runs its C++ tests. Windows, with Visual Studio's C++ tools, CMake and Ninja.
#
#   tools\test.ps1            build, then the tests in memory (and on PostgreSQL when it is set up)
#   tools\test.ps1 -Cross     also: the sample apps built by every other compiler found, run on the same host
#   tools\test.ps1 -Sanitize  instead: host, apps and tests built with the address sanitizer (cl, into
#                             <build>-asan) and with address + undefined behaviour (clang-cl, into
#                             <build>-asan-clang), the whole suite run under each; a report's first lines are printed
#
# All optional:
#   STRATA_BUILD_DIR       the build folder (default: build, in the project)
#   STRATA_PG_ROOT         a PostgreSQL installation; with STRATA_TEST_POSTGRES the tests also run on it
#   STRATA_TEST_POSTGRES   how to reach an empty test database, as libpq writes it
#   OPENSSL_ROOT_DIR       an OpenSSL 3.2 or newer installation (default: the one in STRATA_PG_ROOT)
param([switch]$Cross, [switch]$Sanitize)

$root = Split-Path -Parent $PSScriptRoot
$build = if ($env:STRATA_BUILD_DIR) { $env:STRATA_BUILD_DIR } else { Join-Path $root "build" }
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { Write-Host "error: Visual Studio was not found"; exit 1 }
$latest = & $vswhere -latest -prerelease -products * -property installationPath
$others = @(& $vswhere -all -prerelease -products * -property installationPath | Where-Object { $_ -ne $latest })
$clang = Join-Path $latest "VC\Tools\Llvm\x64\bin\clang-cl.exe"
$failed = $false
if (-not $env:OPENSSL_ROOT_DIR -and $env:STRATA_PG_ROOT) { $env:OPENSSL_ROOT_DIR = $env:STRATA_PG_ROOT }
# The host built without PostgreSQL must not be pointed at one: the setting is put back
# only for the run that is built with it.
$database = $env:STRATA_TEST_POSTGRES
$env:STRATA_TEST_POSTGRES = $null

function Build([string]$Studio, [string]$Source, [string]$Out, [string]$Options) {
    $env:STRATA_CMAKE_ARGS = $Options
    $log = & (Join-Path $PSScriptRoot "build.bat") (Join-Path $Studio "VC\Auxiliary\Build\vcvars64.bat") $Source $Out 2>&1
    if ($LASTEXITCODE -eq 0) { return $true }
    $log | ForEach-Object { "$_" } | Select-String -Pattern "error|FAILED" | Select-Object -First 30 | ForEach-Object { Write-Host "  $($_.Line)" }
    return $false
}

# The first lines of a sanitizer's report in a program's output: what it found and where.
function Show-Report([string[]]$Out) {
    $at = $Out | Select-String -Pattern "ERROR: AddressSanitizer|runtime error:" | Select-Object -First 1
    # An empty line on the error stream comes back as the name of PowerShell's wrapper: it is left out.
    if ($at) { $Out | Select-Object -Skip ($at.LineNumber - 1) | Where-Object { $_ -notmatch "RemoteException" } | Select-Object -First 14 | ForEach-Object { Write-Host "  $_" } }
}

function Test([string]$Name, [string]$Exe, [string[]]$More) {
    $out = & $Exe @More 2>&1 | ForEach-Object { "$_" }
    $code = $LASTEXITCODE
    $out | Select-String -CaseSensitive -Pattern "FAIL" | Select-Object -First 30 | ForEach-Object { Write-Host "  $($_.Line)" }
    Show-Report $out
    $sum = $out | Select-String -Pattern "\d+ checks, \d+ failed" | Select-Object -Last 1
    $said = if ($sum) { $sum.Line.Trim() } else { "no result, exit $code" }
    Write-Host "${Name}: $said"
    return ($code -eq 0)
}

# Runs the tests on PostgreSQL: its programs on the path and the test database named, for this run only.
function Test-Postgres([string]$Name, [string]$Exe) {
    $before = $env:PATH
    $env:PATH = "$(Join-Path $env:STRATA_PG_ROOT 'bin');$env:PATH"
    $env:STRATA_TEST_POSTGRES = $database
    $ok = Test $Name $Exe @()
    $env:STRATA_TEST_POSTGRES = $null
    $env:PATH = $before
    return $ok
}

# A sanitizer must catch a planted bug, or the build only looks checked: strata_probe breaks the rule.
function Probe([string]$Name, [string]$Exe, [string]$Rule, [string]$Pattern) {
    $out = & $Exe $Rule 2>&1 | ForEach-Object { "$_" }
    if ($out | Select-String -Pattern $Pattern) { return $true }
    Write-Host "${Name}: strata_probe $Rule went through: the sanitizer is not in the build"
    return $false
}

# ---- sanitizers: everything built with them, the whole suite run under them ----
if ($Sanitize) {
    $sets = @(@{ Name = "address sanitizer (cl)"; Dir = "$build-asan"; Compiler = "cl"; Kinds = "address"; Probes = @("heap") })
    if (Test-Path $clang) {
        $sets += @{ Name = "address + undefined (clang-cl)"; Dir = "$build-asan-clang"; Compiler = ($clang -replace '\\', '/'); Kinds = "address;undefined"; Probes = @("heap", "overflow") }
    } else {
        Write-Host "address + undefined (clang-cl): skipped (clang-cl was not found)"
    }
    foreach ($set in $sets) {
        $options = "-DCMAKE_BUILD_TYPE=RelWithDebInfo `"-DCMAKE_CXX_COMPILER=$($set.Compiler)`" `"-DSTRATA_SANITIZE=$($set.Kinds)`""
        $dir = $set.Dir
        if ($env:STRATA_PG_ROOT -and $database) {
            $dir = "$dir-pg"
            $options += " `"-DPostgreSQL_ROOT=$($env:STRATA_PG_ROOT -replace '\\', '/')`""
        }
        if (-not (Build $latest $root $dir $options)) {
            Write-Host "error: the build with the $($set.Name) failed"
            $failed = $true
            continue
        }
        if (-not (Test "$($set.Name), in memory" (Join-Path $dir "strata_tests.exe") @())) { $failed = $true }
        if ($env:STRATA_PG_ROOT -and $database) {
            if (-not (Test-Postgres "$($set.Name), on PostgreSQL" (Join-Path $dir "strata_tests.exe"))) { $failed = $true }
        }
        $patterns = @{ heap = "AddressSanitizer: heap-buffer-overflow"; overflow = "runtime error: signed integer overflow" }
        foreach ($rule in $set.Probes) {
            if (-not (Probe $set.Name (Join-Path $dir "fixtures\strata_probe.exe") $rule $patterns[$rule])) { $failed = $true }
        }
    }
    if ($failed) { exit 1 }
    exit 0
}

# ---- the host and the sample apps, without PostgreSQL ----
if (Build $latest $root $build "-DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl") {
    if (-not (Test "in memory" (Join-Path $build "strata_tests.exe") @())) { $failed = $true }
} else {
    Write-Host "error: the build failed"
    exit 1
}

# ---- the same with PostgreSQL ----
if ($env:STRATA_PG_ROOT -and $database) {
    $pg = $env:STRATA_PG_ROOT -replace '\\', '/'
    if (Build $latest $root "$build-pg" "-DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl `"-DPostgreSQL_ROOT=$pg`"") {
        if (-not (Test-Postgres "on PostgreSQL" (Join-Path "$build-pg" "strata_tests.exe"))) { $failed = $true }
    } else {
        Write-Host "error: the build with PostgreSQL failed"
        $failed = $true
    }
} else {
    Write-Host "on PostgreSQL: skipped (set STRATA_PG_ROOT and STRATA_TEST_POSTGRES)"
}

# ---- apps from other compilers on this host: what the plain-C interface is for ----
if ($Cross) {
    $sets = @()
    if (Test-Path $clang) {
        $sets += @{ Name = "clang-cl, Release"; Dir = "clang"; Studio = $latest; Options = "-DCMAKE_BUILD_TYPE=Release `"-DCMAKE_CXX_COMPILER=$($clang -replace '\\', '/')`"" }
    }
    foreach ($other in $others) {
        $year = Split-Path -Leaf (Split-Path -Parent $other)
        $sets += @{ Name = "Visual Studio $year, Debug"; Dir = "vs$year"; Studio = $other; Options = "-DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=cl" }
    }
    if ($sets.Count -eq 0) { Write-Host "apps from other compilers: skipped (no other compiler was found)" }
    foreach ($set in $sets) {
        $base = Join-Path "$build-cross" $set.Dir
        if (Test-Path $base) { Remove-Item -Recurse -Force $base }
        $ok = $true
        foreach ($app in Get-ChildItem (Join-Path $root "apps") -Directory | Where-Object { Test-Path (Join-Path $_.FullName "CMakeLists.txt") }) {
            # The sample apps are Strata's own: a warning stops them under every compiler.
            $more = "`"-DSTRATA_ROOT=$($root -replace '\\', '/')`" `"-DSTRATA_APPS_OUT=$((Join-Path $base 'apps') -replace '\\', '/')`" -DSTRATA_WARNINGS_AS_ERRORS=ON"
            if (-not (Build $set.Studio $app.FullName (Join-Path $base $app.Name) "$($set.Options) $more")) {
                Write-Host "error: $($app.Name) does not build with $($set.Name)"
                $ok = $false
            }
        }
        if (-not $ok -or -not (Test "apps from $($set.Name)" (Join-Path $build "strata_tests.exe") @("--apps", (Join-Path $base "apps")))) { $failed = $true }
    }
}

if ($failed) { exit 1 }

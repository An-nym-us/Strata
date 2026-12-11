# Builds Strata and runs its C++ tests. Windows, with Visual Studio's C++ tools, CMake and Ninja.
#
#   tools\test.ps1            build, then the tests in memory (and on PostgreSQL when it is set up)
#   tools\test.ps1 -Cross     also: the sample apps built by every other compiler found, run on the same host
#
# All optional:
#   STRATA_BUILD_DIR       the build folder (default: build, in the project)
#   STRATA_PG_ROOT         a PostgreSQL installation; with STRATA_TEST_POSTGRES the tests also run on it
#   STRATA_TEST_POSTGRES   how to reach an empty test database, as libpq writes it
#   OPENSSL_ROOT_DIR       an OpenSSL 3.2 or newer installation (default: the one in STRATA_PG_ROOT;
#                          cmake/StrataOpenSSL.cmake gives the order, and each build prints the one it used)
param([switch]$Cross)

$root = Split-Path -Parent $PSScriptRoot
$build = if ($env:STRATA_BUILD_DIR) { $env:STRATA_BUILD_DIR } else { Join-Path $root "build" }
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { Write-Host "error: Visual Studio was not found"; exit 1 }
$latest = & $vswhere -latest -prerelease -products * -property installationPath
$others = @(& $vswhere -all -prerelease -products * -property installationPath | Where-Object { $_ -ne $latest })
$failed = $false
# The host built without PostgreSQL must not be pointed at one: the setting is put back
# only for the run that is built with it.
$database = $env:STRATA_TEST_POSTGRES
$env:STRATA_TEST_POSTGRES = $null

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
        $lines | Select-String -Pattern "error|FAILED" | Select-Object -First 30 | ForEach-Object { Write-Host "  $($_.Line)" }
    }
    return $false
}

# Prints the OpenSSL a host build folder uses, as cmake/StrataOpenSSL.cmake recorded it (STRATA_OPENSSL);
# false when it recorded none.
function OpenSsl([string]$Name, [string]$Out) {
    $used = Select-String -Path (Join-Path $Out "CMakeCache.txt") -Pattern "^STRATA_OPENSSL:INTERNAL=(.*)$" -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $used) { Write-Host "error: the build $Name does not say which OpenSSL it uses"; return $false }
    Write-Host "OpenSSL $($Name): $($used.Matches[0].Groups[1].Value)"
    return $true
}

function Test([string]$Name, [string]$Exe, [string[]]$More) {
    $out = & $Exe @More 2>&1 | ForEach-Object { "$_" }
    $code = $LASTEXITCODE
    $out | Select-String -CaseSensitive -Pattern "FAIL" | Select-Object -First 30 | ForEach-Object { Write-Host "  $($_.Line)" }
    $sum = $out | Select-String -Pattern "\d+ checks, \d+ failed" | Select-Object -Last 1
    $said = if ($sum) { $sum.Line.Trim() } else { "no result, exit $code" }
    Write-Host "${Name}: $said"
    return ($code -eq 0)
}

# ---- the host and the sample apps, without PostgreSQL ----
if ((Build $latest $root $build "-DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl") -and (OpenSsl "in memory" $build)) {
    if (-not (Test "in memory" (Join-Path $build "strata_tests.exe") @())) { $failed = $true }
} else {
    Write-Host "error: the build failed"
    exit 1
}

# ---- the OpenSSL lookup keeps its order (tests/cmake/OpenSslLookup.cmake), tried with the OpenSSL just used ----
$include = Select-String -Path (Join-Path $build "CMakeCache.txt") -Pattern "^OPENSSL_INCLUDE_DIR:PATH=(.*)$" | Select-Object -First 1
$cmake = Join-Path $latest "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$lookup = @("-DROOT=$(Split-Path -Parent $include.Matches[0].Groups[1].Value)", "-DVCVARS=$(Join-Path $latest 'VC\Auxiliary\Build\vcvars64.bat')", "-DOUT=$build-openssl", "-P", (Join-Path $root "tests\cmake\OpenSslLookup.cmake"))
if (-not (Test "OpenSSL lookup" $cmake $lookup)) { $failed = $true }

# ---- the same with PostgreSQL ----
if ($env:STRATA_PG_ROOT -and $database) {
    $pg = $env:STRATA_PG_ROOT -replace '\\', '/'
    if ((Build $latest $root "$build-pg" "-DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl `"-DPostgreSQL_ROOT=$pg`"") -and (OpenSsl "on PostgreSQL" "$build-pg")) {
        $before = $env:PATH
        $env:PATH = "$(Join-Path $env:STRATA_PG_ROOT 'bin');$env:PATH"
        $env:STRATA_TEST_POSTGRES = $database
        if (-not (Test "on PostgreSQL" (Join-Path "$build-pg" "strata_tests.exe") @())) { $failed = $true }
        $env:STRATA_TEST_POSTGRES = $null
        $env:PATH = $before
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
    $clang = Join-Path $latest "VC\Tools\Llvm\x64\bin\clang-cl.exe"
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
            $more = "`"-DSTRATA_ROOT=$($root -replace '\\', '/')`" `"-DSTRATA_APPS_OUT=$((Join-Path $base 'apps') -replace '\\', '/')`""
            if (-not (Build $set.Studio $app.FullName (Join-Path $base $app.Name) "$($set.Options) $more")) {
                Write-Host "error: $($app.Name) does not build with $($set.Name)"
                $ok = $false
            }
        }
        if (-not $ok -or -not (Test "apps from $($set.Name)" (Join-Path $build "strata_tests.exe") @("--apps", (Join-Path $base "apps")))) { $failed = $true }
    }
}

if ($failed) { exit 1 }

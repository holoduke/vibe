# Build the game. Works from a plain PowerShell: it loads the MSVC environment itself.
#
#   ./build.ps1                       dev build -> build\          (daily work; also `-Config Release`)
#   ./build.ps1 -Ship                 ship build -> build_ship\    (whole-program optimisation; a release)
#   ./build.ps1 -Ship -Pgo instrument / -Pgo use   the two steps of tools/perf/pgo.sh
#   ./build.ps1 -Config Debug         debug build -> build_debug\
#   ./build.ps1 -Name <agent>         a dev build of your own -> build_<agent>\   (what `build/trshot/bld.sh <agent>` calls:
#                                     no queue behind the shared build\; the fetched dependencies, the compiler cache
#                                     and the shader cache are shared with every other folder)
#   ./build.ps1 -Clang                dev build with clang-cl + lld-link -> build_clang\   (timing analysis; see docs)
#   ./build.ps1 -Unity                dev build in unity ("jumbo") batches -> build_unity\  (builds from nothing)
#   -Clean   wipe that build folder first        -Test   run the unit tests after the build
#   -Target a,b   build only these targets (default: everything, tests and tools included)
#
# Each kind has its own folder, so switching kind never rebuilds or deletes another one.
# The same configurations are in CMakePresets.json (dev / ship / ship-pgo-instrument / ship-pgo / debug);
# what the flags are and why: the top of CMakeLists.txt and docs/ARCHITECTURE.md "Build setup".
param(
    [string]$Config = "Release",
    [switch]$Ship,
    [string]$Name = "",
    [switch]$Clang,
    [switch]$Unity,
    [ValidateSet("off", "instrument", "use")][string]$Pgo = "off",
    [switch]$Clean,
    [switch]$Test,
    [string[]]$Target
)

$ErrorActionPreference = "Stop"

$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars" }

# Pull PATH and VULKAN_SDK into this session. VULKAN_SDK: the user-level variable wins over the
# machine-level one (an SDK installed side by side without admin rights - "copy_only=1" - sets neither;
# point the user-level variable at it).
$env:Path = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" +
            [Environment]::GetEnvironmentVariable("Path", "User")
$env:VULKAN_SDK = [Environment]::GetEnvironmentVariable("VULKAN_SDK", "User")
if (-not $env:VULKAN_SDK) { $env:VULKAN_SDK = [Environment]::GetEnvironmentVariable("VULKAN_SDK", "Machine") }

# vcvars64.bat needs vswhere.exe; the VS Installer dir often isn't in PATH.
$vsInstaller = "C:\Program Files (x86)\Microsoft Visual Studio\Installer"
if (Test-Path $vsInstaller) { $env:Path = "$vsInstaller;$env:Path" }

# Source vcvars64.bat into this PowerShell session.
Write-Host "Loading MSVC environment..." -ForegroundColor Cyan
& cmd /c "`"$vcvars`" && set" | ForEach-Object {
    if ($_ -match "^(.+?)=(.*)$") {
        Set-Item -Path "env:$($matches[1])" -Value $matches[2] -ErrorAction SilentlyContinue
    }
}

$root = $PSScriptRoot
if (-not $root) { $root = (Get-Location).Path }

# Which build: its folder and its CMake settings.
if ($Ship) { $Config = "Release" }
if ($Pgo -ne "off" -and -not $Ship) { throw "-Pgo needs -Ship" }
$kind = "dev"; $dir = "build"
if ($Ship) { $kind = "ship"; $dir = "build_ship" }
elseif ($Config -eq "Debug") { $kind = "debug"; $dir = "build_debug" }
elseif ($Config -ne "Release") { throw "-Config is Release or Debug" }
if ($Name -and ($Ship -or $Config -eq "Debug")) { throw "-Name is a dev build (no -Ship, no Debug)" }
if ($Name -notmatch '^[A-Za-z0-9_]*$') { throw "-Name: letters, digits, _" }
if ($Clang -and $kind -eq "dev") { $dir = "build_clang" }
if ($Unity -and $kind -eq "dev") { $dir = "build_unity" }
if ($Name) { $dir = "build_$Name" }
# clang-cl + lld-link: from the PATH, or the folder VIBE_LLVM names, or the place this machine keeps it.
$llvmBin = $null
if ($Clang) {
    $cands = @()
    if ($env:VIBE_LLVM) { $cands += (Join-Path $env:VIBE_LLVM "bin") }
    $cands += @("C:\Users\gillis\dev\tools\llvm\bin", "C:\Program Files\LLVM\bin")
    $onPath = Get-Command clang-cl -ErrorAction SilentlyContinue
    if ($onPath) { $llvmBin = Split-Path $onPath.Source }
    else { foreach ($c in $cands) { if (Test-Path (Join-Path $c "clang-cl.exe")) { $llvmBin = $c; break } } }
    if (-not $llvmBin) { throw "clang-cl not found (PATH, VIBE_LLVM, C:\Program Files\LLVM): https://github.com/llvm/llvm-project/releases" }
    $env:Path = "$llvmBin;$env:Path"
}
$build = Join-Path $root $dir
$shipFlag = "OFF"; if ($Ship) { $shipFlag = "ON" }

if ($Clean -and (Test-Path $build)) {
    Write-Host "Cleaning $build" -ForegroundColor Yellow
    Remove-Item -Recurse -Force $build
}

# Configure when the folder has no CMake cache (a new folder, or a configure that was aborted), or when
# the cache was made for another setting (the profile step of a ship build; a folder from before
# 2026-12-03, when Debug and Release shared build\).
function Get-Cached([string]$name) {
    $cache = Join-Path $build "CMakeCache.txt"
    if (-not (Test-Path $cache)) { return $null }
    $line = Select-String -Path $cache -Pattern "^${name}:[A-Z]+=(.*)$" | Select-Object -First 1
    if ($line) { return $line.Matches[0].Groups[1].Value }
    return ""
}
$cachedType = Get-Cached "CMAKE_BUILD_TYPE"
$needConfigure = ($null -eq $cachedType)
if (-not $needConfigure) {
    if ($cachedType -ne $Config) { $needConfigure = $true }
    $cachedShip = Get-Cached "VIBE_SHIP"
    if ($Ship -and $cachedShip -ne "ON") { $needConfigure = $true }
    if (-not $Ship -and $cachedShip -eq "ON") { $needConfigure = $true }
    if ($Ship -and (Get-Cached "VIBE_PGO") -ne $Pgo) { $needConfigure = $true }
}

# The shared build folder is built by ONE process at a time (several sessions work in this tree; two
# ninjas in one folder clash on vibe.exe, the logs and the precompiled header). The lock is the folder
# build\trshot\.buildlock - the same one build/trshot/bld.sh takes (it sets VIBE_BUILD_LOCK_HELD and
# calls this script). mkdir = take it, a lock older than 25 minutes is a dead builder's.
# build_ship\ and build_debug\ have no lock.
$lockDir = $null
$heldByCaller = [bool]$env:VIBE_BUILD_LOCK_HELD
# A folder of one's own (build_<name>\) has a lock of its own: build\trshot\.buildlock_<name>.
$lockName = ".buildlock"
if ($dir -ne "build") { $lockName = ".buildlock_" + $dir.Substring(6) }
$locked = ($dir -eq "build" -or $Name -or $Clang -or $Unity)
if ($locked -and -not $heldByCaller) {
    # (called by a bld.sh that does not set the variable: it holds the lock all the same)
    try {
        $id = $PID
        for ($k = 0; $k -lt 6 -and $id; $k++) {
            $pr = Get-CimInstance Win32_Process -Filter "ProcessId=$id" -ErrorAction Stop
            if (-not $pr) { break }
            if ($pr.CommandLine -match 'bld\.sh') { $heldByCaller = $true; break }
            $id = $pr.ParentProcessId
        }
    } catch { }
}
if ($locked -and -not $heldByCaller) {
    $lockDir = Join-Path $root ("build\trshot\" + $lockName)
    New-Item -ItemType Directory -Force (Join-Path $root "build\trshot") | Out-Null
    $waited = 0
    while ($true) {
        try { New-Item -ItemType Directory -Path $lockDir -ErrorAction Stop | Out-Null; break } catch { }
        $it = Get-Item $lockDir -ErrorAction SilentlyContinue
        if ($it -and ((Get-Date) - $it.LastWriteTime).TotalMinutes -gt 25) {
            Remove-Item $lockDir -Force -ErrorAction SilentlyContinue; continue
        }
        if ($waited -eq 0) { Write-Host "Waiting for another build of $dir\ to finish..." -ForegroundColor Yellow }
        Start-Sleep -Seconds 5; $waited += 5
    }
}
try {

if ($needConfigure) {
    Write-Host "Configuring (${kind}: CMake -> Ninja, $Config, in $dir)" -ForegroundColor Cyan
    # NOTE: splat the CMake args. Inline `-DCMAKE_BUILD_TYPE=$Config` is
    # parsed unreliably by PowerShell when other inline flags are present
    # (the `=` sign confuses argument-mode parsing) - `$Config` ends up
    # passed literally as the string "$Config", and CMake stores that in
    # the cache, which later trips a "$<CONFIG:$Config>" generator-expression
    # error during Generate. Splatting forces each element to be a discrete
    # string argument with `$Config` already expanded.
    $cmakeArgs = @("-S", $root, "-B", $build, "-G", "Ninja",
                   "-DCMAKE_BUILD_TYPE=$Config",
                   "-DVIBE_SHIP=$shipFlag",
                   "-DVIBE_PGO=$Pgo")
    if ($Clang) {
        $cmakeArgs += @("-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl", "-DCMAKE_LINKER=lld-link",
                       "-DVIBE_ENGINE_SIM_DIR=none")      # (the engine simulator's headers are not standard C++: recorded loops in this build)
    } else {
        $cmakeArgs += @("-DCMAKE_C_COMPILER=cl", "-DCMAKE_CXX_COMPILER=cl")
    }
    if ($Unity) { $cmakeArgs += "-DVIBE_UNITY=ON" }
    # A folder of one's own is built WITHOUT precompiled headers when the compiler cache is installed: a
    # compile with a precompiled header cannot be cached, and what one folder compiled every other folder
    # then gets as a file copy (a new folder: 16 s instead of 129 s; a header everybody includes, changed:
    # 90 s for the first folder, seconds for the others - against 62 s for EVERY folder with them).
    # The shared build keeps its precompiled headers: on its own that is the faster of the two.
    if ($Name -and (Get-Command sccache -ErrorAction SilentlyContinue)) { $cmakeArgs += "-DVIBE_PCH=OFF" }
    # cmake's git-clone progress goes to stderr, which $ErrorActionPreference
    # = Stop treats as fatal even when cmake exits 0. Drop to Continue for
    # the native call, then restore.
    $prev = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    & cmake @cmakeArgs
    $ErrorActionPreference = $prev
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }
}

Write-Host "Building ($kind, in $dir)" -ForegroundColor Cyan
$buildArgs = @("--build", $build)
if ($Target) { $buildArgs += "--target"; $buildArgs += $Target }
# Several folders may be built at once (one per agent): Ninja starts no new compile while the machine is
# already as busy as it has threads, so two builds side by side do not make it crawl.
$buildArgs += @("--", "-l", [string][Environment]::ProcessorCount)
if ($env:VIBE_NINJA_KEEP_GOING) { $buildArgs += @("-k", "0") }     # (tools/cmake/unity_fix.sh: all the errors of one round)
$prev = $ErrorActionPreference
$ErrorActionPreference = "Continue"
& cmake @buildArgs
$ErrorActionPreference = $prev
if ($LASTEXITCODE -ne 0) { throw "build failed" }

if ($Test) {
    Write-Host "Running tests" -ForegroundColor Cyan
    ctest --test-dir $build --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "tests failed" }
}

} finally {
    if ($lockDir) { Remove-Item $lockDir -Force -ErrorAction SilentlyContinue }
}

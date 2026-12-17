# Run the synthetic UI benchmark without contacting Codex or modifying tray icons.
param([switch]$Baseline)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$cache = Join-Path $PSScriptRoot '.cache'
[void](New-Item $cache -ItemType Directory -Force)
$zig = '.\zig-x86_64-windows-0.14.1\zig.exe'
if (!(Test-Path $zig)) { $zig = 'zig' }
$extra = @()
if ($Baseline) {
    if (!(Test-Path .cache\baseline.cpp)) { throw 'Missing .cache\baseline.cpp from the original build' }
    $extra = @('-DBASELINE')
}
$oldTemp,$oldTmp,$oldCache = $env:TEMP,$env:TMP,$env:ZIG_GLOBAL_CACHE_DIR
try {
    $env:ZIG_GLOBAL_CACHE_DIR=$env:TEMP=$env:TMP=$cache
    & $zig build-exe -j2 -O ReleaseSmall -fstrip -lc -municode --subsystem windows -cflags -std=c++20 -I. @extra -Wall -DUNICODE -fno-exceptions -fno-rtti -- perf_test.cpp settings.rc -lcomctl32 -lcomdlg32 -luser32 -lshell32 -lgdi32 -ladvapi32 -ldwmapi "-femit-bin=.cache\perf.exe"
    if ($LASTEXITCODE) {throw 'Build failed'}
    $run = Start-Process .\.cache\perf.exe -WorkingDirectory $PSScriptRoot -WindowStyle Hidden -Wait -PassThru
    if ($run.ExitCode) {throw "Test failed with code $($run.ExitCode)"}
    $name = if ($Baseline) {'before'} else {'after'}
    Copy-Item .cache\perf.txt ".cache\$name.txt" -Force
    Get-Content .cache\perf.txt
} finally {
    $env:TEMP,$env:TMP,$env:ZIG_GLOBAL_CACHE_DIR = $oldTemp,$oldTmp,$oldCache
}

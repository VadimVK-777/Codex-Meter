param([string]$OutputName = "CodexMeter.exe")
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$env:ZIG_GLOBAL_CACHE_DIR = "$PSScriptRoot\.cache"
$zig = ".\zig-x86_64-windows-0.14.1\zig.exe"
if (!(Test-Path $zig)) { $zig = 'zig' }
$env:TEMP = $env:TMP = $env:ZIG_GLOBAL_CACHE_DIR
& $zig build-exe -j2 -O ReleaseSmall -fstrip -lc -municode --subsystem windows -cflags -std=c++20 -Wall -DUNICODE -fno-exceptions -fno-rtti -- meter.cpp settings.rc -lcomctl32 -lcomdlg32 -luser32 -lshell32 -lgdi32 -ladvapi32 -ldwmapi "-femit-bin=$OutputName"
exit $LASTEXITCODE

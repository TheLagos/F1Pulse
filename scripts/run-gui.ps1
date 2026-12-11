<#
.SYNOPSIS
    Starts the F1Pulse desktop app from the windows-msvc-gui build. Arguments are passed through.

.EXAMPLE
    .\scripts\run-gui.ps1
    .\scripts\run-gui.ps1 D:\models\other.gguf --race "D:\data\Race"

.NOTES
    Build first: cmake --preset windows-msvc-gui; cmake --build --preset windows-msvc-gui
    The build deploys the Qt runtime next to the executable, so Qt does not need to be on PATH.
#>

$exe = Join-Path (Split-Path -Parent $PSScriptRoot) 'build\windows-msvc-gui\src\gui\Release\f1_pulse_gui.exe'
if (-not (Test-Path $exe)) {
    Write-Error "run-gui.ps1: $exe not found. Build it with: cmake --preset windows-msvc-gui; cmake --build --preset windows-msvc-gui"
    exit 1
}
& $exe @args

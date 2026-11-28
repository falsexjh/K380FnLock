param(
    [string]$CMake = "cmake",
    [string]$BuildDir = (Join-Path $PSScriptRoot "build-release"),
    [string[]]$CMakeArgs = @()
)

$ErrorActionPreference = "Stop"
& $CMake -S $PSScriptRoot -B $BuildDir -DCMAKE_BUILD_TYPE=Release @CMakeArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $CMake --build $BuildDir --config Release --parallel
exit $LASTEXITCODE

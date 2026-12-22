# Build version.dll (legacy CPU compatibility patch for PUKEY GODDESS SHOT TRICK)
# Requirements: Python 3 with the `ziglang` package installed (python -m pip install ziglang)
# Usage: powershell -ExecutionPolicy Bypass -File build.ps1
param(
    [string]$OutDir = "dist"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
New-Item -ItemType Directory -Force -Path (Join-Path $root $OutDir) | Out-Null
$out = Join-Path $root (Join-Path $OutDir "version.dll")

$ccArgs = @(
    "-m", "ziglang", "cc",
    "-target", "x86_64-windows-gnu",
    "-shared", "-O2",
    "-o", $out,
    (Join-Path $root "src\version_proxy.c"),
    (Join-Path $root "src\fastkernels.c"),
    (Join-Path $root "src\pc_swar.S"),
    (Join-Path $root "src\version.def")
)
& python @ccArgs
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
Write-Host "Built: $out"
Get-FileHash $out -Algorithm SHA256 | Format-List


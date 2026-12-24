param(
    [ValidateSet("ProgramData", "AppData")]
    [string]$Target = "ProgramData"
)

$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $PSScriptRoot
$DistDir = Join-Path $RootDir "dist\tiklite"

if (-not (Test-Path (Join-Path $DistDir "bin\64bit\tiklite.dll"))) {
    throw "Plugin not built yet. Run .\scripts\build.ps1 first."
}

$InstallBase = if ($Target -eq "ProgramData") {
    "C:\ProgramData\obs-studio\plugins\tiklite"
} else {
    Join-Path $env:APPDATA "obs-studio\plugins\tiklite"
}

Write-Host "Installing TikLite OBS plugin to: $InstallBase"
New-Item -ItemType Directory -Force -Path (Join-Path $InstallBase "bin\64bit"), (Join-Path $InstallBase "data\locale") | Out-Null
Copy-Item -Force (Join-Path $DistDir "bin\64bit\tiklite.dll") (Join-Path $InstallBase "bin\64bit\tiklite.dll")
Copy-Item -Force (Join-Path $DistDir "data\locale\en-US.ini") (Join-Path $InstallBase "data\locale\en-US.ini")

Write-Host "Installed successfully! Restart OBS Studio 33 to use 'TikTok Live'."

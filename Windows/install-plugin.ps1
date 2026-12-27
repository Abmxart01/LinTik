param(
    [ValidateSet("ProgramData", "AppData")]
    [string]$Target = "ProgramData"
)

$ErrorActionPreference = "Stop"

$WinDir = $PSScriptRoot
$DistDir = Join-Path $WinDir "dist\lintik"

if (-not (Test-Path (Join-Path $DistDir "bin\64bit\lintik.dll"))) {
    throw "Plugin not built yet. Run .\Windows\build.ps1 first."
}

$InstallBase = if ($Target -eq "ProgramData") {
    "C:\ProgramData\obs-studio\plugins\lintik"
} else {
    Join-Path $env:APPDATA "obs-studio\plugins\lintik"
}

foreach ($old in @("C:\ProgramData\obs-studio\plugins\tiklite", (Join-Path $env:APPDATA "obs-studio\plugins\tiklite"))) {
    if (Test-Path $old) { throw "TikLite is installed at $old. Remove it first; LinTik does not load next to TikLite." }
}

Write-Host "Installing LinTik OBS plugin to: $InstallBase"
New-Item -ItemType Directory -Force -Path (Join-Path $InstallBase "bin\64bit"), (Join-Path $InstallBase "data\locale") | Out-Null
Copy-Item -Force (Join-Path $DistDir "bin\64bit\lintik.dll") (Join-Path $InstallBase "bin\64bit\lintik.dll")
Copy-Item -Force (Join-Path $DistDir "data\locale\en-US.ini") (Join-Path $InstallBase "data\locale\en-US.ini")

Write-Host "Installed successfully! Restart OBS Studio 33 to use 'TikTok Live'."

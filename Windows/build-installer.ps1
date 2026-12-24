$ErrorActionPreference = "Stop"

$WinDir = $PSScriptRoot
$RepoRoot = Split-Path -Parent $WinDir
$DistDll = Join-Path $WinDir "dist\tiklite\bin\64bit\tiklite.dll"
$IssFile = Join-Path $WinDir "installer.iss"
$CargoToml = Join-Path $WinDir "Cargo.toml"

if (!(Test-Path $DistDll)) {
    throw "Missing built plugin at $DistDll. Run .\Windows\build.ps1 first."
}

$versionMatch = Select-String -Path $CargoToml -Pattern '^\s*version\s*=\s*"([^"]+)"' | Select-Object -First 1
$AppVersion = if ($versionMatch) { $versionMatch.Matches[0].Groups[1].Value } else { "1.0.0" }

$IsccCandidates = @(
    (Join-Path $RepoRoot ".deps\inno-setup\ISCC.exe"),
    "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
    "C:\Program Files\Inno Setup 6\ISCC.exe",
    "C:\Program Files\Inno Setup 7\ISCC.exe",
    (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe")
)

$Iscc = $null
foreach ($c in $IsccCandidates) {
    if (Test-Path $c) {
        $Iscc = $c
        break
    }
}
if (!$Iscc) {
    $cmd = Get-Command iscc -ErrorAction SilentlyContinue
    if ($cmd) { $Iscc = $cmd.Source }
}
if (!$Iscc) {
    throw "Inno Setup compiler (ISCC.exe) not found. Install Inno Setup or place it in .deps\inno-setup\ISCC.exe."
}

Write-Host "Building TikLite $AppVersion Windows Installer via $Iscc..."
& $Iscc "/DMyAppVersion=$AppVersion" $IssFile
if ($LASTEXITCODE -ne 0) {
    throw "ISCC failed with exit code $LASTEXITCODE"
}

$SetupExe = Join-Path $WinDir "dist\TikLite-$AppVersion-OBS33-Setup.exe"
if (!(Test-Path $SetupExe)) {
    throw "Expected installer output not found: $SetupExe"
}

$OfficialDir = Join-Path $RepoRoot "Official-Release\Windows"
New-Item -ItemType Directory -Path $OfficialDir -Force | Out-Null
$OfficialExe = Join-Path $OfficialDir "TikLite-$AppVersion-OBS33-Setup.exe"
Copy-Item $SetupExe $OfficialExe -Force

Write-Host "Installer ready:"
Write-Host "  Dist:     $SetupExe ($((Get-Item $SetupExe).Length) bytes)"
Write-Host "  Official: $OfficialExe ($((Get-Item $OfficialExe).Length) bytes)"

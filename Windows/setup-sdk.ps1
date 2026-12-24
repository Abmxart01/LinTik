$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $PSScriptRoot
$DepsDir = Join-Path $RootDir ".deps"
$QtDir = Join-Path $DepsDir "qt6"
$ObsHeadersDir = Join-Path $DepsDir "obs-studio-33.0.3"
$ObsLibsDir = Join-Path $DepsDir "obs-libs"
$ObsBinDir = "C:\Program Files\obs-studio\bin\64bit"

New-Item -ItemType Directory -Force -Path $DepsDir, $ObsLibsDir | Out-Null

# 1. Download OBS 33.0.3 sources (for official libobs + obs-frontend-api headers)
$ObsTar = Join-Path $DepsDir "obs-studio-33.0.3.tar.gz"
if (-not (Test-Path (Join-Path $ObsHeadersDir "libobs\obs-module.h"))) {
    Write-Host "[1/3] Downloading OBS Studio 33.0.3 headers..."
    if (-not (Test-Path $ObsTar)) {
        & curl.exe -L --fail --retry 3 -o $ObsTar "https://github.com/obsproject/obs-studio/archive/refs/tags/33.0.3.tar.gz"
        if ($LASTEXITCODE -ne 0) { throw "Failed to download OBS 33.0.3 sources" }
    }
    Write-Host "Extracting libobs and frontend/api headers..."
    & tar.exe -xzf $ObsTar -C $DepsDir "obs-studio-33.0.3/libobs" "obs-studio-33.0.3/frontend/api"
    if ($LASTEXITCODE -ne 0) { throw "Failed to extract OBS headers" }
} else {
    Write-Host "[1/3] OBS Studio 33.0.3 headers already present."
}

# Generate minimal obsconfig.h if missing (libobs headers include <obsconfig.h>)
$ObsConfigH = Join-Path $ObsHeadersDir "libobs\obsconfig.h"
if (-not (Test-Path $ObsConfigH)) {
    @"
#pragma once
#define OBS_VERSION "33.0.3"
#define OBS_DATA_PATH "../../data"
#define OBS_INSTALL_PREFIX ""
#define OBS_PLUGIN_DESTINATION "obs-plugins/64bit"
#define OBS_RELATIVE_PREFIX "../../"
#define OBS_RELEASE_CANDIDATE 0
#define OBS_BETA 0
"@ | Set-Content -Encoding UTF8 $ObsConfigH
}

# 2. Download OBS-matched Qt6 6.11.1 dev package (obs-deps 2026-10-23)
$QtZip = Join-Path $DepsDir "windows-deps-qt6-2026-10-23-x64.zip"
if (-not (Test-Path (Join-Path $QtDir "lib\cmake\Qt6\Qt6Config.cmake"))) {
    Write-Host "[2/3] Downloading OBS Qt6 6.11.1 SDK (2026-10-23)..."
    if (-not (Test-Path $QtZip)) {
        & curl.exe -L --fail --retry 3 -o $QtZip "https://github.com/obsproject/obs-deps/releases/download/2026-10-23/windows-deps-qt6-2026-10-23-x64.zip"
        if ($LASTEXITCODE -ne 0) { throw "Failed to download Qt6 obs-deps" }
    }
    New-Item -ItemType Directory -Force -Path $QtDir | Out-Null
    Write-Host "Extracting Qt6 SDK..."
    & tar.exe -xf $QtZip -C $QtDir
    if ($LASTEXITCODE -ne 0) { throw "Failed to extract Qt6 SDK" }
} else {
    Write-Host "[2/3] Qt6 SDK already present."
}

# 3. Generate obs.lib and obs-frontend-api.lib directly from installed OBS 33.0.3 DLLs
Write-Host "[3/3] Generating obs.lib and obs-frontend-api.lib from installed OBS 33.0.3..."
$MsvcBin = $null
$VsWhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$MsvcCandidates = New-Object System.Collections.Generic.List[string]
if (Test-Path $VsWhere) {
    $found = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
    if ($found) {
        $MsvcCandidates.Add((Join-Path $found.Trim() "VC\Tools\MSVC"))
    }
}
foreach ($fallback in @(
    "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC",
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC",
    "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Tools\MSVC",
    "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Tools\MSVC",
    "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"
)) {
    $MsvcCandidates.Add($fallback)
}
foreach ($vsPath in $MsvcCandidates) {
    if (Test-Path $vsPath) {
        $ver = Get-ChildItem $vsPath -Directory | Sort-Object Name -Descending | Select-Object -First 1
        if ($ver) {
            $cand = Join-Path $ver.FullName "bin\Hostx64\x64"
            if (Test-Path (Join-Path $cand "dumpbin.exe")) {
                $MsvcBin = $cand
                break
            }
        }
    }
}
if (-not $MsvcBin) { throw "Could not find MSVC dumpbin.exe / lib.exe" }

$Dumpbin = Join-Path $MsvcBin "dumpbin.exe"
$LibTool = Join-Path $MsvcBin "lib.exe"

foreach ($dllName in @("obs", "obs-frontend-api")) {
    $dllPath = Join-Path $ObsBinDir "$dllName.dll"
    $defPath = Join-Path $ObsLibsDir "$dllName.def"
    $libPath = Join-Path $ObsLibsDir "$dllName.lib"
    if (-not (Test-Path $dllPath)) { throw "Missing $dllPath" }

    $exports = & $Dumpbin /EXPORTS $dllPath
    if ($LASTEXITCODE -ne 0) { throw "dumpbin failed for $dllName.dll" }

    $defLines = New-Object System.Collections.Generic.List[string]
    $defLines.Add("LIBRARY $dllName")
    $defLines.Add("EXPORTS")

    $inTable = $false
    foreach ($line in $exports) {
        if ($line -match "ordinal\s+hint\s+RVA\s+name") {
            $inTable = $true
            continue
        }
        if ($inTable) {
            if ($line -match "^\s*Summary") { break }
            if ($line -match "^\s*(\d+)\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+(\S+)") {
                $sym = $Matches[2]
                $defLines.Add("    $sym")
            }
        }
    }
    $defLines | Set-Content -Encoding ASCII $defPath
    & $LibTool /NOLOGO /MACHINE:X64 "/DEF:$defPath" "/OUT:$libPath" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "lib.exe failed for $dllName.def" }
    Write-Host "  Generated $libPath ($($defLines.Count - 2) symbols)"
}

Write-Host "SDK setup complete!"

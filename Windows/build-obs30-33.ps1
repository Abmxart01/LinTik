$ErrorActionPreference = "Stop"

$WinDir = $PSScriptRoot
$RepoRoot = Split-Path -Parent $WinDir
$DepsDir = Join-Path $RepoRoot ".deps"
$Obs30Dir = Join-Path $DepsDir "obs-studio-30.0.0"
$Qt30Dir = Join-Path $DepsDir "qt6-obs30"
$BuildDir = Join-Path $WinDir "build-obs30"
$DistDir = Join-Path $WinDir "dist\lintik-obs30-33"
$CargoToml = Join-Path $WinDir "Cargo.toml"

$versionMatch = Select-String -Path $CargoToml -Pattern '^\s*version\s*=\s*"([^"]+)"' | Select-Object -First 1
$AppVersion = if ($versionMatch) { $versionMatch.Matches[0].Groups[1].Value } else { "2.0.0" }

Push-Location $WinDir
try {
    # 1. Ensure OBS 30.0.0 headers + Qt6 (2023-11-03) SDK are present
    $Obs30Tar = Join-Path $DepsDir "obs-studio-30.0.0.tar.gz"
    if (-not (Test-Path (Join-Path $Obs30Dir "libobs\obs-module.h"))) {
        Write-Host "[1/4] Downloading OBS Studio 30.0.0 headers..."
        if (-not (Test-Path $Obs30Tar)) {
            & curl.exe -L --fail --retry 3 -o $Obs30Tar "https://github.com/obsproject/obs-studio/archive/refs/tags/30.0.0.tar.gz"
            if ($LASTEXITCODE -ne 0) { throw "Failed to download OBS 30.0.0 sources" }
        }
        & tar.exe -xzf $Obs30Tar -C $DepsDir "obs-studio-30.0.0/libobs" "obs-studio-30.0.0/UI/obs-frontend-api"
        if ($LASTEXITCODE -ne 0) { throw "Failed to extract OBS 30.0.0 headers" }
    }

    $Obs30ConfigH = Join-Path $Obs30Dir "libobs\obsconfig.h"
    if (-not (Test-Path $Obs30ConfigH)) {
        @"
#pragma once
#define OBS_VERSION "30.0.0"
#define OBS_DATA_PATH "../../data"
#define OBS_INSTALL_PREFIX ""
#define OBS_PLUGIN_DESTINATION "obs-plugins/64bit"
#define OBS_RELATIVE_PREFIX "../../"
#define OBS_RELEASE_CANDIDATE 0
#define OBS_BETA 0
"@ | Set-Content -Encoding UTF8 $Obs30ConfigH
    }

    $Qt30Zip = Join-Path $DepsDir "windows-deps-qt6-2023-11-03-x64.zip"
    if (-not (Test-Path (Join-Path $Qt30Dir "lib\cmake\Qt6\Qt6Config.cmake"))) {
        Write-Host "[1/4] Downloading OBS 30.0.0 Qt6 SDK (2023-11-03)..."
        if (-not (Test-Path $Qt30Zip)) {
            & curl.exe -L --fail --retry 3 -o $Qt30Zip "https://github.com/obsproject/obs-deps/releases/download/2023-11-03/windows-deps-qt6-2023-11-03-x64.zip"
            if ($LASTEXITCODE -ne 0) { throw "Failed to download Qt6 2023-11-03 SDK" }
        }
        New-Item -ItemType Directory -Force -Path $Qt30Dir | Out-Null
        & tar.exe -xf $Qt30Zip -C $Qt30Dir
        if ($LASTEXITCODE -ne 0) { throw "Failed to extract Qt6 2023-11-03 SDK" }
    }

    if (-not (Test-Path (Join-Path $DepsDir "obs-libs\obs.lib"))) {
        throw "Missing .deps\obs-libs\obs.lib. Run .\scripts\setup-sdk.ps1 first."
    }

    # 2. Build Rust core staticlib (release)
    Write-Host "[2/4] Building Rust engine (tiklite_engine v$AppVersion)..."
    & cargo build --release
    if ($LASTEXITCODE -ne 0) { throw "cargo build --release failed" }

    # 3. Locate Visual Studio
    $VsRoot = $null
    $VsWhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $VsWhere) {
        $found = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($found -and (Test-Path (Join-Path $found "VC\Auxiliary\Build\vcvars64.bat"))) {
            $VsRoot = $found.Trim()
        }
    }
    if (-not $VsRoot) {
        foreach ($cand in @(
            "C:\Program Files\Microsoft Visual Studio\18\Community",
            "C:\Program Files\Microsoft Visual Studio\2022\Community",
            "C:\Program Files\Microsoft Visual Studio\2022\Professional",
            "C:\Program Files\Microsoft Visual Studio\2022\Enterprise",
            "C:\Program Files\Microsoft Visual Studio\2022\BuildTools"
        )) {
            if (Test-Path (Join-Path $cand "VC\Auxiliary\Build\vcvars64.bat")) {
                $VsRoot = $cand
                break
            }
        }
    }
    if (-not $VsRoot) { throw "Visual Studio C++ build environment not found." }

    $VcVars = Join-Path $VsRoot "VC\Auxiliary\Build\vcvars64.bat"
    $CmakeExe = Join-Path $VsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    $NinjaExe = Join-Path $VsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    if (-not (Test-Path $CmakeExe)) { $CmakeExe = (Get-Command cmake).Source }
    if (-not (Test-Path $NinjaExe)) { $NinjaExe = (Get-Command ninja -ErrorAction SilentlyContinue).Source }

    # Clean old DLL to ensure fresh relink
    Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $BuildDir "lintik.dll")

    Write-Host "[3/4] Compiling OBS 30-33 compatible plugin (lintik.dll against OBS 30.0.0 + Qt 6.5.3)..."
    $PluginSrc = Join-Path $WinDir "plugin"
    $Qt30Cmake = ($Qt30Dir -replace '\\', '/')
    $Obs30Cmake = ($Obs30Dir -replace '\\', '/')
    $Cmd = "`"$VcVars`" && `"$CmakeExe`" -S `"$PluginSrc`" -B `"$BuildDir`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$NinjaExe`" -DCMAKE_BUILD_TYPE=Release -DQT6_DIR=`"$Qt30Cmake`" -DOBS_HEADERS_DIR=`"$Obs30Cmake`" && `"$CmakeExe`" --build `"$BuildDir`""
    & cmd.exe /c $Cmd
    if ($LASTEXITCODE -ne 0) { throw "CMake/Ninja OBS 30-33 build failed" }

    # 4. Stage & ZIP universal OBS 30-33 package
    Write-Host "[4/4] Staging and packaging OBS 30-33 ZIP..."
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $DistDir
    $BinOut = Join-Path $DistDir "lintik\bin\64bit"
    $LocaleOut = Join-Path $DistDir "lintik\data\locale"
    New-Item -ItemType Directory -Force -Path $BinOut, $LocaleOut | Out-Null
    Copy-Item -Force (Join-Path $BuildDir "lintik.dll") (Join-Path $BinOut "lintik.dll")
    Copy-Item -Force (Join-Path $WinDir "data\locale\en-US.ini") (Join-Path $LocaleOut "en-US.ini")

    @"
LinTik v$AppVersion - Windows 64-bit (OBS Studio 30 - 33)

Installation:
1. Close OBS Studio. If TikLite is installed, remove its 'tiklite' plugin folder first
   (LinTik does not load next to TikLite).
2. Standard OBS Studio (30, 31, 32, or 33):
   Extract the 'lintik' folder into:
   C:\ProgramData\obs-studio\plugins\

3. OBS Studio Portable:
   - OBS 33 Portable: extract the 'lintik' folder into <OBS Portable>\plugins\
   - OBS 30-32 Portable: extract the 'lintik' folder into <OBS Portable>\config\obs-studio\plugins\

4. Open OBS Studio, go to Settings > Stream > Service > select "TikTok Live".
"@ | Set-Content -Encoding UTF8 (Join-Path $DistDir "README-OBS30-33.txt")

    $OfficialDir = Join-Path $RepoRoot "Official-Release\Windows"
    New-Item -ItemType Directory -Force -Path $OfficialDir | Out-Null
    $ZipPath = Join-Path $OfficialDir "LinTik-$AppVersion-OBS30-33-Portable.zip"
    Remove-Item -Force -ErrorAction SilentlyContinue $ZipPath
    Compress-Archive -Path (Join-Path $DistDir "lintik"), (Join-Path $DistDir "README-OBS30-33.txt") -DestinationPath $ZipPath -Force
    Write-Host "OBS 30-33 Portable ZIP ready: $ZipPath ($((Get-Item $ZipPath).Length) bytes)"

    # 5. Build OBS 30-33 Windows x64 Installer (.exe) via Inno Setup
    $IsccCandidates = @(
        (Join-Path $DepsDir "inno-setup\ISCC.exe"),
        "C:\Program Files\Inno Setup 7\ISCC.exe",
        "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
        "C:\Program Files\Inno Setup 6\ISCC.exe"
    )
    $Iscc = $null
    foreach ($c in $IsccCandidates) {
        if (Test-Path $c) { $Iscc = $c; break }
    }
    if (-not $Iscc) { throw "ISCC.exe not found; cannot build OBS 30-33 installer." }

    $IssFile = Join-Path $WinDir "installer.iss"
    $StagePath = Join-Path $DistDir "lintik"
    & $Iscc "/DMyAppVersion=$AppVersion" "/DObsTag=OBS30-33" "/DObsRangeLabel=OBS Studio 30-33" "/DObsMinMajor=30" "/DPluginStageDir=$StagePath" $IssFile
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed for OBS 30-33 installer" }

    $SetupDist = Join-Path $WinDir "dist\LinTik-$AppVersion-OBS30-33-Setup.exe"
    $SetupOfficial = Join-Path $OfficialDir "LinTik-$AppVersion-OBS30-33-Setup.exe"
    Copy-Item -Force $SetupDist $SetupOfficial
    Write-Host "OBS 30-33 Installer ready: $SetupOfficial ($((Get-Item $SetupOfficial).Length) bytes)"
} finally {
    Pop-Location
}

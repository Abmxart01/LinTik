$ErrorActionPreference = "Stop"

$WinDir = $PSScriptRoot
$RepoRoot = Split-Path -Parent $WinDir
$BuildDir = Join-Path $WinDir "build"
$DistDir = Join-Path $WinDir "dist\tiklite"

Push-Location $WinDir
try {
    # 1. Ensure OBS 33 + Qt6 SDK is ready
    if (-not (Test-Path (Join-Path $RepoRoot ".deps\qt6\lib\cmake\Qt6\Qt6Config.cmake")) -or
        -not (Test-Path (Join-Path $RepoRoot ".deps\obs-libs\obs.lib"))) {
        Write-Host "SDK not found in .deps; running setup-sdk.ps1..."
        & powershell -ExecutionPolicy Bypass -File (Join-Path $WinDir "setup-sdk.ps1")
        if ($LASTEXITCODE -ne 0) { throw "setup-sdk.ps1 failed" }
    }

    # 2. Build Rust core staticlib (release)
    Write-Host "[1/3] Building Rust engine (tiklite_engine)..."
    & cargo build --release
    if ($LASTEXITCODE -ne 0) { throw "cargo build --release failed" }

    # 3. Locate Visual Studio (via vswhere.exe first, then standard paths)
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

    Write-Host "[2/3] Configuring and compiling OBS 33 plugin (tiklite.dll)..."
    $PluginSrc = Join-Path $WinDir "plugin"
    $Cmd = "`"$VcVars`" && `"$CmakeExe`" -S `"$PluginSrc`" -B `"$BuildDir`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$NinjaExe`" -DCMAKE_BUILD_TYPE=Release && `"$CmakeExe`" --build `"$BuildDir`""
    & cmd.exe /c $Cmd
    if ($LASTEXITCODE -ne 0) { throw "CMake/Ninja build failed" }

    # 4. Stage distributable OBS plugin package
    Write-Host "[3/3] Staging OBS plugin bundle in $DistDir..."
    $BinOut = Join-Path $DistDir "bin\64bit"
    $LocaleOut = Join-Path $DistDir "data\locale"
    New-Item -ItemType Directory -Force -Path $BinOut, $LocaleOut | Out-Null
    Copy-Item -Force (Join-Path $BuildDir "tiklite.dll") (Join-Path $BinOut "tiklite.dll")
    Copy-Item -Force (Join-Path $WinDir "data\locale\en-US.ini") (Join-Path $LocaleOut "en-US.ini")

    Write-Host "Build succeeded: $(Join-Path $BinOut 'tiklite.dll')"
} finally {
    Pop-Location
}

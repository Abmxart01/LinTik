# Installation

Close OBS Studio first.

## Linux (Ubuntu 24.04 or newer)

```bash
sudo apt install ./LinTik-2.0.0-ubuntu-amd64.deb
```

The package replaces `tiklite-obs`. For a manual install, extract `LinTik-2.0.0-linux-x86_64.tar.gz` and copy the `lintik` folder to `~/.config/obs-studio/plugins/`. Remove any `tiklite` folder there first. Flatpak OBS is untested.

## Windows

No prebuilt Windows binaries exist yet. Build them as described below, then run the installer, or extract the portable zip:

- OBS 33: `lintik` folder into `C:\ProgramData\obs-studio\plugins\` (portable OBS: `<OBS>\plugins\`)
- OBS 30-32 portable: `<OBS>\config\obs-studio\plugins\`

The installer removes an existing TikLite plugin folder. With a zip install, remove it yourself: LinTik refuses to load next to TikLite.

## Moving from TikLite

On first start LinTik copies TikLite's saved profile (including the sign-in) into its own settings folder. The original file is left in place.

## Building from source

Linux:

```bash
cd Linux && ./build-linux.sh
```

The script lists missing dependencies. Packages are written to `Official-Release/Linux/`.

Windows needs Visual Studio with the C++ tools, Rust (MSVC toolchain), OBS Studio and Inno Setup:

```powershell
powershell -ExecutionPolicy Bypass -File Windows\build.ps1
powershell -ExecutionPolicy Bypass -File Windows\build-obs30-33.ps1
```

On a GitHub fork, the "Windows build" workflow (Actions tab, Run workflow) runs the same steps and uploads the results. Neither path has been run yet.

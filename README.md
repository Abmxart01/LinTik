# TikLite

Stream to TikTok Live directly from OBS Studio 30-33 without copying stream keys manually or keeping extra apps open.

## Before you install

1. **No TikTok LIVE Studio exclusive features.** Because OBS streams over standard RTMP, features locked to TikTok LIVE Studio (such as Flare and certain native interactive tools) are not available here. You can still manage chat and basic room controls through Live Monitor in your browser or on the TikTok mobile app.
2. **Third-party integration.** TikLite is an independent community plugin and is not affiliated with TikTok or Streamlabs. Although it uses your approved TikTok LIVE PC access, unofficial third-party clients can break if platform APIs change and carry account policy risks. Use at your own discretion.

## Download

| Platform | Download |
| --- | --- |
| Windows | [TikLite-1.1.1-OBS30-33-Setup.exe](https://github.com/sergioregar/TikLite/releases/download/v1.1.1/TikLite-1.1.1-OBS30-33-Setup.exe) <br> [TikLite-1.1.1-OBS30-33-Portable.zip](https://github.com/sergioregar/TikLite/releases/download/v1.1.1/TikLite-1.1.1-OBS30-33-Portable.zip) |
| Linux | [TikLite-1.1.1-ubuntu-amd64.deb](https://github.com/sergioregar/TikLite/releases/download/v1.1.1/TikLite-1.1.1-ubuntu-amd64.deb) <br> [TikLite-1.1.1-linux-x86_64.tar.gz](https://github.com/sergioregar/TikLite/releases/download/v1.1.1/TikLite-1.1.1-linux-x86_64.tar.gz) |
| macOS | Coming soon |

## How it works

TikLite adds **TikTok Live** right inside **Settings > Stream > Service**. Sign in once through your browser using **Connect Account**, and your session is stored securely on your PC.

When you press **Start Streaming**, a simple window pops up where you can pick a saved preset, set your stream title, search for a game category, and toggle 18+ content. Once you go live, a **Live Monitor** button shows up under **Stop Streaming** in OBS Controls. Stopping the stream closes your TikTok Live room automatically, and if OBS crashes while live, TikLite closes the leftover room on the next launch.

Selecting **TikTok Live** also adds a **TikTok Live Chat** dock on the right side of OBS to read incoming comments, gifts, likes, and viewer counts in real time. It connects automatically when you start streaming and resets back to its default view when you stop.

## Requirements

Windows 64-bit or Linux 64-bit (x86_64), OBS Studio 30, 31, 32, or 33, and an account with approved [TikTok LIVE PC access](https://tiktok.com/falcon/live_g/live_access_pc_apply/result/index.html?id=GL6399433079641606942&lang=en-US).

## Installation

1. Close OBS Studio.
2. Download and run [TikLite-1.1.1-OBS30-33-Setup.exe](https://github.com/sergioregar/TikLite/releases/download/v1.1.1/TikLite-1.1.1-OBS30-33-Setup.exe).
3. Open OBS Studio, go to **Settings > Stream**, select **TikTok Live**, click **Connect Account**, and press **OK**.
4. Press **Start Streaming** to enter your title and game category, then go live.

For **OBS Studio Portable** on Windows, download [TikLite-1.1.1-OBS30-33-Portable.zip](https://github.com/sergioregar/TikLite/releases/download/v1.1.1/TikLite-1.1.1-OBS30-33-Portable.zip) and extract the `tiklite` folder into `<OBS Portable>\plugins\` on OBS 33, or `<OBS Portable>\config\obs-studio\plugins\` on OBS 30-32.

On **Linux**, install [TikLite-1.1.1-ubuntu-amd64.deb](https://github.com/sergioregar/TikLite/releases/download/v1.1.1/TikLite-1.1.1-ubuntu-amd64.deb) on Ubuntu 24.04 or newer with `sudo apt install ./TikLite-1.1.1-ubuntu-amd64.deb`, or extract the `tiklite` folder from [TikLite-1.1.1-linux-x86_64.tar.gz](https://github.com/sergioregar/TikLite/releases/download/v1.1.1/TikLite-1.1.1-linux-x86_64.tar.gz) into `~/.config/obs-studio/plugins/` (or `~/.var/app/com.obsproject.Studio/config/obs-studio/plugins/` for Flatpak).

## License

Licensed under GNU GPL v3.0. See [LICENSE](LICENSE) for details.

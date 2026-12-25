# LinTik

LinTik is a community development fork of [TikLite](https://github.com/sergioregar/TikLite), an OBS Studio plugin for TikTok LIVE. The original project and contributors are credited; this fork retains the upstream GNU GPL v3.0 licensing requirements.

LinTik keeps the original native OBS integration and Rust TikTok LIVE engine while extending the streamer workflow.

## Features in this development branch

- **TikTok LIVE connection:** preserves the original browser sign-in, broadcast setup, live room management, and chat connection.
- **Streamer HUD:** a separate always-on-top desktop window for chat, gifts, follows, shares, and live counters. The HUD can be moved, resized, and switched to native click-through mode. OBS Display Capture can still capture desktop windows; use a suitable capture source when the HUD must stay private.
- **Public Overlay:** a local HTTP server at `http://127.0.0.1:37821/` serves a Browser Source overlay for chat, gift/follow alerts, viewer/like counters, Now Playing, and the live music request queue. Open the TikTok chat dock's **Public Overlay URL** control to copy the URL.
- **Custom CSS:** per-widget CSS editor with live preview, syntax highlighting, validation, and CSS import/export. It includes pixel-based X/Y positioning controls for each widget and applies CSS changes to the Browser Source live. The default widget positions are independent: chat bottom-right, gift/follow alerts upper-center, counters upper-left, Now Playing bottom-left, and Music Queue upper-right. External CSS resources and executable CSS expressions are blocked. Customize `.lt-chat-panel`, `.lt-alert-gift`, `.lt-alert-follow`, `.lt-stats`, `.lt-now-playing`, and `.lt-music-queue` to restyle each widget.
- **Music Requests:** viewers can submit `!sr song name` or `!song song name` in chat. Requests enter a capped queue with per-user cooldowns. The streamer approves a request and plays a matching local audio file (or selects a file) through OBS's FFmpeg media source. Pause, resume, stop/skip, and volume controls are included. This implementation uses local audio files; it does not download or bypass DRM-protected music.
- **OBS Automation:** configurable Gift, Follow, Share, and Music Request events can switch to a selected OBS scene.

## Build

Windows x64: `Windows/build.ps1`

Linux x86_64: `Linux/build-linux.sh`

The repository CI workflow builds both platforms and uploads portable artifacts for successful runs.

## Compatibility

The upstream build scripts target OBS Studio 30–33 on Windows x64 and Linux x86_64. This development branch must pass its CI build and runtime verification before any release is described as tested.

## License and attribution

LinTik is distributed under **GNU General Public License v3.0**. See [LICENSE](LICENSE).

Original project: [sergioregar/TikLite](https://github.com/sergioregar/TikLite).

This is an independent community fork and is not affiliated with TikTok or OBS Project.

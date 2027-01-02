# LinTik

TikTok LIVE streaming plugin for OBS Studio, based on [TikLite](https://github.com/sergioregar/TikLite). LinTik keeps TikLite's sign-in and streaming flow and adds a private streamer HUD, a Browser Source overlay editor with per-widget CSS, chat-driven music requests and event automation.

LinTik is an independent community plugin. It is not affiliated with TikTok or Streamlabs. Unofficial clients can break when platform APIs change and carry account policy risk. Use at your own discretion.

## Status

| Target | State |
| --- | --- |
| Linux x86_64, Ubuntu 24.04, OBS 30.0.2 | Built and tested with local test events and a local RTMP server |
| Windows x64 | Source and packaging scripts updated, **not built or tested** |
| Other OBS versions | Not tested |
| Live TikTok account (sign-in, real chat, gifts, likes) | Not tested for LinTik |

## Features

- **TikTok Live service** in Settings > Stream (from TikLite), live chat dock with search, filters and pause.
- **Streamer HUD**: private window with chat, gifts, follows, viewers and likes, for a second monitor. It is an ordinary window, not an in-game overlay.
- **Overlays**: live chat, gift and follow alerts, like and viewer counters, music player, queue and now playing. Editor with drag, resize, layers, profiles, CSS editor, import/export.
- **Music requests**: `!play <song>` and `!cancel`, played from YouTube without downloading (or from local files), approval, cooldown, per-viewer limit, queue capacity, blocked viewers, playlists, history. Audio plays through OBS.
- **Donations**: paste one value to get Saweria and Trakteer alerts, goal bar and top-supporter leaderboard.
- **Audio**: one-click voice filters for the microphone and separate mic, computer and music sources.
- **Automation**: react to chat, gifts, follows, shares, like milestones, viewer counts, stream and recording state by switching scenes, showing or hiding sources, changing volume or playing sounds.

## Install

See [docs/INSTALL.md](docs/INSTALL.md). Usage and custom CSS are in [docs/USAGE.md](docs/USAGE.md), problems in [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md).

## Requirements

64-bit OBS Studio and an account with approved [TikTok LIVE PC access](https://tiktok.com/falcon/live_g/live_access_pc_apply/result/index.html?id=GL6399433079641606942&lang=en-US).

## Layout

- `common/core`: Rust core (event model, settings, music queue, rules, CSS check, local overlay server).
- `common/plugin`: Qt/C++ UI and OBS integration shared by both platforms.
- `common/web`: overlay page and editor, embedded into the binary.
- `Linux/`, `Windows/`: TikTok engine, stream service and packaging per platform.

## License

GNU GPL v3.0. See [LICENSE](LICENSE).

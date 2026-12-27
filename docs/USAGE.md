# Usage

Open **Tools > LinTik** in OBS.

## Stream

Settings > Stream > Service > **TikTok Live** > **Connect Account**. Then use Start Streaming as usual.

## Overlay

1. Open **Overlays** and launch the editor.
2. Add a **Browser Source** in OBS with the overlay URL shown there (default port 4747). A single widget can be used on its own with its widget URL.

The server listens on `127.0.0.1` only. The editor link carries a private token, so do not show it on stream.

## Custom CSS

Each widget has its own CSS, isolated from the other widgets. Selectors:

`.chat-container` `.chat-message` `.chat-avatar` `.chat-username` `.chat-text` `.gift-notification` `.follow-notification` `.viewer-counter` `.like-counter` `.music-player` `.music-queue` `.now-playing`

Custom CSS may load images, fonts and stylesheets over HTTPS. The overlay page cannot run external scripts or send requests to other hosts from script, and it never receives the account credentials.

## Streamer HUD

The HUD is a separate desktop window and is never part of the overlay. Show, hide and click-through have hotkeys under OBS Settings > Hotkeys (search "LinTik").

- **Windows:** the HUD asks the system to exclude it from screen capture (Windows 10 2004 or newer). Verify with a test recording before going live; this has not been tested.
- **Linux:** there is no capture-exclusion API. A display capture **will** show the HUD. Capture a window or game instead, or keep the HUD on a monitor you do not capture.

## Music

Choose a folder of audio files (mp3, ogg, opus, flac, wav, m4a, aac) on the **Music Request** page, or queue a direct audio URL you are licensed to stream. LinTik does not search or download from streaming services and does not bypass DRM. Viewers type `!play <name>`; `!cancel` removes their request. Chat requests (and approved ones) start automatically; songs you queue yourself start when you press Play. Audio plays through the OBS source "LinTik Music" on output channel 40. Music licensing for your stream is your responsibility.

## TikTok limits

TikTok has no public API for these events; LinTik reads the same web LIVE feed TikLite uses. Events the feed does not deliver cannot trigger anything. Use the test buttons to try alerts and rules. Sending chat messages back is not supported, so request replies appear in the overlay and HUD.

The TikLite update check is disabled in LinTik.

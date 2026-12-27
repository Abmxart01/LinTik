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

Choose a folder of audio files (mp3, ogg, opus, flac, wav, m4a, aac) on the **Music Request** page, or queue a direct audio URL you are licensed to stream. LinTik does not download from streaming services and does not bypass DRM. Viewers type `!play <name>`; `!cancel` removes their request. Chat requests (and approved ones) start automatically; songs you queue yourself start when you press Play. Audio plays through the OBS source "LinTik Music" on output channel 40. Music licensing for your stream is your responsibility.

### YouTube Music through Pear Desktop (optional)

[Pear Desktop](https://github.com/pear-devs/pear-desktop) is an **unofficial** YouTube Music app. Using it may breach YouTube's terms and affect your Google account, and playing copyrighted songs on LIVE can get the stream muted or penalised.

1. Install Pear Desktop and sign in there. LinTik never receives your sign-in.
2. Enable its **API Server** plugin and set the hostname to `127.0.0.1`. **The default, `0.0.0.0`, lets other devices on your network reach the player.** Keep authorization on.
3. In LinTik, open **Music Request**, tick **Send requests to Pear Desktop**, and save. Click **Allow** when Pear asks about "LinTik".
4. Start playing any song in Pear Desktop.
5. In OBS, add an **Application Audio Capture** source for Pear Desktop (Windows).

Requests are searched after approval and the first result is played next, one at a time. Check approval settings before going live: the first result may not be what the viewer meant. While this mode is on, the local folder, playlists and queued URLs do not play, and the LinTik volume setting does not apply.

## TikTok limits

TikTok has no public API for these events; LinTik reads the same web LIVE feed TikLite uses. Events the feed does not deliver cannot trigger anything. Use the test buttons to try alerts and rules. Sending chat messages back is not supported, so request replies appear in the overlay and HUD.

The TikLite update check is disabled in LinTik.

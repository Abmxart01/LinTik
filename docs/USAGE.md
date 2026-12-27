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

### YouTube Music through Aeri (optional)

[Aeri](https://aerimusic.app/) is an **unofficial** YouTube Music app. Using it may breach YouTube's terms, and playing copyrighted songs on LIVE can get the stream muted or penalised.

1. In Aeri, open **Settings > Connections** and turn on **Stream Deck** (its local remote control).
2. In the Google Cloud console, create a project, enable **YouTube Data API v3** and create an API key. Searches have a limited daily quota.
3. In LinTik, open **Music Request**, tick **Play requests in Aeri**, paste the key and save.
4. In OBS, add an **Application Audio Capture** source for Aeri (Windows).

With **Start requests at once** ticked, a request cuts whatever normal song is playing. If another viewer's request is playing, the new one plays right after it. While this mode is on, the local folder and LinTik volume do not apply. Aeri's remote control has no password: any program on this computer can control it.

## Donations (Saweria and Trakteer)

Both services send webhooks over the internet, so they need a tunnel to your PC.

1. Open **Alerts**, tick **Receive donation webhooks** and save.
2. Install [cloudflared](https://developers.cloudflare.com/cloudflare-one/connections/connect-networks/downloads/) and run `cloudflared tunnel --url http://127.0.0.1:4748`.
3. Paste the `https://...trycloudflare.com` address into LinTik, copy each webhook URL and paste it into the Saweria or Trakteer webhook settings. Send a test from their page.

The quick tunnel address changes each time you start it, so update the URLs then. Keep them private: anyone who has one can send fake donations (**New secret** replaces them). Donations made while OBS or the tunnel is closed are not replayed by LinTik.

## Goal bar and leaderboard

Add the `goal`, `leaderboard` and `donation` widgets in the overlay editor if your profile does not have them. Goal settings: count `donation`, `coins`, `follows` or `likes`, a target and a label. Leaderboard ranks by `donation` or `coins`. Totals start at zero when OBS starts and can be reset on the **Alerts** page. CSS selectors: `.donation-notification` `.donation-name` `.donation-amount` `.donation-message` `.goal-bar` `.goal-label` `.goal-track` `.goal-fill` `.leaderboard`

## TikTok limits

TikTok has no public API for these events; LinTik reads the same web LIVE feed TikLite uses. Events the feed does not deliver cannot trigger anything. Use the test buttons to try alerts and rules. Sending chat messages back is not supported, so request replies appear in the overlay and HUD.

The TikLite update check is disabled in LinTik.

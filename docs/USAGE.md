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

**Who joined** lists viewers as they enter so you can greet them (Live Chat has its own **joins** option). TikTok does not report every join, especially in busy rooms.

- **Windows:** the HUD asks the system to exclude it from screen capture (Windows 10 2004 or newer). Verify with a test recording before going live; this has not been tested.
- **Linux:** there is no capture-exclusion API. A display capture **will** show the HUD. Capture a window or game instead, or keep the HUD on a monitor you do not capture.

## Music

Choose a folder of audio files (mp3, ogg, opus, flac, wav, m4a, aac) on the **Music Request** page, or queue a direct audio URL you are licensed to stream. LinTik does not download from streaming services and does not bypass DRM. Viewers type `!play <name>`; `!cancel` removes their request. Chat requests (and approved ones) start automatically; songs you queue yourself start when you press Play. Audio plays through the OBS source "LinTik Music" on output channel 40. Music licensing for your stream is your responsibility.

### YouTube Music through Aeri (optional)

[Aeri](https://aerimusic.app/) is an **unofficial** YouTube Music app. Using it may breach YouTube's terms, and playing copyrighted songs on LIVE can get the stream muted or penalised.

1. In Aeri, open **Settings > Connections** and turn on **Stream Deck** (its local remote control).
2. In LinTik, open **Music Request**, tick **Play requests in Aeri** and save. This is already ticked when no music folder is set.
3. Open **Audio** and press **Separate mic, computer and music** to add the Aeri capture source (Windows).

No API key is needed. LinTik looks songs up through the search endpoint of the YouTube Music web page. That endpoint is not a public API, so YouTube can change or block it without notice.

With **Start requests at once** ticked, a request cuts whatever normal song is playing. If another viewer's request is playing, the new one plays right after it. While this mode is on, the local folder and LinTik volume do not apply. Aeri's remote control has no password: any program on this computer can control it.

## Audio

**Clear voice:** choose your microphone and press **Make my voice clear**. LinTik adds OBS filters for noise removal, noise gate, voice EQ, compressor and limiter. **Remove** takes them away again. Pressing the button again resets them. The filters cannot repair distortion made before OBS: if your voice already crackles, lower the microphone level in your system settings. If quiet words get cut off, lower the thresholds of **LinTik Noise Gate** in the source's filters.

**Separate audio:** the button makes sure your microphone and computer audio each have their own mixer source, and on Windows adds **LinTik Aeri**. Sources are added to the current scene only; use **Add > Existing** in your other scenes.

**Music for viewers only:**

- Local music folder: leave **Monitor in my headphones** off on the **Music Request** page.
- Aeri (Windows): press **Open Windows volume mixer** and set Aeri's output to a device you are not listening to (for example a monitor output with no speakers, or a virtual audio cable). It must also differ from the device OBS captures as computer audio, otherwise viewers hear the music twice.

## Donations (Saweria and Trakteer)

Open **Alerts**, paste and press **Connect**:

- **Saweria:** the alert overlay URL from your Saweria dashboard (it contains `streamKey=`).
- **Trakteer:** the **Channel ID** from <https://trakteer.id/manage/webhook/websocket>.

The status line shows whether each service is connected. Send a test from the service's dashboard. Trakteer tests are shown but not added to the goal or leaderboard. A Saweria test may be counted; use **Reset goal and leaderboard** afterwards.

LinTik uses the same alert streams as those services' own overlays. Neither service documents them, so they can change without notice. Treat both values like passwords: anyone who has them can read your alerts. Donations made while OBS is closed are not replayed.

**Fallback (webhook):** tick **Advanced: webhook through a tunnel**, tick **Receive donation webhooks** and save. Run `cloudflared tunnel --url http://127.0.0.1:4748`, paste the `https://...trycloudflare.com` address, then copy each webhook URL into the service. Do not use this together with **Connect** for the same service, or donations show twice.

## Goal bar and leaderboard

Add the `goal`, `leaderboard` and `donation` widgets in the overlay editor if your profile does not have them. Goal settings: count `donation`, `coins`, `follows` or `likes`, a target and a label. Leaderboard ranks by `donation` or `coins`. Totals start at zero when OBS starts and can be reset on the **Alerts** page. CSS selectors: `.donation-notification` `.donation-name` `.donation-amount` `.donation-message` `.goal-bar` `.goal-label` `.goal-track` `.goal-fill` `.leaderboard`

## TikTok limits

TikTok has no public API for these events; LinTik reads the same web LIVE feed TikLite uses. Events the feed does not deliver cannot trigger anything. Use the test buttons to try alerts and rules. Sending chat messages back is not supported, so request replies appear in the overlay and HUD.

The TikLite update check is disabled in LinTik.

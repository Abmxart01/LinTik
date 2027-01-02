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

Viewers type `!play <name>`; `!cancel` removes their request. By default requests are played from YouTube: nothing is downloaded and no other program or API key is needed.

1. In OBS, open the LinTik dock, go to **Music Request** and press **Add player to this scene**. This creates the browser source **LinTik Player**. In your other scenes, use **Add > Existing** and pick the same source; do not create a second player.
2. Keep **Play requests with** on **Built-in YouTube player** and save.
3. **I approve each request** is on by default, so approve requests on the same page, or untick it to let them start by themselves.

The **Queue** widget (hidden by default) tags each song **Proses** (playing), **Menunggu** (waiting) or, with **Tampilkan yang sudah selesai** ticked, **Selesai**. A **Cooldown** tag counts down until that viewer may request again. The queue plays in order. A song that is not found or is already queued is dropped with a notice. A video that does not allow embedding, fails, or does not start within 25 seconds is skipped. If the player is not open, requests wait in the queue.

Limits:

- YouTube may show ads inside the player.
- Songs are looked up through the search endpoint of the YouTube Music web page. It is not a public API, so YouTube can change or block it without notice.
- Playing copyrighted songs on LIVE can get the stream muted or penalised. Music licensing for your stream is your responsibility.

**Aeri instead (has its own ad blocking):** [Aeri](https://aerimusic.app/) is an **unofficial** YouTube Music app. Using it may breach YouTube's terms.

1. In Aeri, open **Settings > Connections** and turn on **Stream Deck** (its local remote control).
2. In LinTik, set **Play requests with** to **Aeri app** and save.
3. Open **Audio** and press **Separate mic, computer and music** to add the Aeri capture source (Windows). Press **Open Windows volume mixer** and set Aeri's output to a device you do not listen to if only viewers should hear it.

The overlay and dock show what Aeri is playing as now playing, with the viewer's name for requested songs. Aeri's remote control has no password: any program on this computer can control it.

**Local files instead:** set **Play requests with** to **Local music folder** and choose a folder of audio files (mp3, ogg, opus, flac, wav, m4a, aac), or queue a direct audio URL you are licensed to stream. These play through the OBS source "LinTik Music" on output channel 40. LinTik does not download from streaming services and does not bypass DRM.

## Privacy screen

**Privacy screen on/off** (Overview page, or the hotkey **LinTik: Privacy screen on/off**) covers the stream and recording with a blank screen in every scene. Turn it on before typing a password or opening private data, and check that the preview is blank. Sound is not affected. It starts off each time OBS starts and turns off when you switch scene collection. If a game runs as administrator, OBS also has to run as administrator for its hotkeys to work.

## Greeting overlay

Add the **greeting** widget in the overlay editor. It shows "Halo, {name}!" with the viewer's TikTok name a few seconds after they join; text, delay and duration are widget settings. TikTok does not report every join.

## Chat and top likes

LinTik reads chat once it is connected: automatically when you stream with the TikTok Live service, or with **Connect** on the **Overview** page. No browser is needed. The **chat** overlay widget shows comments to viewers, and **Docks > LinTik Live Chat** shows them to you.

A **Top likes** box (the three viewers who liked most since connecting) is on the overlay by default; move or delete it in the overlay editor. TikTok batches likes and does not report every one, so counts are approximate.

## Cover and lyrics

The **now playing** and **music player** overlay widgets show the song's cover, and one lyric line at a time when [LRCLIB](https://lrclib.net) has time-stamped lyrics with the same name and length. Many songs have none. This works with the built-in player and Aeri, not with local files. The song title is sent to lrclib.net. Lyrics are copyrighted, so showing them on a LIVE is your responsibility.

## Running text

A **ticker** bar is added to each layout once. If you imported a layout without one, add the **ticker** widget in the overlay editor. Set its **Running text** and **Speed**, then save.

## Audio

**Clear voice:** choose your microphone and press **Make my voice clear**. LinTik adds OBS filters for noise removal, noise gate, voice EQ, compressor and limiter. **Remove** takes them away again. Pressing the button again resets them. The filters cannot repair distortion made before OBS: if your voice already crackles, lower the microphone level in your system settings. If quiet words get cut off, lower the thresholds of **LinTik Noise Gate** in the source's filters.

**Separate audio:** the button makes sure your microphone and computer audio each have their own mixer source. Sources are added to the current scene only; use **Add > Existing** in your other scenes.

**Music under your voice:** **Lower music while I talk** adds a compressor to the LinTik music sources, keyed by your microphone. Press it again after adding a new music source. It only affects music that reaches viewers through a LinTik source: if **Computer Audio** also captures the player, send the player to another output device in the Windows volume mixer.

**Aeri capture is silent:** open the properties of **LinTik Aeri** and pick the Aeri window (`ytm-rs.exe`) while Aeri is open on screen.

**Music for viewers only:** **LinTik Player** and **LinTik Music** have their own mixer channels. Leave **Monitor in my headphones** off on the **Music Request** page: viewers hear the music and you do not.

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

## Alert pictures

In the overlay editor, select a **gift**, **donation** or **follow** widget and choose **Gambar notifikasi** (PNG, JPG, GIF or WEBP, up to 5 MB), then save. Make the widget tall enough for the picture. Untick **Tampilkan teks di bawah gambar** to show the picture alone. Pictures are stored in a `media` folder next to the LinTik settings; **Export** does not include them.

## TikTok direct messages

LinTik adds a **DM TikTok** dock once, on OBS builds that include the browser (Windows). Open it from the **Docks** menu and sign in there to read and answer messages and accept chat requests. To remove it, use **Docks > Custom Browser Docks**; it is not added again. Messages can hold private data, so do not capture the OBS window on stream.

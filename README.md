# LinTik

LinTik is a community development fork of [TikLite](https://github.com/sergioregar/TikLite), an OBS Studio plugin for streaming to TikTok LIVE. The original project and its contributors are credited; this fork retains the upstream GNU GPL v3.0 licensing requirements.

LinTik preserves the native OBS integration and Rust-based TikTok LIVE engine while adding streamer-focused tools.

## Current development

### TikTok LIVE integration

The upstream streaming workflow remains the foundation:
- Connect an eligible TikTok LIVE account through the browser sign-in flow.
- Configure stream title, category, and available broadcast options.
- Start and stop the TikTok LIVE room through OBS.
- Read chat, gifts, and available live statistics in the OBS dock.

### Private Streamer HUD

The development branch adds a separate desktop chat HUD:
- Displays incoming chat and supported gift, follow, and share events.
- Uses the existing TikTok chat connection; it does not create a second connection.
- Opens as a frameless, always-on-top desktop window.
- Can be moved by dragging its header and resized from its lower-right grip.
- Remembers its window position, size, and click-through preference.
- Offers click-through mode from the OBS TikTok chat dock.

The HUD is a separate desktop window, not a guaranteed capture-exclusion mechanism. OBS Display Capture may include it. Use Game Capture or configure capture sources appropriately when the HUD must remain outside the public stream.

## Build

Build requirements and platform-specific instructions remain in the Windows/ and Linux/ directories.

The plugin's internal module and installation directory retain the tiklite identifier for compatibility with existing packaging and user configuration. OBS displays the product as **LinTik**.

## Compatibility

The upstream project targets OBS Studio 30–33 on Windows x64 and Linux x86_64. This fork must be built and tested against each target before a release is declared compatible.

## License and attribution

LinTik is distributed under **GNU General Public License v3.0**. See [LICENSE](LICENSE).

Original project: [sergioregar/TikLite](https://github.com/sergioregar/TikLite).

This is an independent community fork and is not affiliated with TikTok or OBS Project.

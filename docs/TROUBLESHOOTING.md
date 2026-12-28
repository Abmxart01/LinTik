# Troubleshooting

Plugin messages in the OBS log (Help > Log Files) start with `[lintik]`.

| Problem | Fix |
| --- | --- |
| No LinTik menu | Remove any `tiklite` plugin folder or package. LinTik does not load next to TikLite. |
| Overlay server not running | Another program uses the port. Change it under Settings and update Browser Source URLs. |
| Overlay is empty | Check the URL and port, enable the widget, send a test event. |
| Editor refuses to save | Reopen the editor from LinTik to get a fresh token. |
| No music on stream | For YouTube requests: press **Add player to this scene**, approve the request, and check the "LinTik Player" volume. A video that blocks embedding is skipped. For local files: check the "LinTik Music" volume and that the file plays on its own. |
| Chat does not connect | Sign in again, or set the chat username under Settings. The account must be live. |
| Settings were reset | A damaged `lintik.json` is kept next to it with a `.corrupt` suffix; the previous good copy is `.bak`. |
| HUD visible in capture (Linux) | Expected with display capture. See the HUD section in USAGE.md. |
| HUD cannot be clicked | Click-through is on. Toggle it with its hotkey or on the Streamer HUD page. |
| Cannot position the HUD on Wayland | Window placement and always-on-top depend on the compositor. Running OBS under X11/XWayland may help (untested). |

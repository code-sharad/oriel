# Changelog

## 0.1.0 — 2026-12-08

First release as **Oriel** (renamed from Relay).

- Native Qt Quick window for WhatsApp Web, with its own persistent login.
- Desktop notifications with the sender's picture, Mark read, and Mute chat.
- Unread count in the tray tooltip; Reload, Mute for 1 hour, and Quit in its menu.
- Voice and video calls work (SharedArrayBuffer is enabled for WhatsApp's page).
- Screen-sharing picker from Qt's source list, with a clear message where the
  engine cannot enumerate sources (QtWebEngine 6.140 on Wayland).
- `whatsapp://`, `wa.me`, and `chat.whatsapp.com` links open in Oriel;
  `oriel --setup` registers the handler and Omarchy autostart.
- Commands: `--background`, `--toggle`, `--hide`, `--compose`, `--setup`.
- Follows the Omarchy theme and language; spellcheck uses that language and the
  page zoom is remembered.
- Arch package recipe, release workflow, and AppStream metadata.

Known limitation: QtWebEngine does not list screen or window sources on Wayland,
so screen sharing cannot start there; sharing from WhatsApp Web in a browser
still works.

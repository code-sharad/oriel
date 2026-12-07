# Relay

![Relay showing the WhatsApp Web login screen](docs/relay.png)

WhatsApp Web in a native window on Omarchy. Relay is a small Qt Quick window
around what you already use in a browser: it keeps its own WhatsApp login,
turns messages into desktop notifications, and follows the desktop's theme
and language.

Relay is not made by, or affiliated with, WhatsApp or Meta.

## What it does

- **Stays signed in.** The WhatsApp session is kept in a profile of its own,
  like a browser's, so the phone only has to scan the code once.
- **Stays ready.** Closing the window hides Relay instead of quitting. The
  page, login, and connection stay warm, so the next launch from the app
  launcher is instant. Use `Ctrl+Q` when you really want to quit.
- **Native notifications.** A message shows up through the desktop's
  notification daemon with the sender's picture; clicking it brings Relay
  forward and opens the conversation. The toast also offers **Mark read** and
  **Mute chat**.
- **Speaks up when it matters.** If WhatsApp loses its link to your phone, or
  cannot reach the network after several retries, a toast says so and opens
  Relay.
- **A tray that knows the count.** Hovering the tray icon shows WhatsApp's
  unread count, and its menu opens Relay, reloads the page, silences messages
  for an hour, or quits.
- **Screen sharing in calls.** Where the browser can list sources, the call's
  share button shows your screens and windows in Relay. This QtWebEngine build
  lists none on Wayland, so Relay says so instead of showing an empty picker.
- **Calls work.** Voice and video calls run in the page. Relay switches on the
  browser feature WhatsApp's call check asks for, which Chromium leaves off
  for a page WhatsApp has not cross-origin isolated.
- **Downloads where they belong.** Files go to your Downloads folder, and a
  toast opens one or shows it in the file manager.
- **Links leave the window.** WhatsApp's own pages stay inside Relay; anything
  else opens in your default browser. A `whatsapp://`, `wa.me`, or
  `chat.whatsapp.com` link from anywhere starts Relay and opens that chat or
  invite.
- **Follows Omarchy.** Colors, corners, and language come live from the current
  theme and the language picked under Setup > Region > Language. Message
  spellcheck uses that language, the zoom you pick is remembered, and the
  window title carries WhatsApp's unread count.

## Shortcuts

| Key | Action |
| --- | --- |
| `F1` or `Ctrl+?` | Show or hide the shortcuts |
| `Ctrl+R` | Reload |
| `Ctrl+Shift+R` | Reload without cache |
| `Ctrl++` or `Ctrl+=` | Zoom in |
| `Ctrl+-` | Zoom out |
| `Ctrl+0` | Reset zoom |
| `Ctrl+W` | Hide the window (Relay keeps running) |
| `Ctrl+Q` | Quit |

## Commands

Relay is one background process; these commands talk to it.

| Command | Action |
| --- | --- |
| `relay` | Open Relay, or bring it forward |
| `relay --background` | Load WhatsApp out of sight |
| `relay --toggle` | Show Relay, or hide it when it is in front |
| `relay --hide` | Hide the window |
| `relay --compose` | Show Relay and focus the message box |
| `relay --setup` | Make Relay the `whatsapp://` handler and add it to Omarchy's autostart |
| `relay whatsapp://send?phone=…` | Open that chat |
| `relay https://chat.whatsapp.com/<code>` | Join that group or community |

## Notifications

Omarchy's notification daemon decides what reaches the screen. **Do Not
Disturb** and a fullscreen window silence Relay's toasts and keep them in
history, exactly as they do for any other app; Relay does not duplicate that
switch. The tray's **Mute for 1 hour** is narrower: it stops only WhatsApp
message toasts, while downloads and the link/connection notices still arrive.

## Install

Relay is not packaged yet. Build it and install it for your user:

```sh
cmake -B build
cmake --install build --prefix ~/.local
```

It then appears in the app launcher as **Relay**. Run the install again after
a change to update the copy there.

Finish the desktop integration once:

```sh
relay --setup
```

That makes Relay the `whatsapp://` handler and adds its background start to
`~/.config/hypr/autostart.lua` if it isn't there. It only appends; it never
rewrites an existing config.

Closing the window leaves Relay running in the background. Launching it again
from the app launcher brings the same window back instantly; `Ctrl+Q` quits.

## Start with Omarchy

`relay --setup` adds this line to `~/.config/hypr/autostart.lua`:

```lua
o.launch_on_start("relay --background")
```

Optionally, bind the toggle and compose commands:

```lua
o.bind("SUPER + SHIFT + W", "Relay", "relay --toggle")
o.bind("SUPER + SHIFT + M", "Message in Relay", "relay --compose")
```

`--toggle` gives Relay the everyday scratchpad feel: one key shows it, the
same key hides it, and the page stays loaded in between.

## Hyprland

Relay can follow Omarchy's window opacity like the rest of the desktop. Add
the line from `share/hypr/relay.lua` (installed under
`~/.local/share/relay/relay.lua`) to `~/.config/hypr/hyprland.lua`:

```lua
o.transparent_window({ class = "^relay$" })
```

It then goes opaque or glassy with **Appearance > Windows > Window Opacity**.

## Opening WhatsApp links from a browser

A browser keeps `https://` links to itself, so a page's WhatsApp community or
chat button opens a tab rather than Relay. Relay already owns
`whatsapp://`; the small extension in
`~/.local/share/relay/browser-extension` turns those clicks into that scheme:

1. Open `brave://extensions` (or `chrome://extensions`).
2. Turn on **Developer mode**.
3. Choose **Load unpacked** and select `~/.local/share/relay/browser-extension`.

It rewrites only WhatsApp links (`chat.whatsapp.com`, `wa.me`,
`api.whatsapp.com/send`, and `web.whatsapp.com/accept`) on a plain left
click; other links, and Ctrl-click or middle-click, are untouched. It needs
`relay --setup` so the system knows Relay handles `whatsapp://`.

If you control the page, link to `whatsapp://chat?code=<code>` directly and
the extension is not needed.

Relay loads WhatsApp out of sight and can show desktop notifications with its
window closed. Open Relay from the launcher to bring the loaded page forward.
The Relay icon stays in the system tray while its window is hidden. Use its
menu to reopen Relay or quit and stop receiving notifications.
Keep WhatsApp linked and enable desktop notifications in WhatsApp Web's
settings. If you open Relay immediately after signing in, the initial sync may
still be in progress.

## Build and test

Everything needed is part of Omarchy except Qt WebEngine:

```sh
bin/build
bin/test
```

`bin/test` builds, checks the QML imports, loads the real window offscreen for
a moment, and runs the Qt tests. The tests themselves switch the web view off,
so they need no network, no Chromium, and no display; the short smoke load is
what catches a page component that no longer compiles.

## Where your data lives

- Login, cookies, and cache: `~/.local/share/relay`
- Settings (the first-run hint and the page zoom):
  `~/.config/relay/relay.conf`
- Downloads: `~/Downloads`

Nothing is sent anywhere except to WhatsApp itself.

## Limitations

- Relay is WhatsApp Web in a window, not a new client: your phone must stay
  linked, and message history stays on the phone.
- While the window is hidden, the Chromium page stays in memory (roughly
  300–400 MB) so that reopening and notifications are instant.
- Voice and video calls use the page's WebRTC, so they need a microphone and
  camera. Relay asks for those only for WhatsApp's own pages.
- Screen sharing depends on QtWebEngine listing sources. Version 6.140 lists
  none on Wayland even though the compositor's portal works, so Relay cannot
  start a share there; sharing from WhatsApp Web in a browser still works.
- WhatsApp can change the web page at any time. When it does, Relay may need an
  update.

# Oriel

[![Test](https://github.com/code-sharad/oriel/actions/workflows/test.yml/badge.svg?branch=main)](https://github.com/code-sharad/oriel/actions/workflows/test.yml)
[![Release](https://img.shields.io/github/v/release/code-sharad/oriel)](https://github.com/code-sharad/oriel/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

![Oriel showing the WhatsApp Web login screen](docs/oriel.png)

WhatsApp Web in a native window on Omarchy. Oriel is a small Qt Quick window
around what you already use in a browser: it keeps its own WhatsApp login,
turns messages into desktop notifications, and follows the desktop's theme
and language.

Oriel is not made by, or affiliated with, WhatsApp or Meta.

## What it does

- **Stays signed in.** The WhatsApp session is kept in a profile of its own,
  like a browser's, so the phone only has to scan the code once.
- **Stays ready.** Closing the window hides Oriel instead of quitting. The
  page, login, and connection stay warm, so the next launch from the app
  launcher is instant. Use `Ctrl+Q` when you really want to quit.
- **Native notifications.** A message shows up through the desktop's
  notification daemon with the sender's picture; clicking it brings Oriel
  forward and opens the conversation. The toast also offers **Mark read** and
  **Mute chat**.
- **Speaks up when it matters.** If WhatsApp loses its link to your phone, or
  cannot reach the network after several retries, a toast says so and opens
  Oriel.
- **A tray that knows the count.** Hovering the tray icon shows WhatsApp's
  unread count, and its menu opens Oriel, reloads the page, silences messages
  for an hour, or quits.
- **Screen sharing in calls.** Where the browser can list sources, the call's
  share button shows your screens and windows in Oriel. This QtWebEngine build
  lists none on Wayland, so Oriel says so instead of showing an empty picker.
- **Calls work.** Voice and video calls run in the page. Oriel switches on the
  browser feature WhatsApp's call check asks for, which Chromium leaves off
  for a page WhatsApp has not cross-origin isolated.
- **Downloads where they belong.** Files go to your Downloads folder, and a
  toast opens one or shows it in the file manager.
- **Links leave the window.** WhatsApp's own pages stay inside Oriel; anything
  else opens in your default browser. A `whatsapp://`, `wa.me`, or
  `chat.whatsapp.com` link from anywhere starts Oriel and opens that chat or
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
| `Ctrl+W` | Hide the window (Oriel keeps running) |
| `Ctrl+Q` | Quit |

## Commands

Oriel is one background process; these commands talk to it.

| Command | Action |
| --- | --- |
| `oriel` | Open Oriel, or bring it forward |
| `oriel --background` | Load WhatsApp out of sight |
| `oriel --toggle` | Show Oriel, or hide it when it is in front |
| `oriel --hide` | Hide the window |
| `oriel --compose` | Show Oriel and focus the message box |
| `oriel --setup` | Make Oriel the `whatsapp://` handler and add it to Omarchy's autostart |
| `oriel whatsapp://send?phone=…` | Open that chat |
| `oriel https://chat.whatsapp.com/<code>` | Join that group or community |

## Notifications

Omarchy's notification daemon decides what reaches the screen. **Do Not
Disturb** and a fullscreen window silence Oriel's toasts and keep them in
history, exactly as they do for any other app; Oriel does not duplicate that
switch. The tray's **Mute for 1 hour** is narrower: it stops only WhatsApp
message toasts, while downloads and the link/connection notices still arrive.

## Install

### Arch Linux and Omarchy

Oriel is an Arch package. The recipe is in [`packaging/arch`](packaging/arch).

From the AUR, once `oriel` is published there:

```sh
yay -S oriel
```

Once the recipe is in [Omarchy's package
repository](https://github.com/omacom/omarchy-pkgs), it installs like any other
package:

```sh
sudo pacman -S oriel
```

Until either is available, install the same recipe from here:

```sh
git clone https://github.com/code-sharad/oriel.git
cd oriel/packaging/arch
makepkg -si
```

Every [GitHub Release](https://github.com/code-sharad/oriel/releases) also
carries the x86_64 package and its checksum:

```sh
sudo pacman -U oriel-0.1.0-1-x86_64.pkg.tar.zst
```

Then finish the desktop integration once:

```sh
oriel --setup
```

Open Oriel and link WhatsApp from your phone.

Closing the window leaves Oriel running in the background. Launching it again
from the app launcher brings the same window back instantly; `Ctrl+Q` quits.

### From source

```sh
cmake -B build
cmake --install build --prefix ~/.local
```

Run the install again after a change to update the copy there.

## Upgrading from Relay

Oriel was renamed from Relay. On its first start it copies the old WhatsApp
login and settings from `~/.local/share/relay` and `~/.config/relay` when
Oriel has no profile yet; nothing is deleted. Quit Relay before launching
Oriel, then remove those old directories once the login works.

Two things move by hand: load the browser extension again from
`~/.local/share/oriel/browser-extension`, and change any Hyprland rule or
binding that names `relay` to `oriel` (`class = "^oriel$"`, `oriel --toggle`,
`oriel --compose`).

## Start with Omarchy

`oriel --setup` adds this line to `~/.config/hypr/autostart.lua`:

```lua
o.launch_on_start("oriel --background")
```

Optionally, bind the toggle and compose commands:

```lua
o.bind("SUPER + SHIFT + W", "Oriel", "oriel --toggle")
o.bind("SUPER + SHIFT + M", "Message in Oriel", "oriel --compose")
```

`--toggle` gives Oriel the everyday scratchpad feel: one key shows it, the
same key hides it, and the page stays loaded in between.

Oriel loads WhatsApp out of sight and can show desktop notifications with its
window closed. Open Oriel from the launcher to bring the loaded page forward.
The Oriel icon stays in the system tray while its window is hidden. Use its
menu to reopen Oriel or quit and stop receiving notifications.
Keep WhatsApp linked and enable desktop notifications in WhatsApp Web's
settings. If you open Oriel immediately after signing in, the initial sync may
still be in progress.

## Hyprland

Oriel can follow Omarchy's window opacity like the rest of the desktop. Add
the line from `share/hypr/oriel.lua` (installed under
`~/.local/share/oriel/oriel.lua`) to `~/.config/hypr/hyprland.lua`:

```lua
o.transparent_window({ class = "^oriel$" })
```

It then goes opaque or glassy with **Appearance > Windows > Window Opacity**.

## Opening WhatsApp links from a browser

A browser keeps `https://` links to itself, so a page's WhatsApp community or
chat button opens a tab rather than Oriel. Oriel already owns `whatsapp://`;
the small extension installed with Oriel turns those clicks into that scheme.
A system package puts it in `/usr/share/oriel/browser-extension`; a user
install puts it in `~/.local/share/oriel/browser-extension`.

1. Open `brave://extensions` (or `chrome://extensions`).
2. Turn on **Developer mode**.
3. Choose **Load unpacked** and select the extension path above.

It rewrites only WhatsApp links (`chat.whatsapp.com`, `wa.me`,
`api.whatsapp.com/send`, and `web.whatsapp.com/accept`) on a plain left
click; other links, and Ctrl-click or middle-click, are untouched. It needs
`oriel --setup` so the system knows Oriel handles `whatsapp://`.

If you control the page, link to `whatsapp://chat?code=<code>` directly and
the extension is not needed.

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

The Arch/AUR/Omarchy packaging lives in `packaging/`; `CONTRIBUTING.md` has
the release flow.

## Where your data lives

- Login, cookies, and cache: `~/.local/share/oriel`
- Settings (the first-run hint and the page zoom):
  `~/.config/oriel/oriel.conf`
- Downloads: `~/Downloads`

Nothing is sent anywhere except to WhatsApp itself.

## Limitations

- Oriel is WhatsApp Web in a window, not a new client: your phone must stay
  linked, and message history stays on the phone.
- While the window is hidden, the Chromium page stays in memory (roughly
  300–400 MB) so that reopening and notifications are instant.
- Voice and video calls use the page's WebRTC, so they need a microphone and
  camera. Oriel asks for those only for WhatsApp's own pages.
- Screen sharing depends on QtWebEngine listing sources. Version 6.140 lists
  none on Wayland even though the compositor's portal works, so Oriel cannot
  start a share there; sharing from WhatsApp Web in a browser still works.
- WhatsApp can change the web page at any time. When it does, Oriel may need an
  update.

## Contributing

Oriel is MIT-licensed and welcomes bug reports and pull requests. Read
[CONTRIBUTING.md](CONTRIBUTING.md), report security issues through
[SECURITY.md](SECURITY.md), and see [CHANGELOG.md](CHANGELOG.md) for releases.

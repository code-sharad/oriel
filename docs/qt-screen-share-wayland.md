# QWebEngineDesktopMediaRequest exposes no screen or window sources on Linux Wayland

**Component:** WebEngine
**Version:** Qt 6.12.1, qt6-webengine 6.140.0-2 (Chromium 140.0.7339.264)
**Platform:** Linux, Wayland (Hyprland); also XWayland
**Severity:** Major — screen sharing is impossible in QtWebEngine apps on this desktop.

## Summary

When a page calls `navigator.mediaDevices.getDisplayMedia()`, QtWebEngine emits
`desktopMediaRequested`. The request's `screensModel` and `windowsModel` should let the
application answer with a source. On Linux Wayland (and under XWayland), both models
report zero rows for the whole request, and selecting any row makes the page's promise
reject with `AbortError: Invalid state`. Under `QT_QPA_PLATFORM=offscreen` the same test
reports one screen and one window, so the models are not always empty.

The compositor portal works: xdg-desktop-portal-hyprland created a ScreenCast session and
logged "Sharing initialized" during the same request. The sources are simply never
exposed through QWebEngineDesktopMediaRequest.

## Environment

- Arch Linux / Omarchy, kernel 7.3.6-11-omarchy, Hyprland on Wayland.
- Qt 6.12.1; qt6-webengine 6.140.0-2 (Chromium 140.0.7339.264).
- xdg-desktop-portal-hyprland, ScreenCast interface version 6, AvailableSourceTypes 7.
- Tested with QT_QPA_PLATFORM=wayland (the session default is wayland;xcb), xcb
  (XWayland), and offscreen.

## Steps to reproduce

1. Build the program below and serve the HTML page beside it on
   `http://127.0.0.1:8000/`.
2. Run it on a Wayland session (and again with `QT_QPA_PLATFORM=xcb`).
3. Click "Share screen" in the page.
4. Observe `desktopMediaRequested`: print both models' row counts, then call
   `selectScreen(0)`.

### repro/main.cpp

```cpp
#include <QApplication>
#include <QWebEngineView>
#include <QWebEnginePage>
#include <QWebEngineDesktopMediaRequest>
#include <QDebug>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);

    QWebEngineView view;
    QWebEnginePage page(&view);
    view.setPage(&page);

    QObject::connect(&page, &QWebEnginePage::desktopMediaRequested,
                     [](const QWebEngineDesktopMediaRequest &request) {
        qInfo() << "screens" << request.screensModel()->rowCount()
                << "windows" << request.windowsModel()->rowCount();
        request.selectScreen(request.screensModel()->index(0, 0));
    });

    view.setUrl(QUrl("http://127.0.0.1:8000/"));
    view.show();
    return app.exec();
}
```

### repro/index.html

```html
<!doctype html>
<button id="share">Share screen</button>
<script>
document.getElementById('share').onclick = async () => {
  try {
    const stream = await navigator.mediaDevices.getDisplayMedia({ video: true });
    console.log('stream', stream.getVideoTracks().length);
  } catch (e) {
    console.log('error', e.name, e.message);
  }
};
</script>
```

## Observed

| QPA platform | screensModel | windowsModel | selectScreen(0) |
| --- | --- | --- | --- |
| wayland | 0 | 0 | AbortError: Invalid state |
| xcb (XWayland) | 0 | 0 | AbortError: Invalid state |
| offscreen | 1 | 1 | accepted (nothing to capture) |

The models were polled every 500 ms for over ten seconds; they never gained a row. A
valid `QModelIndex` for row 0, created through a `QAbstractListModel` subclass exposing
`createIndex()`, was also rejected, so this is not just the invalid-index path of an
empty model.

Application output:

```
DMREQ
POLL screens=0 windows=0
POLL screens=0 windows=0
...
SELECT SCREEN row 0 valid true model true
PAGE ERR AbortError Invalid state
```

Portal side, during the same request:

```
[screencopy] New session:
[screencopy]  | /org/freedesktop/portal/desktop/session/.../webrtc_session...
[screencopy] SelectSources:
[screencopy] option persist_mode to 1
[screencopy] SHAREDATA returned selection 0
[screencopy] Start:
[screencopy] Sharing initialized
[screencopy] Sent restore token ...
```

## Expected behaviour

On Wayland, the request's models should enumerate the available monitors (and windows
where the compositor permits), or the API should let the application complete the
request with a source the portal already offered. Selecting a row should start the
capture and let `getDisplayMedia()` resolve.

If source enumeration is intentionally unsupported on Wayland, the models should report
an error state and the API should offer a documented fallback. Today they look identical
to an empty list, and every selection fails.

## Notes

- `qt6-webengine 6.140.0-2` is the newest package in Arch's `extra` repository.
- The portal reports `AvailableSourceTypes = 7` (monitor, window, virtual).
- `QWebEngineDesktopMediaRequest` only accepts indices into Qt's own models; there is no
  way to pass a PipeWire node, stream id, or portal restore token, so applications
  cannot work around this.
- The offscreen backend enumerating 1 screen and 1 window suggests the model works in
  that backend and the real Wayland/X11 paths are where enumeration stops — for
  example, if source enumeration depends on grabbing a thumbnail that the compositor
  refuses.

## Workaround

Share the screen from the web app in a regular Chromium-based browser, where Chromium's
own portal picker is used. Inside a QtWebEngine app there is no application-side
workaround with this API.

# Contributing to Oriel

Thanks for helping. Oriel is a Qt Quick window around WhatsApp Web; the code is
small, and the tools are already in the repository.

## Development

On Arch/Omarchy, install `qt6-base`, `qt6-declarative`, `qt6-svg`,
`qt6-webengine`, `qt6-wayland`, and `cmake`.

```sh
bin/build   # configure and compile
bin/test    # build, lint QML, smoke-load the window, run the tests
```

`bin/test` is the gate: it fails on a missing QML import, on a `qrc:/`
component error, and on any failed test. The window test runs offscreen with
the web view switched off; the smoke load instantiates the real page component
for a moment.

### Where things live

- `src/WebPane.qml` — the Chromium view, notifications, permissions, screen share.
- `src/Main.qml` — the window, shortcuts, overlays, tray-adjacent UI.
- `src/backend.cpp` — settings, notifications, links, tray state, D-Bus.
- `src/app/` — the two small WebEngine bridges (notification icons, screen share).
- `src/setup.cpp` — `oriel --setup`.
- `src/migration.*` — the one-time Relay → Oriel data import.
- `tests/oriel_tests.cpp` — the Qt tests.

## Packaging

- Recipe: `packaging/arch/PKGBUILD` (AUR and Omarchy use the same file).
- Omarchy metadata and the PR steps: `packaging/omarchy/`.
- AUR publish steps: `packaging/aur/`.

For a packaging-only change, bump `pkgrel`. For a new upstream version, bump
`pkgver`, reset `pkgrel=1`, run `updpkgsums`, and regenerate `.SRCINFO`.

## Releases

1. Update `pkgver` in `packaging/arch/PKGBUILD` and the version in
   `src/main.cpp` if it changed.
2. Update `CHANGELOG.md`.
3. Tag and push:

   ```sh
   git tag -a v0.1.0 -m "Oriel 0.1.0"
   git push origin v0.1.0
   ```

4. `.github/workflows/release.yml` builds the Arch package from the tagged
   tarball, runs `updpkgsums`, and creates the GitHub Release with the package,
   checksums, `PKGBUILD`, `.SRCINFO`, and install script.
5. Copy the checksum from the release into `packaging/arch/PKGBUILD` on `main`
   and regenerate `.SRCINFO`; the workflow's artifacts already have it for the
   AUR.

## Pull requests

- Keep a change to one topic.
- Run `bin/test` and say what you tested.
- If behavior visible to users changes, update `README.md` and
  `CHANGELOG.md`.
- Packaging PRs to `omacom/omarchy-pkgs` should touch only `pkgbuilds/oriel/`.

## Reporting bugs

Use the bug-report template. Include `oriel --version`, your Omarchy/Arch
version, whether `oriel --setup` ran, and the output of:

```sh
QT_FORCE_STDERR_LOGGING=1 oriel
```

Please do not paste your WhatsApp session or QR code.

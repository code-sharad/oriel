# Omarchy package repository

Oriel's recipe for [omacom/omarchy-pkgs](https://github.com/omacom/omarchy-pkgs).
The PKGBUILD and install script are the same files as `../arch`; only the
metadata differs.

## Add it to omarchy-pkgs

1. Fork and clone `omacom/omarchy-pkgs`.
2. Create `pkgbuilds/oriel/` and copy in:
   - `packaging/arch/PKGBUILD`
   - `packaging/arch/oriel.install`
   - `packaging/omarchy/package.json` as `pkgbuilds/oriel/.omarchy/package.json`
3. Check the pinned release:

   ```sh
   cd pkgbuilds/oriel && updpkgsums
   python helpers/upstream-watch.py check pkgbuilds/oriel
   ```

   The watch should say the recipe is already current for the latest `v*`
   GitHub Release.
4. Build it locally:

   ```sh
   bin/build --package oriel
   ```

5. Open a PR against `master` with only `pkgbuilds/oriel/`. Say what Oriel is
   and how you tested it. The first build waits for a maintainer's
   `build-approved` label.

The package publishes to `edge` on merge and reaches `rc` and `stable` through
normal channel promotion. Oriel links against Qt 6, so the recipe declares
`rebuild_on` for its Qt packages. Version changes in those dependencies
trigger an Oriel rebuild.

# AUR

The AUR package is named `oriel`; the recipe is `../arch/PKGBUILD`. The
release workflow builds the tagged tarball, runs `updpkgsums`, and uploads the
resulting `PKGBUILD`, `.SRCINFO`, and package with each GitHub Release.

## Publish it

The AUR accepts pushes over SSH, so this needs your AUR account and a key on
it:

1. Create an account at <https://aur.archlinux.org/account/>.
2. Add an SSH public key under **My Account → SSH Public Key**.
3. Clone the (empty) package repository and copy the recipe:

   ```sh
   git clone ssh://aur@aur.archlinux.org/oriel.git
   cp packaging/arch/PKGBUILD packaging/arch/.SRCINFO packaging/arch/oriel.install oriel/
   cd oriel
   ```

4. Regenerate the checksum metadata for the current release:

   ```sh
   updpkgsums
   makepkg --printsrcinfo > .SRCINFO
   ```

5. Commit and push:

   ```sh
   git add PKGBUILD .SRCINFO oriel.install
   git commit -m "oriel 0.1.0-1"
   git push
   ```

## Update it

For a new version, update `pkgver`, reset `pkgrel=1`, run `updpkgsums`, then
regenerate `.SRCINFO` and push.

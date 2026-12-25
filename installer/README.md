# nfscarbon-nx installer page

Makes the Nintendo Switch package of nfscarbon-nx from the player's own Xbox 360 copy of Need for Speed: Carbon
(a disc image or the extracted disc), entirely in the browser: the game files are never uploaded.

1. Identifies the edition by the SHA-1 of `default.xex` (`editions.json`, the same table as the README).
2. Downloads the release zip of that edition from this site, checks its SHA-256 (`release/manifest.json`) and
   takes `nfscarbon.nro` and `nfscarbon.toml` out of it.
3. Adds the shader pack of the release, when it has one (`nfscarbon-shaders.zip`, copied as it is into the game
   folder).
4. Copies the game files into `game_root/` (full package), or leaves them out (update).
5. Streams the zip to disk through the service worker, so a package of several GB never has to fit in memory.

## Deployment

`.github/workflows/installer-pages.yml` publishes this folder on GitHub Pages. The release files are not stored in
the repository: each deployment downloads them from a release of this repository, writes `release/manifest.json`
with their SHA-256 (`tools/make_manifest.mjs`) and publishes the page with them. It runs when a release is
published, and by hand from the Actions tab; not on a push, so a page made for the next release does not go out with the
files of the last one. Settings > Pages > Source must be
"GitHub Actions".

A new edition needs its line in `editions.json` and its zip in the release (`tools/package_release.sh`).

## Testing locally

Put release zips in `installer/release/`, run `node installer/tools/make_manifest.mjs test`, then serve the folder
(`python3 -m http.server -d installer`) and open it in Chrome, Edge or Firefox.

## Credits

The download path (service worker, streaming zip writer) and the disc image reader come from
[nfsmw-nx-installer](https://github.com/StevensND/nfsmw-nx-installer) by StevensND, under GPL-3.0; see `NOTICES.md`.

# GitHub updater bootstrap v1.0.0

1. Build this project with `build_cia.bat` and install the resulting CIA manually once.
2. Open `[INFO]` in the file browser (or press SELECT).
3. Press A to check GitHub Releases.
4. If `version.json` has a larger `version_code`, the CIA is downloaded to
   `sdmc:/cias/midiplayer_update.cia.part`.
5. Size and SHA-256 are verified before it is renamed to
   `sdmc:/cias/midiplayer_update.cia`.
6. Install that CIA with FBI. Press B while downloading to cancel safely.

Repository: `yukkurikasutera3/3ds-midi-player`
Manifest: `releases/latest/download/version.json`

This bootstrap reports version code 10000. Publish a test update as 1.0.1
(version code 10001) after installing this build.

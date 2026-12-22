3DS MIDI Player - GitHub Update Publisher
==========================================

1. Put publish_update.bat in the same folder as:
   - Makefile
   - build_cia_windows_path_fixed.bat (preferred), or build_cia.bat

2. One-time setup:
   winget install --id GitHub.cli

3. Reopen Command Prompt and log in once:
   gh auth login

   Select:
   - GitHub.com
   - HTTPS
   - Login with a web browser

4. Double-click publish_update.bat.

5. Enter a new version such as:
   1.0.1

The BAT automatically:
- Builds midiplayer.cia
- Calculates its byte size and SHA-256
- Generates release_upload\version.json as UTF-8 without BOM
- Creates the GitHub Release
- Uploads midiplayer.cia and version.json
- Marks the release as latest

Repository:
https://github.com/yukkurikasutera3/3ds-midi-player-updates

Do not reuse a version number. Use 1.0.1, then 1.0.2, and so on.

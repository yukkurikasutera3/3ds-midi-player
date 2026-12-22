# 3DSX + CIA dual build

## Output formats

- `build.bat`: development 3DSX build
- `build_cia.bat`: builds both `midiplayer.3dsx` and `midiplayer.cia`
- `build_release.bat`: builds both formats and collects them in `release/` with SHA-256 checksums

Pass `clean` to any BAT for a clean build, for example:

```bat
build_cia.bat clean
build_release.bat clean
```

## CIA tools

The CIA target requires these commands in the devkitPro/MSYS2 PATH:

- `makerom`
- `bannertool`

The normal 3DSX build does not require either tool.

## Fixed title identity

- Product code: `CTR-P-MIDP`
- Unique ID: `0xF4D49`
- Installed title ID: `000400000F4D4900`

Do not change the Unique ID after installing or distributing the CIA. Future CIAs must use the same ID so they update the existing installation instead of appearing as a separate application.

## Old 3DS compatibility

The RSF deliberately uses:

- Legacy memory mode
- 268 MHz CPU declaration
- L2 cache disabled
- Core 2 access disabled

The program still uses its existing O3DS-compatible runtime code and graphics.

## Files and settings

MIDI, WAV exports and settings continue to use their existing `sdmc:/` paths, so the 3DSX and CIA editions can share them.

## Installation

Install `midiplayer.cia` with a CFW-compatible title installer. The CIA is intended for modded systems. Keep the 3DSX build as the development and recovery edition.

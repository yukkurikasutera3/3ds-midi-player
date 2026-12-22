3DS MIDI Player - libcurl updater fix
=====================================

Why this exists
---------------
The Old 3DS HTTPC service returns D8A0A03C for both GitHub Releases and
raw.githubusercontent.com on the tested console. This version does not use
HTTPC. It uses the devkitPro 3ds-curl + 3ds-mbedtls port instead.

First-time build steps
----------------------
1. Run install_network_deps.bat once.
   It installs: 3ds-curl, 3ds-mbedtls, 3ds-zlib
2. Run build_cia.bat.
3. Install the generated v1.0.0 CIA with FBI.
4. Open INFO and press A.
5. The already-published v1.0.2 manifest should be detected.

No source/header editing is required.

Expected error messages
-----------------------
MANIFEST CURL ERROR: number  = libcurl/TLS/network failure
MANIFEST HTTP: number        = server returned a non-200 response
INVALID version.json         = downloaded JSON is missing a required field
CIA CURL ERROR: number       = CIA transfer failure
CIA VERIFY ERROR: number     = size/SHA-256/file finalization failure

Security note
-------------
Certificate verification is disabled because a current CA bundle is not
included in the 3DS portlibs build. Use a trusted network. SHA-256 detects
transfer corruption, but because the hash comes from the same channel it does
not by itself authenticate the server.

# Agent instructions

Before inspecting or changing this project, read `wilibsp/AGENTS.md` completely
through EOF. That file is the authoritative FreeWili 2 BSP and app contract.
It is intentionally long: if your reader truncates output, continue from the
last line in additional chunks until you reach EOF. Do not act after reading
only its first chunk.

After that contract is loaded, read this repository's README and any additional
instructions below.

## This app

- One source file, `src/main.c`, one CMake target, `lgremote`, built against
  the BSP pinned at `wilibsp/` (add `wilibsp/bsp` only, never the wilibsp root).
- LG TVs take NEC frames at address `0x04`; the command table is the `LG_*`
  enum at the top of `src/main.c`. Keys are data (`rkey_t` tables per page).
- The on-board receiver decodes the board's own transmissions and logs them
  as `rx:` lines over RTT; use that, not the `tx:` line, as evidence a frame
  left the LED. Record hardware runs in
  `docs/hardware-verification.md`.
- Install to the SD card with `tools/install_app.py` (it wraps `fw
  install-app`, which on macOS fails with "Permission denied: '/Volumes/NO
  NAME/apps'" because it writes before the card is mounted). Pass `--port`
  for MAIN's serial port (the "FW2 ... FreeWili" device), as pyfwfinder may
  find nothing, and `--folder ir` to install under `/apps/ir/`.
- Bump `VERSION` in `CMakeLists.txt` for every release and attach the
  validated `build/lgremote.uf2` to the GitHub release.

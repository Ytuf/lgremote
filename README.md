# lgremote

An LG TV and Roku infrared remote for the [FreeWili 2](https://freewili.com).
LG keys go out of the on-board IR LED as standard NEC frames (address `0x04`,
38 kHz), the codes LG TVs use; holding volume, channel or an arrow sends NEC
repeat frames every 108 ms, as a real remote does. Roku keys go out as
extended NEC frames (address `0xC7EA`), the codes Roku players and Roku TVs
use; holding a Roku key resends the whole frame every 108 ms.

![REMOTE page](docs/remotes.png) ![MAIN page](docs/main.png) ![MORE page](docs/more.png) ![LOCK page](docs/lock.png) ![Roku page](docs/roku.png)

## Choosing a remote

Every remote's first page is **REMOTE**, a tile for each remote the app
knows. Reach it the same way from anywhere:

- **hold PAGE for 2 s**, from any page, or
- step onto it with short PAGE presses; it comes after LOCK.

Tap a tile, or move with the nav pad and press OK. The remote opens on its
MAIN page. CANCEL goes back to the current remote's MAIN page. On REMOTE the
coloured buttons and HOME send nothing.

The title bar names the remote in use. The app starts as the LG remote, and
the choice is not saved, so each launch starts on LG.

## Install

Download `lgremote.uf2` from the latest
[release](https://github.com/Ytuf/lgremote/releases) and copy it to `/apps/`
on the FreeWili 2's SD card, then launch it from the device. It is a RAM app:
it never touches the stock firmware in flash.

## Controls (LG)

Bottom row (each label sits directly above its front-panel button; touching a
label does the same, except on the LOCK page): grey **POWER**, yellow **MUTE**, green **VOL-**, blue
**VOL+**, red **INPUT**.

| Front panel | TV key |
|---|---|
| nav pad | arrows (repeat while held) |
| OK, nav centre | OK |
| CANCEL | BACK |
| HOME (short press) | HOME |
| PAGE (short press) | next page: REMOTE, MAIN, MORE, LOCK, back to REMOTE |
| hold PAGE 2 s | REMOTE (choose a remote) |
| hold HOME 5 s | leave the app |
| hold PAGE 5 s | About (version and this repository) |

Touch page **MAIN**: BACK, HOME, SETUP and EXIT around the arrows and OK;
VOL and CH rockers; INFO, Q.MENU, and MORE. Touch page **MORE**: number pad
with LIST and GUIDE; REW, PLAY, FF, PAUSE, STOP, BACK; the red, green,
yellow and blue keys; MAIN and LOCK.

Page **LOCK** is for when pets walk on the remote: it has no touch keys at
all, the bottom row included. A touch stamps a paw print where it landed and
adds to a "paws blocked" count, but sends nothing and does not wake a dimmed
screen. The front-panel buttons all still work; press PAGE to leave.

## Controls (Roku)

Bottom row: grey **POWER**, yellow **MUTE**, green **VOL-**, blue **VOL+**,
red **PLAY** (play/pause). The nav pad, OK, CANCEL (BACK) and a short HOME
press send the Roku's own keys. PAGE steps through REMOTE, the Roku page and LOCK.

Touch page: BACK, HOME, REPLAY and `*` (options) around the arrows and OK; a
VOL rocker; REW, PLAY/PAUSE and FF; LOCK.

## Both remotes

The title bar shows the last key sent, and its square lights red while a
frame is on the air. Point the board's IR LED at the TV.

The battery gauge beside it shows the charge, estimated from the cell
voltage: green while charging, yellow at 20% and below, red at 10% and below.
The number reads high while charging and dips under heavy load, as any
voltage-based gauge does.

After 30 seconds with no touch or button press the screen dims to save
power. Any touch or button brings it back to full brightness and still does
what it normally does, so the first press is never lost.

## Build

The FreeWili 2 BSP is pinned as a submodule at `wilibsp/`. Prerequisites are
those of the BSP: Pico SDK 2.3.0 and its ARM toolchain (`~/.pico-sdk`),
CMake, Ninja and Python 3.

    git clone --recursive https://github.com/Ytuf/lgremote.git
    cd lgremote
    cmake --preset target -DPICO_SDK_PATH=$HOME/.pico-sdk/sdk/2.3.0 \
          -DPICO_TOOLCHAIN_PATH=$HOME/.pico-sdk/toolchain/14_2_Rel1
    cmake --build --preset target          # -> build/lgremote.uf2

Install over the SD card with the BSP's tool, or run it from SRAM over the
debug probe:

    python wilibsp/tools/fw.py install-app build/lgremote.uf2
    openocd -s <pico-sdk openocd>/scripts -f wilibsp/tools/openocd/freewili2.cfg \
            -c "set ELF build/lgremote.elf" -f wilibsp/tools/openocd/ramrun.tcl
    python wilibsp/tools/fw.py rtt         # "tx: VOL+ cmd 0x02", then
                                           # "rx: NEC A:0x04 C:0x02"

The board's own IR receiver hears its LED, so every frame that actually left
is logged a second time as it decodes. A frame from any other remote pointed
at the board is logged the same way.

## Status

Works on an LG TV. The Roku remote's frames are verified on the board's own
receiver but have not yet been tried on a Roku. On-board verification (every
key path, repeats, About) is recorded in
[docs/hardware-verification.md](docs/hardware-verification.md).
The less common keys (GUIDE, LIST, Q.MENU, the media keys) use LG's published
codes, which can vary between TV models.

## License

MIT; see [LICENSE](LICENSE). The pinned BSP carries its own license.

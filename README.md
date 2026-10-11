# lgremote

An LG TV infrared remote for the [FreeWili 2](https://freewili.com). Keys go
out of the on-board IR LED as standard NEC frames (address `0x04`, 38 kHz),
the codes LG TVs use. Holding volume, channel or an arrow sends NEC repeat
frames every 108 ms, as a real remote does.

![MAIN page](docs/main.png) ![MORE page](docs/more.png)

## Install

Download `lgremote.uf2` from the latest
[release](https://github.com/Ytuf/lgremote/releases) and copy it to `/apps/`
on the FreeWili 2's SD card, then launch it from the device. It is a RAM app:
it never touches the stock firmware in flash.

## Controls

Bottom row (each label sits directly above its front-panel button; touching a
label does the same): grey **POWER**, yellow **MUTE**, green **VOL-**, blue
**VOL+**, red **INPUT**.

| Front panel | TV key |
|---|---|
| nav pad | arrows (repeat while held) |
| OK, nav centre | OK |
| CANCEL | BACK |
| HOME (short press) | HOME |
| PAGE (short press) | flips the touch page |
| hold HOME 5 s | leave the app |
| hold PAGE 5 s | About (version and this repository) |

Touch page **MAIN**: BACK, HOME, SETUP and EXIT around the arrows and OK;
VOL and CH rockers; INFO, Q.MENU, and MORE. Touch page **MORE**: number pad
with LIST and GUIDE; REW, PLAY, FF, PAUSE, STOP, BACK; the red, green,
yellow and blue keys; MAIN.

The title bar shows the last key sent, and its square lights red while a
frame is on the air. Point the board's IR LED at the TV.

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

Works on an LG TV. On-board verification (every key path, repeats, About) is
recorded in [docs/hardware-verification.md](docs/hardware-verification.md).
The less common keys (GUIDE, LIST, Q.MENU, the media keys) use LG's published
codes, which can vary between TV models.

## License

MIT; see [LICENSE](LICENSE). The pinned BSP carries its own license.

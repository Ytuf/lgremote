# Hardware verification

## 2026-10-11, v001

FreeWili 2 with the stock MAIN and DISPLAY firmware; this app run from SRAM
over the debug probe, inputs injected with the BSP's agentio harness while
`fw rtt` logged. The app's own IR receiver decodes the board's LED, so each
`tx:` line below is backed by an `rx:` line showing the frame on the air.

Every key below was sent and decoded as `NEC A:0x04` with the command shown:

| Path | Keys (command) |
|---|---|
| Front-panel bar | POWER (0x08), MUTE (0x09), VOL- (0x03), VOL+ (0x02), INPUT (0x0B) |
| Nav pad, OK, CANCEL, short HOME | UP (0x40), DOWN (0x41), RIGHT (0x06), OK (0x44), BACK (0x28), HOME (0x7C) |
| MAIN touch | BACK, OK, VOL+ (0x02), CH- (0x01), INFO (0xAA), SETUP (0x43), DOWN |
| MORE touch | 2 (0x12), 0 (0x10), RED (0x72), REW (0x8F) |

- Holding RIGHT for 0.8 s sent one frame and 10 NEC repeats; all 10 decoded.
  A 1.2 s hold of the blue button sent VOL+ and 13 repeats.
- A short PAGE press and the MORE / MAIN touch keys flip pages.
- Holding PAGE 5 s shows About (`docs/about.png`): name, VERSION 001 and the
  repository link. Releasing it redraws the page.
- The owner used it on an LG TV the same day.

Screenshots: `docs/main.png`, `docs/more.png`, `docs/about.png`.

Not exercised on the board: CH+, EXIT, Q.MENU, LIST, GUIDE, PLAY, FF, PAUSE,
STOP, the green, yellow and blue keys, the remaining digits, and leaving the
app with a 5 s HOME hold.

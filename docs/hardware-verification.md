# Hardware verification

## 2026-11-27, v002: Roku remote

App run from SRAM over the debug probe, inputs injected with agentio while
`fw rtt` logged. Every Roku `tx:` line was followed by an `rx:` line from the
board's own receiver, decoded as `NECext A:0xC7EA` with the command and its
complement:

| Path | Keys (command) |
|---|---|
| Front-panel bar | POWER (0x17), MUTE (0x20), VOL- (0x10), VOL+ (0x0F), PLAY (0x4C) |
| Nav pad, OK, CANCEL, short HOME | UP (0x19), RIGHT (0x2D), OK (0x2A), BACK (0x66), HOME (0x03) |
| Roku touch | REPLAY (0x78), `*` (0x61), REW (0x34), FF (0x55), VOL+ |

- REMOTE picker (`docs/remotes.png`): short PAGE presses from LG MAIN stepped
  MORE, LOCK, REMOTE, MAIN. Holding PAGE 3 s on MORE, and again on the Roku
  LOCK page, logged `ui: PAGE held, remote picker` and opened REMOTE; the
  release did not also step the page.
- On REMOTE, nav right then OK logged `ui: remote ROKU` and drew the Roku
  MAIN page (`docs/roku.png`); yellow then sent Roku MUTE (`rx: NECext
  A:0xC7EA C:0xDF20`). HOME and blue there sent nothing, and CANCEL returned to
  the Roku MAIN page. Tapping the LG TV tile logged `ui: remote LG TV`, and
  blue then sent LG VOL+ (`rx: NEC A:0x04 C:0x02`).
- The Roku LOCK page reads "Roku Remote".
- Holding RIGHT for 0.8 s, and the blue button for 0.8 s, each sent one frame
  and 8 full-frame repeats; all 9 decoded as full frames.

Not verified: any key on a real Roku device, LEFT, DOWN, the Roku
touch arrows and the touch PLAY/PAUSE key. The Roku codes are the commonly
published ones for Roku remotes.

## 2026-10-20, v002: battery gauge, idle dimming, LOCK page

Same setup as v001: app run from SRAM over the debug probe, the board on USB
power, inputs injected with agentio while `fw rtt` logged.

- The title bar draws the gauge and `100%` in green (screenshots of both
  pages); RTT logged `batt: 4204 mV avg 4204 mV, 100%, charging`.
- With no input the log showed `ui: idle, backlight dimmed` 30 s after
  start. A touch on an empty spot (280,150) logged `ui: backlight full` and
  sent nothing; 30 s later it dimmed again.
- A short PAGE press while dimmed logged `ui: backlight full` then
  `ui: page MORE`: the press both woke the screen and flipped the page.
- LOCK page (`docs/lock.png`): two short PAGE presses reach it from MAIN,
  and the LOCK touch key on MORE opens it. Six injected taps, two of them on
  the POWER and INPUT labels, each logged `ui: paw at x,y, n blocked` and drew
  a paw; none produced a `tx:` line. The green button then sent VOL- (`rx:
  NEC A:0x04 C:0x03`), and PAGE returned to MAIN.
- On a dimmed LOCK page 17 taps stamped paws without a `ui: backlight full`.
  The 17th wiped the 16 shown and redrew the page; the count carried on. Two
  real panel touches arrived during that run and were blocked the same way.

Backlight PWM, judged by eye (a screenshot reads the frame buffer, not the
backlight): a sweep of GPIO 25 settings showed 25 kHz at 6% duty fully dark,
while 25 kHz at 20% and 40%, and 5 kHz, 1 kHz and 200 Hz at both 6% and 20%,
were all lit and readable, with no flicker or whine. The app dims to 6% at
1 kHz.

Not verified: running on battery, so the discharging colours and the
voltage-to-percent curve below 100% are untested.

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

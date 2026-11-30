/* lgremote — an LG TV and Roku infrared remote on the FreeWili 2.
 *
 * LG TVs take standard NEC frames (8-bit address 0x04, 8-bit command, both
 * complement-checked) on a 38 kHz carrier, sent here from the on-board IR LED.
 * A held key sends the NEC repeat frame every 108 ms, like a real remote, for
 * the keys where holding means something (volume, channel, the arrows).
 *
 * Roku players and Roku TVs take extended NEC: a 16-bit address 0xC7EA and an
 * 8-bit command with its complement. A held Roku key resends the whole frame
 * every 108 ms, which a Roku reads as repeated presses.
 *
 * Page 0 of every remote is REMOTE, the picker: one tile per entry in
 * remotes[], so a new remote appears there without any other UI change. PAGE
 * steps onto it like any page, and holding PAGE for PICK_HOLD_MS jumps to it
 * from anywhere. Tap a tile, or move with the nav pad and press OK; the remote
 * opens on its MAIN page, and CANCEL returns to the current one's MAIN. The
 * title bar names the remote in use. Each remote has its own pages, bottom
 * row and front-panel mapping.
 *
 * The LG remote has three pages sharing one bottom row:
 *   MAIN   BACK / arrows / HOME, OK, SETTINGS, EXIT; VOL and CH rockers;
 *          INFO, Q.MENU, and MORE (to the second page)
 *   MORE   number pad with LIST and GUIDE; REW PLAY FF, PAUSE STOP BACK;
 *          the four LG colour keys; MAIN (back to the first page) and LOCK
 *   LOCK   pet-proof: no touch keys at all, the bar included. A touch only
 *          stamps a paw print where it landed and counts it; it sends
 *          nothing and does not wake a dimmed screen. The front-panel
 *          buttons still work, and PAGE leaves.
 * The Roku remote has two: ROKU (BACK / arrows / HOME, OK, REPLAY, *; VOL
 * rocker; REW, PLAY/PAUSE, FF) and the same LOCK. Its bottom row is POWER,
 * MUTE, VOL-, VOL+ and PLAY.
 *
 * Front panel: the bottom row labels the five buttons, each label directly
 * above its button: grey POWER, yellow MUTE, green VOL-, blue VOL+, red INPUT
 * on LG, PLAY on Roku (touching a label does the same, except on LOCK). The nav pad is the arrows, OK and the nav
 * centre are OK, CANCEL is BACK. A short HOME press is the TV's HOME and a
 * short PAGE press steps to the next page; holding HOME 5 s leaves the app and
 * holding PAGE 5 s shows About.
 *
 * The title bar shows the battery: a gauge and a percentage estimated from
 * the cell voltage in the charger telemetry, green while charging. After
 * IDLE_DIM_MS with no touch or button the backlight dims (it is PWM-driven
 * here, not the BSP's on/off GPIO); any touch or button brings it back, and
 * still does what it would have done.
 *
 * Every transmitted key is logged over RTT ("tx: VOL+ cmd 0x02", then the
 * repeat count on release). The on-board receiver hears the board's own LED,
 * so each frame that actually left is logged again as it decodes ("rx: NEC
 * A:0x04 C:0x02", "rx: NEC repeat"); a frame from any other remote shows up
 * the same way. */
#include "fw2.h"
#include "platform/diag.h"
#include "pico/stdlib.h"
#include "input/uartkbd.h"
#include "agentio/agentio.h"
#include "hardware/clocks.h"
#include "hardware/pwm.h"
#include <stdio.h>
#include <string.h>

#define LG_NEC_ADDR      0x04
#define ROKU_NEC_ADDR    0xC7EAu  /* extended NEC, low byte first on the air */
#define IR_CARRIER_HZ    38000
#define NEC_PERIOD_MS    108    /* frame start to frame start, repeats included */
#define TOUCH_PERIOD_MS  20     /* each poll is an I2C transaction; 50 Hz is plenty */
#define FLASH_MS         150    /* minimum key highlight after a press */
#define SHORT_PRESS_MS   1000   /* HOME/PAGE releases shorter than this act */
#define PICK_HOLD_MS     2000   /* holding PAGE this long opens the picker; the
                                 * BSP's About follows at 5 s */
#define BTN_FRESH_MS     1100   /* a held front-panel button must stay this fresh */
#define BATT_PERIOD_MS   1000   /* charger telemetry sample rate */
#define IDLE_DIM_MS      30000  /* no touch or button this long dims the backlight */
#define BL_PWM_HZ        1000   /* the backlight stays dark at 25 kHz 6%; 5 kHz and
                                 * below light, without flicker or whine */
#define BL_PWM_TOP       999
#define BL_DIM_LEVEL     60     /* of BL_PWM_TOP + 1: 6% */

/* RGB565, byte-swapped to the panel's wire order. */
#define BE(c)     ((uint16_t)((((c) >> 8) & 0xFFu) | (((c) & 0xFFu) << 8)))
#define C_BG      BE(0x0000)
#define C_WHITE   BE(0xFFFF)
#define C_GREY    BE(0x8410)
#define C_DGREY   BE(0x4208)
#define C_KEY     BE(0x2945)
#define C_KEY_ALT BE(0x3186)
#define C_ACCENT  BE(0xA006)    /* LG magenta-red */
#define C_TITLE   BE(0x18C3)
#define C_TX      BE(0xF800)
#define C_RED     BE(0xD000)
#define C_GREEN   BE(0x0560)
#define C_YELLOW  BE(0xFE60)
#define C_BLUE    BE(0x001F)
#define C_CHG     BE(0x07E0)
/* The five front-panel buttons, in the colours the stock firmware's menu bar
 * uses for them (AGENTS.md, "The five front-panel buttons"). */
#define C_KEY_GREY   BE(0xD69A)
#define C_KEY_YELLOW BE(0xFF06)
#define C_KEY_GREEN  BE(0x1200)
#define C_KEY_BLUE   BE(0x00F8)
#define C_KEY_RED    BE(0x8007)

/* LG command codes (NEC address 0x04). */
enum {
    LG_CH_UP = 0x00, LG_CH_DOWN = 0x01, LG_VOL_UP = 0x02, LG_VOL_DOWN = 0x03,
    LG_RIGHT = 0x06, LG_LEFT = 0x07, LG_POWER = 0x08, LG_MUTE = 0x09,
    LG_INPUT = 0x0B, LG_NUM0 = 0x10, LG_BACK = 0x28, LG_UP = 0x40,
    LG_DOWN = 0x41, LG_SETTINGS = 0x43, LG_OK = 0x44, LG_QMENU = 0x45,
    LG_LIST = 0x53, LG_EXIT = 0x5B, LG_BLUE = 0x61, LG_YELLOW = 0x63,
    LG_GREEN = 0x71, LG_RED = 0x72, LG_HOME = 0x7C, LG_FF = 0x8E,
    LG_REW = 0x8F, LG_INFO = 0xAA, LG_GUIDE = 0xAB, LG_PLAY = 0xB0,
    LG_STOP = 0xB1, LG_PAUSE = 0xBA,
};

/* Roku command codes (extended NEC address 0xC7EA; the 8-bit command goes
 * out with its complement). */
enum {
    RK_HOME = 0x03, RK_VOL_UP = 0x0F, RK_VOL_DOWN = 0x10, RK_POWER = 0x17,
    RK_UP = 0x19, RK_LEFT = 0x1E, RK_MUTE = 0x20, RK_OK = 0x2A, RK_RIGHT = 0x2D,
    RK_DOWN = 0x33, RK_REW = 0x34, RK_PLAY = 0x4C, RK_FF = 0x55,
    RK_OPTIONS = 0x61, RK_BACK = 0x66, RK_REPLAY = 0x78,
};

/* ── keys ──────────────────────────────────────────────────────────────── */
enum { G_NONE, G_UP, G_DOWN, G_LEFT, G_RIGHT };
/* A K_PAGE key's code is the page it opens; a K_REMOTE key's, the remote.
 *
 * Adding a remote: its command codes, a 5-key bottom row, its page(s) with a
 * PG_ id and a page_tbl[] entry, and one remotes[] entry. The picker and the
 * title bar pick it up from remotes[]. */
enum { K_REPEAT = 1, K_PAGE = 2, K_REMOTE = 4 };
enum { PG_MAIN, PG_MORE, PG_LOCK, PG_ROKU, PG_PICK, PG_COUNT };
enum { RM_LG, RM_ROKU, RM_COUNT };
typedef struct {
    const char* label;
    uint8_t     code, flags, glyph;
    uint16_t    bg, fg;
    int16_t     x, y, w, h;
} rkey_t;

#define KEY(lbl, c, fl, gl, bg, fg, x, y, w, h) { lbl, c, fl, gl, bg, fg, x, y, w, h }

/* The bottom row: fixed fifths of the width, one box over each button. */
#define BAR_Y     276
#define BAR_H     40
#define BAR_W     ((ST7796_W - 12) / 5)   /* 93 */
#define BAR_X(i)  ((i) * (BAR_W + 3))     /* 96 pitch */
static const rkey_t lg_bar[5] = {
    KEY("POWER", LG_POWER,    0,        G_NONE, C_KEY_GREY,   C_BG,    BAR_X(0), BAR_Y, BAR_W, BAR_H),
    KEY("MUTE",  LG_MUTE,     0,        G_NONE, C_KEY_YELLOW, C_BG,    BAR_X(1), BAR_Y, BAR_W, BAR_H),
    KEY("VOL-",  LG_VOL_DOWN, K_REPEAT, G_NONE, C_KEY_GREEN,  C_WHITE, BAR_X(2), BAR_Y, BAR_W, BAR_H),
    KEY("VOL+",  LG_VOL_UP,   K_REPEAT, G_NONE, C_KEY_BLUE,   C_WHITE, BAR_X(3), BAR_Y, BAR_W, BAR_H),
    KEY("INPUT", LG_INPUT,    0,        G_NONE, C_KEY_RED,    C_WHITE, BAR_X(4), BAR_Y, BAR_W, BAR_H),
};
static const rkey_t roku_bar[5] = {
    KEY("POWER", RK_POWER,    0,        G_NONE, C_KEY_GREY,   C_BG,    BAR_X(0), BAR_Y, BAR_W, BAR_H),
    KEY("MUTE",  RK_MUTE,     0,        G_NONE, C_KEY_YELLOW, C_BG,    BAR_X(1), BAR_Y, BAR_W, BAR_H),
    KEY("VOL-",  RK_VOL_DOWN, K_REPEAT, G_NONE, C_KEY_GREEN,  C_WHITE, BAR_X(2), BAR_Y, BAR_W, BAR_H),
    KEY("VOL+",  RK_VOL_UP,   K_REPEAT, G_NONE, C_KEY_BLUE,   C_WHITE, BAR_X(3), BAR_Y, BAR_W, BAR_H),
    KEY("PLAY",  RK_PLAY,     0,        G_NONE, C_KEY_RED,    C_WHITE, BAR_X(4), BAR_Y, BAR_W, BAR_H),
};

/* MAIN: a 3x3 navigation block on the left, VOL/CH rockers and a utility
 * column on the right. */
#define NAV_X(c)  (8 + (c) * 76)
#define NAV_Y(r)  (32 + (r) * 78)
#define NAV_S     72
#define VOL_X     248
#define CH_X      316
#define ROCK_W    64
#define UTIL_X    384
#define UTIL_W    88
static const rkey_t main_keys[] = {
    KEY("BACK",     LG_BACK,     0,        G_NONE,  C_KEY_ALT, C_WHITE, NAV_X(0), NAV_Y(0), NAV_S, NAV_S),
    KEY("",         LG_UP,       K_REPEAT, G_UP,    C_KEY,     C_WHITE, NAV_X(1), NAV_Y(0), NAV_S, NAV_S),
    KEY("HOME",     LG_HOME,     0,        G_NONE,  C_KEY_ALT, C_WHITE, NAV_X(2), NAV_Y(0), NAV_S, NAV_S),
    KEY("",         LG_LEFT,     K_REPEAT, G_LEFT,  C_KEY,     C_WHITE, NAV_X(0), NAV_Y(1), NAV_S, NAV_S),
    KEY("OK",       LG_OK,       0,        G_NONE,  C_ACCENT,  C_WHITE, NAV_X(1), NAV_Y(1), NAV_S, NAV_S),
    KEY("",         LG_RIGHT,    K_REPEAT, G_RIGHT, C_KEY,     C_WHITE, NAV_X(2), NAV_Y(1), NAV_S, NAV_S),
    KEY("SETUP",    LG_SETTINGS, 0,        G_NONE,  C_KEY_ALT, C_WHITE, NAV_X(0), NAV_Y(2), NAV_S, NAV_S),
    KEY("",         LG_DOWN,     K_REPEAT, G_DOWN,  C_KEY,     C_WHITE, NAV_X(1), NAV_Y(2), NAV_S, NAV_S),
    KEY("EXIT",     LG_EXIT,     0,        G_NONE,  C_KEY_ALT, C_WHITE, NAV_X(2), NAV_Y(2), NAV_S, NAV_S),
    KEY("+",        LG_VOL_UP,   K_REPEAT, G_NONE,  C_KEY,     C_WHITE, VOL_X, NAV_Y(0), ROCK_W, NAV_S),
    KEY("-",        LG_VOL_DOWN, K_REPEAT, G_NONE,  C_KEY,     C_WHITE, VOL_X, NAV_Y(2), ROCK_W, NAV_S),
    KEY("+",        LG_CH_UP,    K_REPEAT, G_NONE,  C_KEY,     C_WHITE, CH_X,  NAV_Y(0), ROCK_W, NAV_S),
    KEY("-",        LG_CH_DOWN,  K_REPEAT, G_NONE,  C_KEY,     C_WHITE, CH_X,  NAV_Y(2), ROCK_W, NAV_S),
    KEY("INFO",     LG_INFO,     0,        G_NONE,  C_KEY_ALT, C_WHITE, UTIL_X, NAV_Y(0), UTIL_W, NAV_S),
    KEY("Q.MENU",   LG_QMENU,    0,        G_NONE,  C_KEY_ALT, C_WHITE, UTIL_X, NAV_Y(1), UTIL_W, NAV_S),
    KEY("MORE",     PG_MORE,     K_PAGE,   G_NONE,  C_DGREY,   C_WHITE, UTIL_X, NAV_Y(2), UTIL_W, NAV_S),
};

/* MORE: a number pad on the left, media and colour keys on the right. */
#define PAD_X(c)  (8 + (c) * 76)
#define PAD_Y(r)  (32 + (r) * 60)
#define PAD_W     72
#define PAD_H     56
#define MED_X(c)  (248 + (c) * 76)
#define CLR_X(c)  (248 + (c) * 57)
#define CLR_W     53
static const rkey_t more_keys[] = {
    KEY("1",     LG_NUM0 + 1, 0, G_NONE, C_KEY,     C_WHITE, PAD_X(0), PAD_Y(0), PAD_W, PAD_H),
    KEY("2",     LG_NUM0 + 2, 0, G_NONE, C_KEY,     C_WHITE, PAD_X(1), PAD_Y(0), PAD_W, PAD_H),
    KEY("3",     LG_NUM0 + 3, 0, G_NONE, C_KEY,     C_WHITE, PAD_X(2), PAD_Y(0), PAD_W, PAD_H),
    KEY("4",     LG_NUM0 + 4, 0, G_NONE, C_KEY,     C_WHITE, PAD_X(0), PAD_Y(1), PAD_W, PAD_H),
    KEY("5",     LG_NUM0 + 5, 0, G_NONE, C_KEY,     C_WHITE, PAD_X(1), PAD_Y(1), PAD_W, PAD_H),
    KEY("6",     LG_NUM0 + 6, 0, G_NONE, C_KEY,     C_WHITE, PAD_X(2), PAD_Y(1), PAD_W, PAD_H),
    KEY("7",     LG_NUM0 + 7, 0, G_NONE, C_KEY,     C_WHITE, PAD_X(0), PAD_Y(2), PAD_W, PAD_H),
    KEY("8",     LG_NUM0 + 8, 0, G_NONE, C_KEY,     C_WHITE, PAD_X(1), PAD_Y(2), PAD_W, PAD_H),
    KEY("9",     LG_NUM0 + 9, 0, G_NONE, C_KEY,     C_WHITE, PAD_X(2), PAD_Y(2), PAD_W, PAD_H),
    KEY("LIST",  LG_LIST,     0, G_NONE, C_KEY_ALT, C_WHITE, PAD_X(0), PAD_Y(3), PAD_W, PAD_H),
    KEY("0",     LG_NUM0,     0, G_NONE, C_KEY,     C_WHITE, PAD_X(1), PAD_Y(3), PAD_W, PAD_H),
    KEY("GUIDE", LG_GUIDE,    0, G_NONE, C_KEY_ALT, C_WHITE, PAD_X(2), PAD_Y(3), PAD_W, PAD_H),
    KEY("<<",    LG_REW,      0, G_NONE, C_KEY,     C_WHITE, MED_X(0), PAD_Y(0), PAD_W, PAD_H),
    KEY("PLAY",  LG_PLAY,     0, G_NONE, C_KEY,     C_WHITE, MED_X(1), PAD_Y(0), PAD_W, PAD_H),
    KEY(">>",    LG_FF,       0, G_NONE, C_KEY,     C_WHITE, MED_X(2), PAD_Y(0), PAD_W, PAD_H),
    KEY("PAUSE", LG_PAUSE,    0, G_NONE, C_KEY,     C_WHITE, MED_X(0), PAD_Y(1), PAD_W, PAD_H),
    KEY("STOP",  LG_STOP,     0, G_NONE, C_KEY,     C_WHITE, MED_X(1), PAD_Y(1), PAD_W, PAD_H),
    KEY("BACK",  LG_BACK,     0, G_NONE, C_KEY_ALT, C_WHITE, MED_X(2), PAD_Y(1), PAD_W, PAD_H),
    KEY("",      LG_RED,      0, G_NONE, C_RED,     C_WHITE, CLR_X(0), PAD_Y(2), CLR_W, PAD_H),
    KEY("",      LG_GREEN,    0, G_NONE, C_GREEN,   C_WHITE, CLR_X(1), PAD_Y(2), CLR_W, PAD_H),
    KEY("",      LG_YELLOW,   0, G_NONE, C_YELLOW,  C_BG,    CLR_X(2), PAD_Y(2), CLR_W, PAD_H),
    KEY("",      LG_BLUE,     0, G_NONE, C_BLUE,    C_WHITE, CLR_X(3), PAD_Y(2), CLR_W, PAD_H),
    KEY("MAIN",  PG_MAIN,     K_PAGE, G_NONE, C_DGREY, C_WHITE, MED_X(0), PAD_Y(3), 148, PAD_H),
    KEY("LOCK",  PG_LOCK,     K_PAGE, G_NONE, C_DGREY, C_WHITE, MED_X(2), PAD_Y(3), PAD_W, PAD_H),
};

/* ROKU: the same 3x3 navigation block, a VOL rocker, the media column where
 * LG has CH, and LOCK where LG has MORE. */
static const rkey_t roku_keys[] = {
    KEY("BACK",   RK_BACK,     0,        G_NONE,  C_KEY_ALT, C_WHITE, NAV_X(0), NAV_Y(0), NAV_S, NAV_S),
    KEY("",       RK_UP,       K_REPEAT, G_UP,    C_KEY,     C_WHITE, NAV_X(1), NAV_Y(0), NAV_S, NAV_S),
    KEY("HOME",   RK_HOME,     0,        G_NONE,  C_KEY_ALT, C_WHITE, NAV_X(2), NAV_Y(0), NAV_S, NAV_S),
    KEY("",       RK_LEFT,     K_REPEAT, G_LEFT,  C_KEY,     C_WHITE, NAV_X(0), NAV_Y(1), NAV_S, NAV_S),
    KEY("OK",     RK_OK,       0,        G_NONE,  C_ACCENT,  C_WHITE, NAV_X(1), NAV_Y(1), NAV_S, NAV_S),
    KEY("",       RK_RIGHT,    K_REPEAT, G_RIGHT, C_KEY,     C_WHITE, NAV_X(2), NAV_Y(1), NAV_S, NAV_S),
    KEY("REPLAY", RK_REPLAY,   0,        G_NONE,  C_KEY_ALT, C_WHITE, NAV_X(0), NAV_Y(2), NAV_S, NAV_S),
    KEY("",       RK_DOWN,     K_REPEAT, G_DOWN,  C_KEY,     C_WHITE, NAV_X(1), NAV_Y(2), NAV_S, NAV_S),
    KEY("*",      RK_OPTIONS,  0,        G_NONE,  C_KEY_ALT, C_WHITE, NAV_X(2), NAV_Y(2), NAV_S, NAV_S),
    KEY("+",      RK_VOL_UP,   K_REPEAT, G_NONE,  C_KEY,     C_WHITE, VOL_X, NAV_Y(0), ROCK_W, NAV_S),
    KEY("-",      RK_VOL_DOWN, K_REPEAT, G_NONE,  C_KEY,     C_WHITE, VOL_X, NAV_Y(2), ROCK_W, NAV_S),
    KEY("<<",     RK_REW,      0,        G_NONE,  C_KEY,     C_WHITE, CH_X,  NAV_Y(0), ROCK_W, NAV_S),
    KEY(">||",    RK_PLAY,     0,        G_NONE,  C_KEY,     C_WHITE, CH_X,  NAV_Y(1), ROCK_W, NAV_S),
    KEY(">>",     RK_FF,       0,        G_NONE,  C_KEY,     C_WHITE, CH_X,  NAV_Y(2), ROCK_W, NAV_S),
    KEY("LOCK",   PG_LOCK,     K_PAGE,   G_NONE,  C_DGREY,   C_WHITE, UTIL_X, NAV_Y(2), UTIL_W, NAV_S),
};

/* What the front-panel nav cluster and HOME send on each remote. */
typedef struct { uint8_t ok, up, down, left, right, back, home; } nav_codes_t;

typedef struct {
    const char*   title;        /* title bar */
    const char*   lock_title;   /* LOCK page headline */
    ir_protocol_t proto;
    uint32_t      addr;
    bool          full_repeat;  /* a held key resends the frame, not NEC repeats */
    const rkey_t* bar;
    nav_codes_t   nav;
    int           pages[4], npages;   /* pages[0] is PG_PICK, pages[1] MAIN */
} remote_t;

static const remote_t remotes[RM_COUNT] = {
    [RM_LG]   = { "LG TV", "LG Remote", IR_PROTO_NEC, LG_NEC_ADDR, false, lg_bar,
                  { LG_OK, LG_UP, LG_DOWN, LG_LEFT, LG_RIGHT, LG_BACK, LG_HOME },
                  { PG_PICK, PG_MAIN, PG_MORE, PG_LOCK }, 4 },
    [RM_ROKU] = { "ROKU", "Roku Remote", IR_PROTO_NECEXT, ROKU_NEC_ADDR, true, roku_bar,
                  { RK_OK, RK_UP, RK_DOWN, RK_LEFT, RK_RIGHT, RK_BACK, RK_HOME },
                  { PG_PICK, PG_ROKU, PG_LOCK }, 3 },
};
static int remote;   /* RM_* */
#define RM (&remotes[remote])
#define bar_keys (RM->bar)

/* Names for the RTT log and the title-bar status, where a key's label is
 * a glyph or a bare "+". */
static const rkey_t* page_keys(int p, size_t* n);

static const char* code_name(uint8_t code) {
    static char num[8];
    if (remote == RM_ROKU) {
        switch (code) {
        case RK_VOL_UP:   return "VOL+";
        case RK_VOL_DOWN: return "VOL-";
        case RK_UP:       return "UP";
        case RK_DOWN:     return "DOWN";
        case RK_LEFT:     return "LEFT";
        case RK_RIGHT:    return "RIGHT";
        case RK_REW:      return "REW";
        case RK_FF:       return "FF";
        case RK_PLAY:     return "PLAY";
        case RK_OPTIONS:  return "OPTIONS";
        default:          break;
        }
    } else switch (code) {
    case LG_CH_UP:    return "CH+";
    case LG_CH_DOWN:  return "CH-";
    case LG_VOL_UP:   return "VOL+";
    case LG_VOL_DOWN: return "VOL-";
    case LG_UP:       return "UP";
    case LG_DOWN:     return "DOWN";
    case LG_LEFT:     return "LEFT";
    case LG_RIGHT:    return "RIGHT";
    case LG_RED:      return "RED";
    case LG_GREEN:    return "GREEN";
    case LG_YELLOW:   return "YELLOW";
    case LG_BLUE:     return "BLUE";
    case LG_REW:      return "REW";
    case LG_FF:       return "FF";
    default:          break;
    }
    if (remote == RM_LG && code >= LG_NUM0 && code <= LG_NUM0 + 9) {
        snprintf(num, sizeof num, "%u", (unsigned)(code - LG_NUM0));
        return num;
    }
    for (int i = 0; i < 5; i++) if (bar_keys[i].code == code) return bar_keys[i].label;
    for (int p = 0; p < RM->npages; p++) {
        size_t n;
        const rkey_t* keys = page_keys(RM->pages[p], &n);
        for (size_t i = 0; i < n; i++)
            if (!(keys[i].flags & (K_PAGE | K_REMOTE)) && keys[i].code == code) return keys[i].label;
    }
    return "?";
}

/* ── drawing ───────────────────────────────────────────────────────────── */
static int page;   /* PG_* */
static int pick_focus;  /* the highlighted tile, for the nav pad */

/* REMOTE picker: a tile per remote, two columns, built from remotes[]. */
#define PICK_W  228
#define PICK_H  64
#define PICK_X(i) (8 + ((i) % 2) * (PICK_W + 8))
#define PICK_Y(i) (40 + ((i) / 2) * (PICK_H + 8))
static rkey_t pick_keys[RM_COUNT];

static void pick_build(void) {
    for (int i = 0; i < RM_COUNT; i++)
        pick_keys[i] = (rkey_t)KEY(remotes[i].title, i, K_REMOTE, G_NONE,
                                   i == remote ? C_ACCENT : C_KEY, C_WHITE,
                                   PICK_X(i), PICK_Y(i), PICK_W, PICK_H);
}

#define COUNT(a) (sizeof (a) / sizeof (a)[0])
static const struct { const char* name; const rkey_t* keys; size_t n; } page_tbl[PG_COUNT] = {
    [PG_MAIN] = { "MAIN",   main_keys, COUNT(main_keys) },
    [PG_MORE] = { "MORE",   more_keys, COUNT(more_keys) },
    [PG_LOCK] = { "LOCK",   NULL,      0 },
    [PG_ROKU] = { "MAIN",   roku_keys, COUNT(roku_keys) },
    [PG_PICK] = { "REMOTE", pick_keys, RM_COUNT },
};

static const rkey_t* page_keys(int p, size_t* n) {
    *n = page_tbl[p].n;
    return page_tbl[p].keys;
}

static void draw_glyph(const rkey_t* k) {
    const int h = 14, cx = k->x + k->w / 2, cy = k->y + k->h / 2;
    for (int i = 0; i < h; i++) {
        switch (k->glyph) {
        case G_UP:    st7796_fill_rect(cx - i, cy - h / 2 + i, 2 * i + 1, 1, k->fg); break;
        case G_DOWN:  st7796_fill_rect(cx - i, cy + h / 2 - i, 2 * i + 1, 1, k->fg); break;
        case G_LEFT:  st7796_fill_rect(cx - h / 2 + i, cy - i, 1, 2 * i + 1, k->fg); break;
        case G_RIGHT: st7796_fill_rect(cx + h / 2 - i, cy - i, 1, 2 * i + 1, k->fg); break;
        default:      break;
        }
    }
}

static void key_draw(const rkey_t* k, int lit) {
    int len = (int)strlen(k->label), scale = len == 1 ? 3 : 2;
    st7796_fill_rect(k->x, k->y, k->w, k->h, k->bg);
    if (k->glyph) {
        draw_glyph(k);
    } else if (len) {
        if (len * 6 * scale > k->w - 6) scale = 1;
        st7796_draw_text(k->x + (k->w - len * 6 * scale + scale) / 2, k->y + (k->h - 7 * scale) / 2,
                         scale, k->fg, k->bg, k->label);
    }
    if (lit) {   /* in the label colour, which contrasts with every key */
        st7796_fill_rect(k->x, k->y, k->w, 3, k->fg);
        st7796_fill_rect(k->x, k->y + k->h - 3, k->w, 3, k->fg);
        st7796_fill_rect(k->x, k->y, 3, k->h, k->fg);
        st7796_fill_rect(k->x + k->w - 3, k->y, 3, k->h, k->fg);
    }
}

static char status_text[32];

static void status_draw(int tx) {
    char padded[16];
    snprintf(padded, sizeof padded, "%-9.9s", status_text);
    st7796_fill_rect(452, 7, 14, 14, tx ? C_TX : C_DGREY);
    st7796_draw_text(232, 7, 2, C_WHITE, C_TITLE, padded);
}

/* Battery gauge between the status text and the TX square. */
#define BAT_X  352
#define BAT_Y  8
#define BAT_W  22
#define BAT_H  12
static struct {
    uint32_t mv_x8;     /* cell voltage, averaged over ~8 samples, x8 */
    int      pct;       /* shown percentage, -1 before the first reading */
    bool     charging;
} batt = { 0, -1, false };

static void batt_draw(void) {
    char text[8];
    uint16_t c = batt.pct < 0 ? C_GREY : batt.charging ? C_CHG
               : batt.pct <= 10 ? C_TX : batt.pct <= 20 ? C_YELLOW : C_WHITE;
    st7796_fill_rect(BAT_X, BAT_Y, BAT_W, BAT_H, C_GREY);
    st7796_fill_rect(BAT_X + 1, BAT_Y + 1, BAT_W - 2, BAT_H - 2, C_TITLE);
    st7796_fill_rect(BAT_X + BAT_W, BAT_Y + 3, 2, BAT_H - 6, C_GREY);
    if (batt.pct > 0)
        st7796_fill_rect(BAT_X + 2, BAT_Y + 2, 1 + (BAT_W - 5) * batt.pct / 100, BAT_H - 4, c);
    if (batt.pct < 0) snprintf(text, sizeof text, " --%%");
    else              snprintf(text, sizeof text, "%3d%%", batt.pct);
    st7796_draw_text(BAT_X + BAT_W + 6, 7, 2, c, C_TITLE, text);
}

/* ── LOCK: a big paw, and a small one wherever a pet touches ───────────── */
static int isqrt(int v) {
    int r = 0;
    while ((r + 1) * (r + 1) <= v) r++;
    return r;
}

static void fill_ellipse(int cx, int cy, int rx, int ry, uint16_t c) {
    for (int dy = -ry; dy <= ry; dy++) {
        int dx = isqrt((ry * ry - dy * dy) * rx * rx / (ry * ry));
        st7796_fill_rect(cx - dx, cy + dy, 2 * dx + 1, 1, c);
    }
}

/* Spans r*1.45 above cy and r*1.2 below it. */
static void paw_draw(int cx, int cy, int r, uint16_t c) {
    const int toe = r * 38 / 100;
    fill_ellipse(cx, cy + r * 4 / 10, r, r * 8 / 10, c);
    fill_ellipse(cx - r * 95 / 100, cy - r * 35 / 100, toe, toe * 5 / 4, c);
    fill_ellipse(cx + r * 95 / 100, cy - r * 35 / 100, toe, toe * 5 / 4, c);
    fill_ellipse(cx - r * 38 / 100, cy - r * 105 / 100 + toe / 2, toe, toe * 5 / 4, c);
    fill_ellipse(cx + r * 38 / 100, cy - r * 105 / 100 + toe / 2, toe, toe * 5 / 4, c);
}

#define LOCK_TEXT(y, sc, c, t) st7796_draw_text((ST7796_W - (int)strlen(t) * 6 * (sc) + (sc)) / 2, y, sc, c, C_BG, t)
#define PAW_R      9
#define PAWS_SHOWN 16      /* stamps on screen before it is wiped clean */
static uint32_t paws;      /* touches blocked since launch */
static int      paws_shown;

static void paws_count_draw(void) {
    char t[32];
    snprintf(t, sizeof t, "  %u paw%s blocked  ", (unsigned)paws, paws == 1 ? "" : "s");
    LOCK_TEXT(250, 1, C_GREY, t);
}

static void lock_draw(void) {
    paw_draw(ST7796_W / 2, 98, 30, C_ACCENT);
    LOCK_TEXT(152, 4, C_WHITE, RM->lock_title);
    LOCK_TEXT(196, 2, C_GREY, "Touch is off. Buttons work.");
    LOCK_TEXT(220, 2, C_GREY, "PAGE unlocks.");
    paws_count_draw();
    paws_shown = 0;
}

static void paw_stamp(uint16_t x, uint16_t y) {
    static const uint16_t tints[] = { BE(0x8C51), BE(0xB596), BE(0x6B4D), BE(0xA514) };
    int cx = x < 14 ? 14 : x > ST7796_W - 14 ? ST7796_W - 14 : x;
    int cy = y < 29 + 15 ? 29 + 15 : y > 269 - 12 ? 269 - 12 : y;
    paws++;
    if (++paws_shown > PAWS_SHOWN) {
        st7796_fill_rect(0, 29, ST7796_W, 270 - 29, C_BG);
        lock_draw();
        paws_shown = 1;
    }
    paw_draw(cx, cy, PAW_R, tints[paws % 4]);
    paws_count_draw();
    DIAG("ui: paw at %u,%u, %u blocked\n", (unsigned)x, (unsigned)y, (unsigned)paws);
}

/* Where the shown page sits in the current remote's PAGE cycle. */
static int page_index(void) {
    for (int i = 0; i < RM->npages; i++) if (RM->pages[i] == page) return i;
    return 0;
}

static void screen_draw(void) {
    size_t n;
    char of[8];
    const rkey_t* keys = page_keys(page, &n);
    const int px = 12 + (int)strlen(RM->title) * 12 + 12;
    st7796_fill_screen(C_BG);
    st7796_fill_rect(0, 0, ST7796_W, 28, C_TITLE);
    st7796_fill_rect(0, 0, 4, 28, C_ACCENT);
    st7796_draw_text(12, 7, 2, C_WHITE, C_TITLE, RM->title);
    st7796_draw_text(px, 7, 2, C_GREY, C_TITLE, page_tbl[page].name);
    snprintf(of, sizeof of, "%d/%d", page_index() + 1, RM->npages);
    st7796_draw_text(px + (int)strlen(page_tbl[page].name) * 12 + 4, 11, 1, C_GREY, C_TITLE, of);
    status_draw(0);
    batt_draw();
    if (page == PG_LOCK) lock_draw();
    if (page == PG_MAIN || page == PG_ROKU)   /* rocker captions between their + and - keys */
        st7796_draw_text(VOL_X + (ROCK_W - 36) / 2, NAV_Y(1) + 28, 2, C_GREY, C_BG, "VOL");
    if (page == PG_MAIN)
        st7796_draw_text(CH_X + (ROCK_W - 24) / 2, NAV_Y(1) + 28, 2, C_GREY, C_BG, "CH");
    for (size_t i = 0; i < n; i++) key_draw(&keys[i], page == PG_PICK && (int)i == pick_focus);
    if (page == PG_PICK) {   /* the front-panel row does nothing here: no bar */
        LOCK_TEXT(266, 2, C_GREY, "Tap a remote, or nav pad + OK.");
        LOCK_TEXT(290, 2, C_GREY, "Hold PAGE 2 s to come back here.");
        return;
    }
    st7796_fill_rect(0, 270, ST7796_W, 1, C_DGREY);
    for (int i = 0; i < 5; i++) key_draw(&bar_keys[i], 0);
}

/* ── transmit ──────────────────────────────────────────────────────────── */
/* NEC needs the full 108 ms period between frame starts, and ir_tx_busy()
 * goes false while the last mark still plays, so the next send waits for
 * the period instead. A key pressed inside it waits in a one-slot queue. */
static struct {
    uint32_t ready_at;         /* earliest next frame start */
    int      pending;          /* -1, or a code waiting for ready_at */
    int      held;             /* code repeating while its key is held, or -1 */
    int      held_btn;         /* the front-panel button holding it, or -1 for touch */
    uint32_t repeats;
    uint32_t sent, refused;
    uint32_t tx_lit_until;
} tx = { 0, -1, -1, -1, 0, 0, 0, 0 };

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static bool tx_frame(uint8_t code, bool repeat, uint32_t now) {
    static uint32_t durs[IR_MAX_TIMINGS];
    /* Extended NEC carries the command's complement itself. */
    uint32_t cmd = RM->proto == IR_PROTO_NECEXT ? code | (uint32_t)(uint8_t)~code << 8 : code;
    const ir_message_t msg = { RM->proto, RM->addr, cmd, repeat && !RM->full_repeat };
    uint32_t n = ir_encode(&msg, durs, IR_MAX_TIMINGS);
    if (!n || !ir_tx_send(durs, n, IR_CARRIER_HZ)) {
        tx.refused++;
        return false;
    }
    tx.ready_at = now + NEC_PERIOD_MS;
    tx.tx_lit_until = now + NEC_PERIOD_MS;
    return true;
}

static void tx_first(uint8_t code, uint32_t now) {
    if (!tx_frame(code, false, now)) return;
    tx.sent++;
    snprintf(status_text, sizeof status_text, "%s", code_name(code));
    status_draw(1);
    DIAG("tx: %s cmd 0x%02x\n", code_name(code), (unsigned)code);
}

static void tx_release(void) {
    if (tx.held >= 0 && tx.repeats)
        DIAG("tx: %s released after %u repeats\n", code_name((uint8_t)tx.held), (unsigned)tx.repeats);
    tx.held = -1;
    tx.held_btn = -1;
}

/* A new key always wins: it ends any repeat and replaces a queued key. */
static void key_send(uint8_t code, bool repeat, int btn, uint32_t now) {
    tx_release();
    if (repeat) {
        tx.held = code;
        tx.held_btn = btn;
        tx.repeats = 0;
    }
    if ((int32_t)(now - tx.ready_at) >= 0 && !ir_tx_busy()) {
        tx.pending = -1;
        tx_first(code, now);
    } else {
        tx.pending = code;
    }
}

static void tx_task(uint32_t now) {
    if (tx.held_btn >= 0 && !uartkbd_button_down_fresh((uartkbd_btn_t)tx.held_btn, BTN_FRESH_MS))
        tx_release();   /* the release edge was lost; never repeat forever */
    if ((int32_t)(now - tx.ready_at) >= 0 && !ir_tx_busy()) {
        if (tx.pending >= 0) {
            uint8_t code = (uint8_t)tx.pending;
            tx.pending = -1;
            tx_first(code, now);
        } else if (tx.held >= 0 && tx_frame((uint8_t)tx.held, true, now)) {
            tx.repeats++;
        }
    }
    if (tx.tx_lit_until && (int32_t)(now - tx.tx_lit_until) >= 0) {
        tx.tx_lit_until = 0;
        status_draw(0);
    }
}

/* What the on-board receiver decodes: our own frames, or another remote's. */
static void rx_poll(void) {
    static ir_frame_t frame;
    ir_message_t msg;
    if (!ir_capture_poll(&frame)) return;
    if (!ir_decode(frame.durs, frame.count, &msg))
        DIAG("rx: %u edges, not decoded\n", (unsigned)frame.count);
    else if (msg.repeat)
        DIAG("rx: %s repeat\n", ir_protocol_name(msg.protocol));
    else
        DIAG("rx: %s A:0x%02x C:0x%02x\n", ir_protocol_name(msg.protocol),
             (unsigned)msg.address, (unsigned)msg.command);
}

/* ── battery and backlight ─────────────────────────────────────────────── */
/* Single-cell Li-ion resting voltage to charge, interpolated. The reading is
 * the charger's cell voltage, so it sags under load and rises while charging;
 * the average and a 2 % dead band keep the number from flickering. */
static int batt_percent(uint32_t mv) {
    static const uint16_t curve[][2] = {
        { 4180, 100 }, { 4100, 92 }, { 4000, 82 }, { 3900, 70 }, { 3800, 55 },
        { 3750, 45 },  { 3700, 35 }, { 3650, 22 }, { 3600, 12 }, { 3500, 5 },
        { 3300, 0 },
    };
    if (mv >= curve[0][0]) return 100;
    for (size_t i = 1; i < sizeof curve / sizeof curve[0]; i++)
        if (mv >= curve[i][0])
            return curve[i][1] + (int)((mv - curve[i][0]) * (uint32_t)(curve[i - 1][1] - curve[i][1])
                                       / (uint32_t)(curve[i - 1][0] - curve[i][0]));
    return 0;
}

static void batt_task(uint32_t now) {
    static uint32_t next;
    uartkbd_charger_t chg;
    if ((int32_t)(now - next) < 0) return;
    next = now + BATT_PERIOD_MS;
    if (!uartkbd_charger(&chg)) return;
    batt.mv_x8 = batt.mv_x8 ? batt.mv_x8 - batt.mv_x8 / 8 + chg.vbatt_mv : chg.vbatt_mv * 8u;
    int pct = batt_percent(batt.mv_x8 / 8);
    bool charging = chg.charge_status == UARTKBD_CHG_PRECHARGE || chg.charge_status == UARTKBD_CHG_FASTCHARGE;
    if (charging == batt.charging && batt.pct >= 0 && pct > batt.pct - 2 && pct < batt.pct + 2) return;
    batt.pct = pct;
    batt.charging = charging;
    batt_draw();
    DIAG("batt: %u mV avg %u mV, %d%%%s\n", (unsigned)chg.vbatt_mv, (unsigned)(batt.mv_x8 / 8), pct,
         charging ? ", charging" : "");
}

/* The BSP drives the backlight as an on/off GPIO; PWM on the same pin dims it. */
static uint32_t last_input;
static bool     dimmed;

static void backlight_init(void) {
    uint slice = pwm_gpio_to_slice_num(PIN_LCD_BL);
    pwm_set_clkdiv(slice, (float)clock_get_hz(clk_sys) / (BL_PWM_HZ * (BL_PWM_TOP + 1)));
    pwm_set_wrap(slice, BL_PWM_TOP);
    pwm_set_gpio_level(PIN_LCD_BL, BL_PWM_TOP + 1);   /* full on */
    pwm_set_enabled(slice, true);
    gpio_set_function(PIN_LCD_BL, GPIO_FUNC_PWM);
}

static void backlight_dim(bool dim) {
    if (dim == dimmed) return;
    dimmed = dim;
    pwm_set_gpio_level(PIN_LCD_BL, dim ? BL_DIM_LEVEL : BL_PWM_TOP + 1);
    DIAG("ui: %s\n", dim ? "idle, backlight dimmed" : "backlight full");
}

/* Every touch and button press counts, and still does what it does. */
static void input_seen(uint32_t now) {
    last_input = now;
    backlight_dim(false);
}

static void idle_task(uint32_t now) {
    if (!dimmed && (uint32_t)(now - last_input) >= IDLE_DIM_MS) backlight_dim(true);
}

/* ── input ─────────────────────────────────────────────────────────────── */
static const rkey_t* lit_key;
static uint32_t     lit_until;
static bool         lit_holding;

static void key_light(const rkey_t* k, uint32_t now) {
    if (lit_key && lit_key != k) key_draw(lit_key, 0);
    lit_key = k;
    lit_until = now + FLASH_MS;
    lit_holding = true;
    key_draw(k, 1);
}

static void page_set(int p) {
    tx_release();
    tx.pending = -1;
    lit_key = NULL;
    page = p;
    if (p == PG_PICK) {
        pick_focus = remote;
        pick_build();
    }
    screen_draw();
    DIAG("ui: page %s\n", page_tbl[page].name);
}

static void key_press(const rkey_t* k, int btn, uint32_t now) {
    if (k->flags & K_REMOTE) {
        if (k->code != remote) {
            remote = k->code;
            DIAG("ui: remote %s\n", RM->title);
        }
        page_set(RM->pages[1]);
        return;
    }
    if (k->flags & K_PAGE) {
        page_set(k->code);
        return;
    }
    key_light(k, now);
    key_send(k->code, (k->flags & K_REPEAT) != 0, btn, now);
}

static const rkey_t* key_hit(uint16_t x, uint16_t y) {
    size_t n;
    const rkey_t* keys = page_keys(page, &n);
    for (int i = 0; i < 5 && page != PG_PICK; i++) {   /* 4 px of slack above and below the bar */
        const rkey_t* k = &bar_keys[i];
        if (x >= k->x && x < k->x + k->w && y + 4 >= k->y && y < k->y + k->h + 4) return k;
    }
    for (size_t i = 0; i < n; i++) {
        const rkey_t* k = &keys[i];
        if (x >= k->x && x < k->x + k->w && y >= k->y && y < k->y + k->h) return k;
    }
    return NULL;
}

static void touch_poll(uint32_t now) {
    static int was_down;
    uint16_t x, y;
    int down = ft6336_poll(&x, &y);
    if (page == PG_LOCK) {   /* a sleeping cat is not input: no keys, no wake */
        if (down && !was_down) paw_stamp(x, y);
        was_down = down;
        return;
    }
    if (down) input_seen(now);   /* a long hold is not idle */
    if (down && !was_down) {
        const rkey_t* k = key_hit(x, y);
        if (k) key_press(k, -1, now);
    } else if (!down && was_down) {
        if (tx.held_btn < 0) tx_release();
        lit_holding = false;
    }
    was_down = down;
}

/* Front-panel buttons that act on press; the nav pad repeats while held. */
static const rkey_t* button_key(uartkbd_btn_t b) {
    static rkey_t nav[] = {
        KEY("OK",    0, 0,        G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("UP",    0, K_REPEAT, G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("DOWN",  0, K_REPEAT, G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("LEFT",  0, K_REPEAT, G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("RIGHT", 0, K_REPEAT, G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("BACK",  0, 0,        G_NONE, 0, 0, 0, 0, 0, 0),
    };
    const nav_codes_t* c = &RM->nav;
    nav[0].code = c->ok;   nav[1].code = c->up;    nav[2].code = c->down;
    nav[3].code = c->left; nav[4].code = c->right; nav[5].code = c->back;
    switch (b) {
    case UARTKBD_BTN_GREY: case UARTKBD_BTN_YELLOW: case UARTKBD_BTN_GREEN:
    case UARTKBD_BTN_BLUE: case UARTKBD_BTN_RED:
        return &bar_keys[b - UARTKBD_BTN_GREY];
    case UARTKBD_BTN_OK:
    case UARTKBD_BTN_NAV_CENTER: return &nav[0];
    case UARTKBD_BTN_NAV_UP:     return &nav[1];
    case UARTKBD_BTN_NAV_DOWN:   return &nav[2];
    case UARTKBD_BTN_NAV_LEFT:   return &nav[3];
    case UARTKBD_BTN_NAV_RIGHT:  return &nav[4];
    case UARTKBD_BTN_CANCEL:     return &nav[5];
    default:                     return NULL;
    }
}

/* The on-screen key a front-panel button stands for, if this page shows it. */
static const rkey_t* key_on_screen(uint8_t code) {
    size_t n;
    const rkey_t* keys = page_keys(page, &n);
    for (size_t i = 0; i < n; i++)
        if (!(keys[i].flags & (K_PAGE | K_REMOTE)) && keys[i].code == code) return &keys[i];
    return NULL;
}

/* The picker from the front panel: the nav pad walks the two-column grid,
 * OK picks, CANCEL goes back. The coloured row and HOME do nothing here. */
static void pick_button(uartkbd_btn_t b, uint32_t now) {
    int f = pick_focus;
    switch (b) {
    case UARTKBD_BTN_NAV_LEFT:  if (f % 2) f--; break;
    case UARTKBD_BTN_NAV_RIGHT: if (!(f % 2) && f + 1 < RM_COUNT) f++; break;
    case UARTKBD_BTN_NAV_UP:    if (f >= 2) f -= 2; break;
    case UARTKBD_BTN_NAV_DOWN:  if (f + 2 < RM_COUNT) f += 2; break;
    case UARTKBD_BTN_OK:
    case UARTKBD_BTN_NAV_CENTER: key_press(&pick_keys[f], -1, now); return;
    case UARTKBD_BTN_CANCEL:    page_set(RM->pages[1]); return;
    default:                    return;
    }
    if (f == pick_focus) return;
    key_draw(&pick_keys[pick_focus], 0);
    pick_focus = f;
    key_draw(&pick_keys[pick_focus], 1);
}

static void keys_poll(uint32_t now) {
    static uint32_t down_at[UARTKBD_BTN_COUNT];
    static bool     page_down, page_hold_done;
    uartkbd_event_t ev;
    while (uartkbd_next_event(&ev)) {
        input_seen(now);
        if (ev.btn == UARTKBD_BTN_PAGE) {
            page_down = ev.pressed;
            if (ev.pressed) page_hold_done = false;
        }
        if (page == PG_PICK && ev.btn != UARTKBD_BTN_PAGE) {
            if (ev.pressed) pick_button(ev.btn, now);   /* HOME sends nothing here */
            continue;
        }
        /* HOME and PAGE act on a short release: a 5 s hold of either belongs
         * to the BSP (leave the app, show About), and must not send first. */
        if (ev.btn == UARTKBD_BTN_HOME || ev.btn == UARTKBD_BTN_PAGE) {
            if (ev.pressed) {
                down_at[ev.btn] = now;
            } else if ((uint32_t)(now - down_at[ev.btn]) < SHORT_PRESS_MS) {
                if (ev.btn == UARTKBD_BTN_PAGE) {
                    page_set(RM->pages[(page_index() + 1) % RM->npages]);
                } else {
                    const rkey_t* k = key_on_screen(RM->nav.home);
                    if (k) key_light(k, now);
                    key_send(RM->nav.home, false, -1, now);
                    lit_holding = false;
                }
            }
            continue;
        }
        const rkey_t* k = button_key(ev.btn);
        if (!k) continue;
        if (ev.pressed) {
            const rkey_t* shown = (int)(ev.btn) <= UARTKBD_BTN_RED ? k : key_on_screen(k->code);
            if (shown) key_light(shown, now);
            key_send(k->code, (k->flags & K_REPEAT) != 0, (int)ev.btn, now);
        } else {
            if (tx.held_btn == (int)ev.btn) tx_release();
            lit_holding = false;
        }
    }
    /* A PAGE hold opens the picker while still held; its release then falls
     * outside SHORT_PRESS_MS, so it does not also step the page. */
    if (page_down && !page_hold_done && (uint32_t)(now - down_at[UARTKBD_BTN_PAGE]) >= PICK_HOLD_MS) {
        page_hold_done = true;
        if (uartkbd_button_down_fresh(UARTKBD_BTN_PAGE, BTN_FRESH_MS) && page != PG_PICK) {
            DIAG("ui: PAGE held, remote picker\n");
            page_set(PG_PICK);
        }
    }
}

int main(void) {
    uint32_t now, next_touch;
    int touch_ok;

    board_init();
    fw2_app_recovery_init();
    st7796_init();
    fw2_app_about_use_lcd_restore(screen_draw);
    agentio_init();            /* before the first clear: it owns the capture shadow */
    screen_draw();
    backlight_init();          /* full on */
    touch_ok = ft6336_init();
    picpwr_release_unused();

    ir_capture_init();         /* raises the IR rail (ioexp_ir_pwr) for RX and TX */
    fw2_app_recovery_sleep_ms(5);
    ir_tx_init(IR_CARRIER_HZ);
    ir_capture_start();
    snprintf(status_text, sizeof status_text, "READY");
    status_draw(0);
    DIAG("lgremote: up (touch %s), remote %s, %u Hz carrier\n",
         touch_ok ? "ok" : "MISSING", RM->title, (unsigned)IR_CARRIER_HZ);

    next_touch = last_input = now_ms();
    for (;;) {
        fw2_app_recovery_task();
        picpwr_task();
        agentio_task();
        now = now_ms();
        if ((int32_t)(now - next_touch) >= 0) {
            next_touch = now + TOUCH_PERIOD_MS;
            touch_poll(now);
        }
        keys_poll(now);
        tx_task(now);
        rx_poll();
        batt_task(now);
        idle_task(now);
        if (lit_key && !lit_holding && (int32_t)(now - lit_until) >= 0) {
            key_draw(lit_key, 0);
            lit_key = NULL;
        }
    }
}

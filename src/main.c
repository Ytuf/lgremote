/* lgremote — an LG TV infrared remote on the FreeWili 2.
 *
 * LG TVs take standard NEC frames (8-bit address 0x04, 8-bit command, both
 * complement-checked) on a 38 kHz carrier, sent here from the on-board IR LED.
 * A held key sends the NEC repeat frame every 108 ms, like a real remote, for
 * the keys where holding means something (volume, channel, the arrows).
 *
 * Two touch pages share one bottom row:
 *   MAIN   BACK / arrows / HOME, OK, SETTINGS, EXIT; VOL and CH rockers;
 *          INFO, Q.MENU, and MORE (to the second page)
 *   MORE   number pad with LIST and GUIDE; REW PLAY FF, PAUSE STOP BACK;
 *          the four LG colour keys; MAIN (back to the first page)
 *
 * Front panel: the bottom row labels the five buttons, each label directly
 * above its button: grey POWER, yellow MUTE, green VOL-, blue VOL+, red INPUT
 * (touching a label does the same). The nav pad is the arrows, OK and the nav
 * centre are OK, CANCEL is BACK. A short HOME press is the TV's HOME and a
 * short PAGE press flips the touch page; holding HOME 5 s leaves the app and
 * holding PAGE 5 s shows About.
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
#include <stdio.h>
#include <string.h>

#define LG_NEC_ADDR      0x04
#define IR_CARRIER_HZ    38000
#define NEC_PERIOD_MS    108    /* frame start to frame start, repeats included */
#define TOUCH_PERIOD_MS  20     /* each poll is an I2C transaction; 50 Hz is plenty */
#define FLASH_MS         150    /* minimum key highlight after a press */
#define SHORT_PRESS_MS   1000   /* HOME/PAGE releases shorter than this act */
#define BTN_FRESH_MS     1100   /* a held front-panel button must stay this fresh */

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

/* ── keys ──────────────────────────────────────────────────────────────── */
enum { G_NONE, G_UP, G_DOWN, G_LEFT, G_RIGHT };
enum { K_REPEAT = 1, K_PAGE = 2 };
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
static const rkey_t bar_keys[5] = {
    KEY("POWER", LG_POWER,    0,        G_NONE, C_KEY_GREY,   C_BG,    BAR_X(0), BAR_Y, BAR_W, BAR_H),
    KEY("MUTE",  LG_MUTE,     0,        G_NONE, C_KEY_YELLOW, C_BG,    BAR_X(1), BAR_Y, BAR_W, BAR_H),
    KEY("VOL-",  LG_VOL_DOWN, K_REPEAT, G_NONE, C_KEY_GREEN,  C_WHITE, BAR_X(2), BAR_Y, BAR_W, BAR_H),
    KEY("VOL+",  LG_VOL_UP,   K_REPEAT, G_NONE, C_KEY_BLUE,   C_WHITE, BAR_X(3), BAR_Y, BAR_W, BAR_H),
    KEY("INPUT", LG_INPUT,    0,        G_NONE, C_KEY_RED,    C_WHITE, BAR_X(4), BAR_Y, BAR_W, BAR_H),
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
    KEY("MORE",     0,           K_PAGE,   G_NONE,  C_DGREY,   C_WHITE, UTIL_X, NAV_Y(2), UTIL_W, NAV_S),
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
    KEY("MAIN",  0,           K_PAGE, G_NONE, C_DGREY, C_WHITE, MED_X(0), PAD_Y(3), 224, PAD_H),
};

/* Names for the RTT log and the title-bar status, where a key's label is
 * a glyph or a bare "+". */
static const char* code_name(uint8_t code) {
    static char num[8];
    switch (code) {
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
    if (code >= LG_NUM0 && code <= LG_NUM0 + 9) {
        snprintf(num, sizeof num, "%u", (unsigned)(code - LG_NUM0));
        return num;
    }
    for (int i = 0; i < 5; i++) if (bar_keys[i].code == code) return bar_keys[i].label;
    for (size_t i = 0; i < sizeof main_keys / sizeof main_keys[0]; i++)
        if (!(main_keys[i].flags & K_PAGE) && main_keys[i].code == code) return main_keys[i].label;
    for (size_t i = 0; i < sizeof more_keys / sizeof more_keys[0]; i++)
        if (!(more_keys[i].flags & K_PAGE) && more_keys[i].code == code) return more_keys[i].label;
    return "?";
}

/* ── drawing ───────────────────────────────────────────────────────────── */
static int page;   /* 0 MAIN, 1 MORE */

static const rkey_t* page_keys(int p, size_t* n) {
    if (p == 0) { *n = sizeof main_keys / sizeof main_keys[0]; return main_keys; }
    *n = sizeof more_keys / sizeof more_keys[0];
    return more_keys;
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
    char padded[24];
    snprintf(padded, sizeof padded, "%-18.18s", status_text);
    st7796_fill_rect(452, 7, 14, 14, tx ? C_TX : C_DGREY);
    st7796_draw_text(232, 7, 2, C_WHITE, C_TITLE, padded);
}

static void screen_draw(void) {
    size_t n;
    const rkey_t* keys = page_keys(page, &n);
    st7796_fill_screen(C_BG);
    st7796_fill_rect(0, 0, ST7796_W, 28, C_TITLE);
    st7796_fill_rect(0, 0, 4, 28, C_ACCENT);
    st7796_draw_text(12, 7, 2, C_WHITE, C_TITLE, "LG TV");
    st7796_draw_text(84, 7, 2, C_GREY, C_TITLE, page == 0 ? "MAIN" : "MORE");
    st7796_draw_text(140, 11, 1, C_GREY, C_TITLE, page == 0 ? "1/2" : "2/2");
    status_draw(0);
    if (page == 0) {   /* rocker captions between their + and - keys */
        st7796_draw_text(VOL_X + (ROCK_W - 36) / 2, NAV_Y(1) + 28, 2, C_GREY, C_BG, "VOL");
        st7796_draw_text(CH_X + (ROCK_W - 24) / 2, NAV_Y(1) + 28, 2, C_GREY, C_BG, "CH");
    }
    for (size_t i = 0; i < n; i++) key_draw(&keys[i], 0);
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
    const ir_message_t msg = { IR_PROTO_NEC, LG_NEC_ADDR, code, repeat };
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
    screen_draw();
    DIAG("ui: page %s\n", page == 0 ? "MAIN" : "MORE");
}

static void key_press(const rkey_t* k, int btn, uint32_t now) {
    if (k->flags & K_PAGE) {
        page_set(!page);
        return;
    }
    key_light(k, now);
    key_send(k->code, (k->flags & K_REPEAT) != 0, btn, now);
}

static const rkey_t* key_hit(uint16_t x, uint16_t y) {
    size_t n;
    const rkey_t* keys = page_keys(page, &n);
    for (int i = 0; i < 5; i++) {   /* 4 px of slack above and below the bar */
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
    static const rkey_t nav[] = {
        KEY("OK",    LG_OK,    0,        G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("UP",    LG_UP,    K_REPEAT, G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("DOWN",  LG_DOWN,  K_REPEAT, G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("LEFT",  LG_LEFT,  K_REPEAT, G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("RIGHT", LG_RIGHT, K_REPEAT, G_NONE, 0, 0, 0, 0, 0, 0),
        KEY("BACK",  LG_BACK,  0,        G_NONE, 0, 0, 0, 0, 0, 0),
    };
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
        if (!(keys[i].flags & K_PAGE) && keys[i].code == code) return &keys[i];
    return NULL;
}

static void keys_poll(uint32_t now) {
    static uint32_t down_at[UARTKBD_BTN_COUNT];
    uartkbd_event_t ev;
    while (uartkbd_next_event(&ev)) {
        /* HOME and PAGE act on a short release: a 5 s hold of either belongs
         * to the BSP (leave the app, show About), and must not send first. */
        if (ev.btn == UARTKBD_BTN_HOME || ev.btn == UARTKBD_BTN_PAGE) {
            if (ev.pressed) {
                down_at[ev.btn] = now;
            } else if ((uint32_t)(now - down_at[ev.btn]) < SHORT_PRESS_MS) {
                if (ev.btn == UARTKBD_BTN_PAGE) {
                    page_set(!page);
                } else {
                    const rkey_t* k = key_on_screen(LG_HOME);
                    if (k) key_light(k, now);
                    key_send(LG_HOME, false, -1, now);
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
    board_backlight_set(1);
    touch_ok = ft6336_init();
    picpwr_release_unused();

    ir_capture_init();         /* raises the IR rail (ioexp_ir_pwr) for RX and TX */
    fw2_app_recovery_sleep_ms(5);
    ir_tx_init(IR_CARRIER_HZ);
    ir_capture_start();
    snprintf(status_text, sizeof status_text, "READY");
    status_draw(0);
    DIAG("lgremote: up (touch %s), NEC address 0x%02x at %u Hz\n",
         touch_ok ? "ok" : "MISSING", (unsigned)LG_NEC_ADDR, (unsigned)IR_CARRIER_HZ);

    next_touch = now_ms();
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
        if (lit_key && !lit_holding && (int32_t)(now - lit_until) >= 0) {
            key_draw(lit_key, 0);
            lit_key = NULL;
        }
    }
}

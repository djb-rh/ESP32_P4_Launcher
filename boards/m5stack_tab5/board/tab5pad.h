/*
 * The Tab5 gamepad add-on: what its two board revisions say, turned into the
 * standard gamepad bits (BSP_BTN_*, the same as PAPP_BTN_*). No hardware in here, so the host tests can
 * include it: tests/host/test_tab5pad.c.
 *
 * Rev B plugs into the EXT socket and has a PCA9555 at 0x20: twelve inputs with the chip's own pull-ups, low
 * when pressed. Which bit is which button is fixed by the board's routing (the table in that project's README).
 *
 * Rev A is a slab wired by hand to the M5-Bus, twelve lines to ground, in whatever order the wires went on.
 * So its wiring is a text file on the card, one line a button:
 *     # /sd/config/tab5pad.txt
 *     UP=G16
 *     DOWN=G17
 *     ...
 * Buttons: UP DOWN LEFT RIGHT A B X Y L R SELECT START. Only the twelve header lines the pad can be wired to
 * are accepted, so a slip of the finger cannot turn the SD card's or the display's pins into inputs.
 */
#pragma once

#include <stdint.h>
#include <string.h>

#define TAB5PAD_BUTTONS 12
#define TAB5PAD_BTN(n)  (1u << (n))
/* the standard layout's bits, as in bsp.h, spelt out so this file stands alone */
static const uint32_t tab5pad_bit[TAB5PAD_BUTTONS] = {
    1u << 16, 1u << 17, 1u << 18, 1u << 19,        /* UP DOWN LEFT RIGHT */
    1u << 0, 1u << 1, 1u << 2, 1u << 3,            /* A B X Y            */
    1u << 4, 1u << 5, 1u << 8, 1u << 9,            /* L R SELECT START   */
};
static const char *const tab5pad_name[TAB5PAD_BUTTONS] = {
    "UP", "DOWN", "LEFT", "RIGHT", "A", "B", "X", "Y", "L", "R", "SELECT", "START" };

/* Rev B: where each button is on the PCA9555. 0..7 = P00..P07 (input port 0), 8..15 = P10..P17 (port 1). */
static const uint8_t tab5pad_revb_pin[TAB5PAD_BUTTONS] = {
    15, 1, 14, 0,                                  /* UP P17, DOWN P01, LEFT P16, RIGHT P00 */
    9, 6, 8, 7,                                    /* A P11, B P06, X P10, Y P07            */
    13, 10, 2, 5,                                  /* L P15, R P12, SELECT P02, START P05   */
};
/* The two input ports as read, to buttons: a line is low while its button is down. */
static inline uint32_t tab5pad_revb_buttons(uint8_t port0, uint8_t port1)
{
    const uint16_t down = (uint16_t)~((uint16_t)port0 | ((uint16_t)port1 << 8));
    uint32_t b = 0;
    for (int i = 0; i < TAB5PAD_BUTTONS; i++)
        if (down & (1u << tab5pad_revb_pin[i])) b |= tab5pad_bit[i];
    return b;
}

/* Rev B's contacts are rubber on bare pads, read as they are every 5 ms, and the input task takes a change only
 * when two reads in a row agree. A quick or light press can touch for one read, or flicker while it is held, and a
 * game looking once a frame then never sees it. So the sixteen lines go through this first:
 *   - a line counts as down from the first read that finds it down;
 *   - once down it stays down for TAB5PAD_MIN_PRESS_US at least (two and a half frames of a 60 Hz game);
 *   - it comes up when it has read up for TAB5PAD_RELEASE_US without a break, so a flicker in a held button is
 *     not a release.
 * What it costs is 30 ms on a release (the contacts were measured opening for up to 56 ms inside one press). A read that fails changes nothing; the caller simply does not call. */
#define TAB5PAD_MIN_PRESS_US 40000
#define TAB5PAD_RELEASE_US   30000
typedef struct {
    uint16_t held;                  /* lines given out as down */
    int64_t  down_at[16];           /* when each went down */
    int64_t  up_since[16];          /* since when each has read up (0 = it read down last) */
} tab5pad_filter_t;
/* down: the lines as just read (1 = down). Returns the lines to give out as down. */
static inline uint16_t tab5pad_filter(tab5pad_filter_t *f, uint16_t down, int64_t now_us)
{
    for (int i = 0; i < 16; i++) {
        const uint16_t bit = (uint16_t)(1u << i);
        if (down & bit) {
            if (!(f->held & bit)) { f->held |= bit; f->down_at[i] = now_us; }
            f->up_since[i] = 0;
        } else if (f->held & bit) {
            if (!f->up_since[i]) f->up_since[i] = now_us ? now_us : 1;
            if (now_us - f->up_since[i] >= TAB5PAD_RELEASE_US && now_us - f->down_at[i] >= TAB5PAD_MIN_PRESS_US)
                f->held &= (uint16_t)~bit;
        }
    }
    return f->held;
}

/* A D-pad cannot be up and down at once: when one of a pair closes and the other is only being held over
 * (its contact is open), the other goes at once, so a quick change of direction is not two directions. */
static inline void tab5pad_filter_opposites(tab5pad_filter_t *f, uint16_t down, uint16_t a, uint16_t b)
{
    if ((down & a) && !(down & b)) f->held &= (uint16_t)~b;
    if ((down & b) && !(down & a)) f->held &= (uint16_t)~a;
}

/* Rev A: the M5-Bus lines a pad can be wired to (the twelve Tabulous5 reads). */
static const int8_t tab5pad_reva_gpio[TAB5PAD_BUTTONS] = { 16, 17, 45, 52, 7, 6, 3, 4, 2, 48, 47, 51 };
#define TAB5PAD_NONE (-1)

/* Reads the wiring file's text into gpio_of[button] (TAB5PAD_NONE where a button has no line). Returns how
 * many buttons got a line, or -(line number) of the first line it will not take: an unknown button, a GPIO
 * that is not one of the twelve, or one already given to another button. */
static inline int tab5pad_parse(const char *text, int8_t gpio_of[TAB5PAD_BUTTONS])
{
    for (int i = 0; i < TAB5PAD_BUTTONS; i++) gpio_of[i] = TAB5PAD_NONE;
    int line = 0, n = 0;
    while (*text) {
        line++;
        const char *end = text;
        while (*end && *end != '\n') end++;
        char buf[48];
        size_t len = 0;
        for (const char *p = text; p < end && *p != '#' && len < sizeof(buf) - 1; p++)
            if (*p != ' ' && *p != '\t' && *p != '\r') buf[len++] = (char)((*p >= 'a' && *p <= 'z') ? *p - 32 : *p);
        buf[len] = 0;
        text = *end ? end + 1 : end;
        if (!len) continue;
        char *eq = strchr(buf, '=');
        if (!eq || eq == buf || !eq[1]) return -line;
        *eq = 0;
        const char *val = eq + 1;
        if (!strcmp(buf, "L1")) buf[1] = 0;                    /* L1 and R1 are L and R */
        if (!strcmp(buf, "R1")) buf[1] = 0;
        int button = -1;
        for (int i = 0; i < TAB5PAD_BUTTONS; i++) if (!strcmp(buf, tab5pad_name[i])) button = i;
        if (button < 0) return -line;
        if (*val == 'G') val++;
        int gpio = 0, digits = 0;
        while (*val >= '0' && *val <= '9' && digits < 3) { gpio = gpio * 10 + (*val++ - '0'); digits++; }
        if (!digits || *val) return -line;
        int known = 0;
        for (int i = 0; i < TAB5PAD_BUTTONS; i++) if (tab5pad_reva_gpio[i] == gpio) known = 1;
        if (!known) return -line;
        for (int i = 0; i < TAB5PAD_BUTTONS; i++) if (gpio_of[i] == gpio) return -line;
        if (gpio_of[button] == TAB5PAD_NONE) n++;
        gpio_of[button] = (int8_t)gpio;
    }
    return n;
}
/* level_of(gpio) is 0 while that line is held to ground. */
static inline uint32_t tab5pad_reva_buttons(const int8_t gpio_of[TAB5PAD_BUTTONS], int (*level_of)(int gpio))
{
    uint32_t b = 0;
    for (int i = 0; i < TAB5PAD_BUTTONS; i++)
        if (gpio_of[i] != TAB5PAD_NONE && level_of(gpio_of[i]) == 0) b |= tab5pad_bit[i];
    return b;
}

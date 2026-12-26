/*
 * Board buttons: the Tab5 gamepad add-on, found at start. No paddle. The battery (a 2-cell pack
 * read by an INA226 at 0x41) is board_power.c's. The accelerometer (board_imu.c) is offered as three
 * analog inputs.
 *
 * Rev B is looked for first: a PCA9555 at 0x20 on the EXT socket's own I2C bus (G0 SDA, G1 SCL), which it
 * shares with the clip-on keyboard's driver (board_ext_bus). It is only ever read, never written, and it is taken for the pad only if
 * its configuration and polarity registers hold what a PCA9555 has after power-on (all inputs, not inverted),
 * so something else that happens to answer at 0x20 is left alone. Its interrupt line (G50) is not used: the
 * input task asks every 5 ms anyway, and two bytes at 400 kHz take a fifth of a millisecond.
 *
 * Failing that, rev A: twelve lines on the M5-Bus, if the card has a wiring file for them (tab5pad.h).
 * Without the file no pin is touched.
 */
#include "board_internal.h"
#include "tab5pad.h"

#include <stdio.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_heap_caps.h"
#include <time.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "bsp_buttons";

#define PAD_ADDR       0x20
#define PAD_WIRING     "/sd/config/tab5pad.txt"

static enum { PAD_NONE, PAD_REV_B, PAD_REV_A } s_pad;
static i2c_master_dev_handle_t s_dev;
static int8_t s_gpio_of[TAB5PAD_BUTTONS];
static uint32_t s_last;             /* what the pad said last, kept through a read that fails */
static int s_errors;
static int64_t s_retry_at;           /* a pad that has gone is asked again twice a second, not every poll */

/* What the pad has been doing, for `papp_dev`'s pad report (DevLink INPUT 0x70): counts since the last report
 * that asked for a reset, and the last TRACE_N things that happened, each with the time in ms. A change of the
 * sixteen lines as read (before the input task's two-polls-agree rule), a read that failed, a pause of the
 * polling. It costs a compare a poll. */
#define TRACE_N 1400             /* what one DevLink reply holds */
enum { TR_CHANGE, TR_FAIL, TR_GAP, TR_MARK };
typedef struct { uint32_t ms; uint16_t v; uint8_t kind, us100; } pad_trace_t;
static pad_trace_t *s_trace;
static uint32_t s_trace_n;
static uint16_t s_raw;                 /* lines down, as last read */
static uint32_t s_reads, s_fails, s_read_max_us, s_read_sum_us, s_slow, s_gap_max_us, s_gaps;
static int64_t s_polled_at;
static tab5pad_filter_t s_filter;

static void trace(uint8_t kind, uint16_t v, uint32_t us)
{
    if (!s_trace) return;
    s_trace[s_trace_n++ % TRACE_N] = (pad_trace_t){ .ms = (uint32_t)(esp_timer_get_time() / 1000), .v = v, .kind = kind,
                                                    .us100 = (uint8_t)(us / 100 > 255 ? 255 : us / 100) };
}

size_t bsp_buttons_diag(char *buf, size_t cap, int mode)
{
    size_t n = 0;
    n += (size_t)snprintf(buf + n, cap - n, "pad %s now %lu ms: %lu reads, %lu failed, read mean %lu us max %lu us, %lu over 2 ms; poll gap max %lu us, %lu over 12 ms; lines down %04x\n",
                          s_pad == PAD_REV_B ? "rev B" : s_pad == PAD_REV_A ? "rev A" : "none", (unsigned long)(esp_timer_get_time() / 1000),
                          (unsigned long)s_reads, (unsigned long)s_fails, (unsigned long)(s_reads ? s_read_sum_us / s_reads : 0),
                          (unsigned long)s_read_max_us, (unsigned long)s_slow, (unsigned long)s_gap_max_us, (unsigned long)s_gaps, s_raw);
    uint32_t end = s_trace_n, from = end > TRACE_N ? end - TRACE_N : 0;
    for (uint32_t i = from; i < end && s_trace && n + 40 < cap; i++) {
        const pad_trace_t *t = &s_trace[i % TRACE_N];
        n += (size_t)snprintf(buf + n, cap - n, "%lu %c %04x %u\n", (unsigned long)t->ms, "CFGM"[t->kind & 3], t->v, t->us100);
    }
    if (mode == 2) trace(TR_MARK, 0, 0);
    if (mode == 1) { s_reads = s_fails = s_read_max_us = s_read_sum_us = s_slow = s_gap_max_us = s_gaps = 0; }
    return n;
}

/* The same trace, kept on the card (PAD_TRACE_FILE) so that it outlives the power switch: what is new goes out
 * at a quiet moment (nothing for four seconds), or when half the ring is waiting. */
#define PAD_TRACE_FILE "/sd/logs/padtrace.txt"
static void padlog_task(void *arg)
{
    uint32_t saved = 0;
    bool first = true;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        uint32_t n = s_trace_n;
        if (n == saved) continue;
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        if (now - s_trace[(n - 1) % TRACE_N].ms < 4000 && n - saved < TRACE_N / 2) continue;
        FILE *f = fopen(PAD_TRACE_FILE, "a");
        if (!f) { mkdir("/sd/logs", 0775); f = fopen(PAD_TRACE_FILE, "a"); }
        if (!f) { saved = n; continue; }
        if (first) { fprintf(f, "boot %lld\n", (long long)time(NULL)); first = false; }
        if (n - saved > TRACE_N) { fprintf(f, "lost %lu\n", (unsigned long)(n - saved - TRACE_N)); saved = n - TRACE_N; }
        for (; saved < n; saved++) {
            const pad_trace_t *t = &s_trace[saved % TRACE_N];
            fprintf(f, "%lu %c %04x %u\n", (unsigned long)t->ms, "CFGM"[t->kind & 3], t->v, t->us100);
        }
        fprintf(f, "stat %lu reads %lu failed max %lu us gapmax %lu us gaps %lu\n", (unsigned long)s_reads, (unsigned long)s_fails,
                (unsigned long)s_read_max_us, (unsigned long)s_gap_max_us, (unsigned long)s_gaps);
        fclose(f);
    }
}

static int pad_level(int gpio) { return gpio_get_level((gpio_num_t)gpio); }

static bool pca_read(uint8_t reg, uint8_t *two)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, two, 2, 20) == ESP_OK;
}

static bool revb_find(void)
{
    i2c_master_bus_handle_t bus = board_ext_bus();    /* the keyboard's too: it stays whether or not a pad is here */
    if (!bus) return false;
    bool found = false;
    if (i2c_master_probe(bus, PAD_ADDR, 20) == ESP_OK) {
        i2c_device_config_t dev = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = PAD_ADDR, .scl_speed_hz = 400000 };
        if (i2c_master_bus_add_device(bus, &dev, &s_dev) == ESP_OK) {
            uint8_t pol[2] = { 0xFF, 0xFF }, dir[2] = { 0, 0 }, in[2];
            if (pca_read(4, pol) && pca_read(6, dir) && pol[0] == 0 && pol[1] == 0 && dir[0] == 0xFF && dir[1] == 0xFF && pca_read(0, in)) {
                found = true;
                s_last = tab5pad_revb_buttons(in[0], in[1]);
                ESP_LOGI(TAG, "Tab5 gamepad rev B: PCA9555 at 0x%02X on G0/G1, inputs %02X %02X", PAD_ADDR, in[0], in[1]);
            } else {
                ESP_LOGW(TAG, "0x%02X on the EXT socket answers but is not a fresh PCA9555 (polarity %02X %02X, direction %02X %02X): left alone",
                         PAD_ADDR, pol[0], pol[1], dir[0], dir[1]);
                i2c_master_bus_rm_device(s_dev);
                s_dev = NULL;
            }
        }
    }
    return found;
}

static bool reva_find(void)
{
    FILE *f = fopen(PAD_WIRING, "r");
    if (!f) return false;
    static char text[1024];
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = 0;
    int got = tab5pad_parse(text, s_gpio_of);
    if (got < 0) { ESP_LOGW(TAG, "%s: line %d is not BUTTON=Gnn for one of the pad's twelve lines; no pad", PAD_WIRING, -got); return false; }
    if (got == 0) return false;
    uint64_t mask = 0;
    for (int i = 0; i < TAB5PAD_BUTTONS; i++) if (s_gpio_of[i] != TAB5PAD_NONE) mask |= 1ULL << s_gpio_of[i];
    gpio_config_t io = { .pin_bit_mask = mask, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
    if (gpio_config(&io) != ESP_OK) return false;
    char list[128] = ""; size_t len = 0;
    for (int i = 0; i < TAB5PAD_BUTTONS && len < sizeof(list) - 16; i++)
        if (s_gpio_of[i] != TAB5PAD_NONE) len += (size_t)snprintf(list + len, sizeof(list) - len, " %s=G%d", tab5pad_name[i], s_gpio_of[i]);
    ESP_LOGI(TAG, "Tab5 gamepad rev A: %d buttons from %s:%s", got, PAD_WIRING, list);
    uint32_t held = tab5pad_reva_buttons(s_gpio_of, pad_level);
    if (held) ESP_LOGW(TAG, "rev A: buttons %05lx read as held at start (a short, or a finger)", (unsigned long)held);
    return true;
}

static void padscan_task(void *arg);
static bool s_sampler;

esp_err_t bsp_buttons_init(void)
{
    if (revb_find()) s_pad = PAD_REV_B;
    else if (reva_find()) s_pad = PAD_REV_A;
    else { ESP_LOGI(TAG, "no Tab5 gamepad: nothing at 0x%02X on the EXT socket, no usable %s", PAD_ADDR, PAD_WIRING); return ESP_ERR_NOT_FOUND; }
    s_trace = heap_caps_calloc(TRACE_N, sizeof(pad_trace_t), MALLOC_CAP_SPIRAM);
    if (s_trace && s_pad == PAD_REV_B) xTaskCreatePinnedToCore(padlog_task, "padlog", 6144, NULL, 1, NULL, 0);
    if (s_pad == PAD_REV_B) s_sampler = xTaskCreatePinnedToCore(padscan_task, "padscan", 4096, NULL, 6, NULL, 0) == pdPASS;
    board_set_cap(BSP_CAP_GPIO_PAD | BSP_CAP_PAD_OWN_PLAYER);   /* a console's own pad: a USB pad is the second player */
    return ESP_OK;
}

/* One read of rev B's sixteen lines, through the filter, into s_last. */
static void revb_sample(void)
{
    int64_t now = esp_timer_get_time();
    if (s_errors > 10) {
        if (now < s_retry_at) return;
        s_retry_at = now + 500000;
    } else if (s_polled_at) {
        uint32_t gap = (uint32_t)(now - s_polled_at);
        if (gap > s_gap_max_us) s_gap_max_us = gap;
        if (gap > 12000) { s_gaps++; trace(TR_GAP, (uint16_t)(gap / 1000 > 65535 ? 65535 : gap / 1000), 0); }
    }
    s_polled_at = now;
    uint8_t in[2];
    bool ok = pca_read(0, in);
    uint32_t took = (uint32_t)(esp_timer_get_time() - now);
    s_reads++;
    s_read_sum_us += took;
    if (took > s_read_max_us) s_read_max_us = took;
    if (took > 2000) s_slow++;
    if (ok) {
        if (s_errors > 10) ESP_LOGI(TAG, "rev B: the pad answers again");
        s_errors = 0;
        uint16_t raw = (uint16_t)~((uint16_t)in[0] | ((uint16_t)in[1] << 8));
        if (raw != s_raw) { s_raw = raw; trace(TR_CHANGE, raw, took); }
        tab5pad_filter(&s_filter, raw, now);
        tab5pad_filter_opposites(&s_filter, raw, 1u << 15, 1u << 1);     /* up, down */
        tab5pad_filter_opposites(&s_filter, raw, 1u << 14, 1u << 0);     /* left, right */
        const uint16_t held = s_filter.held;
        s_last = tab5pad_revb_buttons((uint8_t)~held, (uint8_t)(~held >> 8));
    } else {
        s_fails++;
        trace(TR_FAIL, (uint16_t)s_errors, took);
        if (++s_errors >= 10) {                         /* 50 ms of silence: the pad has gone, and nothing is held */
            if (s_errors == 10) ESP_LOGW(TAG, "rev B: the pad has stopped answering");
            s_errors = 10 + 1;
            s_last = 0;
            memset(&s_filter, 0, sizeof(s_filter));
        }
    }
}

/* Rev B's contacts can close for a few milliseconds only, in pieces, under a light quick press (measured:
 * single 5 ms reads, 5 to 50 ms apart). So the chip is asked every millisecond by a task of its own, and
 * the input task's 5 ms poll takes what the filter holds. */
static void padscan_task(void *arg)
{
    TickType_t t = xTaskGetTickCount();
    for (;;) {
        revb_sample();
        vTaskDelayUntil(&t, 1);
    }
}

uint32_t bsp_buttons_read(void)
{
    if (s_pad == PAD_REV_A) return tab5pad_reva_buttons(s_gpio_of, pad_level);
    if (s_pad != PAD_REV_B) return 0;
    if (!s_sampler) revb_sample();
    return s_last;
}

int bsp_analog_read(int ch)
{
    if (ch >= BSP_ANALOG_ACCEL_X && ch <= BSP_ANALOG_ACCEL_Z) return board_imu_read(ch - BSP_ANALOG_ACCEL_X);
    return -1;
}

/* bsp_battery_mv: board_power.c */

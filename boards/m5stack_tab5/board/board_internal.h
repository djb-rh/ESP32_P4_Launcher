/* Shared state between the board's driver files. Not part of the BSP contract. */
#pragma once

#include "bsp.h"
#include "driver/i2c_master.h"

i2c_master_bus_handle_t board_i2c_bus(void);
/* The EXT socket's own I2C bus (G0 SDA, G1 SCL; I2C port 0), made at the first call and kept. The clip-on
 * keyboard and the rev B gamepad are both on it: each adds its own device, neither makes a bus of its own (a
 * second i2c_new_master_bus on a port that is taken fails AND leaves the first one unable to talk). NULL if it
 * could not be made; that is not tried again. board_keyboard.c has it. */
i2c_master_bus_handle_t board_ext_bus(void);
void board_set_cap(uint32_t cap);
esp_err_t bsp_power_init(void);                /* board_power.c: the battery, and charging on */
int board_imu_read(int axis);      /* board_imu.c: 0..2 -> 0..65535, -1 if no accelerometer */
void board_touch_reset(void);      /* GT911: reset through the I/O expander, address 0x14 */

/* The Tab5 ships with one of three panels, told apart by the touch controller on I2C
 * (board_display.c): ILI9881C + GT911 at 0x5D/0x14, or ST7123 / ST7121 with built-in touch at 0x55. */
typedef enum { BOARD_PANEL_ILI9881C, BOARD_PANEL_ST7123, BOARD_PANEL_ST7121 } board_panel_t;
board_panel_t board_panel(void);
const char *board_panel_name(void);

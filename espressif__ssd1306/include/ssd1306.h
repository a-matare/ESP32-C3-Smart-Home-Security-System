#ifndef SSD1306_H
#define SSD1306_H

#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SSD1306_WIDTH  128
#define SSD1306_HEIGHT 64

typedef void *ssd1306_handle_t;

ssd1306_handle_t ssd1306_create(
    i2c_master_bus_handle_t bus,
    uint16_t dev_addr
);

esp_err_t ssd1306_init(ssd1306_handle_t dev);
void ssd1306_delete(ssd1306_handle_t dev);

void ssd1306_clear_screen(
    ssd1306_handle_t dev,
    uint8_t chFill
);

void ssd1306_draw_string(
    ssd1306_handle_t dev,
    uint8_t chXpos,
    uint8_t chYpos,
    const uint8_t *pchString,
    uint8_t chSize,
    uint8_t chMode
);

esp_err_t ssd1306_refresh_gram(ssd1306_handle_t dev);

void ssd1306_draw_line(
    ssd1306_handle_t dev,
    int16_t x1,
    int16_t y1,
    int16_t x2,
    int16_t y2
);

#ifdef __cplusplus
}
#endif

#endif
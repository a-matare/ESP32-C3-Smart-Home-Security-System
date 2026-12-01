#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "ssd1306.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"

#define OLED_CONTROL_CMD  0x00
#define OLED_CONTROL_DATA 0x40

typedef struct {
    i2c_master_dev_handle_t i2c;
    uint8_t buffer[SSD1306_WIDTH * SSD1306_HEIGHT / 8];
} ssd1306_dev_t;

static esp_err_t oled_write(
    ssd1306_dev_t *dev,
    uint8_t control,
    const uint8_t *data,
    size_t length)
{
    uint8_t *tx = malloc(length + 1);
    if (tx == NULL) {
        return ESP_ERR_NO_MEM;
    }

    tx[0] = control;
    memcpy(&tx[1], data, length);

    esp_err_t err = i2c_master_transmit(
        dev->i2c, tx, length + 1, 1000);

    free(tx);
    return err;
}

static esp_err_t oled_command(
    ssd1306_dev_t *dev,
    uint8_t command)
{
    return oled_write(dev, OLED_CONTROL_CMD, &command, 1);
}

ssd1306_handle_t ssd1306_create(
    i2c_master_bus_handle_t bus,
    uint16_t dev_addr)
{
    if (bus == NULL) {
        return NULL;
    }

    ssd1306_dev_t *dev = calloc(1, sizeof(*dev));
    if (dev == NULL) {
        return NULL;
    }

    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = dev_addr,
        .scl_speed_hz = 400000,
    };

    if (i2c_master_bus_add_device(
            bus, &cfg, &dev->i2c) != ESP_OK) {
        free(dev);
        return NULL;
    }

    return (ssd1306_handle_t)dev;
}

esp_err_t ssd1306_init(ssd1306_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    ssd1306_dev_t *dev = handle;

    const uint8_t init_sequence[] = {
        0xAE,       /* Display off */
        0xD5, 0x80, /* Clock */
        0xA8, 0x3F, /* Multiplex: 64 rows */
        0xD3, 0x00, /* Display offset */
        0x40,       /* Start line */
        0x8D, 0x14, /* Charge pump */
        0x20, 0x00, /* Horizontal addressing */
        0xA1,       /* Segment remap */
        0xC8,       /* COM scan direction */
        0xDA, 0x12, /* COM pins */
        0x81, 0x7F, /* Contrast */
        0xD9, 0xF1, /* Precharge */
        0xDB, 0x40, /* VCOMH */
        0xA4,       /* Resume RAM display */
        0xA6,       /* Normal display */
        0xAF        /* Display on */
    };

    for (size_t i = 0; i < sizeof(init_sequence); i++) {
        esp_err_t err = oled_command(dev, init_sequence[i]);
        if (err != ESP_OK) {
            return err;
        }
    }

    memset(dev->buffer, 0, sizeof(dev->buffer));
    return ssd1306_refresh_gram(handle);
}

void ssd1306_delete(ssd1306_handle_t handle)
{
    if (handle == NULL) {
        return;
    }

    ssd1306_dev_t *dev = handle;

    if (dev->i2c != NULL) {
        i2c_master_bus_rm_device(dev->i2c);
    }

    free(dev);
}

void ssd1306_clear_screen(
    ssd1306_handle_t handle,
    uint8_t fill)
{
    if (handle == NULL) {
        return;
    }

    ssd1306_dev_t *dev = handle;
    memset(dev->buffer, fill ? 0xFF : 0x00,
           sizeof(dev->buffer));
}

esp_err_t ssd1306_refresh_gram(ssd1306_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    ssd1306_dev_t *dev = handle;

    esp_err_t err = oled_command(dev, 0x21);
    if (err != ESP_OK) return err;
    err = oled_command(dev, 0x00);
    if (err != ESP_OK) return err;
    err = oled_command(dev, 0x7F);
    if (err != ESP_OK) return err;

    err = oled_command(dev, 0x22);
    if (err != ESP_OK) return err;
    err = oled_command(dev, 0x00);
    if (err != ESP_OK) return err;
    err = oled_command(dev, 0x07);
    if (err != ESP_OK) return err;

    return oled_write(dev, OLED_CONTROL_DATA,
                      dev->buffer, sizeof(dev->buffer));
}

/* Basic 5x7 glyphs for uppercase letters, digits and space. */
static const uint8_t *glyph(char c)
{
    static const uint8_t blank[5] = {0, 0, 0, 0, 0};

    static const uint8_t digits[10][5] = {
        {0x3E,0x51,0x49,0x45,0x3E},
        {0x00,0x42,0x7F,0x40,0x00},
        {0x42,0x61,0x51,0x49,0x46},
        {0x21,0x41,0x45,0x4B,0x31},
        {0x18,0x14,0x12,0x7F,0x10},
        {0x27,0x45,0x45,0x45,0x39},
        {0x3C,0x4A,0x49,0x49,0x30},
        {0x01,0x71,0x09,0x05,0x03},
        {0x36,0x49,0x49,0x49,0x36},
        {0x06,0x49,0x49,0x29,0x1E}
    };

    static const uint8_t letters[26][5] = {
        {0x7E,0x11,0x11,0x11,0x7E},
        {0x7F,0x49,0x49,0x49,0x36},
        {0x3E,0x41,0x41,0x41,0x22},
        {0x7F,0x41,0x41,0x22,0x1C},
        {0x7F,0x49,0x49,0x49,0x41},
        {0x7F,0x09,0x09,0x09,0x01},
        {0x3E,0x41,0x49,0x49,0x7A},
        {0x7F,0x08,0x08,0x08,0x7F},
        {0x00,0x41,0x7F,0x41,0x00},
        {0x20,0x40,0x41,0x3F,0x01},
        {0x7F,0x08,0x14,0x22,0x41},
        {0x7F,0x40,0x40,0x40,0x40},
        {0x7F,0x02,0x0C,0x02,0x7F},
        {0x7F,0x04,0x08,0x10,0x7F},
        {0x3E,0x41,0x41,0x41,0x3E},
        {0x7F,0x09,0x09,0x09,0x06},
        {0x3E,0x41,0x51,0x21,0x5E},
        {0x7F,0x09,0x19,0x29,0x46},
        {0x46,0x49,0x49,0x49,0x31},
        {0x01,0x01,0x7F,0x01,0x01},
        {0x3F,0x40,0x40,0x40,0x3F},
        {0x1F,0x20,0x40,0x20,0x1F},
        {0x3F,0x40,0x38,0x40,0x3F},
        {0x63,0x14,0x08,0x14,0x63},
        {0x07,0x08,0x70,0x08,0x07},
        {0x61,0x51,0x49,0x45,0x43}
    };

    c = (char)toupper((unsigned char)c);

    if (c >= '0' && c <= '9') return digits[c - '0'];
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];

    return blank;
}

static void pixel(
    ssd1306_dev_t *dev,
    int x,
    int y,
    int on)
{
    if (x < 0 || x >= SSD1306_WIDTH ||
        y < 0 || y >= SSD1306_HEIGHT) {
        return;
    }

    size_t index = (size_t)x +
                   (size_t)(y / 8) * SSD1306_WIDTH;
    uint8_t mask = (uint8_t)(1U << (y % 8));

    if (on) dev->buffer[index] |= mask;
    else    dev->buffer[index] &= (uint8_t)~mask;
}

void ssd1306_draw_string(
    ssd1306_handle_t handle,
    uint8_t x,
    uint8_t y,
    const uint8_t *str,
    uint8_t size,
    uint8_t mode)
{
    if (handle == NULL || str == NULL) return;

    ssd1306_dev_t *dev = handle;
    int scale = (size >= 16) ? 2 : 1;

    while (*str != '\0') {
        char c = (char)*str++;
        const uint8_t *g = glyph(c);

        for (int col = 0; col < 5; col++) {
            for (int row = 0; row < 7; row++) {
                int on = (g[col] >> row) & 1;

                for (int dx = 0; dx < scale; dx++) {
                    for (int dy = 0; dy < scale; dy++) {
                        pixel(dev,
                              x + col * scale + dx,
                              y + row * scale + dy,
                              mode ? !on : on);
                    }
                }
            }
        }

        x = (uint8_t)(x + 6 * scale);
        if (x > SSD1306_WIDTH - 6 * scale) break;
    }
}

void ssd1306_draw_line(
    ssd1306_handle_t handle,
    int16_t x1,
    int16_t y1,
    int16_t x2,
    int16_t y2)
{
    if (handle == NULL) return;

    ssd1306_dev_t *dev = handle;
    int dx = abs(x2 - x1);
    int sx = x1 < x2 ? 1 : -1;
    int dy = -abs(y2 - y1);
    int sy = y1 < y2 ? 1 : -1;
    int error = dx + dy;

    for (;;) {
        pixel(dev, x1, y1, 1);
        if (x1 == x2 && y1 == y2) break;

        int e2 = 2 * error;
        if (e2 >= dy) {
            error += dy;
            x1 += sx;
        }
        if (e2 <= dx) {
            error += dx;
            y1 += sy;
        }
    }
}
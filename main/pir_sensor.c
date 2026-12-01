#include "pir_sensor.h"

#include "driver/gpio.h"
#include "esp_log.h"

#define PIR_GPIO GPIO_NUM_4

static const char *TAG = "PIR_SENSOR";

esp_err_t pir_sensor_init(void)
{
    const gpio_config_t pir_config = {
        .pin_bit_mask = (1ULL << PIR_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };

    esp_err_t err = gpio_config(&pir_config);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "PIR GPIO configuration failed");
        return err;
    }

    ESP_LOGI(TAG, "PIR sensor initialized on GPIO %d", PIR_GPIO);

    return ESP_OK;
}

bool pir_sensor_is_motion_detected(void)
{
    return gpio_get_level(PIR_GPIO) == 1;
}
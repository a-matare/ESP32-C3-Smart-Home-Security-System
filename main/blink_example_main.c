#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_event.h"
#include "nvs_flash.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"

#include "ssd1306.h"

#include "esp_rmaker_core.h"
#include "esp_rmaker_ota.h"
#include "esp_rmaker_common_events.h"
#include "esp_rmaker_standard_devices.h"

#include "app_network.h"
#include "app_reset.h"
#include "app_insights.h"

/* Pin configuration */

#define PIR_GPIO            GPIO_NUM_4
#define BUZZER_GPIO         GPIO_NUM_5
#define RELAY_GPIO          GPIO_NUM_3

#define OLED_SDA_GPIO       GPIO_NUM_6
#define OLED_SCL_GPIO       GPIO_NUM_7
#define OLED_ADDRESS        0x3C

#define PIR_WARMUP_TIME_MS  30000
#define ALARM_DURATION_MS   2000
#define PIR_POLL_MS         50

static const char *TAG = "SMART_HOME";

/* Application state */

static i2c_master_bus_handle_t i2c_bus;
static ssd1306_handle_t oled;

static SemaphoreHandle_t oled_mutex = NULL;

/* Protect shared security state between tasks */

static portMUX_TYPE security_state_mux =
    portMUX_INITIALIZER_UNLOCKED;

static bool system_armed = true;
static bool alarm_active = false;

static volatile bool relay_state = false;
static volatile bool motion_detected = false;

static esp_rmaker_param_t *motion_param;
static esp_rmaker_param_t *alarm_param;
static esp_rmaker_param_t *armed_param;
static esp_rmaker_param_t *relay_param;

/* Standard RainMaker switch for supported voice-assistant integrations */

static esp_rmaker_device_t *relay_device;
static esp_rmaker_param_t *relay_power_param;

/* OLED functions */

static void oled_show_status(const char *line1, const char *line2)
{
    if (oled == NULL || oled_mutex == NULL) {
        return;
    }

    if (xSemaphoreTake(oled_mutex, portMAX_DELAY) == pdTRUE) {

        ssd1306_clear_screen(oled, 0);

        ssd1306_draw_string(
            oled, 0, 0,
            (const uint8_t *)line1, 12, 1);

        ssd1306_draw_string(
            oled, 0, 16,
            (const uint8_t *)line2, 12, 1);

        ESP_ERROR_CHECK(ssd1306_refresh_gram(oled));

        xSemaphoreGive(oled_mutex);
    }
}

static void oled_init(void)
{
    oled_mutex = xSemaphoreCreateMutex();

    if (oled_mutex == NULL) {
        ESP_LOGE(TAG, "OLED mutex creation failed");
        abort();
    }

    const i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = OLED_SDA_GPIO,
        .scl_io_num = OLED_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };

    ESP_ERROR_CHECK(
        i2c_new_master_bus(&bus_config, &i2c_bus));

    oled = ssd1306_create(i2c_bus, OLED_ADDRESS);

    if (oled == NULL) {
        ESP_LOGE(TAG, "OLED creation failed");
        abort();
    }

    ESP_ERROR_CHECK(ssd1306_init(oled));

    oled_show_status("Smart Home", "Starting...");
}

/* GPIO functions */

static void gpio_init_all(void)
{
    const gpio_config_t output_config = {
        .pin_bit_mask =
            (1ULL << BUZZER_GPIO) |
            (1ULL << RELAY_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_ERROR_CHECK(gpio_config(&output_config));

    const gpio_config_t pir_config = {
        .pin_bit_mask = (1ULL << PIR_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_ERROR_CHECK(gpio_config(&pir_config));

    ESP_ERROR_CHECK(gpio_set_level(BUZZER_GPIO, 0));
    ESP_ERROR_CHECK(gpio_set_level(RELAY_GPIO, 0));
}

static void buzzer_set(bool enabled)
{
    gpio_set_level(BUZZER_GPIO, enabled ? 1 : 0);
}

static void relay_set(bool enabled)
{
    relay_state = enabled;
    gpio_set_level(RELAY_GPIO, enabled ? 1 : 0);
}

/* RainMaker reporting */

static void report_bool_param(
    esp_rmaker_param_t *param,
    bool value)
{
    if (param == NULL) {
        return;
    }

    esp_err_t err = esp_rmaker_param_update_and_report(
        param,
        esp_rmaker_bool(value));

    if (err != ESP_OK) {
        ESP_LOGW(TAG,
                 "RainMaker parameter report failed: %s",
                 esp_err_to_name(err));
    }
}

/* RainMaker event handler */

static void event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data)
{
    (void)arg;
    (void)event_data;

    ESP_LOGI(TAG,
             "RainMaker event: base=%s, id=%" PRId32,
             event_base,
             event_id);
}

/* RainMaker write callback */

static esp_err_t security_write_callback(
    const esp_rmaker_device_t *device,
    const esp_rmaker_param_t *param,
    const esp_rmaker_param_val_t value,
    void *priv_data,
    esp_rmaker_write_ctx_t *ctx)
{
    (void)device;
    (void)priv_data;
    (void)ctx;

    if (param == armed_param) {

        bool new_armed_state = value.val.b;

        /* Update shared security state atomically */

        taskENTER_CRITICAL(&security_state_mux);

        system_armed = new_armed_state;

        if (!new_armed_state) {
            alarm_active = false;
            buzzer_set(false);
        }

        taskEXIT_CRITICAL(&security_state_mux);

        ESP_LOGI(TAG, "System armed: %s",
                 new_armed_state ? "YES" : "NO");

        report_bool_param(armed_param, new_armed_state);

        if (!new_armed_state) {

            report_bool_param(alarm_param, false);

            oled_show_status(
                "Security System",
                "DISARMED");

        } else {

            oled_show_status(
                "Security System",
                "ARMED");
        }

        return ESP_OK;
    }

    /*
     * Accept writes from either the Security System relay parameter
     * or the standard Smart Home Relay Power parameter.
     * Both RainMaker controls operate the same physical relay.
     */

    if (param == relay_param || param == relay_power_param) {

        relay_set(value.val.b);

        ESP_LOGI(TAG, "Relay switched: %s",
                 relay_state ? "ON" : "OFF");

        /* Keep both RainMaker device states synchronised. */

        report_bool_param(relay_param, relay_state);
        report_bool_param(relay_power_param, relay_state);

        return ESP_OK;
    }

    return ESP_ERR_INVALID_ARG;
}

/* PIR monitoring task */

static void security_monitor_task(void *arg)
{
    (void)arg;

    TickType_t alarm_start_tick = 0;

    ESP_LOGI(TAG, "PIR sensor warm-up started");

    oled_show_status(
        "PIR Warming Up",
        "Please wait");

    vTaskDelay(pdMS_TO_TICKS(PIR_WARMUP_TIME_MS));

    int previous_pir_state = gpio_get_level(PIR_GPIO);

    ESP_LOGI(TAG, "PIR monitoring started");

    oled_show_status(
        "System Ready",
        "Monitoring");

    while (1) {

        int current_pir_state = gpio_get_level(PIR_GPIO);

        motion_detected = (current_pir_state != 0);

        /* Report motion state changes */

        if (motion_detected != (previous_pir_state != 0)) {
            report_bool_param(
                motion_param,
                motion_detected);
        }

        /* Detect a new motion event safely */

        if (current_pir_state == 1 &&
            previous_pir_state == 0) {

            bool alarm_started = false;

            taskENTER_CRITICAL(&security_state_mux);

            if (system_armed) {

                alarm_active = true;
                alarm_start_tick = xTaskGetTickCount();

                buzzer_set(true);

                alarm_started = true;
            }

            taskEXIT_CRITICAL(&security_state_mux);

            if (alarm_started) {

                ESP_LOGW(TAG, "MOTION DETECTED!");

                /* Request a RainMaker notification */

                esp_err_t notify_err =
                    esp_rmaker_param_update_and_notify(
                        alarm_param,
                        esp_rmaker_bool(true));

                if (notify_err != ESP_OK) {
                    ESP_LOGW(TAG,
                             "Alarm notification request failed: %s",
                             esp_err_to_name(notify_err));
                }

                /*
                 * Check whether the alarm is still active.
                 * It may have been cancelled by a disarm command.
                 */

                bool still_active;

                taskENTER_CRITICAL(&security_state_mux);
                still_active = system_armed && alarm_active;
                taskEXIT_CRITICAL(&security_state_mux);

                if (still_active) {
                    oled_show_status(
                        "!!! ALERT !!!",
                        "Motion Detected");
                }
            }
        }

        /*
         * Check the alarm duration without blocking PIR monitoring.
         * Disarming the system also ends an active alarm immediately.
         */

        bool alarm_stopped = false;
        bool armed_snapshot = false;

        taskENTER_CRITICAL(&security_state_mux);

        if (alarm_active &&
            (!system_armed ||
             (xTaskGetTickCount() - alarm_start_tick) >=
             pdMS_TO_TICKS(ALARM_DURATION_MS))) {

            alarm_active = false;
            buzzer_set(false);

            alarm_stopped = true;
            armed_snapshot = system_armed;
        }

        taskEXIT_CRITICAL(&security_state_mux);

        if (alarm_stopped) {

            report_bool_param(alarm_param, false);

            if (armed_snapshot) {

                oled_show_status(
                    "System Armed",
                    "Monitoring");

            } else {

                oled_show_status(
                    "Security System",
                    "DISARMED");
            }
        }

        previous_pir_state = current_pir_state;

        /* Continue checking the PIR sensor every 50 ms */

        vTaskDelay(pdMS_TO_TICKS(PIR_POLL_MS));
    }
}

/* NVS initialisation */

static void initialise_nvs(void)
{
    esp_err_t err = nvs_flash_init();

    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {

        ESP_ERROR_CHECK(nvs_flash_erase());

        err = nvs_flash_init();
    }

    ESP_ERROR_CHECK(err);
}

/* RainMaker initialisation */

static void initialise_rainmaker(void)
{
    esp_rmaker_config_t rainmaker_config = {
        .enable_time_sync = true,
        .local_only = !app_network_provides_network(),
    };

    esp_rmaker_node_t *node = esp_rmaker_node_init(
        &rainmaker_config,
        "Smart Home Security",
        "Smart Home");

    if (node == NULL) {
        ESP_LOGE(TAG, "RainMaker node creation failed");
        abort();
    }

    esp_rmaker_device_t *security_device =
        esp_rmaker_device_create(
            "Security System",
            "esp.device.security",
            NULL);

    if (security_device == NULL) {
        ESP_LOGE(TAG, "Security device creation failed");
        abort();
    }

    /* Motion parameter */

    motion_param = esp_rmaker_param_create(
        "Motion Detected",
        "motion_detected",
        esp_rmaker_bool(false),
        PROP_FLAG_READ);

    /* Alarm parameter */

    alarm_param = esp_rmaker_param_create(
        "Alarm Active",
        "alarm_active",
        esp_rmaker_bool(false),
        PROP_FLAG_READ);

    /* Security armed parameter */

    armed_param = esp_rmaker_param_create(
        "System Armed",
        "system_armed",
        esp_rmaker_bool(true),
        PROP_FLAG_READ | PROP_FLAG_WRITE);

    /* Relay parameter */

    relay_param = esp_rmaker_param_create(
        "Relay",
        "relay",
        esp_rmaker_bool(false),
        PROP_FLAG_READ | PROP_FLAG_WRITE);

    if (!motion_param ||
        !alarm_param ||
        !armed_param ||
        !relay_param) {

        ESP_LOGE(TAG, "RainMaker parameter creation failed");
        abort();
    }

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_param(
            security_device, motion_param));

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_param(
            security_device, alarm_param));

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_param(
            security_device, armed_param));

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_param(
            security_device, relay_param));

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_cb(
            security_device,
            security_write_callback,
            NULL));

    ESP_ERROR_CHECK(
        esp_rmaker_node_add_device(
            node,
            security_device));

    /*
     * Create a separate standard switch device.
     * RainMaker's standard switch model is used by supported
     * voice-assistant integrations.
     */

    relay_device = esp_rmaker_switch_device_create(
        "Smart Home Relay",
        NULL,
        false);

    if (relay_device == NULL) {
        ESP_LOGE(TAG, "Standard relay switch creation failed");
        abort();
    }

    /* The helper creates its mandatory standard Power parameter. */

    relay_power_param = esp_rmaker_device_get_param_by_name(
        relay_device,
        "Power");

    if (relay_power_param == NULL) {
        ESP_LOGE(TAG, "Could not find standard relay Power parameter");
        abort();
    }

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_cb(
            relay_device,
            security_write_callback,
            NULL));

    ESP_ERROR_CHECK(
        esp_rmaker_node_add_device(
            node,
            relay_device));

    /* Enable OTA */

    ESP_ERROR_CHECK(esp_rmaker_ota_enable_default());

    /* Enable Espressif Insights */

    app_insights_enable();

    /* Start RainMaker */

    ESP_ERROR_CHECK(esp_rmaker_start());

    ESP_LOGI(TAG, "RainMaker started");
}

/* Main application */

void app_main(void)
{
    ESP_LOGI(TAG, "Starting Smart Home Automation");

    /* Initialise hardware */

    gpio_init_all();

    oled_init();

    /* Initialise NVS */

    initialise_nvs();

    /* Initialise network */

    app_network_init();

    /* Register RainMaker event handlers */

    ESP_ERROR_CHECK(
        esp_event_handler_register(
            RMAKER_EVENT,
            ESP_EVENT_ANY_ID,
            event_handler,
            NULL));

    ESP_ERROR_CHECK(
        esp_event_handler_register(
            RMAKER_COMMON_EVENT,
            ESP_EVENT_ANY_ID,
            event_handler,
            NULL));

    ESP_ERROR_CHECK(
        esp_event_handler_register(
            APP_NETWORK_EVENT,
            ESP_EVENT_ANY_ID,
            event_handler,
            NULL));

    ESP_ERROR_CHECK(
        esp_event_handler_register(
            RMAKER_OTA_EVENT,
            ESP_EVENT_ANY_ID,
            event_handler,
            NULL));

    /* Reset button configuration
       GPIO10 active low
       Hold 3 seconds: Wi-Fi reset
       Hold 10 seconds: factory reset */

    button_handle_t reset_button =
        app_reset_button_create(GPIO_NUM_10, 0);

    if (reset_button == NULL) {
        ESP_LOGE(TAG, "Reset button creation failed");
        abort();
    }

    ESP_ERROR_CHECK(
        app_reset_button_register(
            reset_button,
            3,
            10));

    /* Initialise RainMaker */

    initialise_rainmaker();

    /* Start security monitoring before network provisioning */

    BaseType_t task_result = xTaskCreate(
        security_monitor_task,
        "security_monitor",
        4096,
        NULL,
        5,
        NULL);

    if (task_result != pdPASS) {
        ESP_LOGE(TAG,
                 "Could not create security monitor task");
        abort();
    }

    ESP_LOGI(TAG,
             "Starting RainMaker network provisioning");

    esp_err_t network_err =
        app_network_start(POP_TYPE_RANDOM);

    if (network_err != ESP_OK) {
        ESP_LOGE(TAG,
                 "Network start failed: %s",
                 esp_err_to_name(network_err));
    }
}
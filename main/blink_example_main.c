/*
 * Smart Home Automation and Security Alerts
 * ESP32-C3 SuperMini, ESP-IDF 6.1, ESP RainMaker (Public Global)
 *
 * RTOS structure:
 *   Task 1: sensor_task  - PIR reading (interrupt + queue driven)
 *   Task 2: cloud_task   - sends all parameter reports to RainMaker
 *   Task 3: notify_task  - decides when to send the push alert
 *   Task 4: voice_task   - relay commands from Google Assistant and the app
 *   Task 5: ota_task     - tracks RainMaker OTA update events
 *   Helper: alarm_task   - buzzer and OLED alarm handling
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"
#include "freertos/timers.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "nvs.h"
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
#define RELAY_GPIO          GPIO_NUM_3      /* drives the room light LED */

#define OLED_SDA_GPIO       GPIO_NUM_6
#define OLED_SCL_GPIO       GPIO_NUM_7
#define OLED_ADDRESS        0x3C

/* Timing and naming */
#define PIR_WARMUP_TIME_MS  30000
#define PIR_DEBOUNCE_MS     50
#define ALARM_DURATION_MS   10000
#define ALERT_COOLDOWN_MS   30000

/*Name of the standard switch device. Voice assistants use this name,
 * for example "Google Assistant, turn on Smart home relay (lights)*/
#define RELAY_DEVICE_NAME   "Smart Home Relay"

#define NVS_NAMESPACE       "smart_home"
#define NVS_KEY_RELAY       "relay"

/* Task stack sizes and priorities */
#define SENSOR_TASK_STACK   4096
#define CLOUD_TASK_STACK    4096
#define NOTIFY_TASK_STACK   4096
#define VOICE_TASK_STACK    4096
#define ALARM_TASK_STACK    4096
#define OTA_TASK_STACK      3072

#define SENSOR_TASK_PRIO    6
#define ALARM_TASK_PRIO     5
#define VOICE_TASK_PRIO     4
#define CLOUD_TASK_PRIO     4
#define NOTIFY_TASK_PRIO    4
#define OTA_TASK_PRIO       3

static const char *TAG = "SMART_HOME";

/* Shared RTOS objects*/
/* Event group bits */
#define EVT_ARMED             (1U << 0)   /* system is armed                  */
#define EVT_ALARM_TRIGGER     (1U << 1)   /* new motion: sound the buzzer     */
#define EVT_NOTIFY_TRIGGER    (1U << 2)   /* new motion: send push alert      */
#define EVT_ALARM_STOP        (1U << 3)   /* stop the buzzer (disarmed)       */
#define EVT_CLOUD_UP          (1U << 4)   /* MQTT connection to RainMaker     */
#define EVT_CLOUD_RECONNECTED (1U << 5)   /* cloud (re)connected: wake notify */
#define EVT_WARMUP_DONE       (1U << 6)   /* PIR warm-up timer has expired    */

static EventGroupHandle_t app_events = NULL;

/* One-shot timer for the PIR warm-up (replaces a blocking delay) */
static TimerHandle_t warmup_timer = NULL;

/* Queue of parameter reports, consumed only by the cloud task */
typedef enum {
    RPT_MOTION,
    RPT_ALARM,
    RPT_ARMED,
    RPT_RELAY,
    RPT_BUZZER,
} report_id_t;

typedef struct {
    report_id_t id;
    bool value;
} report_msg_t;

#define REPORT_QUEUE_LEN    16
static QueueHandle_t report_queue = NULL;

/* Queue of PIR levels, filled from the GPIO interrupt */
#define PIR_QUEUE_LEN       16
static QueueHandle_t pir_queue = NULL;

/* Queue of relay commands (voice assistants and the app), read by the voice task */
#define VOICE_QUEUE_LEN     8
static QueueHandle_t voice_queue = NULL;

/* Queue of RainMaker OTA event ids, read by the OTA task */
#define OTA_QUEUE_LEN       8
static QueueHandle_t ota_queue = NULL;

/* Application state                                                   */
static i2c_master_bus_handle_t i2c_bus;
static ssd1306_handle_t oled;
static SemaphoreHandle_t oled_mutex = NULL;

static volatile bool relay_state = false;
static volatile bool motion_detected = false;
static volatile bool alarm_active = false;
static volatile bool buzzer_alarm = false;   /* buzzer driven by the alarm  */
static volatile bool buzzer_manual = false;  /* buzzer driven from the app  */

static esp_rmaker_param_t *motion_param;
static esp_rmaker_param_t *alarm_param;
static esp_rmaker_param_t *armed_param;
static esp_rmaker_param_t *relay_param;
static esp_rmaker_param_t *buzzer_param;

/* Standard RainMaker switch for voice assistant integrations */
static esp_rmaker_device_t *relay_device;
static esp_rmaker_param_t *relay_power_param;

/* OLED  */
static void oled_show_status(const char *line1, const char *line2)
{
    if (oled == NULL || oled_mutex == NULL) {
        return;
    }

    if (xSemaphoreTake(oled_mutex, portMAX_DELAY) == pdTRUE) {

        ssd1306_clear_screen(oled, 0);

        ssd1306_draw_string(
            oled, 0, 0,
            (const uint8_t *)line1, 12, 0);

        ssd1306_draw_string(
            oled, 0, 20,
            (const uint8_t *)line2, 12, 0);

        ESP_ERROR_CHECK(ssd1306_refresh_gram(oled));

        xSemaphoreGive(oled_mutex);
    }
}

/* Show the normal armed or disarmed screen */
static void oled_show_idle(void)
{
    if (xEventGroupGetBits(app_events) & EVT_ARMED) {
        oled_show_status("System Armed", "Monitoring");
    } else {
        oled_show_status("Security System", "DISARMED");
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

/* Relay state saved in NVS so it is restored after a power cut */

static void relay_state_load(void)
{
    nvs_handle_t handle;
    uint8_t value = 0;

    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u8(handle, NVS_KEY_RELAY, &value);
        nvs_close(handle);
    }

    relay_state = (value != 0);
}

static void relay_state_save(bool on)
{
    nvs_handle_t handle;

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_u8(handle, NVS_KEY_RELAY, on ? 1 : 0);
        nvs_commit(handle);
        nvs_close(handle);
    }
}

/* GPIO helpers  */

static void buzzer_apply(void)
{
    gpio_set_level(BUZZER_GPIO,
                   (buzzer_alarm || buzzer_manual) ? 1 : 0);
}

static void relay_set(bool enabled, bool persist)
{
    relay_state = enabled;
    gpio_set_level(RELAY_GPIO, enabled ? 1 : 0);

    if (persist) {
        relay_state_save(enabled);
    }
}

/* GPIO interrupt: pushes the PIR level into a queue and returns at once */
static void IRAM_ATTR pir_isr_handler(void *arg)
{
    (void)arg;

    int level = gpio_get_level(PIR_GPIO);
    BaseType_t higher_priority_woken = pdFALSE;

    xQueueSendFromISR(pir_queue, &level, &higher_priority_woken);

    if (higher_priority_woken) {
        portYIELD_FROM_ISR();
    }
}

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

    /* Pull-down keeps the PIR input low when idle or disconnected */
    const gpio_config_t pir_config = {
        .pin_bit_mask = (1ULL << PIR_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };

    ESP_ERROR_CHECK(gpio_config(&pir_config));

    ESP_ERROR_CHECK(gpio_set_level(BUZZER_GPIO, 0));
    ESP_ERROR_CHECK(gpio_set_level(RELAY_GPIO, 0));

    /* Interrupt service: it may already be installed by another component */
    esp_err_t err = gpio_install_isr_service(0);

    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(err);
    }

    ESP_ERROR_CHECK(
        gpio_isr_handler_add(PIR_GPIO, pir_isr_handler, NULL));
}

/* Cloud reporting: all RainMaker parameter reports go through here */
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

/* Non-blocking: any task can queue a report without waiting */
static void cloud_report(report_id_t id, bool value)
{
    if (report_queue == NULL) {
        return;
    }

    report_msg_t msg = { .id = id, .value = value };

    if (xQueueSend(report_queue, &msg, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Report queue full, dropped report %d", (int)id);
    }
}

/* Re-send the current state after the cloud connection comes back */
static void cloud_sync_all(void)
{
    cloud_report(RPT_ARMED,
                 (xEventGroupGetBits(app_events) & EVT_ARMED) != 0);
    cloud_report(RPT_ALARM, alarm_active);
    cloud_report(RPT_MOTION, motion_detected);
    cloud_report(RPT_RELAY, relay_state);
    cloud_report(RPT_BUZZER, buzzer_manual);
}

/* Task 2: Cloud communication task */
static void cloud_task(void *arg)
{
    (void)arg;

    report_msg_t msg;

    while (1) {

        if (xQueueReceive(report_queue, &msg, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        switch (msg.id) {

            case RPT_MOTION:
                report_bool_param(motion_param, msg.value);
                break;

            case RPT_ALARM:
                report_bool_param(alarm_param, msg.value);
                break;

            case RPT_ARMED:
                report_bool_param(armed_param, msg.value);
                break;

            case RPT_RELAY:
                /* Keep both RainMaker devices in step */
                report_bool_param(relay_param, msg.value);
                report_bool_param(relay_power_param, msg.value);
                break;

            case RPT_BUZZER:
                report_bool_param(buzzer_param, msg.value);
                break;

            default:
                break;
        }
    }
}

/* Event handler: connectivity recovery without blocking any task      */
static void event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data)
{
    (void)arg;
    (void)event_data;

    if (event_base == RMAKER_COMMON_EVENT) {

        if (event_id == RMAKER_MQTT_EVENT_CONNECTED) {

            ESP_LOGI(TAG, "Cloud connected, syncing state");

            /* CLOUD_RECONNECTED also wakes the notify task so it can
             * send an alert that was held back while offline */
            xEventGroupSetBits(app_events,
                               EVT_CLOUD_UP | EVT_CLOUD_RECONNECTED);
            cloud_sync_all();

        } else if (event_id == RMAKER_MQTT_EVENT_DISCONNECTED) {

            ESP_LOGW(TAG, "Cloud disconnected, waiting for reconnect");

            xEventGroupClearBits(app_events, EVT_CLOUD_UP);
        }

    } else if (event_base == RMAKER_OTA_EVENT) {

        /* Hand the OTA event to the OTA task without blocking */
        int32_t ota_id = event_id;

        if (ota_queue != NULL) {
            xQueueSend(ota_queue, &ota_id, 0);
        }
    }

    ESP_LOGI(TAG,
             "RainMaker event: base=%s, id=%" PRId32,
             event_base,
             event_id);
}


/* RainMaker write callback (remote control from the app or voice)     */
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

        if (new_armed_state) {
            xEventGroupSetBits(app_events, EVT_ARMED);
        } else {
            xEventGroupClearBits(app_events, EVT_ARMED);
            xEventGroupSetBits(app_events, EVT_ALARM_STOP);
        }

        ESP_LOGI(TAG, "System armed: %s",
                 new_armed_state ? "YES" : "NO");

        cloud_report(RPT_ARMED, new_armed_state);

        if (!new_armed_state) {
            cloud_report(RPT_ALARM, false);
        }

        oled_show_status(
            "Security System",
            new_armed_state ? "ARMED" : "DISARMED");

        return ESP_OK;
    }

    /*Relay commands from the Security System relay parameter or the
     standard switch Power parameter ( Google Assistant, app).
     They are handed to the voice task through a queue */

    if (param == relay_param || param == relay_power_param) {

        bool command = value.val.b;

        if (xQueueSend(voice_queue, &command, 0) != pdTRUE) {

            /* Queue full: apply directly so the command is not lost */
            ESP_LOGW(TAG, "Voice queue full, applying relay directly");

            relay_set(command, true);
            cloud_report(RPT_RELAY, relay_state);
        }

        return ESP_OK;
    }

    /* Manual buzzer control from the app */

    if (param == buzzer_param) {

        buzzer_manual = value.val.b;
        buzzer_apply();

        ESP_LOGI(TAG, "Buzzer (manual): %s",
                 buzzer_manual ? "ON" : "OFF");

        cloud_report(RPT_BUZZER, buzzer_manual);

        return ESP_OK;
    }

    return ESP_ERR_INVALID_ARG;
}

/* Warm-up timer callback: runs once when the PIR warm-up time is over */
static void warmup_timer_cb(TimerHandle_t timer)
{
    (void)timer;

    xEventGroupSetBits(app_events, EVT_WARMUP_DONE);
}

/* Task 1: Sensor reading task (interrupt driven)                      */
static void sensor_task(void *arg)
{
    (void)arg;

    ESP_LOGI(TAG, "PIR sensor warm-up started");

    oled_show_status(
        "PIR Warming Up",
        "Please wait");

    /* Event driven: sleep until the warm-up timer sets EVT_WARMUP_DONE.
     * No blocking delay is used. */
    xEventGroupWaitBits(
        app_events,
        EVT_WARMUP_DONE,
        pdFALSE,
        pdFALSE,
        portMAX_DELAY);

    /* Drop any edges that happened during warm-up */
    xQueueReset(pir_queue);

    int last_level = gpio_get_level(PIR_GPIO);

    ESP_LOGI(TAG, "PIR monitoring started");

    oled_show_status(
        "System Ready",
        "Monitoring");

    while (1) {

        int level = 0;

        /* Sleep until the PIR pin changes */
        if (xQueueReceive(pir_queue, &level, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        /* Debounce without a delay: keep collecting edges until the pin
         * has been quiet for PIR_DEBOUNCE_MS, then read the settled level */
        while (xQueueReceive(pir_queue, &level,
                             pdMS_TO_TICKS(PIR_DEBOUNCE_MS)) == pdTRUE) {
            /* discard the extra edge */
        }

        level = gpio_get_level(PIR_GPIO);

        if (level == last_level) {
            continue;
        }

        last_level = level;
        motion_detected = (level != 0);

        cloud_report(RPT_MOTION, motion_detected);

        if (motion_detected &&
            (xEventGroupGetBits(app_events) & EVT_ARMED)) {

            ESP_LOGW(TAG, "MOTION DETECTED!");

            /* Wake the alarm task and the notification task */
            xEventGroupSetBits(
                app_events,
                EVT_ALARM_TRIGGER | EVT_NOTIFY_TRIGGER);
        }
    }
}

/* Task 4: Voice assistant / remote relay control task */

static void voice_task(void *arg)
{
    (void)arg;

    bool command;

    while (1) {

        /* Sleep until a relay command arrives */
        if (xQueueReceive(voice_queue, &command, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        relay_set(command, true);

        ESP_LOGI(TAG, "Relay switched by voice/app command: %s",
                 relay_state ? "ON" : "OFF");

        /* Keep both RainMaker devices in step */
        cloud_report(RPT_RELAY, relay_state);
    }
}

/* Task 5: OTA update task (event driven)
 * RainMaker downloads and installs the firmware in its own task.
 * This task reacts to the OTA events: it logs them and shows the
 * progress on the OLED. */

static void ota_task(void *arg)
{
    (void)arg;

    int32_t ota_id;

    while (1) {

        /* Sleep until an OTA event arrives */
        if (xQueueReceive(ota_queue, &ota_id, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        switch (ota_id) {

            case RMAKER_OTA_EVENT_STARTING:
                ESP_LOGI(TAG, "OTA: download starting");
                oled_show_status("OTA Update", "Downloading...");
                break;

            case RMAKER_OTA_EVENT_IN_PROGRESS:
                ESP_LOGI(TAG, "OTA: in progress");
                break;

            case RMAKER_OTA_EVENT_SUCCESSFUL:
                ESP_LOGI(TAG, "OTA: successful, device will reboot");
                oled_show_status("OTA Update", "Success, reboot");
                break;

            case RMAKER_OTA_EVENT_FAILED:
                ESP_LOGW(TAG, "OTA: failed");
                oled_show_status("OTA Update", "Failed");
                oled_show_idle();
                break;

            default:
                ESP_LOGI(TAG, "OTA: event id %" PRId32, ota_id);
                break;
        }
    }
}


/* Alarm task: buzzer and OLED (event driven, no polling)              */

static void alarm_stop_outputs(void)
{
    buzzer_alarm = false;
    buzzer_apply();

    if (alarm_active) {
        alarm_active = false;
        cloud_report(RPT_ALARM, false);
    }

    oled_show_idle();
}

static void alarm_task(void *arg)
{
    (void)arg;

    while (1) {

        EventBits_t bits = xEventGroupWaitBits(
            app_events,
            EVT_ALARM_TRIGGER | EVT_ALARM_STOP,
            pdTRUE,     /* clear the bits when returning */
            pdFALSE,    /* any one bit is enough         */
            portMAX_DELAY);

        if (bits & EVT_ALARM_STOP) {
            alarm_stop_outputs();
            continue;
        }

        if (!(bits & EVT_ALARM_TRIGGER)) {
            continue;
        }

        if (!(xEventGroupGetBits(app_events) & EVT_ARMED)) {
            continue;
        }

        /* Start the alarm */

        alarm_active = true;
        buzzer_alarm = true;
        buzzer_apply();

        cloud_report(RPT_ALARM, true);
        oled_show_status("!!! ALERT !!!", "Motion Detected");

        /*Keep the buzzer on for ALARM_DURATION_MS. New motion restarts
         * the time, and disarming ends the alarm at once.*/
        while (1) {

            bits = xEventGroupWaitBits(
                app_events,
                EVT_ALARM_TRIGGER | EVT_ALARM_STOP,
                pdTRUE,
                pdFALSE,
                pdMS_TO_TICKS(ALARM_DURATION_MS));

            if (bits & EVT_ALARM_STOP) {
                break;
            }

            if (bits & EVT_ALARM_TRIGGER) {
                continue;   /* restart the countdown */
            }

            break;          /* timed out */
        }

        alarm_stop_outputs();
    }
}

/* Task 3: Push notification task
 * Sends one alert per cooldown period. If the cloud is offline when
 * motion happens, the alert is held back and sent as soon as the
 * cloud connection returns. */

static void notify_task(void *arg)
{
    (void)arg;

    /* Start negative so the first alert is sent immediately */
    int64_t last_alert_us = -((int64_t)ALERT_COOLDOWN_MS * 1000);

    /* True while an alert is waiting for the cloud to come back */
    bool alert_pending = false;

    while (1) {

        EventBits_t bits = xEventGroupWaitBits(
            app_events,
            EVT_NOTIFY_TRIGGER | EVT_CLOUD_RECONNECTED,
            pdTRUE,
            pdFALSE,   /* any one bit is enough */
            portMAX_DELAY);

        bool armed = (xEventGroupGetBits(app_events) & EVT_ARMED) != 0;
        bool want_send = false;

        /* New motion: threshold check is armed and cooldown has passed */
        if (bits & EVT_NOTIFY_TRIGGER) {

            if (armed) {

                int64_t now_us = esp_timer_get_time();

                if ((now_us - last_alert_us) >=
                    ((int64_t)ALERT_COOLDOWN_MS * 1000)) {
                    want_send = true;
                } else {
                    ESP_LOGI(TAG, "Alert suppressed by cooldown");
                }
            }
        }

        /* Cloud is back: deliver an alert that was held back */
        if ((bits & EVT_CLOUD_RECONNECTED) && alert_pending && armed) {
            want_send = true;
        }

        if (!want_send) {
            continue;
        }

        /* Offline: do not start the cooldown, send when the cloud returns */
        if (!(xEventGroupGetBits(app_events) & EVT_CLOUD_UP)) {
            ESP_LOGW(TAG, "Cloud offline, alert held until reconnect");
            alert_pending = true;
            continue;
        }

        esp_err_t err = esp_rmaker_raise_alert("Motion detected!");

        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Alert failed: %s", esp_err_to_name(err));
            alert_pending = true;   /* try again on the next reconnect */
        } else {
            last_alert_us = esp_timer_get_time();
            alert_pending = false;
            ESP_LOGI(TAG, "Push alert sent");
        }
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

/* RainMaker initialisation                                            */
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

    motion_param = esp_rmaker_param_create(
        "Motion Detected",
        "motion_detected",
        esp_rmaker_bool(false),
        PROP_FLAG_READ);

    alarm_param = esp_rmaker_param_create(
        "Alarm Active",
        "alarm_active",
        esp_rmaker_bool(false),
        PROP_FLAG_READ);

    armed_param = esp_rmaker_param_create(
        "System Armed",
        "system_armed",
        esp_rmaker_bool(true),
        PROP_FLAG_READ | PROP_FLAG_WRITE);

    relay_param = esp_rmaker_param_create(
        "Relay",
        "relay",
        esp_rmaker_bool(relay_state),
        PROP_FLAG_READ | PROP_FLAG_WRITE);

    buzzer_param = esp_rmaker_param_create(
        "Buzzer",
        "buzzer",
        esp_rmaker_bool(false),
        PROP_FLAG_READ | PROP_FLAG_WRITE);

    if (!motion_param ||
        !alarm_param ||
        !armed_param ||
        !relay_param ||
        !buzzer_param) {

        ESP_LOGE(TAG, "RainMaker parameter creation failed");
        abort();
    }

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_param(security_device, motion_param));

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_param(security_device, alarm_param));

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_param(security_device, armed_param));

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_param(security_device, relay_param));

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_param(security_device, buzzer_param));

    ESP_ERROR_CHECK(
        esp_rmaker_device_add_cb(
            security_device,
            security_write_callback,
            NULL));

    ESP_ERROR_CHECK(
        esp_rmaker_node_add_device(node, security_device));

    /* switch device for Google Assistant and Alexa.
     * It controls the same relay (the room light LED).*/

    relay_device = esp_rmaker_switch_device_create(
        RELAY_DEVICE_NAME,
        NULL,
        relay_state);

    if (relay_device == NULL) {
        ESP_LOGE(TAG, "Standard relay switch creation failed");
        abort();
    }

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
        esp_rmaker_node_add_device(node, relay_device));

    /* OTA updates (RainMaker runs these in its own task) */

    ESP_ERROR_CHECK(esp_rmaker_ota_enable_default());

    /* Espressif Insights dashboard */

    app_insights_enable();

    ESP_ERROR_CHECK(esp_rmaker_start());

    ESP_LOGI(TAG, "RainMaker started");
}

/* Task creation helper  */

static void create_task_or_abort(
    TaskFunction_t fn,
    const char *name,
    uint32_t stack,
    UBaseType_t prio)
{
    if (xTaskCreate(fn, name, stack, NULL, prio, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Could not create task %s", name);
        abort();
    }
}


/* Main application */

void app_main(void)
{
    ESP_LOGI(TAG, "Starting Smart Home Automation");

    /* Storage first, so the relay state can be restored */

    initialise_nvs();

    /* RTOS objects shared by all tasks */

    app_events = xEventGroupCreate();
    report_queue = xQueueCreate(REPORT_QUEUE_LEN, sizeof(report_msg_t));
    pir_queue = xQueueCreate(PIR_QUEUE_LEN, sizeof(int));
    voice_queue = xQueueCreate(VOICE_QUEUE_LEN, sizeof(bool));
    ota_queue = xQueueCreate(OTA_QUEUE_LEN, sizeof(int32_t));

    warmup_timer = xTimerCreate(
        "pir_warmup",
        pdMS_TO_TICKS(PIR_WARMUP_TIME_MS),
        pdFALSE,            /* one shot */
        NULL,
        warmup_timer_cb);

    if (app_events == NULL ||
        report_queue == NULL ||
        pir_queue == NULL ||
        voice_queue == NULL ||
        ota_queue == NULL ||
        warmup_timer == NULL) {

        ESP_LOGE(TAG, "RTOS object creation failed");
        abort();
    }

    /* System starts armed */

    xEventGroupSetBits(app_events, EVT_ARMED);

    /* Hardware */

    gpio_init_all();

    relay_state_load();
    relay_set(relay_state, false);

    oled_init();

    /* Network */

    app_network_init();

    /* Event handlers for connectivity recovery */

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

    /* RainMaker node, devices and parameters */

    initialise_rainmaker();

    /* Application tasks */

    create_task_or_abort(cloud_task,  "cloud_task",  CLOUD_TASK_STACK,  CLOUD_TASK_PRIO);
    create_task_or_abort(voice_task,  "voice_task",  VOICE_TASK_STACK,  VOICE_TASK_PRIO);
    create_task_or_abort(alarm_task,  "alarm_task",  ALARM_TASK_STACK,  ALARM_TASK_PRIO);
    create_task_or_abort(notify_task, "notify_task", NOTIFY_TASK_STACK, NOTIFY_TASK_PRIO);
    create_task_or_abort(ota_task,    "ota_task",    OTA_TASK_STACK,    OTA_TASK_PRIO);
    create_task_or_abort(sensor_task, "sensor_task", SENSOR_TASK_STACK, SENSOR_TASK_PRIO);

    /* Start the PIR warm-up timer; it sets EVT_WARMUP_DONE when it expires */
    if (xTimerStart(warmup_timer, 0) != pdPASS) {
        ESP_LOGE(TAG, "Could not start PIR warm-up timer");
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
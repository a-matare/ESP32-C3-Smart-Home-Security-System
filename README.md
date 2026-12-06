# ESP32-C3 Smart Home Security System

Smart home automation with security alerts, built on the **ESP32-C3 SuperMini**, **ESP-IDF v6.1**, **FreeRTOS** and **ESP RainMaker**.
A PIR sensor guards the room while the system is armed. Motion sounds a buzzer, shows an alert on an OLED display and sends a push notification to the phone. The room light through a controlled relay from the RainMaker app and by voice through Google Home and Google Assistant.

**Current version: 1.0.1**

- Web report: ` https://a-matare.github.io/ESP32-C3-Smart-Home-Security-System/
  
- Demo video: ` https://drive.google.com/file/d/1sm17DEzCZwbFOiKCsLNXG1POdN_w18iL/view?usp=sharingk
- Author: Farai A. Matare

---

## Features

- Real-time monitoring and control from the **ESP RainMaker** phone app (motion, alert, armed state, light/relay, buzzer)
- **Push notifications** when motion is detected while armed
- **Voice control** of the light with **Google Home / Google Assistant** ("Hey Google, turn On/Off Smart Home Relay")
- **OTA (over-the-air) firmware updates** through RainMaker, using a dual-slot partition layout
- **Espressif Insights** dashboard for uptime, heap, Wi-Fi signal, logs and reboot history
- **Automatic recovery after a power cut**: Wi-Fi reconnects, cloud sync resumes and the light returns to its previous state (saved in NVS)
- **Reset button** (GPIO10): hold 3 s to reset Wi-Fi and re-provision, hold 10 s for a factory reset
- Event-driven **FreeRTOS** design with no blocking delays (queues, event group, software timer, GPIO interrupt)

![Schematic](docs/schematic.png)

## Hardware

| Component | Pin | Purpose |
|---|---|---|
| PIR motion sensor | GPIO4 (input, pull-down, interrupt on any edge) | Detects intruders/motion |
| Buzzer | GPIO5 | Local alarm and manual control |
| Relay module (5V) | GPIO3 | Switches the room light (demonstrated with an LED and 330 ohm series resistor) |
| SSD1306 OLED (I2C, 0x3C) | SDA GPIO6, SCL GPIO7 | Status display |
| Push button | GPIO10 (active low) | Wi-Fi reset and factory reset |

The relay module's 5V input is taken from the board's 5V pin; keep all grounds common. The Green Led is connected to the same 5V

## Software structure

The firmware is in `main/` (single main file) with the RainMaker network helper in `components/rmaker_app_network/`. Tasks communicate only through RTOS objects.

| Task (priority) | Function | Synchronisation |
|---|---|---|
| `sensor_task` (6) | Reads the PIR, 30 s warm-up, 50 ms debounce | GPIO ISR to queue, software timer, event group |
| `alarm_task` (5) | Buzzer and OLED alarm (10 s, restarts on new motion) | Event group with timeout |
| `cloud_task` (4) | Sends all parameter reports to RainMaker | Report queue |
| `notify_task` (4) | Raises push alerts, applies cooldown, holds alerts while offline | Event group |
| `voice_task` (4) | Applies relay commands from the app and Google Assistant, saves state | Voice queue |
| `ota_task` (3) | Tracks OTA events and shows progress on the OLED | OTA queue |

RainMaker devices: **Security System** (Motion Detected, Alarm Active, System Armed, Relay, Buzzer) and a standard **Smart Home Relay** switch used by voice assistants.

## Build and flash

Requirements: ESP-IDF v6.1, ESP32-C3 board, USB cable.

```
idf.py set-target esp32c3
idf.py menuconfig        # check the settings below
idf.py build
idf.py flash monitor
```

Important settings (in `sdkconfig.defaults.esp32c3` / `sdkconfig.defaults`):

```
CONFIG_FREERTOS_TIMER_TASK_STACK_DEPTH=4096
CONFIG_ESP_INSIGHTS_ENABLED=y
CONFIG_ESP_INSIGHTS_CMD_RESP_ENABLED=y
```

The timer task stack of 4096 bytes is required: with the default 2048 bytes the board crashed during TLS/MQTT activity and rebooted.

## Setup and use

1. Flash the firmware and open the serial monitor.
2. Install the **ESP RainMaker** app, sign in, and add the device by scanning the QR code from the log (Bluetooth LE provisioning).
3. Control the light, buzzer and arming state from the app. Motion while armed triggers the buzzer, the OLED alert and a push notification.
4. **Voice:** in the Google Home app, add a device and link **ESP RainMaker** with the same account. The Smart Home Relay then appears as a light you can control by voice. On This use Smart Home Relay which we have in our system using lights ON will not bring the on but Smart Home Relay On will work
5. **Insights:** sign in at https://dashboard.insights.espressif.com with the same account.

## Partition table (4 MB flash)

| Partition | Type | Offset | Size |
|---|---|---|---|
| nvs | data | 0x9000 | 16 KB |
| otadata | data | 0xD000 | 8 KB |
| phy_init | data | 0xF000 | 4 KB |
| ota_0 | app | 0x10000 | 1792 KB |
| ota_1 | app | 0x1D0000 | 1792 KB |
| fctry | data | 0x3F0000 | 24 KB |

There is no factory slot, so both slots are as large as possible for OTA. The application fits with only a small margin, (about 2%, so any new feature must be balanced by savings elsewhere.

## Screenshots

| | |
|---|---|
| ![RainMaker app](docs/app-home.png) | ![Push notification](docs/app-notification.png) |
| ![OLED armed](docs/oled-after.png) | ![OLED alert](docs/oled-alert.png) |
| ![Insights overview](docs/insights-overview.png) | ![Insights metrics](docs/insights-metrics.png) |

## Version history

| Version | Changes |
|---|---|
| 0 | First prototype: PIR polling every 50 ms, blocking 30 s warm-up, unreadable OLED output, relay lost on power cut |
| 1.0.1 | Readable OLED (draw value corrected to 0); interrupt-driven PIR with queue and debounce; six event-driven tasks; relay state saved in NVS; push-alert task with cooldown and offline hold; manual buzzer control; Insights with command response; timer task stack fix; OTA event handling; tuned Wi-Fi recovery |

## Problems solved

- **OLED unreadable:** a drawing value started at 1 instead of 0; corrected, second line repositioned.
- **Reboots and relay dropping out:** stack overflow in the FreeRTOS timer task during TLS/MQTT; fixed by raising the timer task stack to 4096.
- **Phone not showing notifications:** the Samsung S20 did not display alerts; the Samsung S25 does.
- **PIR alerts not arriving:** the delays in the alert path were reduced to the minimum.
- **Flash space:** custom partition table with two large OTA slots, fitting with about 2% margin.
  
## Links

- Web report: ` https://a-matare.github.io/ESP32-C3-Smart-Home-Security-System/
- Demo video: ` [https://drive.google.com/file/d/1sm17DEzCZwbFOiKCsLNXG1POdN_w18iL/view?usp=sharing`](https://drive.google.com/file/d/1sm17DEzCZwbFOiKCsLNXG1POdN_w18iL/view?usp=sharing)
  
- Espressif RainMaker: https://rainmaker.espressif.com
- ESP-IDF: https://docs.espressif.com/projects/esp-idf

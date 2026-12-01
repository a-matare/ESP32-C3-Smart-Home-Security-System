Smart Home Automation with Security Alerts

Platform: ESP32-C3 SuperMini
Framework: ESP-IDF 6.1 (C)
RTOS: FreeRTOS
Cloud platform: Espressif ESP RainMaker

1. Project overview

This project implements a smart home automation and security system using an ESP32-C3 microcontroller. It is designed to monitor motion, activate a local alarm, control a relay remotely, and provide cloud-based monitoring and control through the Espressif RainMaker mobile application.

The firmware is developed in C using ESP-IDF. It uses FreeRTOS for task management and is designed to support remote notifications, OTA firmware updates, device insights and voice-assistant integration.

2. Main features

Motion detection using a PIR sensor.

Local audible alarm using a buzzer.

Relay control through the RainMaker application.

Security-system armed/disarmed control.

OLED status display using an SSD1306 display.

FreeRTOS-based security monitoring.

ESP RainMaker cloud connectivity.

Push-notification support for security events.

OTA update support.

Espressif Insights integration.

Physical button support for connectivity recovery and reset functions.

Testing note: Features that require the physical device, cloud connection or mobile application must be confirmed through hardware testing before being described as fully operational.

3. Hardware components

Component

Purpose

ESP32-C3 SuperMini

Main controller

HC-SR501 PIR sensor

Motion detection

SSD1306 OLED

System status display

Active buzzer

Audible security alarm

Relay module

Switching a connected load

Push button

Reset and recovery interaction

Power supply and wiring

System power and connections

4. Pin assignments

Function

ESP32-C3 GPIO

PIR sensor output

GPIO4

Buzzer control

GPIO5

Relay control

GPIO3

Reset/recovery button

GPIO10

OLED SDA

GPIO6

OLED SCL

GPIO7

Check the wiring and voltage requirements of each module before powering the assembled system. In particular, ensure that the relay and buzzer are driven safely and that the PIR output voltage is suitable for the ESP32-C3 GPIO.

5. Software requirements

ESP-IDF 6.1

ESP32-C3 toolchain and build tools installed through Espressif

Python environment configured by ESP-IDF

Git

Espressif RainMaker mobile application for cloud testing

This project uses native ESP-IDF C development. It does not use the Arduino framework.

6. Project structure

smart-home-automation-esp32c3/
├── main/
│   ├── blink_example_main.c
│   └── CMakeLists.txt
├── components/
├── docs/
│   ├── images/
│   ├── hardware-design.md
│   ├── system-architecture.md
│   └── test-results.md
├── partitions.csv
├── sdkconfig.defaults
├── dependencies.lock
├── CMakeLists.txt
├── .gitignore
├── LICENSE
└── README.md

Some entries, such as components/, sdkconfig.defaults and dependencies.lock, should be included only if they exist in the actual project directory.

7. Building the firmware

Open an ESP-IDF 6.1 PowerShell environment, navigate to the project directory, and run:

idf.py set-target esp32c3
idf.py build

The build output is generated in the build directory.

The current recorded build completed successfully. The application image was approximately 1.78 MB, with approximately 3% of the configured application partition remaining.

8. Partition configuration

The project uses a custom partition table containing:

NVS storage

OTA metadata

PHY initialisation data

Two OTA application partitions

A factory data partition

The partition table was generated successfully. The custom partition table must be included when preparing the initial device programming process.

9. Cloud integration

ESP RainMaker is used as the intended cloud platform for remote device monitoring and control.

The firmware is configured with a security-system device and a relay device. Security parameters include motion detection, alarm status and armed status. The relay exposes a remotely controllable power state.

Cloud claiming, remote operation and mobile application behaviour must be verified on the physical device.

10. Notifications, OTA and Insights

The firmware includes configuration and integration for:

RainMaker security-event notifications.

OTA firmware update support.

Espressif Insights diagnostics.

Successful compilation does not by itself prove that notifications are delivered, OTA updates complete or diagnostic information appears in the cloud dashboard. These functions require practical verification.

11. Current development status

Item

Status

ESP-IDF C firmware

Implemented

FreeRTOS security monitoring

Implemented

OLED interface

Implemented in firmware

PIR alarm logic

Implemented in firmware

RainMaker integration

Configured

Custom partition table

Generated successfully

Firmware build

Successful

Physical sensor testing

Pending

Relay and buzzer testing

Pending

RainMaker device claiming

Pending

Push-notification testing

Pending

Voice-assistant testing

Pending

OTA update testing

Pending

Insights dashboard verification

Pending

Wi-Fi recovery testing

Pending

12. Safety and testing

Do not connect mains-voltage equipment directly to the ESP32. Use an appropriately rated relay module and follow electrical safety practices. Verify module voltage levels and common ground requirements before connecting GPIO signals.

Hardware testing and cloud acceptance testing will be documented after the physical system is assembled and tested.

13. Project objective

The objective is to develop a connected smart home security and automation system that combines local sensing and alarm functions with cloud-based monitoring, remote control, diagnostics and maintainable firmware updates.

14. Project status disclaimer

This repository documents the software development stage. The firmware has built successfully, but features requiring the physical ESP32-C3, connected sensors, RainMaker cloud service or mobile application remain subject to testing. Results will be updated as tests are completed.

15. Author and project information

Student: [Insert your name]

Institution: [Insert institution]

Course/module: [Insert course or module]

Supervisor: [Insert supervisor]

Project: Smart Home Automation with Security Alerts

Year: 2026
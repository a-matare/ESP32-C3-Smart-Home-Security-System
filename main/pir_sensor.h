#ifndef PIR_SENSOR_H
#define PIR_SENSOR_H

#include "esp_err.h"
#include <stdbool.h>

esp_err_t pir_sensor_init(void);
bool pir_sensor_is_motion_detected(void);

#endif
#pragma once

#include "door.h"

typedef struct {

} locker_config_t;

typedef struct locker_t locker_t;
typedef struct locker_t* locker_handle_t;

esp_err_t locker_create(const locker_config_t* config, locker_handle_t* ret_handle);
esp_err_t locker_setup(locker_handle_t locker, i2c_master_bus_handle_t bus_handle);
esp_err_t locker_open_door(locker_handle_t locker, uint8_t door_index);
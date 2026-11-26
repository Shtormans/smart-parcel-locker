#pragma once

#include "esp_err.h"
#include "driver/i2c_master.h"

#define DOOR_I2C_MIN_ADDR 0x20
#define DOOR_I2C_MAX_ADDR 0x27
#define DOOR_I2C_ADDR_EXCEPTIONS_CNT 1
#define DOOR_I2C_POSSIBLE_ADDR_CNT (DOOR_I2C_MAX_ADDR - DOOR_I2C_MIN_ADDR - DOOR_I2C_ADDR_EXCEPTIONS_CNT + 1)

typedef struct {
    i2c_master_dev_handle_t device;
} door_config_t;

typedef struct door_t door_t;
typedef door_t* door_handle_t;

typedef enum {
    DOOR_LOCK_STATUS_OPEN = 0,
    DOOR_LOCK_STATUS_CLOSED = 1
} door_lock_status_t;

esp_err_t door_create(const door_config_t* config, door_handle_t* ret_handle);
esp_err_t door_del(door_handle_t door);
esp_err_t door_setup(door_handle_t door);
esp_err_t door_lock_write_status(door_handle_t door, door_lock_status_t status);
esp_err_t door_lock_open(door_handle_t door);

bool door_i2c_addr_is_correct(uint8_t addr);
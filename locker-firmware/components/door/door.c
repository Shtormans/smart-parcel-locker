#include <stdio.h>
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "app_macros.h"

#include "door.h"

#define I2C_DIRECTION_A 0x00  
#define I2C_DIRECTION_B 0x01  
#define I2C_WRITE_A 0x12  
#define I2C_WRITE_B 0x13  

#define LOCK_REGISTER I2C_WRITE_A
#define LOCK_PIN 0
#define LOCK_IMPULSE_TIME 200

#define MS_TO_US(time_in_ms) (time_in_ms * 1000)

static const char* TAG = "door";
static const uint8_t i2c_addr_exceptions[] = {0x24};

struct door_t {
    i2c_master_dev_handle_t device;
    esp_timer_handle_t close_timer;
};

static void door_close_timer_callback(void* arg)
{
    door_handle_t door = (door_handle_t)arg;
    door_lock_write_status(door, DOOR_LOCK_STATUS_CLOSED);
}

static esp_err_t door_write_register(door_handle_t door, uint8_t reg, uint8_t value)
{
    uint8_t write_buf[] = {reg, value};
    size_t length = sizeof(write_buf);

    RETURN_ON_ERROR(i2c_master_transmit(door->device, write_buf, length, -1));

    return ESP_OK;
}

bool door_i2c_addr_is_correct(uint8_t addr)
{
    if (addr < DOOR_I2C_MIN_ADDR || addr > DOOR_I2C_MAX_ADDR) {
        return false;
    }

    size_t exception_cnt = sizeof(i2c_addr_exceptions);
    for (int i = 0; i < exception_cnt; i++) {
        if (addr == i2c_addr_exceptions[i]) {
            return false;
        }
    }

    return true;
}

esp_err_t door_create(const door_config_t* config, door_handle_t* ret_handle)
{
    door_t* door = calloc(1, sizeof(door_t));
    door->device = config->device;

    *ret_handle = door;

    return ESP_OK;
}

esp_err_t door_del(door_handle_t door)
{
    ESP_RETURN_ON_FALSE(door != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid arguments");

    free(door);
    return ESP_OK;
}

esp_err_t door_setup(door_handle_t door)
{
    RETURN_ON_ERROR(door_write_register(door, I2C_DIRECTION_A, 0x00));
    RETURN_ON_ERROR(door_write_register(door, I2C_DIRECTION_B, 0x00));

    RETURN_ON_ERROR(door_write_register(door, I2C_WRITE_A, 0x01));
    RETURN_ON_ERROR(door_write_register(door, I2C_WRITE_B, 0x00));

    const esp_timer_create_args_t timer_args = {
        .callback = &door_close_timer_callback,
        .arg = (void*)door,
        .name = "door_close_timer"
    };
    RETURN_ON_ERROR(esp_timer_create(&timer_args, &door->close_timer));

    return ESP_OK;
}

esp_err_t door_lock_write_status(door_handle_t door, door_lock_status_t status)
{
    ESP_RETURN_ON_FALSE(door != NULL, ESP_ERR_INVALID_ARG, TAG, "Door is not initialized");

    uint8_t register_value = status << LOCK_PIN;
    return door_write_register(door, LOCK_REGISTER, register_value);
}

esp_err_t door_lock_open(door_handle_t door)
{
    ESP_RETURN_ON_FALSE(door != NULL, ESP_ERR_INVALID_ARG, TAG, "Door is not initialized");

    if (door == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_timer_stop(door->close_timer);

    RETURN_ON_ERROR(door_lock_write_status(door, DOOR_LOCK_STATUS_OPEN));
    RETURN_ON_ERROR(esp_timer_start_once(door->close_timer, MS_TO_US(LOCK_IMPULSE_TIME)));

    return ESP_OK;
}
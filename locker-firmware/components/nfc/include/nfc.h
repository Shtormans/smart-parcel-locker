#pragma once

#include "esp_err.h"
#include "driver/i2c_master.h"

typedef struct nfc_device_t nfc_device_t;
typedef nfc_device_t* nfc_device_handle_t;

typedef void (*nfc_message_handler_t)(const char* message);

typedef struct {
    i2c_master_bus_handle_t i2c_bus;
    nfc_message_handler_t message_handler;
} nfc_device_config_t;

esp_err_t nfc_device_create(nfc_device_config_t* config, nfc_device_handle_t* ret_handle);
esp_err_t nfc_device_start_scanning(nfc_device_handle_t device);
esp_err_t nfc_device_stop_scanning(nfc_device_handle_t device);
esp_err_t nfc_device_destroy(nfc_device_handle_t device);
#include <stdio.h>
#include "esp_err.h"
#include "esp_check.h"
#include "app_macros.h"

#include "locker.h"

#define I2C_PROBE_TIMEOUT_MS 20
#define I2C_DEFAULT_FREQUENCY (100 * 1000)

static const char* TAG = "locker";
#define MAX_DOOR_CNT (DOOR_I2C_POSSIBLE_ADDR_CNT)

typedef enum : uint8_t {
    LOCKER_DOOR_STATUS_OFFLINE = 0,
    LOCKER_DOOR_STATUS_ONLINE = 1,
} locker_door_status_t;

typedef struct {
    door_handle_t door_handle;
    locker_door_status_t status;
    esp_err_t last_err; 
} locker_door_item_t;

struct locker_t {
    locker_door_item_t door_list[MAX_DOOR_CNT];
};

typedef struct {
    uint8_t device_addr;
    bool is_connected;
    esp_err_t err;
} locker_door_scan_result_t;

static esp_err_t locker_scan_doors(i2c_master_bus_handle_t bus_handle, locker_door_scan_result_t* results, size_t max_results, size_t* out_connected_count)
{
    ESP_RETURN_ON_FALSE(bus_handle != NULL && results != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid arguments");
    ESP_RETURN_ON_FALSE(MAX_DOOR_CNT <= max_results, ESP_ERR_INVALID_SIZE, TAG, "Result buffer too small");

    size_t connected_count = 0;
    size_t index = 0;

    for (uint8_t addr = DOOR_I2C_MIN_ADDR; addr <= DOOR_I2C_MAX_ADDR; addr++) {
        if (!door_i2c_addr_is_correct(addr)) {
            continue;
        }

        esp_err_t err = i2c_master_probe(bus_handle, addr, I2C_PROBE_TIMEOUT_MS);
        if (err == ESP_ERR_TIMEOUT) {
            ESP_LOGE(TAG, "I2C bus timeout at 0x%02X (check SDA/SCL pull-ups or shorts)", addr);
            return err;
        }

        bool is_connected = (err == ESP_OK);
        if (is_connected) {
            connected_count++;
        }

        results[index] = (locker_door_scan_result_t) {
            .device_addr = addr,
            .is_connected = is_connected,
            .err = err
        };

        index++;
    }

    if (out_connected_count != NULL) {
        *out_connected_count = connected_count;
    }

    return ESP_OK;
}

esp_err_t locker_create(const locker_config_t* config, locker_handle_t* ret_handle)
{
    locker_t* locker = calloc(1, sizeof(locker_t));
    *ret_handle = locker;

    return ESP_OK;
}

esp_err_t locker_setup(locker_handle_t locker, i2c_master_bus_handle_t bus_handle)
{
    ESP_RETURN_ON_FALSE(locker != NULL && bus_handle != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid arguments");

    esp_err_t overall_err = ESP_OK;
    uint8_t ready_count = 0;

    locker_door_scan_result_t scan_results[MAX_DOOR_CNT] = {0};
    size_t connected_count = 0;

    RETURN_ON_ERROR(locker_scan_doors(bus_handle, scan_results, MAX_DOOR_CNT, &connected_count));
    ESP_RETURN_ON_FALSE(connected_count > 0, ESP_ERR_INVALID_RESPONSE, TAG, "There are no connected doors");
    
    for (uint8_t index = 0; index < MAX_DOOR_CNT; index++) {
        locker_door_item_t* current = &locker->door_list[index];
        locker_door_scan_result_t scan = scan_results[index];

        current->door_handle = NULL;

        if (!scan.is_connected) {
            current->status = LOCKER_DOOR_STATUS_OFFLINE;
            current->last_err = scan.err;

             ESP_LOGI(TAG, "Door [%u] (addr 0x%02X) not connected - marking offline",
                     index, scan.device_addr);

            continue;
        }

        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = scan.device_addr,
            .scl_speed_hz = I2C_DEFAULT_FREQUENCY
        };

        i2c_master_dev_handle_t dev_handle = NULL;
        door_handle_t door_handle = NULL;

        esp_err_t err = i2c_master_bus_add_device(bus_handle, &dev_cfg, &dev_handle);
        if (err == ESP_OK) {
            door_config_t door_cfg = {
                .device = dev_handle,
            };
            err = door_create(&door_cfg, &door_handle);
        }

        if (err == ESP_OK) {
            err = door_setup(door_handle);
        }

        if (err != ESP_OK) {
            if (door_handle != NULL) {
                door_del(door_handle);
            } else if (dev_handle != NULL) {
                i2c_master_bus_rm_device(dev_handle);
            }

            current->status = LOCKER_DOOR_STATUS_OFFLINE;
            current->last_err = err;
            overall_err = err;

            ESP_LOGE(TAG, "Door [%u] (addr 0x%02X) setup failed (%s) - marking offline",
                     index, scan.device_addr, esp_err_to_name(err));
        } else {
            current->door_handle = door_handle;
            current->status = LOCKER_DOOR_STATUS_ONLINE;
            current->last_err = ESP_OK;
            ready_count++;

            ESP_LOGI(TAG, "Door [%u] (addr 0x%02X) setup succeeded - marking online",
                     index, scan.device_addr);
        }
    }

    if  (ready_count == 0) {
        ESP_LOGE(TAG, "All doors failed to initialize");
        return overall_err;
    }

    return ESP_OK;
}

esp_err_t locker_open_door(locker_handle_t locker, uint8_t door_index)
{
    ESP_RETURN_ON_FALSE(door_index < MAX_DOOR_CNT, ESP_ERR_INVALID_ARG, TAG, "Door index is invalid");
    
    locker_door_item_t door_item = locker->door_list[door_index];
    ESP_RETURN_ON_FALSE(door_item.status == LOCKER_DOOR_STATUS_ONLINE, ESP_ERR_INVALID_ARG, TAG, "Door is not connected");
    
    return door_lock_open(door_item.door_handle);
}
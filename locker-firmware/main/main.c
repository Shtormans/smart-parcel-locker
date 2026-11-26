#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "door.h"
#include "locker.h"
#include "ws_client.h"
#include "nfc.h"
#include "esp_mac.h"

#define I2C_PORT I2C_NUM_0
#define I2C_SDA_PIN GPIO_NUM_8
#define I2C_SCL_PIN GPIO_NUM_9

#define SSID "TP-Link_0C3D"
#define PASSWORD "22122004"
#define WEBSOCKET_URI "ws://192.168.0.183:8080"

static const char *TAG = "MAIN";

static i2c_master_bus_handle_t bus_handle;
static locker_handle_t locker_handle;
static ws_client_handle_t ws_client;
static nfc_device_handle_t nfc_device_handle;

static void wifi_event_handler(void* event_handler_arg, esp_event_base_t event_base, int32_t event_id, void* event_data)
{
    const char* tag = "WIFI";

    switch (event_id) {
    case WIFI_EVENT_STA_START:
        ESP_LOGI(tag, "WiFi connection...");
        break;
    case WIFI_EVENT_STA_CONNECTED:
        ESP_LOGI(tag, "WiFi connected");
        break;
    case WIFI_EVENT_STA_DISCONNECTED:
        wifi_event_sta_disconnected_t *disc = (wifi_event_sta_disconnected_t *)event_data;
        ESP_LOGW("WIFI", "Disconnected, reason=%d, retrying...", disc->reason);
        break;
    case IP_EVENT_STA_GOT_IP:
        ESP_LOGI(tag, "WiFi got IP");
        break;
    default:
        break;
    }
}

static void wifi_connection(void)
{
    nvs_flash_init();

    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t wifi_init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&wifi_init_cfg);

    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL);

    wifi_config_t wifi_cfg = {
        .sta = {
            .ssid = SSID,
            .password = PASSWORD
        }
    };

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_wifi_start();
    esp_wifi_connect();
}

static void i2c_bus_init(void) 
{
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_PORT,
        .sda_io_num = I2C_SDA_PIN,
        .scl_io_num = I2C_SCL_PIN,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus_handle));
}

static void on_command_locker_open_door(const ws_command_open_door_params_t *params)
{
    ESP_LOGI(TAG, "Opening door #%u...", params->door_index);
    locker_open_door(locker_handle, params->door_index);
}

static void on_ws_command(ws_command_t command, const ws_command_params_t *params)
{
    switch (command) {
        case WS_COMMAND_OPEN_DOOR:
            on_command_locker_open_door(&params->open_door);     
            break;

        case WS_COMMAND_OPEN_DOORS_ALL:
            ESP_LOGI(TAG, "Opening all doors");
            break;
    }
}

static void on_ws_connected(ws_client_handle_t ws_client) {
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);

    char msg[64];
    snprintf(msg, sizeof(msg),
             "{\"device_id\":\"%02x%02x%02x%02x%02x%02x\"}",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    ESP_LOGI("MAIN", "Sending registration: %s", msg);
    ws_client_send_text(ws_client, msg);
}

static void ws_init(void)
{
    ws_client_config_t ws_cfg = {
        .uri = WEBSOCKET_URI,
        .command_handler = on_ws_command,
        .on_connected = on_ws_connected
    };

    ESP_ERROR_CHECK(ws_client_start(&ws_cfg, &ws_client));
}

static void locker_init(void)
{
    locker_config_t locker_cfg = {};

    ESP_ERROR_CHECK(locker_create(&locker_cfg, &locker_handle));
    ESP_ERROR_CHECK(locker_setup(locker_handle, bus_handle));
}

static void on_nfc_message(const char* message)
{
    if (message == NULL || message[0] == '\0') {
        return;
    }

    if (!ws_client_is_connected(ws_client)) {
        ESP_LOGW(TAG, "WebSocket disconnected, cannot send JWT");
        return;
    }

    char msg[320];
    int written = snprintf(msg, sizeof(msg), "{\"jwt\":\"%s\"}", message);
    if (written < 0 || (size_t)written >= sizeof(msg)) {
        ESP_LOGE(TAG, "JWT too long for buffer (%d bytes)", written);
        return;
    }

    ESP_LOGI(TAG, "Forwarding JWT to server...");
    ws_client_send_text(ws_client, msg);
}

static void nfc_device_init(void)
{
    nfc_device_config_t nfc_device_cfg = {
        .i2c_bus = bus_handle,
        .message_handler = on_nfc_message
    };

    ESP_ERROR_CHECK(nfc_device_create(&nfc_device_cfg, &nfc_device_handle));
    ESP_ERROR_CHECK(nfc_device_start_scanning(nfc_device_handle));
}

void app_main(void)
{
    wifi_connection();
    vTaskDelay(pdMS_TO_TICKS(1000));

    i2c_bus_init();
    locker_init();
    nfc_device_init();
    
    ws_init();

    while(1) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

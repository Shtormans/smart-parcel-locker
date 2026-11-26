#include <stdio.h>
#include "esp_websocket_client.h"
#include "cJSON.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "ws_client.h"

struct ws_client_t {
    ws_command_handler_t command_handler;
    ws_connected_handler_t on_connected;
    ws_disconnected_handler_t on_disconnected;
    esp_websocket_client_handle_t client;
};

static const char *TAG = "WS_CLIENT";

static esp_err_t handle_ws_command(ws_client_handle_t ws_client, const char* payload, int len)
{
    esp_err_t ret = ESP_OK;
    
    cJSON* root = cJSON_ParseWithLength(payload, len);
    ESP_RETURN_ON_FALSE(root != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid JSON received");

    cJSON* cmd = cJSON_GetObjectItemCaseSensitive(root, "cmd");
    cJSON* params = cJSON_GetObjectItemCaseSensitive(root, "params");

    ESP_GOTO_ON_FALSE((cJSON_IsNumber(cmd)), ESP_ERR_INVALID_ARG, cleanup, TAG, "Command is invalid");

    ws_command_t ws_command = cmd->valueint;
    ws_command_params_t parsed_params = {0};
    
    switch (ws_command) {
        case WS_COMMAND_OPEN_DOOR:
            ESP_GOTO_ON_FALSE(cJSON_IsObject(params), ESP_ERR_INVALID_ARG, cleanup, TAG, "Missing params object");
            cJSON* door_index = cJSON_GetObjectItemCaseSensitive(params, "door_index");
            ESP_GOTO_ON_FALSE((cJSON_IsNumber(door_index)), ESP_ERR_INVALID_ARG, cleanup, TAG, "Door index parameter is invalid");

            parsed_params.open_door.door_index = (uint8_t)door_index->valueint;
            break;

        default:
            ESP_LOGW(TAG, "Unknown command: %d", ws_command);
            break;
    }

    if (ws_client->command_handler != NULL) {
        ws_client->command_handler(ws_command, &parsed_params);
    }

cleanup:
    cJSON_Delete(root);
    return ret;
}

static void websocket_event_handler(void* handler_args, esp_event_base_t base, int32_t event_id, void* event_data)
{
    esp_websocket_event_data_t* data = (esp_websocket_event_data_t*)event_data;
    ws_client_handle_t ws_client = (ws_client_handle_t)handler_args;

    switch (event_id) {
        case WEBSOCKET_EVENT_CONNECTED:
            ESP_LOGI(TAG, "WebSocket connected");
            if (ws_client->on_connected != NULL) {
                ws_client->on_connected(ws_client);
            }
            break;

        case WEBSOCKET_EVENT_DISCONNECTED:
            ESP_LOGW(TAG, "WebSocket disconnected");
            if (ws_client->on_disconnected != NULL) {
                ws_client->on_disconnected(ws_client);
            }
            break;

        case WEBSOCKET_EVENT_DATA:
            if (data != NULL && data->op_code == 0x01 && data->data_len > 0 && data->data_ptr != NULL) {
                ESP_LOGI(TAG, "Received: %.*s", data->data_len, (const char *)data->data_ptr);
                handle_ws_command(ws_client, data->data_ptr, data->data_len);
            }
            break;

        case WEBSOCKET_EVENT_ERROR:
            ESP_LOGE(TAG, "WebSocket error");
            break;

        default:
            break;
    }
}

esp_err_t ws_client_start(const ws_client_config_t* config, ws_client_handle_t* out_handle)
{
    ESP_RETURN_ON_FALSE(config != NULL && config->uri != NULL && out_handle != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid config");

    ws_client_handle_t ws_client = calloc(1, sizeof(ws_client_t));
    ESP_RETURN_ON_FALSE(ws_client != NULL, ESP_ERR_NO_MEM, TAG, "Out of memory");

    ws_client->command_handler = config->command_handler;
    ws_client->on_connected = config->on_connected;
    ws_client->on_disconnected = config->on_disconnected;

    esp_websocket_client_config_t websocket_cfg = {
        .uri = config->uri,
        .buffer_size = 1024,
    };

    ws_client->client = esp_websocket_client_init(&websocket_cfg);
    if (ws_client->client == NULL) {
        free(ws_client);
        return ESP_FAIL;
    }

    esp_websocket_register_events(ws_client->client, WEBSOCKET_EVENT_ANY, websocket_event_handler, ws_client);
    
    esp_err_t err = esp_websocket_client_start(ws_client->client);
    if (err != ESP_OK) {
        esp_websocket_client_destroy(ws_client->client);
        free(ws_client);
        return err;
    }

    *out_handle = ws_client;
    return ESP_OK;
}

esp_err_t ws_client_send_text(ws_client_handle_t handle, const char *text)
{
    ESP_RETURN_ON_FALSE(handle != NULL && text != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid argument");
    ESP_RETURN_ON_FALSE(esp_websocket_client_is_connected(handle->client), ESP_ERR_INVALID_STATE, TAG, "Client is not connected");

    int sent = esp_websocket_client_send_text(handle->client, text, strlen(text), pdMS_TO_TICKS(2000));
    return (sent >= 0) ? ESP_OK : ESP_FAIL;
}

bool ws_client_is_connected(ws_client_handle_t handle)
{
    if (handle == NULL || handle->client == NULL) {
        return false;
    }

    return esp_websocket_client_is_connected(handle->client);
}

esp_err_t ws_client_stop(ws_client_handle_t handle)
{
    ESP_RETURN_ON_FALSE(handle != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid handle");

    if (handle->client != NULL) {
        esp_websocket_client_stop(handle->client);
        esp_websocket_client_destroy(handle->client);
    }

    free(handle);
    return ESP_OK;
}
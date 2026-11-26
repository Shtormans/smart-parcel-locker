#pragma once

typedef enum {
    WS_COMMAND_OPEN_DOOR = 0,
    WS_COMMAND_OPEN_DOORS_ALL = 1
} ws_command_t;

typedef struct ws_client_t ws_client_t;
typedef ws_client_t* ws_client_handle_t;

typedef struct {
    uint8_t door_index;
} ws_command_open_door_params_t;

typedef union {
    ws_command_open_door_params_t open_door;
} ws_command_params_t;

typedef void (*ws_command_handler_t)(ws_command_t command, const ws_command_params_t *params);
typedef void (*ws_connected_handler_t)(ws_client_handle_t client);
typedef void (*ws_disconnected_handler_t)(ws_client_handle_t client);

typedef struct {
    char* uri;
    ws_command_handler_t command_handler;
    ws_connected_handler_t on_connected;
    ws_disconnected_handler_t on_disconnected;
} ws_client_config_t;

esp_err_t ws_client_start(const ws_client_config_t *config, ws_client_handle_t *out_handle);
esp_err_t ws_client_send_text(ws_client_handle_t handle, const char *text);
bool ws_client_is_connected(ws_client_handle_t handle);
esp_err_t ws_client_stop(ws_client_handle_t handle);
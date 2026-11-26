#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "app_macros.h"

#include "nfc.h"

/* Hardware & Timing Constants */
#define PN532_I2C_ADDR                  0x24
#define PN532_POLLING_TIMEOUT_MS        500
#define PN532_POLL_INTERVAL_MS          10
#define PN532_WRITE_TIMEOUT_MS          100
#define PN532_READ_TIMEOUT_MS           50
#define PN532_READ_DELAY_MS             15
#define PN532_WAKE_UP_DELAY_US          2000
#define PN532_SCL_TIMEOUT_US            50000
#define PN532_MAX_FRAME_SIZE            255
#define PN532_ACK_FRAME_READ_LEN        7

/* PN532 Frame Structure & Checksum Constants */
#define PN532_PREAMBLE                  0x00
#define PN532_STARTCODE1                0x00
#define PN532_STARTCODE2                0xFF
#define PN532_POSTAMBLE                 0x00
#define PN532_HOST_TO_PN532             0xD4
#define PN532_PN532_TO_HOST             0xD5
#define PN532_STATUS_READY              0x01
#define PN532_ACK_LEN_BYTE              0x00
#define PN532_ACK_LCS_BYTE              0xFF
#define PN532_MIN_NORMAL_FRAME_LEN      2

/* PN532 Frame Byte Offsets (on I2C Read including Status Byte) */
#define PN532_RX_OFFSET_STATUS          0
#define PN532_RX_OFFSET_PREAMBLE        1
#define PN532_RX_OFFSET_START1          2
#define PN532_RX_OFFSET_START2          3
#define PN532_RX_OFFSET_LEN             4
#define PN532_RX_OFFSET_LCS             5
#define PN532_RX_OFFSET_TFI             6
#define PN532_RX_OFFSET_DATA            7

/* PN532 Commands & Response Codes */
#define PN532_CMD_SAMCONFIGURATION      0x14
#define PN532_RSP_SAMCONFIGURATION      0x15
#define PN532_CMD_INLISTPASSIVETARGET   0x4A
#define PN532_RSP_INLISTPASSIVETARGET   0x4B
#define PN532_CMD_INDATAEXCHANGE        0x40
#define PN532_RSP_INDATAEXCHANGE        0x41

/* SAMConfiguration & Target Polling Parameters */
#define PN532_SAM_MODE_NORMAL           0x01
#define PN532_SAM_TIMEOUT_1S            0x14    /* 20 * 50ms = 1000ms */
#define PN532_SAM_IRQ_ENABLE            0x01
#define PN532_MAX_TARGETS               0x01
#define PN532_BAUD_106KBPS_ISO14443A    0x00
#define PN532_ERR_NONE                  0x00

/* ISO/IEC 7816-4 APDU Constants */
#define ISO7816_CLA_STANDARD            0x00
#define ISO7816_INS_SELECT              0xA4
#define ISO7816_P1_SELECT_BY_NAME       0x04
#define ISO7816_P2_FIRST_OR_ONLY        0x00
#define ISO7816_LE_MAX_RESPONSE         0x00
#define ISO7816_SW1_OK                  0x90
#define ISO7816_SW2_OK                  0x00
#define ISO7816_STATUS_WORDS_LEN        2

#define I2C_DEFAULT_FREQUENCY (100 * 1000)

#define NFC_SCAN_COOLDOWN 150
#define NFC_SCAN_COOLDOWN_ON_SUCCESS 1500
#define NFC_SCAN_TASK_STACK_SIZE 4096
#define NFC_SCAN_TASK_PRIORITY   5
#define NFC_TOKEN_MAX_LEN        256
#define NFC_REMOVAL_CONFIRM_COUNT 3

struct nfc_device_t {
    i2c_master_dev_handle_t i2c_device;
    i2c_master_bus_handle_t i2c_bus;
    nfc_message_handler_t message_handler;
    TaskHandle_t scan_task;
    volatile bool is_scanning;
};

static const char *TAG = "NFC";
static const uint8_t LOCKER_AID[] = {0xF0, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};

static esp_err_t nfc_write_command(nfc_device_handle_t device, const uint8_t* cmd, uint8_t cmd_len)
{
    uint8_t frame[PN532_MAX_FRAME_SIZE];
    uint8_t len = cmd_len + 1;
    uint8_t lcs = (uint8_t)(~len + 1);

    uint8_t sum = PN532_HOST_TO_PN532;
    for (uint8_t i = 0; i < cmd_len; i++) {
        sum += cmd[i];
    }
    uint8_t dcs = (uint8_t)(~sum + 1);

    int idx = 0;
    frame[idx++] = PN532_PREAMBLE;
    frame[idx++] = PN532_STARTCODE1;
    frame[idx++] = PN532_STARTCODE2;
    frame[idx++] = len;
    frame[idx++] = lcs;
    frame[idx++] = PN532_HOST_TO_PN532;

    memcpy(&frame[idx], cmd, cmd_len);
    idx += cmd_len;

    frame[idx++] = dcs;
    frame[idx++] = PN532_POSTAMBLE;
    
    return i2c_master_transmit(device->i2c_device, frame, idx, PN532_WRITE_TIMEOUT_MS);
}

static int nfc_read_response(nfc_device_handle_t device, uint8_t *out_buf, size_t max_len)
{
    uint8_t rx[PN532_MAX_FRAME_SIZE] = {0};
    int elapsed_ms = 0;

    while (elapsed_ms < PN532_POLLING_TIMEOUT_MS) {
        if (i2c_master_receive(device->i2c_device, rx, PN532_ACK_FRAME_READ_LEN, PN532_READ_TIMEOUT_MS) == ESP_OK) {
            if (rx[PN532_RX_OFFSET_STATUS] == PN532_STATUS_READY) {
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(PN532_POLL_INTERVAL_MS));
        elapsed_ms += PN532_POLL_INTERVAL_MS;
    }

    if (rx[PN532_RX_OFFSET_STATUS] != PN532_STATUS_READY) {
        return -1;
    }

    if (rx[PN532_RX_OFFSET_PREAMBLE] != PN532_PREAMBLE ||
        rx[PN532_RX_OFFSET_START1]   != PN532_STARTCODE1 ||
        rx[PN532_RX_OFFSET_START2]   != PN532_STARTCODE2 ||
        rx[PN532_RX_OFFSET_LEN]      != PN532_ACK_LEN_BYTE ||
        rx[PN532_RX_OFFSET_LCS]      != PN532_ACK_LCS_BYTE) {
        ESP_LOGW(TAG, "Invalid ACK frame");
        return -1;
    }

    memset(rx, 0, sizeof(rx));
    elapsed_ms = 0;
    size_t read_len = (max_len + 9 <= sizeof(rx)) ? (max_len + 9) : sizeof(rx);

    while (elapsed_ms < PN532_POLLING_TIMEOUT_MS) {
        if (i2c_master_receive(device->i2c_device, rx, read_len, PN532_READ_TIMEOUT_MS) == ESP_OK) {
            if (rx[PN532_RX_OFFSET_STATUS] == PN532_STATUS_READY) {
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(PN532_POLL_INTERVAL_MS));
        elapsed_ms += PN532_POLL_INTERVAL_MS;
    }

    if (rx[PN532_RX_OFFSET_STATUS] != PN532_STATUS_READY) {
        return -1;
    }

    if (rx[PN532_RX_OFFSET_PREAMBLE] != PN532_PREAMBLE ||
        rx[PN532_RX_OFFSET_START1]   != PN532_STARTCODE1 ||
        rx[PN532_RX_OFFSET_START2]   != PN532_STARTCODE2) {
        return -1;
    }

    uint8_t len = rx[PN532_RX_OFFSET_LEN];
    if (len < PN532_MIN_NORMAL_FRAME_LEN || rx[PN532_RX_OFFSET_TFI] != PN532_PN532_TO_HOST) {
        return -1;
    }

    uint8_t data_len = len - 1;
    if (data_len > max_len) {
        data_len = max_len;
    }

    memcpy(out_buf, &rx[PN532_RX_OFFSET_DATA], data_len);
    return data_len;
}

static bool nfc_is_target_in_field(nfc_device_handle_t device)
{
    uint8_t resp[16] = {0};
    uint8_t poll_cmd[] = {
        PN532_CMD_INLISTPASSIVETARGET,
        PN532_MAX_TARGETS,
        PN532_BAUD_106KBPS_ISO14443A
    };

    if (nfc_write_command(device, poll_cmd, sizeof(poll_cmd)) != ESP_OK) {
        return false;
    }

    int len = nfc_read_response(device, resp, sizeof(resp));
    return (len >= 2 && resp[0] == PN532_RSP_INLISTPASSIVETARGET && resp[1] > 0);
}

static esp_err_t nfc_sam_config(nfc_device_handle_t device)
{
    uint8_t resp[16] = {0};
    uint8_t cmd[] = {
        PN532_CMD_SAMCONFIGURATION,
        PN532_SAM_MODE_NORMAL,
        PN532_SAM_TIMEOUT_1S,
        PN532_SAM_IRQ_ENABLE
    };

    uint8_t wakeup = 0x00;
    i2c_master_transmit(device->i2c_device, &wakeup, 1, PN532_WRITE_TIMEOUT_MS);

    esp_rom_delay_us(3000);

    ESP_RETURN_ON_ERROR(nfc_write_command(device, cmd, sizeof(cmd)), TAG, "SAM config write failed");

    int len = nfc_read_response(device, resp, sizeof(resp));
    if (len <= 0 || resp[0] != PN532_RSP_SAMCONFIGURATION) {
        ESP_LOGE(TAG, "Unexpected SAM response: len=%d, code=0x%02X", len, resp[0]);
        return ESP_FAIL;
    }

    return ESP_OK;
}

static bool nfc_read_phone_hce(nfc_device_handle_t device, char* out_payload, size_t max_payload_len)
{
    uint8_t resp[PN532_MAX_FRAME_SIZE] = {0};
    uint8_t poll_cmd[] = {
        PN532_CMD_INLISTPASSIVETARGET,
        PN532_MAX_TARGETS,
        PN532_BAUD_106KBPS_ISO14443A
    };

    if (nfc_write_command(device, poll_cmd, sizeof(poll_cmd)) != ESP_OK) {
        return false;
    }

    int len = nfc_read_response(device, resp, sizeof(resp));
    if (len < 3 || resp[0] != PN532_RSP_INLISTPASSIVETARGET || resp[1] == 0) {
        return false;
    }

    ESP_LOGI(TAG, "Target detected! target_id=%u, sens_res=0x%02X%02X, sel_res=0x%02X",
             resp[2], resp[3], resp[4], resp[5]);

    uint8_t target_id = resp[2];

    uint8_t apdu[32];
    size_t idx = 0;

    apdu[idx++] = PN532_CMD_INDATAEXCHANGE;
    apdu[idx++] = target_id;
    apdu[idx++] = ISO7816_CLA_STANDARD;
    apdu[idx++] = ISO7816_INS_SELECT;
    apdu[idx++] = ISO7816_P1_SELECT_BY_NAME;
    apdu[idx++] = ISO7816_P2_FIRST_OR_ONLY;
    apdu[idx++] = sizeof(LOCKER_AID);

    memcpy(&apdu[idx], LOCKER_AID, sizeof(LOCKER_AID));
    idx += sizeof(LOCKER_AID);

    apdu[idx++] = ISO7816_LE_MAX_RESPONSE;

    if (nfc_write_command(device, apdu, idx) != ESP_OK) {
        return false;
    }

    const size_t header_len = 2;
    len = nfc_read_response(device, resp, sizeof(resp));
    
    ESP_LOGI(TAG, "APDU response len=%d", len);
    if (len > 0) {
        ESP_LOG_BUFFER_HEX(TAG, resp, len);
    }

    if (len >= (int)(header_len + ISO7816_STATUS_WORDS_LEN) &&
        resp[0] == PN532_RSP_INDATAEXCHANGE &&
        resp[1] == PN532_ERR_NONE) {

        uint8_t sw1 = resp[len - 2];
        uint8_t sw2 = resp[len - 1];

        if (sw1 == ISO7816_SW1_OK && sw2 == ISO7816_SW2_OK) {
            size_t data_bytes = len - header_len - ISO7816_STATUS_WORDS_LEN;

            if (data_bytes >= max_payload_len) {
                data_bytes = max_payload_len - 1;
            }

            memcpy(out_payload, &resp[header_len], data_bytes);
            out_payload[data_bytes] = '\0';

            return true;
        }
    }

    return false;
}

static void nfc_scan_task(void* arg)
{
    nfc_device_handle_t device = (nfc_device_handle_t)arg;
    char token[NFC_TOKEN_MAX_LEN];
    bool target_present = false;
    int empty_polls = 0;

    ESP_LOGI(TAG, "PN532 initialized, waiting for phone tap...");

    while (device->is_scanning) {
        if (!target_present) {
            memset(token, 0, sizeof(token));

            if (nfc_read_phone_hce(device, token, sizeof(token))) {
                ESP_LOGI(TAG, "Received phone token: %s", token);

                if (device->message_handler != NULL) {
                    device->message_handler(token);
                }

                target_present = true;
                empty_polls = 0;
            }
        } else {
            if (nfc_is_target_in_field(device)) {
                empty_polls = 0;
            } else {
                empty_polls++;
                if (empty_polls >= NFC_REMOVAL_CONFIRM_COUNT) {
                    ESP_LOGI(TAG, "Phone removed, ready for next tap");
                    target_present = false;
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(NFC_SCAN_COOLDOWN));
    }

    ESP_LOGI(TAG, "NFC scan task stopping...");
    device->scan_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t nfc_device_create(nfc_device_config_t* config, nfc_device_handle_t* ret_handle)
{
    ESP_RETURN_ON_FALSE(config != NULL && config->i2c_bus != NULL && ret_handle != NULL,
                        ESP_ERR_INVALID_ARG, TAG, "Invalid arguments");

    i2c_device_config_t i2c_device_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_7,
        .device_address = PN532_I2C_ADDR,
        .scl_speed_hz = I2C_DEFAULT_FREQUENCY,
        .scl_wait_us = PN532_SCL_TIMEOUT_US,
        .flags.disable_ack_check = true
    };

    i2c_master_dev_handle_t i2c_device;
    RETURN_ON_ERROR(i2c_master_bus_add_device(config->i2c_bus, &i2c_device_cfg, &i2c_device));

    nfc_device_t* nfc_device = calloc(1, sizeof(nfc_device_t));

    nfc_device->message_handler = config->message_handler;
    nfc_device->i2c_device = i2c_device;
    nfc_device->i2c_bus = config->i2c_bus;

    *ret_handle = nfc_device;
    return ESP_OK;
}

esp_err_t nfc_device_start_scanning(nfc_device_handle_t device)
{  
    ESP_RETURN_ON_FALSE(device != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid device handle");
    ESP_RETURN_ON_FALSE(!device->is_scanning && device->scan_task == NULL, ESP_ERR_INVALID_STATE, TAG, "Scanning already running");

    RETURN_ON_ERROR(nfc_sam_config(device));
    
    device->is_scanning = true;

    BaseType_t created = xTaskCreate(
        nfc_scan_task,
        "nfc_scan_task",
        NFC_SCAN_TASK_STACK_SIZE,
        device,
        NFC_SCAN_TASK_PRIORITY,
        &device->scan_task
    );

    if (created != pdPASS) {
        device->is_scanning = false;
        device->scan_task = NULL;

        return ESP_ERR_NO_MEM;
    }    

    return ESP_OK;
}

esp_err_t nfc_device_stop_scanning(nfc_device_handle_t device)
{
    ESP_RETURN_ON_FALSE(device != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid device handle");

    device->is_scanning = false;
    return ESP_OK;
}

esp_err_t nfc_device_destroy(nfc_device_handle_t device)
{
    ESP_RETURN_ON_FALSE(device != NULL, ESP_ERR_INVALID_ARG, TAG, "Invalid device handle");
    
    nfc_device_stop_scanning(device);

    while (device->scan_task != NULL) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    
    if (device->i2c_device != NULL) {
        i2c_master_bus_rm_device(device->i2c_device);
    }
    
    free(device);
    return ESP_OK;
}
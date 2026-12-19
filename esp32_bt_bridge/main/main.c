#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/ringbuf.h"
#include "esp_system.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "driver/uart.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"

#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_bt_device.h"
#include "esp_gap_bt_api.h"
#include "esp_a2dp_api.h"

#define TAG "BT_BRIDGE"

// Wiring per diagram (ESP32-VROOM-32D <-> ESP32-S3)
#define UART_BRIDGE_NUM     UART_NUM_2
#define UART_TX_PIN         GPIO_NUM_17
#define UART_RX_PIN         GPIO_NUM_16
#define UART_BAUD_RATE      115200

#define I2S_BCLK_PIN        GPIO_NUM_26
#define I2S_LRC_PIN         GPIO_NUM_25
#define I2S_DIN_PIN         GPIO_NUM_22

// Xiaozhi S3 outputs 24kHz stereo/mono; A2DP SBC uses 44.1kHz stereo
#define INPUT_SAMPLE_RATE   24000
#define A2DP_SAMPLE_RATE    44100

#define MAX_BT_DEVICES      15
#define RINGBUF_SIZE        (32 * 1024)

typedef struct {
    esp_bd_addr_t bda;
    char name[64];
    int rssi;
    bool has_audio;
} bt_scan_dev_t;

static bt_scan_dev_t s_scan_devs[MAX_BT_DEVICES];
static int s_scan_count = 0;
static bool s_scanning = false;
static bool s_a2dp_connected = false;
static bool s_a2dp_started = false;
static bool s_target_bda_valid = false;
static esp_bd_addr_t s_target_bda = {0};
static char s_target_name[64] = {0};
static bool s_connecting = false;
static bool s_bt_active = false;
static TickType_t s_last_bt_activity = 0;

static i2s_chan_handle_t s_rx_chan = NULL;
static RingbufHandle_t s_audio_rb = NULL;

// Resampler state (24000 Hz stereo -> 44100 Hz stereo)
static int16_t s_prev_l = 0, s_prev_r = 0;
static int16_t s_curr_l = 0, s_curr_r = 0;
static uint32_t s_phase = 0;
// Fixed point 16.16 step = 24000 / 44100 * 65536 = 35664
#define RESAMPLE_STEP 35664

static void uart_send_line(const char *line) {
    uart_write_bytes(UART_BRIDGE_NUM, line, strlen(line));
    uart_write_bytes(UART_BRIDGE_NUM, "\n", 1);
    ESP_LOGI(TAG, "UART TX: %s", line);
}

static void bda_to_str(const esp_bd_addr_t bda, char *out) {
    sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X",
            bda[0], bda[1], bda[2], bda[3], bda[4], bda[5]);
}

static bool get_name_from_eir(uint8_t *eir, char *bdname, uint8_t *bdname_len) {
    uint8_t *rmt_bdname = NULL;
    uint8_t rmt_bdname_len = 0;
    if (!eir) return false;
    rmt_bdname = esp_bt_gap_resolve_eir_data(eir, ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &rmt_bdname_len);
    if (!rmt_bdname) {
        rmt_bdname = esp_bt_gap_resolve_eir_data(eir, ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &rmt_bdname_len);
    }
    if (rmt_bdname) {
        if (rmt_bdname_len > 63) rmt_bdname_len = 63;
        memcpy(bdname, rmt_bdname, rmt_bdname_len);
        bdname[rmt_bdname_len] = '\0';
        if (bdname_len) *bdname_len = rmt_bdname_len;
        return true;
    }
    return false;
}

static void init_i2s_slave_rx(void) {
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_SLAVE);
    chan_cfg.dma_desc_num = 8;
    chan_cfg.dma_frame_num = 240;
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, NULL, &s_rx_chan));

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(INPUT_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = I2S_BCLK_PIN,
            .ws = I2S_LRC_PIN,
            .dout = I2S_GPIO_UNUSED,
            .din = I2S_DIN_PIN,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_rx_chan, &std_cfg));
    ESP_LOGI(TAG, "I2S Slave RX initialized (standby, disabled until BT needed)");
}

static void i2s_rx_task(void *arg) {
    uint8_t buf[960];
    size_t bytes_read = 0;
    while (1) {
        if (s_rx_chan && s_a2dp_started) {
            esp_err_t ret = i2s_channel_read(s_rx_chan, buf, sizeof(buf), &bytes_read, pdMS_TO_TICKS(50));
            if (ret == ESP_OK && bytes_read > 0 && s_audio_rb) {
                xRingbufferSend(s_audio_rb, buf, bytes_read, 0);
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

static int32_t bt_app_a2d_data_cb(uint8_t *data, int32_t len) {
    if (len < 0 || data == NULL) return 0;
    if (!s_a2dp_started || !s_audio_rb) {
        memset(data, 0, len);
        return len;
    }

    int16_t *out = (int16_t *)data;
    int frames_needed = len / 4; // 4 bytes per stereo 16-bit frame

    // Pull available 32-bit mono input samples into a small local buffer
    static int32_t in_buf[512];
    static int in_frames = 0;
    static int in_pos = 0;

    for (int i = 0; i < frames_needed; i++) {
        while (s_phase >= 65536) {
            s_phase -= 65536;
            s_prev_l = s_curr_l;
            s_prev_r = s_curr_r;
            if (in_pos >= in_frames) {
                size_t item_size = 0;
                uint8_t *item = (uint8_t *)xRingbufferReceiveUpTo(s_audio_rb, &item_size, 0, sizeof(in_buf));
                if (item && item_size >= 4) {
                    size_t aligned = (item_size / 4) * 4;
                    memcpy(in_buf, item, aligned);
                    vRingbufferReturnItem(s_audio_rb, item);
                    in_frames = aligned / 4;
                    in_pos = 0;
                } else {
                    if (item) vRingbufferReturnItem(s_audio_rb, item);
                    s_curr_l = 0;
                    s_curr_r = 0;
                    continue;
                }
            }
            int16_t sample16 = (int16_t)(in_buf[in_pos++] >> 16);
            s_curr_l = sample16;
            s_curr_r = sample16;
        }
        int32_t frac = s_phase;
        int32_t l = s_prev_l + (((int32_t)(s_curr_l - s_prev_l) * frac) >> 16);
        int32_t r = s_prev_r + (((int32_t)(s_curr_r - s_prev_r) * frac) >> 16);
        out[i * 2] = (int16_t)l;
        out[i * 2 + 1] = (int16_t)r;
        s_phase += RESAMPLE_STEP;
    }
    return len;
}

static void bt_app_gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
    switch (event) {
        case ESP_BT_GAP_DISC_RES_EVT: {
            char name[64] = {0};
            uint32_t cod = 0;
            int rssi = -100;
            for (int i = 0; i < param->disc_res.num_prop; i++) {
                esp_bt_gap_dev_prop_t *p = &param->disc_res.prop[i];
                if (p->type == ESP_BT_GAP_DEV_PROP_COD) {
                    cod = *(uint32_t *)p->val;
                } else if (p->type == ESP_BT_GAP_DEV_PROP_RSSI) {
                    rssi = *(int8_t *)p->val;
                } else if (p->type == ESP_BT_GAP_DEV_PROP_EIR) {
                    get_name_from_eir((uint8_t *)p->val, name, NULL);
                } else if (p->type == ESP_BT_GAP_DEV_PROP_BDNAME && name[0] == '\0') {
                    int l = p->len > 63 ? 63 : p->len;
                    memcpy(name, p->val, l);
                    name[l] = '\0';
                }
            }
            // Check if already in list
            int idx = -1;
            for (int i = 0; i < s_scan_count; i++) {
                if (memcmp(s_scan_devs[i].bda, param->disc_res.bda, 6) == 0) {
                    idx = i;
                    break;
                }
            }
            bool is_audio = esp_bt_gap_is_valid_cod(cod) &&
                            ((esp_bt_gap_get_cod_srvc(cod) & ESP_BT_COD_SRVC_AUDIO) ||
                             (esp_bt_gap_get_cod_srvc(cod) & ESP_BT_COD_SRVC_RENDERING) ||
                             (esp_bt_gap_get_cod_major_dev(cod) == ESP_BT_COD_MAJOR_DEV_AV));

            if (idx < 0 && s_scan_count < MAX_BT_DEVICES) {
                idx = s_scan_count++;
                memcpy(s_scan_devs[idx].bda, param->disc_res.bda, 6);
                s_scan_devs[idx].rssi = rssi;
                s_scan_devs[idx].has_audio = is_audio;
                if (name[0] != '\0') {
                    strncpy(s_scan_devs[idx].name, name, 63);
                } else {
                    bda_to_str(param->disc_res.bda, s_scan_devs[idx].name);
                    esp_bt_gap_read_remote_name(param->disc_res.bda);
                }
                char mac_str[20];
                bda_to_str(s_scan_devs[idx].bda, mac_str);
                char msg[128];
                snprintf(msg, sizeof(msg), "DEV:%d:%s:%s", idx + 1, mac_str, s_scan_devs[idx].name);
                uart_send_line(msg);
            } else if (idx >= 0 && name[0] != '\0' && strcmp(s_scan_devs[idx].name, name) != 0) {
                strncpy(s_scan_devs[idx].name, name, 63);
                char mac_str[20];
                bda_to_str(s_scan_devs[idx].bda, mac_str);
                char msg[128];
                snprintf(msg, sizeof(msg), "DEV:%d:%s:%s", idx + 1, mac_str, s_scan_devs[idx].name);
                uart_send_line(msg);
            }
            break;
        }
        case ESP_BT_GAP_READ_REMOTE_NAME_EVT: {
            if (param->read_rmt_name.stat == ESP_BT_STATUS_SUCCESS) {
                for (int i = 0; i < s_scan_count; i++) {
                    if (memcmp(s_scan_devs[i].bda, param->read_rmt_name.bda, 6) == 0) {
                        strncpy(s_scan_devs[i].name, (const char *)param->read_rmt_name.rmt_name, 63);
                        s_scan_devs[i].name[63] = '\0';
                        char mac_str[20];
                        bda_to_str(s_scan_devs[i].bda, mac_str);
                        char msg[128];
                        snprintf(msg, sizeof(msg), "DEV:%d:%s:%s", i + 1, mac_str, s_scan_devs[i].name);
                        uart_send_line(msg);
                        break;
                    }
                }
            }
            break;
        }
        case ESP_BT_GAP_DISC_STATE_CHANGED_EVT:
            if (param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STOPPED) {
                if (s_scanning) {
                    s_scanning = false;
                    char msg[32];
                    snprintf(msg, sizeof(msg), "SCAN_DONE:%d", s_scan_count);
                    uart_send_line(msg);
                }
                if (s_connecting) {
                    esp_a2d_source_connect(s_target_bda);
                }
            }
            break;
        case ESP_BT_GAP_PIN_REQ_EVT: {
            esp_bt_pin_code_t pin_code = {'0', '0', '0', '0'};
            esp_bt_gap_pin_reply(param->pin_req.bda, true, 4, pin_code);
            break;
        }
        case ESP_BT_GAP_CFM_REQ_EVT:
            esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, true);
            break;
        default:
            break;
    }
}

static void bt_app_a2d_cb(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *param) {
    switch (event) {
        case ESP_A2D_CONNECTION_STATE_EVT: {
            uint8_t state = param->conn_stat.state;
            if (state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
                s_a2dp_connected = true;
                s_connecting = false;
                ESP_LOGI(TAG, "A2DP Connected, starting media...");
                esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY);
                char msg[96];
                snprintf(msg, sizeof(msg), "STATUS:CONNECTED:%s", s_target_name);
                uart_send_line(msg);
            } else if (state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
                bool was_connecting = s_connecting;
                s_a2dp_connected = false;
                s_a2dp_started = false;
                s_connecting = false;
                if (was_connecting) {
                    uart_send_line("STATUS:FAILED:CONNECT_ERROR");
                } else {
                    uart_send_line("STATUS:DISCONNECTED");
                }
            }
            break;
        }
        case ESP_A2D_MEDIA_CTRL_ACK_EVT:
            if (param->media_ctrl_stat.cmd == ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY &&
                param->media_ctrl_stat.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS) {
                esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_START);
            } else if (param->media_ctrl_stat.cmd == ESP_A2D_MEDIA_CTRL_START &&
                       param->media_ctrl_stat.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS) {
                s_a2dp_started = true;
                ESP_LOGI(TAG, "A2DP Media Started!");
            }
            break;
        default:
            break;
    }
}

static void ensure_bt_enabled(void) {
    s_last_bt_activity = xTaskGetTickCount();
    if (s_bt_active) return;

    ESP_LOGI(TAG, "Powering ON Bluetooth A2DP (on-demand)...");
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&bt_cfg));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT));
    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());

    esp_bt_dev_set_device_name("XIAOZHI_BT_BRIDGE");
    esp_bt_gap_register_callback(bt_app_gap_cb);
    esp_a2d_register_callback(bt_app_a2d_cb);
    esp_a2d_source_register_data_callback(bt_app_a2d_data_cb);
    esp_a2d_source_init();

    esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;
    esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof(uint8_t));
    esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);

    if (s_rx_chan) {
        i2s_channel_enable(s_rx_chan);
    }
    s_bt_active = true;
    s_last_bt_activity = xTaskGetTickCount();
    ESP_LOGI(TAG, "Bluetooth powered ON!");
}

static void disable_bt_power(void) {
    if (!s_bt_active) return;

    ESP_LOGI(TAG, "Powering OFF Bluetooth for battery saving...");
    if (s_scanning) {
        s_scanning = false;
        esp_bt_gap_cancel_discovery();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (s_a2dp_connected) {
        esp_a2d_source_disconnect(s_target_bda);
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    s_a2dp_connected = false;
    s_a2dp_started = false;
    s_connecting = false;

    if (s_rx_chan) {
        i2s_channel_disable(s_rx_chan);
    }

    esp_a2d_source_deinit();
    esp_bluedroid_disable();
    esp_bluedroid_deinit();
    esp_bt_controller_disable();
    esp_bt_controller_deinit();

    s_bt_active = false;
    ESP_LOGI(TAG, "Bluetooth powered OFF (standby).");
}

static void handle_uart_cmd(char *cmd) {
    ESP_LOGI(TAG, "UART RX: %s", cmd);
    if (strcmp(cmd, "PING") == 0) {
        uart_send_line("PONG");
    } else if (strcmp(cmd, "SCAN") == 0) {
        ensure_bt_enabled();
        if (s_scanning) {
            esp_bt_gap_cancel_discovery();
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        s_scan_count = 0;
        s_scanning = true;
        uart_send_line("SCAN_START");
        esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 4, 0);
    } else if (strncmp(cmd, "CONNECT:", 8) == 0) {
        ensure_bt_enabled();
        int idx = atoi(cmd + 8) - 1;
        if (idx < 0 || idx >= s_scan_count) {
            uart_send_line("STATUS:FAILED:INVALID_INDEX");
            return;
        }
        memcpy(s_target_bda, s_scan_devs[idx].bda, 6);
        strncpy(s_target_name, s_scan_devs[idx].name, sizeof(s_target_name) - 1);
        if (s_a2dp_connected) {
            esp_a2d_source_disconnect(s_target_bda);
            vTaskDelay(pdMS_TO_TICKS(200));
        }
        s_connecting = true;
        char msg[96];
        snprintf(msg, sizeof(msg), "STATUS:CONNECTING:%s", s_target_name);
        uart_send_line(msg);
        if (s_scanning) {
            s_scanning = false;
            esp_bt_gap_cancel_discovery();
        } else {
            esp_a2d_source_connect(s_target_bda);
        }
    } else if (strcmp(cmd, "DISCONNECT") == 0) {
        if (s_a2dp_connected) {
            esp_a2d_source_disconnect(s_target_bda);
            vTaskDelay(pdMS_TO_TICKS(300));
        }
        uart_send_line("STATUS:DISCONNECTED");
        disable_bt_power();
    }
}

static void uart_rx_task(void *arg) {
    char line[128];
    int pos = 0;
    uint8_t ch;
    while (1) {
        int len = uart_read_bytes(UART_BRIDGE_NUM, &ch, 1, pdMS_TO_TICKS(100));
        if (len > 0) {
            if (ch == '\n' || ch == '\r') {
                if (pos > 0) {
                    line[pos] = '\0';
                    handle_uart_cmd(line);
                    pos = 0;
                }
            } else if (pos < (int)sizeof(line) - 1) {
                line[pos++] = (char)ch;
            }
        }
        // Auto-power-down Bluetooth if idle & disconnected for 60 seconds
        if (s_bt_active && !s_a2dp_connected && !s_scanning && !s_connecting) {
            if ((xTaskGetTickCount() - s_last_bt_activity) > pdMS_TO_TICKS(60000)) {
                ESP_LOGI(TAG, "BT idle timeout (60s) -> auto power off");
                disable_bt_power();
            }
        }
    }
}

void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // Init UART2 for S3 communication
    uart_config_t uart_cfg = {
        .baud_rate = UART_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(UART_BRIDGE_NUM, 2048, 2048, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_BRIDGE_NUM, &uart_cfg));
    ESP_ERROR_CHECK(uart_set_pin(UART_BRIDGE_NUM, UART_TX_PIN, UART_RX_PIN,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    // Init ringbuffer and I2S Slave RX (standby until BT needed)
    s_audio_rb = xRingbufferCreate(RINGBUF_SIZE, RINGBUF_TYPE_BYTEBUF);
    init_i2s_slave_rx();
    xTaskCreatePinnedToCore(i2s_rx_task, "i2s_rx", 4096, NULL, 10, NULL, 1);

    // Release unused BLE memory; Classic BT stays OFF until SCAN/CONNECT!
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_BLE));

    xTaskCreate(uart_rx_task, "uart_rx", 4096, NULL, 8, NULL);
    uart_send_line("READY");
    ESP_LOGI(TAG, "ESP32 Bluetooth A2DP Bridge Ready (Battery Saver: BT OFF until SCAN)");
}

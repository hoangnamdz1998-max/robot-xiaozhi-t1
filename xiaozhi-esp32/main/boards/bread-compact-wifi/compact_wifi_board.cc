#include "wifi_board.h"
#include "no_audio_codec.h"
#include "display/oled_display.h"
#include "system_reset.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "sh1106_panel.h"
#include "mcp_server.h"
#include "led/single_led.h"
#include "assets/lang_config.h"
#include "settings.h"
#include "vl53l0x.h"
#include "online_music.h"
#include "web_tools.h"
#include "wake_prompt_sound.h"

#include <esp_log.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <driver/i2c_master.h>
#include <driver/gpio.h>
#include <driver/uart.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <wifi_configuration_ap.h>
#include <nvs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <cJSON.h>
#include <vector>
#include <string>
#include <sstream>
#include <atomic>
#include <mutex>
#include <cmath>
#include <algorithm>
#include <esp_http_server.h>

#define TAG "XiaozhiRobotBT"

LV_FONT_DECLARE(font_vi_14_1);
LV_FONT_DECLARE(font_awesome_14_1);

struct BtDeviceInfo {
    int index;
    std::string mac;
    std::string name;
};

class CompactWifiBoard : public WifiBoard {
private:
    i2c_master_bus_handle_t display_i2c_bus_ = nullptr;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    Display* display_ = nullptr;
    Button boot_button_;

    // Bluetooth UART state
    SemaphoreHandle_t bt_mutex_ = nullptr;
    std::vector<BtDeviceInfo> bt_devices_;
    bool bt_scan_done_ = false;
    bool bt_connected_ = false;
    std::string bt_connected_name_;

    // Distance sensor state (VL53L0X)
    enum DistanceMode {
        DIST_OFF = 0,
        DIST_OBSTACLE = 1,
        DIST_CLIFF = 2,
        DIST_ALL = 3
    };
    i2c_master_bus_handle_t vl53_i2c_bus_ = nullptr;
    i2c_master_dev_handle_t vl53_dev_ = nullptr;
    bool vl53_initialized_ = false;
    SemaphoreHandle_t vl53_mutex_ = nullptr;
    int distance_mode_ = DIST_OFF;
    int obstacle_thresh_cm_ = 15;
    int cliff_delta_cm_ = 2;
    int baseline_ground_cm_ = -1;
    std::atomic<bool> is_moving_forward_{false};
    std::atomic<bool> is_free_roaming_{false};
    TaskHandle_t free_roam_task_ = nullptr;

    // Motor state
    esp_timer_handle_t motor_stop_timer_ = nullptr;

    // Mic test state
    std::mutex mic_test_mutex_;
    std::vector<int16_t> mic_test_buffer_;
    std::atomic<bool> is_recording_mic_{false};
    TaskHandle_t mic_record_task_ = nullptr;

    void InitializeMotors() {
        gpio_config_t io_conf = {
            .pin_bit_mask = (1ULL << MOTOR_LEFT_IN1) | (1ULL << MOTOR_LEFT_IN2) |
                            (1ULL << MOTOR_RIGHT_IN3) | (1ULL << MOTOR_RIGHT_IN4) |
                            (1ULL << EYE_LED_1_GPIO) | (1ULL << EYE_LED_2_GPIO),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&io_conf);
        DriveMotorsRaw(0, 0);
        // Turn on eye LEDs
        gpio_set_level(EYE_LED_1_GPIO, 1);
        gpio_set_level(EYE_LED_2_GPIO, 1);

        esp_timer_create_args_t timer_args = {
            .callback = [](void* arg) {
                auto* self = static_cast<CompactWifiBoard*>(arg);
                self->is_moving_forward_.store(false);
                self->DriveMotorsRaw(0, 0);
            },
            .arg = this,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "motor_stop",
            .skip_unhandled_events = true,
        };
        esp_timer_create(&timer_args, &motor_stop_timer_);
    }

    void DriveMotorsRaw(int left_dir, int right_dir) {
        // left_dir: +1 fwd, -1 bwd, 0 stop
        gpio_set_level(MOTOR_LEFT_IN1, left_dir > 0 ? 1 : 0);
        gpio_set_level(MOTOR_LEFT_IN2, left_dir < 0 ? 1 : 0);
        // right_dir: +1 fwd, -1 bwd, 0 stop
        gpio_set_level(MOTOR_RIGHT_IN3, right_dir > 0 ? 1 : 0);
        gpio_set_level(MOTOR_RIGHT_IN4, right_dir < 0 ? 1 : 0);
    }

        bool IsObstacleDetected(int cm) {
        // In Free Roam: ALWAYS active! In manual/voice: check configured mode
        if (!is_free_roaming_.load()) {
            if (distance_mode_ != DIST_OBSTACLE && distance_mode_ != DIST_ALL) {
                return false;
            }
        }
        if (cm <= 0) return false;
        int base = (baseline_ground_cm_ >= 3 && baseline_ground_cm_ <= 25) ? baseline_ground_cm_ : 7;
        int eff_thresh = obstacle_thresh_cm_;
        // If threshold >= baseline, tabletop would be treated as obstacle; clamp to base - 2
        if (eff_thresh >= base) {
            eff_thresh = base - 2;
            if (eff_thresh < 3) eff_thresh = 3;
        }
        return (cm <= eff_thresh);
    }

    bool IsCliffDetected(int cm) {
        // In Free Roam: ALWAYS active! In manual/voice: check configured mode
        if (!is_free_roaming_.load()) {
            if (distance_mode_ != DIST_CLIFF && distance_mode_ != DIST_ALL) {
                return false;
            }
        }
        // 1. When sensor reads out of range (-1) or beam shoots far away (> 120cm): table edge / void!
        if (cm < 0 || cm > 120) {
            return true;
        }
        int base = (baseline_ground_cm_ >= 3 && baseline_ground_cm_ <= 25) ? baseline_ground_cm_ : 7;
        int delta = (cliff_delta_cm_ >= 1 && cliff_delta_cm_ <= 15) ? cliff_delta_cm_ : 2;
        if (cm >= (base + delta)) {
            return true;
        }
        return false;
    }

    void MoveRobot(const std::string& dir, bool inv_l, bool inv_r, bool swap_lr, int duration_ms = 0) {
        if (motor_stop_timer_) {
            esp_timer_stop(motor_stop_timer_);
        }

        if (dir == "forward") {
            // Pre-check sensor if enabled before starting motors
            if ((is_free_roaming_.load() || distance_mode_ != DIST_OFF) && vl53_initialized_) {
                int cm = ReadDistanceCm();
                if (IsObstacleDetected(cm)) {
                    ESP_LOGW(TAG, "Cannot move forward: obstacle ahead at %d cm", cm);
                    if (display_) display_->ShowNotification(("Vat can: " + std::to_string(cm) + "cm!").c_str(), 2000);
                    is_moving_forward_.store(false);
                    DriveMotorsRaw(0, 0);
                    return;
                }
                if (IsCliffDetected(cm)) {
                    ESP_LOGW(TAG, "Cannot move forward: cliff/edge ahead (dist=%d cm)", cm);
                    if (display_) display_->ShowNotification("Mep ban phia truoc!", 2000);
                    is_moving_forward_.store(false);
                    DriveMotorsRaw(0, 0);
                    return;
                }
            }
            is_moving_forward_.store(true);
        } else {
            is_moving_forward_.store(false);
        }

        int l = 0, r = 0;
        if (dir == "forward") { l = 1; r = 1; }
        else if (dir == "backward") { l = -1; r = -1; }
        else if (dir == "left") { l = -1; r = 1; }
        else if (dir == "right") { l = 1; r = -1; }
        else { l = 0; r = 0; }

        if (swap_lr) {
            int tmp = l; l = r; r = tmp;
        }
        if (inv_l) l = -l;
        if (inv_r) r = -r;

        DriveMotorsRaw(l, r);
        ESP_LOGI(TAG, "Robot move '%s' -> L=%d R=%d (invL=%d invR=%d swap=%d)",
                 dir.c_str(), l, r, inv_l, inv_r, swap_lr);

        if (duration_ms > 0 && (l != 0 || r != 0) && motor_stop_timer_) {
            esp_timer_start_once(motor_stop_timer_, (uint64_t)duration_ms * 1000ULL);
        }
    }

    void MoveRobotSaved(const std::string& dir, int duration_ms = 1000) {
        uint8_t inv_l = 0, inv_r = 0, swap_lr = 0;
        nvs_handle_t nvs;
        if (nvs_open("robot", NVS_READONLY, &nvs) == ESP_OK) {
            nvs_get_u8(nvs, "inv_l", &inv_l);
            nvs_get_u8(nvs, "inv_r", &inv_r);
            nvs_get_u8(nvs, "swap_lr", &swap_lr);
            nvs_close(nvs);
        }
        MoveRobot(dir, inv_l != 0, inv_r != 0, swap_lr != 0, duration_ms);
    }

    void InitializeVl53l0x() {
        vl53_mutex_ = xSemaphoreCreateMutex();

        // Load configured thresholds and modes from NVS
        nvs_handle_t nvs;
        if (nvs_open("robot", NVS_READONLY, &nvs) == ESP_OK) {
            uint8_t obs = 15, cliff = 2, mode = 0, base = 0;
            if (nvs_get_u8(nvs, "obs_thresh", &obs) == ESP_OK && obs > 0) {
                obstacle_thresh_cm_ = obs;
            }
            if (nvs_get_u8(nvs, "cliff_delta", &cliff) == ESP_OK && cliff > 0) {
                cliff_delta_cm_ = cliff;
            }
            if (nvs_get_u8(nvs, "sensor_mode", &mode) == ESP_OK) {
                distance_mode_ = mode;
                ESP_LOGI(TAG, "Loaded distance_mode from NVS: %d", distance_mode_);
            }
            if (nvs_get_u8(nvs, "baseline_cm", &base) == ESP_OK && base > 0) {
                baseline_ground_cm_ = base;
                ESP_LOGI(TAG, "Loaded baseline_cm from NVS: %d cm", baseline_ground_cm_);
            }
            nvs_close(nvs);
        }

        i2c_master_bus_config_t bus_config = {
            .i2c_port = (i2c_port_t)1,
            .sda_io_num = (gpio_num_t)VL53L0X_SDA_PIN,
            .scl_io_num = (gpio_num_t)VL53L0X_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        esp_err_t err = i2c_new_master_bus(&bus_config, &vl53_i2c_bus_);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to create I2C bus 1 for VL53L0X: %s", esp_err_to_name(err));
            return;
        }

        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = 0x29,
            .scl_speed_hz = 400000,
        };
        err = i2c_master_bus_add_device(vl53_i2c_bus_, &dev_cfg, &vl53_dev_);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to add VL53L0X I2C device: %s", esp_err_to_name(err));
            return;
        }

        if (vl53l0x_init(vl53_dev_, 0)) {
            vl53_initialized_ = true;
            ESP_LOGI(TAG, "VL53L0X initialized on I2C_NUM_1 (SDA=%d, SCL=%d)", VL53L0X_SDA_PIN, VL53L0X_SCL_PIN);
            StartDistanceCalibration();
            StartDistanceSafetyTask();
        } else {
            ESP_LOGE(TAG, "VL53L0X init failed! Check sensor wiring (SDA=%d, SCL=%d)", VL53L0X_SDA_PIN, VL53L0X_SCL_PIN);
        }
    }

    int ReadDistanceCm() {
        if (!vl53_mutex_) return -1;
        if (!vl53_initialized_) {
            if (vl53_dev_ && vl53l0x_init(vl53_dev_, 0)) {
                vl53_initialized_ = true;
                ESP_LOGI(TAG, "VL53L0X detected on probe! Initializing...");
                StartDistanceCalibration();
                StartDistanceSafetyTask();
            } else {
                return -1;
            }
        }
        if (xSemaphoreTake(vl53_mutex_, pdMS_TO_TICKS(150)) != pdTRUE) return -1;
        int mm = vl53l0x_read_distance();
        xSemaphoreGive(vl53_mutex_);
        if (mm <= 0 || mm > 2000) return -1;
        return (mm + 5) / 10;
    }

    void StartDistanceCalibration() {
        xTaskCreate([](void* arg) {
            auto* self = static_cast<CompactWifiBoard*>(arg);
            ESP_LOGI(TAG, "VL53L0X: Checking ground baseline...");
            vTaskDelay(pdMS_TO_TICKS(600));

            int sum = 0;
            int count = 0;
            for (int i = 0; i < 12; i++) {
                int cm = self->ReadDistanceCm();
                if (cm >= 3 && cm <= 15) {
                    sum += cm;
                    count++;
                }
                vTaskDelay(pdMS_TO_TICKS(80));
            }

            if (count >= 4) {
                int measured = sum / count;
                if (self->baseline_ground_cm_ <= 0) {
                    self->baseline_ground_cm_ = measured;
                }
                ESP_LOGI(TAG, "VL53L0X: Ground baseline active=%d cm (measured %d cm, %d samples)",
                         self->baseline_ground_cm_, measured, count);
            } else {
                if (self->baseline_ground_cm_ <= 0) {
                    self->baseline_ground_cm_ = 7;
                }
                ESP_LOGW(TAG, "VL53L0X: In air / no ground sample, default baseline=%d cm",
                         self->baseline_ground_cm_);
            }
            vTaskDelete(nullptr);
        }, "vl53_calib", 4096, this, 4, nullptr);
    }

    void StartFreeRoam() {
        if (is_free_roaming_.load()) return;
        is_free_roaming_.store(true);
        if (display_) display_->ShowNotification("Tu do: Ne+Roi", 2000);

        xTaskCreate([](void* arg) {
            auto* self = static_cast<CompactWifiBoard*>(arg);
            ESP_LOGI(TAG, "Free roam autonomous task started");

            uint8_t inv_l = 0, inv_r = 0, swap_lr = 0;
            nvs_handle_t nvs;
            if (nvs_open("robot", NVS_READONLY, &nvs) == ESP_OK) {
                nvs_get_u8(nvs, "inv_l", &inv_l);
                nvs_get_u8(nvs, "inv_r", &inv_r);
                nvs_get_u8(nvs, "swap_lr", &swap_lr);
                nvs_close(nvs);
            }

            // Start forward cruise
            self->MoveRobot("forward", inv_l != 0, inv_r != 0, swap_lr != 0, 0);

            while (self->is_free_roaming_.load()) {
                vTaskDelay(pdMS_TO_TICKS(20));
                int cm = self->ReadDistanceCm();
                bool need_avoid = false;
                std::string reason = "";

                // In Free Roam: ALWAYS prioritize Cliff / Table edge check!
                if (self->IsCliffDetected(cm)) {
                    need_avoid = true;
                    reason = "Mep ban!";
                    ESP_LOGW(TAG, "FreeRoam: CLIFF DETECTED! cm=%d, baseline=%d, delta=%d",
                             cm, self->baseline_ground_cm_, self->cliff_delta_cm_);
                }
                else if (self->IsObstacleDetected(cm)) {
                    need_avoid = true;
                    reason = "Vat can: " + std::to_string(cm) + "cm";
                    ESP_LOGI(TAG, "FreeRoam: OBSTACLE detected at %d cm", cm);
                }

                if (need_avoid) {
                    // 1. Stop motors IMMEDIATELY
                    self->DriveMotorsRaw(0, 0);
                    Application::GetInstance().Schedule([self, reason]() {
                        if (self->display_) self->display_->ShowNotification(reason.c_str(), 1500);
                    });

                    // 2. Emergency Reverse for 450ms
                    self->MoveRobot("backward", inv_l != 0, inv_r != 0, swap_lr != 0, 450);
                    vTaskDelay(pdMS_TO_TICKS(500));

                    if (!self->is_free_roaming_.load()) break;

                    // 3. Turn left or right for 450ms
                    bool turn_left = (esp_random() % 2 == 0);
                    self->MoveRobot(turn_left ? "left" : "right", inv_l != 0, inv_r != 0, swap_lr != 0, 450);
                    vTaskDelay(pdMS_TO_TICKS(500));

                    if (!self->is_free_roaming_.load()) break;

                    // 4. Resume forward cruise
                    self->MoveRobot("forward", inv_l != 0, inv_r != 0, swap_lr != 0, 0);
                }
            }

            self->DriveMotorsRaw(0, 0);
            self->is_moving_forward_.store(false);
            self->free_roam_task_ = nullptr;
            ESP_LOGI(TAG, "Free roam autonomous task ended.");
            vTaskDelete(nullptr);
        }, "free_roam", 4096, this, 4, &free_roam_task_);
    }

    void StopFreeRoam() {
        if (!is_free_roaming_.load()) return;
        is_free_roaming_.store(false);
        if (motor_stop_timer_) {
            esp_timer_stop(motor_stop_timer_);
        }
        DriveMotorsRaw(0, 0);
        is_moving_forward_.store(false);
        if (display_) display_->ShowNotification("Tu hanh: TAT", 2000);
    }

    void StartDistanceSafetyTask() {
        xTaskCreate([](void* arg) {
            auto* self = static_cast<CompactWifiBoard*>(arg);
            while (true) {
                vTaskDelay(pdMS_TO_TICKS(20));
                if (!self->vl53_initialized_) {
                    continue;
                }
                if (!self->is_moving_forward_.load() || self->is_free_roaming_.load()) {
                    continue;
                }

                int cm = self->ReadDistanceCm();

                // 1. Cliff check ALWAYS first!
                if (self->IsCliffDetected(cm)) {
                    ESP_LOGW(TAG, "CLIFF DETECTED (dist=%d cm, baseline=%d cm)! Emergency stop & reverse!",
                             cm, self->baseline_ground_cm_);
                    self->is_moving_forward_.store(false);
                    if (self->motor_stop_timer_) esp_timer_stop(self->motor_stop_timer_);
                    self->DriveMotorsRaw(0, 0);

                    // Immediate emergency reverse for 450ms
                    uint8_t inv_l = 0, inv_r = 0, swap_lr = 0;
                    nvs_handle_t nvs;
                    if (nvs_open("robot", NVS_READONLY, &nvs) == ESP_OK) {
                        nvs_get_u8(nvs, "inv_l", &inv_l);
                        nvs_get_u8(nvs, "inv_r", &inv_r);
                        nvs_get_u8(nvs, "swap_lr", &swap_lr);
                        nvs_close(nvs);
                    }
                    self->MoveRobot("backward", inv_l != 0, inv_r != 0, swap_lr != 0, 450);

                    Application::GetInstance().Schedule([self]() {
                        if (self->display_) {
                            self->display_->ShowNotification("Mep ban! Da lui", 2500);
                        }
                    });
                    vTaskDelay(pdMS_TO_TICKS(550));
                    continue;
                }

                // 2. Obstacle Avoidance check
                if (self->IsObstacleDetected(cm)) {
                    ESP_LOGW(TAG, "OBSTACLE DETECTED at %d cm! Emergency stop!", cm);
                    self->is_moving_forward_.store(false);
                    if (self->motor_stop_timer_) esp_timer_stop(self->motor_stop_timer_);
                    self->DriveMotorsRaw(0, 0);
                    Application::GetInstance().Schedule([self, cm]() {
                        if (self->display_) {
                            self->display_->ShowNotification(("Vat can: " + std::to_string(cm) + "cm!").c_str(), 2000);
                        }
                    });
                    continue;
                }
            }
        }, "dist_safety", 4096, this, 5, nullptr);
    }

    void InitializeDisplayI2c() {
        i2c_master_bus_config_t bus_config = {
            .i2c_port = (i2c_port_t)0,
            .sda_io_num = DISPLAY_SDA_PIN,
            .scl_io_num = DISPLAY_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&bus_config, &display_i2c_bus_));
    }

    void InitializeSsd1306Display() {
        uint8_t oled_type = 0; // 0 = 0.96" SSD1306, 1 = 1.3" SH1106
        uint8_t oled_flip = 1; // 1 = flipped 180 deg (default), 0 = normal
        nvs_handle_t nvs;
        if (nvs_open("display", NVS_READONLY, &nvs) == ESP_OK) {
            nvs_get_u8(nvs, "oled_type", &oled_type);
            nvs_get_u8(nvs, "oled_flip", &oled_flip);
            nvs_close(nvs);
        }

        esp_lcd_panel_io_i2c_config_t io_config = {};
        io_config.dev_addr = 0x3C;
        io_config.scl_speed_hz = 400 * 1000;
        io_config.control_phase_bytes = 1;
        io_config.dc_bit_offset = 6;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(display_i2c_bus_, &io_config, &panel_io_));

        if (oled_type == 1) {
            ESP_LOGI(TAG, "Install 1.3\" SH1106 driver");
            ESP_ERROR_CHECK(esp_lcd_new_panel_sh1106_custom(panel_io_, &panel_));
        } else {
            ESP_LOGI(TAG, "Install 0.96\" SSD1306 driver");
            esp_lcd_panel_dev_config_t panel_config = {};
            panel_config.reset_gpio_num = GPIO_NUM_NC;
            panel_config.bits_per_pixel = 1;
            esp_lcd_panel_ssd1306_config_t ssd1306_config = {
                .height = static_cast<uint8_t>(DISPLAY_HEIGHT),
            };
            panel_config.vendor_config = &ssd1306_config;
            ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(panel_io_, &panel_config, &panel_));
        }

        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
        if (esp_lcd_panel_init(panel_) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to initialize display");
            display_ = new NoDisplay();
            return;
        }
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_, false));
        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));

        bool mirror_x = (oled_flip == 1) ? false : true;
        bool mirror_y = (oled_flip == 1) ? false : true;

        display_ = new OledDisplay(panel_io_, panel_, DISPLAY_WIDTH, DISPLAY_HEIGHT, mirror_x, mirror_y,
            {
                .text_font = &font_vi_14_1,
                .icon_font = &font_awesome_14_1,
            });
    }

    void SendBtUart(const std::string& cmd) {
        uart_write_bytes(BT_UART_NUM, cmd.c_str(), cmd.size());
        uart_write_bytes(BT_UART_NUM, "\n", 1);
        ESP_LOGI(TAG, "BT UART TX: %s", cmd.c_str());
    }

    void HandleBtUartLine(const std::string& line) {
        ESP_LOGI(TAG, "BT UART RX: %s", line.c_str());
        if (line == "SCAN_START") {
            xSemaphoreTake(bt_mutex_, portMAX_DELAY);
            bt_devices_.clear();
            bt_scan_done_ = false;
            xSemaphoreGive(bt_mutex_);
            Application::GetInstance().Schedule([this]() {
                if (display_) {
                    display_->ShowNotification("Đang quét loa BT...", 6000);
                }
            });
        } else if (line.rfind("DEV:", 0) == 0) {
            // Format: DEV:<idx>:<mac>:<name>
            size_t p1 = line.find(':', 4);
            if (p1 != std::string::npos) {
                int idx = atoi(line.substr(4, p1 - 4).c_str());
                if (p1 + 19 <= line.size()) {
                    std::string mac = line.substr(p1 + 1, 17);
                    std::string name = line.substr(p1 + 19);
                    if (name.empty()) {
                        name = "Loa " + (mac.size() >= 5 ? mac.substr(mac.size() - 5) : mac);
                    }
                    xSemaphoreTake(bt_mutex_, portMAX_DELAY);
                    bool updated = false;
                    for (auto& d : bt_devices_) {
                        if (d.index == idx) { d.name = name; updated = true; break; }
                    }
                    if (!updated) {
                        bt_devices_.push_back({idx, mac, name});
                    }
                    std::string list_txt;
                    for (const auto& d : bt_devices_) {
                        list_txt += std::to_string(d.index) + "." + d.name + "  ";
                    }
                    xSemaphoreGive(bt_mutex_);
                    Application::GetInstance().Schedule([this, list_txt]() {
                        if (display_) {
                            display_->SetChatMessage("system", list_txt.c_str());
                        }
                    });
                }
            }
        } else if (line.rfind("SCAN_DONE:", 0) == 0) {
            xSemaphoreTake(bt_mutex_, portMAX_DELAY);
            bt_scan_done_ = true;
            xSemaphoreGive(bt_mutex_);
        } else if (line.rfind("STATUS:CONNECTED:", 0) == 0) {
            std::string name = line.substr(17);
            xSemaphoreTake(bt_mutex_, portMAX_DELAY);
            bt_connected_ = true;
            bt_connected_name_ = name;
            xSemaphoreGive(bt_mutex_);
            Application::GetInstance().Schedule([this, name]() {
                auto* codec = static_cast<NoAudioCodecSimplex*>(GetAudioCodec());
                codec->SwitchOutputPin(AUDIO_I2S_BT_GPIO_DOUT);
                if (display_) {
                    display_->ShowNotification(("BT: " + name).c_str(), 4000);
                }
            });
        } else if (line == "STATUS:DISCONNECTED" || line.rfind("STATUS:FAILED:", 0) == 0) {
            xSemaphoreTake(bt_mutex_, portMAX_DELAY);
            bt_connected_ = false;
            bt_connected_name_.clear();
            xSemaphoreGive(bt_mutex_);
            Application::GetInstance().Schedule([this]() {
                auto* codec = static_cast<NoAudioCodecSimplex*>(GetAudioCodec());
                codec->SwitchOutputPin(AUDIO_I2S_SPK_GPIO_DOUT);
                if (display_) {
                    display_->ShowNotification("Đã ngắt loa BT", 3000);
                }
            });
        }
    }

    static void BtUartRxTask(void* arg) {
        auto* self = static_cast<CompactWifiBoard*>(arg);
        std::string line;
        uint8_t ch;
        while (true) {
            if (uart_read_bytes(BT_UART_NUM, &ch, 1, pdMS_TO_TICKS(100)) > 0) {
                if (ch == '\n' || ch == '\r') {
                    if (!line.empty()) {
                        self->HandleBtUartLine(line);
                        line.clear();
                    }
                } else if (line.size() < 160) {
                    line.push_back((char)ch);
                }
            }
        }
    }

    void InitializeBtUart() {
        bt_mutex_ = xSemaphoreCreateMutex();
        uart_config_t uart_cfg = {
            .baud_rate = BT_UART_BAUD,
            .data_bits = UART_DATA_8_BITS,
            .parity = UART_PARITY_DISABLE,
            .stop_bits = UART_STOP_BITS_1,
            .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
            .source_clk = UART_SCLK_DEFAULT,
        };
        ESP_ERROR_CHECK(uart_driver_install(BT_UART_NUM, 2048, 1024, 0, nullptr, 0));
        ESP_ERROR_CHECK(uart_param_config(BT_UART_NUM, &uart_cfg));
        ESP_ERROR_CHECK(uart_set_pin(BT_UART_NUM, BT_UART_TX_PIN, BT_UART_RX_PIN,
                                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
        xTaskCreate(BtUartRxTask, "bt_uart_rx", 6144, this, 6, nullptr);
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            static int64_t last_music_stop_us = 0;
            int64_t now_us = esp_timer_get_time();
            if (OnlineMusic::GetInstance().IsPlaying()) {
                ESP_LOGI(TAG, "BOOT/Touch click while music playing -> STOP music & resume chat");
                last_music_stop_us = now_us;
                OnlineMusic::GetInstance().StopAndResumeChat();
                return;
            }
            if (last_music_stop_us > 0 && (now_us - last_music_stop_us) < 800000) {
                ESP_LOGI(TAG, "Ignoring bounce click right after stopping music");
                return;
            }
            if (is_free_roaming_.load()) {
                ESP_LOGI(TAG, "BOOT/Touch click while FreeRoam -> STOP FreeRoam");
                StopFreeRoam();
                return;
            }
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                ESP_LOGI(TAG, "BOOT/Touch click while starting -> ResetWifiConfiguration");
                app.Schedule([this]() {
                    ResetWifiConfiguration();
                });
                return;
            }
            app.ToggleChatState();
        });
        boot_button_.OnPressDown([this]() {
            if (is_free_roaming_.load()) {
                ESP_LOGI(TAG, "BOOT/Touch press down while FreeRoam -> STOP FreeRoam");
                StopFreeRoam();
            }
        });
        boot_button_.OnLongPress([this]() {
            if (is_free_roaming_.load()) {
                StopFreeRoam();
                return;
            }
            ESP_LOGI(TAG, "BOOT long press -> ResetWifiConfiguration");
            Application::GetInstance().Schedule([this]() {
                ResetWifiConfiguration();
            });
        });
        boot_button_.OnDoubleClick([this]() {
            if (is_free_roaming_.load()) {
                StopFreeRoam();
                return;
            }
            ESP_LOGI(TAG, "BOOT double click -> ResetWifiConfiguration");
            Application::GetInstance().Schedule([this]() {
                ResetWifiConfiguration();
            });
        });
        boot_button_.OnMultipleClick([this]() {
            if (is_free_roaming_.load()) {
                StopFreeRoam();
                return;
            }
            ESP_LOGI(TAG, "BOOT triple click -> ResetWifiConfiguration");
            Application::GetInstance().Schedule([this]() {
                ResetWifiConfiguration();
            });
        }, 3);
    }

    void InitializeMcpTools() {
        auto& mcp = McpServer::GetInstance();

        mcp.AddTool("self.bluetooth.scan_speakers",
            "Quét tìm các loa Bluetooth xung quanh và hiển thị danh sách đánh số lên màn hình OLED. Gọi hàm này khi người dùng nói 'kết nối với loa bluetooth', 'tìm loa bluetooth', hoặc 'quét bluetooth'.",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                xSemaphoreTake(bt_mutex_, portMAX_DELAY);
                bt_devices_.clear();
                bt_scan_done_ = false;
                xSemaphoreGive(bt_mutex_);

                SendBtUart("SCAN");
                // Wait up to 8 seconds for scan completion
                for (int i = 0; i < 80; i++) {
                    vTaskDelay(pdMS_TO_TICKS(100));
                    xSemaphoreTake(bt_mutex_, portMAX_DELAY);
                    bool done = bt_scan_done_;
                    xSemaphoreGive(bt_mutex_);
                    if (done) break;
                }

                xSemaphoreTake(bt_mutex_, portMAX_DELAY);
                if (bt_devices_.empty()) {
                    xSemaphoreGive(bt_mutex_);
                    return std::string("Không tìm thấy loa Bluetooth nào xung quanh.");
                }
                std::string result = "Đã tìm thấy các thiết bị Bluetooth (đã hiện lên màn hình):\n";
                std::string screen_txt;
                for (const auto& d : bt_devices_) {
                    result += std::to_string(d.index) + ". " + d.name + "\n";
                    screen_txt += std::to_string(d.index) + "." + d.name + "  ";
                }
                xSemaphoreGive(bt_mutex_);
                if (display_) {
                    display_->SetChatMessage("system", screen_txt.c_str());
                }
                result += "Hãy hỏi người dùng muốn chọn thiết bị thứ mấy để kết nối.";
                return result;
            });

        mcp.AddTool("self.bluetooth.connect_speaker",
            "Kết nối tới loa Bluetooth theo số thứ tự từ danh sách đã quét (1, 2, 3...) và phát âm thanh ra loa Bluetooth.",
            PropertyList({
                Property("index", kPropertyTypeInteger, 1, 15)
            }),
            [this](const PropertyList& props) -> ReturnValue {
                int idx = props["index"].value<int>();
                SendBtUart("CONNECT:" + std::to_string(idx));
                for (int i = 0; i < 50; i++) {
                    vTaskDelay(pdMS_TO_TICKS(100));
                    xSemaphoreTake(bt_mutex_, portMAX_DELAY);
                    bool conn = bt_connected_;
                    std::string name = bt_connected_name_;
                    xSemaphoreGive(bt_mutex_);
                    if (conn) {
                        return std::string("Đã kết nối loa Bluetooth: ") + name + " và chuyển âm thanh ra loa ngoài.";
                    }
                }
                return std::string("Đang thử kết nối thiết bị số ") + std::to_string(idx) + ".";
            });

        mcp.AddTool("self.bluetooth.disconnect_speaker",
            "Ngắt kết nối loa Bluetooth và phát âm thanh trở lại loa tích hợp trên robot.",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                SendBtUart("DISCONNECT");
                return std::string("Đã ngắt kết nối loa Bluetooth, chuyển về loa trong.");
            });

        mcp.AddTool("self.robot.move",
            "Điều khiển robot di chuyển: forward (tiến), backward (lùi), left (rẽ trái), right (rẽ phải), stop (dừng). Khi bật cảm biến, robot tự dừng khi gặp vật cản hoặc mép bàn. "
            "Lưu ý: nếu nhận dạng giọng nói tiếng Việt bị sai dấu/nhầm từ (vd 'lùi lại'/'rẽ trái' bị nghe sai dấu), hãy tự suy luận ra lệnh có nghĩa đúng trước khi gọi.",
            PropertyList({
                Property("direction", kPropertyTypeString),
                Property("duration_ms", kPropertyTypeInteger, 1000, 100, 5000)
            }),
            [this](const PropertyList& props) -> ReturnValue {
                std::string dir = props["direction"].value<std::string>();
                int dur = props["duration_ms"].value<int>();
                if (is_free_roaming_.load()) {
                    StopFreeRoam();
                }
                MoveRobotSaved(dir, dur);
                return std::string("OK: ") + dir;
            });

        mcp.AddTool("self.robot.start_free_roam",
            "Bật chế độ robot chạy tự do (tự hành, tự động khám phá và né vật cản, tránh rơi mép bàn). "
            "Robot sẽ tự động chạy quanh phòng, khi gặp vật cản hoặc mép bàn sẽ tự lùi lại và rẽ hướng khác. "
            "Gọi hàm này khi người dùng nói: 'chạy tự do', 'bật chế độ tự do', 'tự hành đi', 'đi dạo đi', 'tự lái đi'.",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                StartFreeRoam();
                return "Đã bật chế độ chạy tự do (tự hành). Robot đang tự động khám phá và né tránh vật cản.";
            });

        mcp.AddTool("self.robot.stop_free_roam",
            "Dừng chế độ robot chạy tự do / tự hành. "
            "Gọi hàm này khi người dùng nói: 'dừng chạy tự do', 'tắt chế độ tự do', 'dừng tự hành', 'đứng yên', 'dừng lại'.",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                StopFreeRoam();
                return "Đã dừng chế độ chạy tự do. Robot đã đứng yên.";
            });

        mcp.AddTool("self.sensor.set_distance_mode",
            "Cài đặt chế độ cảm biến khoảng cách laser (VL53L0X) để tránh vật cản hoặc chống rơi mép bàn. "
            "Gọi hàm này khi người dùng nói: "
            "'bật cảm biến né vật cản' hoặc 'bật tránh vật cản' (mode='obstacle'), "
            "'bật cảm biến tránh rơi' hoặc 'bật cảm biến mép bàn' hoặc 'chống rơi bàn' (mode='cliff'), "
            "'bật tất cả cảm biến' hoặc 'bật cảm biến thông minh' (mode='all'), "
            "'tắt cảm biến khoảng cách' hoặc 'tắt cảm biến né vật cản' hoặc 'tắt cảm biến' (mode='off').",
            PropertyList({
                Property("mode", kPropertyTypeString)
            }),
            [this](const PropertyList& props) -> ReturnValue {
                std::string mode_str = props["mode"].value<std::string>();
                if (mode_str == "obstacle") {
                    distance_mode_ = DIST_OBSTACLE;
                    if (display_) display_->ShowNotification("Bật né vật cản", 2500);
                    return "Đã bật cảm biến né vật cản. Robot sẽ tự dừng khi có vật cản phía trước trong phạm vi " +
                           std::to_string(obstacle_thresh_cm_) + " cm.";
                } else if (mode_str == "cliff") {
                    distance_mode_ = DIST_CLIFF;
                    if (display_) display_->ShowNotification("Bật chống rơi bàn", 2500);
                    return "Đã bật cảm biến chống rơi mép bàn. Độ cao chuẩn là " +
                           std::to_string(baseline_ground_cm_ > 0 ? baseline_ground_cm_ : 6) +
                           " cm. Robot sẽ tự động lùi lại an toàn khi gặp mép bàn.";
                } else if (mode_str == "all") {
                    distance_mode_ = DIST_ALL;
                    if (display_) display_->ShowNotification("Bật tất cả cảm biến", 2500);
                    return "Đã bật toàn bộ cảm biến khoảng cách: vừa né vật cản vừa chống rơi mép bàn.";
                } else {
                    distance_mode_ = DIST_OFF;
                    if (display_) display_->ShowNotification("Tắt cảm biến", 2000);
                    return "Đã tắt cảm biến khoảng cách.";
                }
            });

        mcp.AddTool("self.sensor.get_distance",
            "Đo khoảng cách laser hiện tại từ cảm biến đến vật cản hoặc mặt sàn theo đơn vị centimet (cm). "
            "Gọi khi người dùng hỏi: 'khoảng cách hiện tại bao nhiêu', 'đo khoảng cách', 'phía trước có vật cản không'.",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                int cm = ReadDistanceCm();
                std::string mode_name = "Đang tắt";
                if (distance_mode_ == DIST_OBSTACLE) mode_name = "Né vật cản";
                else if (distance_mode_ == DIST_CLIFF) mode_name = "Chống rơi mép bàn";
                else if (distance_mode_ == DIST_ALL) mode_name = "Né vật cản & Chống rơi";

                if (cm < 0) {
                    return "Cảm biến hiện không đo được vật phản xạ hoặc ngoài tầm đo. (Chế độ hiện tại: " + mode_name + ", Mặt sàn chuẩn: " + std::to_string(baseline_ground_cm_) + " cm).";
                }
                return "Khoảng cách đo được hiện tại là " + std::to_string(cm) + " cm. (Mặt sàn chuẩn: " + std::to_string(baseline_ground_cm_) + " cm, Chế độ: " + mode_name + ").";
            });

        mcp.AddTool("self.sensor.calibrate",
            "Căn chỉnh lại độ cao mặt đất/mặt bàn chuẩn cho cảm biến khoảng cách trong 2 giây. "
            "Gọi khi người dùng nói 'căn chỉnh cảm biến', 'đo lại mặt đất', 'hiệu chuẩn cảm biến'.",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                StartDistanceCalibration();
                return "Đang thực hiện căn chỉnh lại mặt đất cho cảm biến khoảng cách trong 2 giây. Xin giữ yên robot trên mặt bàn phẳng.";
            });

        mcp.AddTool("self.system.enter_wifi_config",
            "Vào chế độ cấu hình Wi-Fi, Robot và loa Bluetooth (mở điểm phát sóng Wi-Fi tại 192.168.4.1). Gọi hàm này khi người dùng nói 'vào cấu hình wifi', 'cài đặt wifi', 'mở cấu hình robot'.",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                xTaskCreate([](void* arg) {
                    vTaskDelay(pdMS_TO_TICKS(1500));
                    static_cast<CompactWifiBoard*>(arg)->ResetWifiConfiguration();
                    vTaskDelete(nullptr);
                }, "enter_wifi_cfg", 4096, this, 5, nullptr);
                return std::string("Đang khởi động lại vào chế độ cấu hình Wi-Fi và Robot tại 192.168.4.1.");
            });

        mcp.AddTool("self.music.play_song",
            "Phát nhạc / mở bài hát trực tuyến từ Zing MP3 hoặc YouTube ra loa thiết bị. "
            "Gọi công cụ này khi người dùng muốn nghe nhạc ('mở bài...', 'phát nhạc...', 'nghe bài...', 'bật nhạc...'). "
            "Luôn tách riêng tên bài hát vào `song_name` và tên ca sĩ vào `artist_name` (viết gọn không dấu gạch ngang, ví dụ song_name='SUPERCAR', artist_name='Sơn Tùng MTP' thay vì 'Sơn Tùng M-TP'). "
            "QUAN TRỌNG KHI KHÔNG NÊU TÊN BÀI CỤ THỂ (ví dụ: 'bài hát bất kỳ', 'đổi bài', 'bài khác', 'qua bài', 'bài tiếp theo', 'nhạc ngẫu nhiên', 'nhạc gì cũng được', 'nhạc ballad', 'nhạc điện tử', 'EDM', 'nhạc trẻ', 'nhạc bolero', 'nhạc chill', 'nhạc buồn', 'nhạc thiếu nhi'...): "
            "BẮT BUỘC đặt `random=true`, để `artist_name=\"\"`, và truyền thể loại hoặc từ khóa yêu cầu vào `song_name` (ví dụ 'ngẫu nhiên', 'đổi bài', 'nhạc ballad', 'EDM', 'bolero', 'chill', 'thiếu nhi') để THIẾT BỊ tự chọn ngẫu nhiên không trùng lặp. "
            "KHÔNG tự bịa tên bài cố định (như 'Nơi này có anh', 'Lạc trôi'...) khi người dùng chỉ yêu cầu đổi bài hoặc nhạc bất kỳ. "
            "Công cụ sẽ trả về tên bài hát thật mà thiết bị vừa chọn, bạn hãy đọc lại tên bài đó cho người dùng. "
            "QUAN TRỌNG VỀ LỖI NGHE NHẦM TIẾNG VIỆT (ASR): Nhận dạng giọng nói hay sai đồng âm, gần âm hoặc thiếu dấu "
            "(ví dụ: '1 công việc'/'một con việc' -> 'Một con vịt', 'cát bụi nổi sầu' -> 'Cắt đôi nỗi sầu'). "
            "1) Nếu tên bài hát đã rõ HOẶC đoán được bài hợp lý nhất từ phát âm gần giống -> TỰ SỬA sang tên bài hát chuẩn rồi gọi tool ngay, trả lời vui vẻ ngắn gọn như 'Đang mở bài ...'. "
            "2) Nếu không rõ tên bài cụ thể thì đặt random=true để thiết bị tự chọn bài ngẫu nhiên, KHÔNG hỏi vặn lại người dùng.",
            PropertyList({
                Property("song_name", kPropertyTypeString),
                Property("artist_name", kPropertyTypeString, std::string("")),
                Property("source", kPropertyTypeString, std::string("zing")),
                Property("random", kPropertyTypeBoolean, false)
            }),
            [this](const PropertyList& props) -> ReturnValue {
                std::string song_name = "";
                std::string artist_name = "";
                std::string source = "zing";
                bool force_random = false;
                try { song_name = props["song_name"].value<std::string>(); } catch (...) {}
                try { artist_name = props["artist_name"].value<std::string>(); } catch (...) {}
                try { source = props["source"].value<std::string>(); } catch (...) {}
                try { force_random = props["random"].value<bool>(); } catch (...) {}
                if (song_name.empty()) {
                    if (force_random) {
                        song_name = "ngẫu nhiên";
                    } else {
                        return std::string("Vui lòng cho biết tên bài hát.");
                    }
                }
                OnlineMusic::GetInstance().Play(song_name, artist_name, source, force_random);
                const std::string& picked_song = OnlineMusic::GetInstance().GetCurrentSong();
                const std::string& picked_artist = OnlineMusic::GetInstance().GetCurrentArtist();
                if (picked_artist.empty()) {
                    return std::string("Đang mở bài: ") + picked_song;
                }
                return std::string("Đang mở bài: ") + picked_song + " - " + picked_artist;
            });

        mcp.AddTool("self.music.stop",
            "Dừng hoặc tắt phát nhạc trên thiết bị. BẮT BUỘC gọi công cụ này ngay khi người dùng nói 'dừng nhạc', 'tắt nhạc', 'ngừng phát', 'tắt đi', 'thôi không nghe nữa'.",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                OnlineMusic::GetInstance().Stop();
                return std::string("OK");
            });

        mcp.AddTool("self.info.get_weather",
            "Xem thời tiết hiện tại và nhiệt độ hôm nay tại một tỉnh/thành phố ở Việt Nam hoặc thế giới. "
            "Gọi khi người dùng hỏi về thời tiết, nhiệt độ, trời mưa hay nắng. "
            "Nếu tên tỉnh/thành phố bị ASR nghe sai gần âm (vd 'hạ nội' -> 'Hà Nội'), hãy tự suy luận sửa sang tên địa danh chuẩn rồi gọi tool luôn, không cần hỏi lại.",
            PropertyList({
                Property("city", kPropertyTypeString, std::string("Hà Nội"))
            }),
            [this](const PropertyList& props) -> ReturnValue {
                std::string city = "Hà Nội";
                try { city = props["city"].value<std::string>(); } catch (...) {}
                return WebTools::GetWeather(city);
            });

        mcp.AddTool("self.info.get_gold_price",
            "Xem giá vàng SJC và vàng nhẫn 9999 PNJ hôm nay tại Việt Nam (giá mua vào, bán ra theo triệu đồng/lượng). Gọi khi người dùng hỏi giá vàng hôm nay.",
            PropertyList(),
            [this](const PropertyList&) -> ReturnValue {
                return WebTools::GetGoldPrice();
            });

        mcp.AddTool("self.info.search_wikipedia",
            "Tra cứu kiến thức lịch sử, khoa học, địa danh, tiểu sử nhân vật từ Wikipedia tiếng Việt. "
            "(Nếu hỏi về lãnh đạo/chức vụ đương nhiệm hiện nay, hãy ưu tiên dùng self.info.web_search). "
            "Nếu câu hỏi có từ bị nghe nhầm đồng âm/sai dấu tiếng Việt, hãy tự suy luận ra ý hợp lý nhất rồi tra cứu và trả lời hóm hỉnh luôn, không hỏi lại người dùng.",
            PropertyList({
                Property("query", kPropertyTypeString)
            }),
            [this](const PropertyList& props) -> ReturnValue {
                std::string query = "";
                try { query = props["query"].value<std::string>(); } catch (...) {}
                return WebTools::SearchWikipedia(query);
            });

        mcp.AddTool("self.info.web_search",
            "Tra cứu thông tin mới nhất và chính xác nhất qua Internet. "
            "BẮT BUỘC gọi công cụ này khi người dùng hỏi về: nhân vật/lãnh đạo đương nhiệm (Thủ tướng, Chủ tịch nước, Tổng Bí thư, Bộ trưởng hiện tại...), tin tức mới nhất, tỷ giá, giá xăng, kết quả bóng đá, sự kiện hiện nay. "
            "TUYỆT ĐỐI KHÔNG tự trả lời bằng kiến thức cũ mà phải gọi tool này để kiểm tra thông tin thực tế. "
            "Nếu câu người dùng có lỗi nghe nhầm gần âm/sai dấu tiếng Việt, hãy tự suy luận sửa thành câu có nghĩa hợp lý nhất rồi tìm kiếm và trả lời tự nhiên, không hỏi lại xác nhận.",
            PropertyList({
                Property("query", kPropertyTypeString)
            }),
            [this](const PropertyList& props) -> ReturnValue {
                std::string query = "";
                try { query = props["query"].value<std::string>(); } catch (...) {}
                return WebTools::WebSearch(query);
            });
    }

public:
    virtual AudioCodec* GetAudioCodec() override {
        static NoAudioCodecSimplex audio_codec(
            AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK, AUDIO_I2S_SPK_GPIO_DOUT,
            AUDIO_I2S_MIC_GPIO_SCK, AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN);
        return &audio_codec;
    }

    virtual void PlayWakePrompt() override {
        auto codec = GetAudioCodec();
        if (!codec) return;
        if (!codec->output_enabled()) {
            codec->EnableOutput(true);
        }
        const size_t chunk_size = 960; // 40ms at 24000Hz
        std::vector<int16_t> chunk;
        chunk.reserve(chunk_size);
        for (size_t i = 0; i < WAKE_PROMPT_PCM_SAMPLES; i += chunk_size) {
            size_t count = std::min(chunk_size, WAKE_PROMPT_PCM_SAMPLES - i);
            chunk.assign(&WAKE_PROMPT_PCM[i], &WAKE_PROMPT_PCM[i] + count);
            codec->OutputData(chunk);
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }

    std::string HandleMicTest(const std::string& action, const std::string& data) {
        if (action == "set_gain") {
            int new_gain = std::atoi(data.c_str());
            if (new_gain >= 20 && new_gain <= 400) {
                NoAudioCodec::SetMicGain(new_gain);
                ESP_LOGI(TAG, "Mic gain dynamically set to %d%%", new_gain);
            }
            return "{\"success\":true}";
        } else if (action == "start") {
            if (is_recording_mic_.load()) {
                return "{\"success\":true,\"status\":\"already_recording\"}";
            }
            {
                std::lock_guard<std::mutex> lock(mic_test_mutex_);
                mic_test_buffer_.clear();
            }
            is_recording_mic_.store(true);
            xTaskCreate([](void* arg) {
                auto* self = static_cast<CompactWifiBoard*>(arg);
                const int CHUNK = 512;
                std::vector<int16_t> temp(CHUNK);
                auto codec = self->GetAudioCodec();
                const size_t MAX_SAMPLES = 16000 * 6; // Max 6s
                while (self->is_recording_mic_.load()) {
                    if (codec->InputData(temp)) {
                        std::lock_guard<std::mutex> lock(self->mic_test_mutex_);
                        if (self->mic_test_buffer_.size() + temp.size() <= MAX_SAMPLES) {
                            self->mic_test_buffer_.insert(self->mic_test_buffer_.end(), temp.begin(), temp.end());
                        } else {
                            break;
                        }
                    }
                }
                self->is_recording_mic_.store(false);
                self->mic_record_task_ = nullptr;
                vTaskDelete(nullptr);
            }, "mic_rec", 4096, this, 4, &mic_record_task_);
            return "{\"success\":true,\"status\":\"recording\"}";
        } else if (action == "stop") {
            is_recording_mic_.store(false);
            int wait_count = 0;
            while (mic_record_task_ != nullptr && wait_count++ < 30) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }

            std::lock_guard<std::mutex> lock(mic_test_mutex_);
            size_t total_samples = mic_test_buffer_.size();
            int peak = 0;
            double sum_sq = 0;
            for (int16_t s : mic_test_buffer_) {
                int val = std::abs((int)s);
                if (val > peak) peak = val;
                sum_sq += (double)val * val;
            }
            double rms = total_samples > 0 ? std::sqrt(sum_sq / total_samples) : 0;
            double peak_db = peak > 0 ? 20.0 * std::log10(peak / 32767.0) : -96.0;
            double rms_db = rms > 0 ? 20.0 * std::log10(rms / 32767.0) : -96.0;
            int level_pct = (int)((peak * 100) / 32767);
            if (level_pct > 100) level_pct = 100;

            std::string quality_msg = "Âm thanh tốt";
            if (peak < 1000) {
                quality_msg = "Tín hiệu quá yếu, hãy tăng độ nhạy Mic hoặc nói to hơn";
            } else if (peak > 30000) {
                quality_msg = "Âm thanh bị vỡ/rè, hãy giảm độ nhạy Mic hoặc nói xa hơn";
            } else {
                quality_msg = "Âm thanh rõ ràng, tín hiệu chuẩn";
            }

            cJSON* root = cJSON_CreateObject();
            cJSON_AddBoolToObject(root, "success", true);
            cJSON_AddNumberToObject(root, "samples", (double)total_samples);
            cJSON_AddNumberToObject(root, "duration_ms", (double)(total_samples * 1000 / 16000));
            cJSON_AddNumberToObject(root, "peak", peak);
            cJSON_AddNumberToObject(root, "peak_db", round(peak_db * 10.0) / 10.0);
            cJSON_AddNumberToObject(root, "rms_db", round(rms_db * 10.0) / 10.0);
            cJSON_AddNumberToObject(root, "level_pct", level_pct);
            cJSON_AddStringToObject(root, "quality", quality_msg.c_str());
            char* s = cJSON_PrintUnformatted(root);
            std::string out(s ? s : "{\"success\":true}");
            cJSON_free(s);
            cJSON_Delete(root);
            return out;
        } else if (action == "playback") {
            xTaskCreate([](void* arg) {
                auto* board = static_cast<CompactWifiBoard*>(arg);
                std::vector<int16_t> play_copy;
                {
                    std::lock_guard<std::mutex> lock(board->mic_test_mutex_);
                    play_copy = board->mic_test_buffer_;
                }
                if (!play_copy.empty()) {
                    // Resample 16000 -> 24000 (ratio 3/2) for MAX98357A output
                    size_t out_len = play_copy.size() * 3 / 2;
                    std::vector<int16_t> play_24k(out_len);
                    for (size_t i = 0; i < out_len; i++) {
                        float src_idx = (float)i * 2.0f / 3.0f;
                        size_t idx0 = (size_t)src_idx;
                        size_t idx1 = std::min(idx0 + 1, play_copy.size() - 1);
                        float frac = src_idx - (float)idx0;
                        play_24k[i] = (int16_t)((1.0f - frac) * play_copy[idx0] + frac * play_copy[idx1]);
                    }
                    auto codec = board->GetAudioCodec();
                    codec->OutputData(play_24k);
                }
                vTaskDelete(nullptr);
            }, "mic_play", 4096, this, 3, nullptr);
            return "{\"success\":true}";
        }
        return "{\"success\":false}";
    }

    esp_err_t HandleMicWav(httpd_req_t* req) {
        std::lock_guard<std::mutex> lock(mic_test_mutex_);
        if (mic_test_buffer_.empty()) {
            httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "No recording");
            return ESP_FAIL;
        }

        struct {
            char riff_tag[4];
            uint32_t riff_length;
            char wave_tag[4];
            char fmt_tag[4];
            uint32_t fmt_length;
            uint16_t audio_format;
            uint16_t num_channels;
            uint32_t sample_rate;
            uint32_t byte_rate;
            uint16_t block_align;
            uint16_t bits_per_sample;
            char data_tag[4];
            uint32_t data_length;
        } __attribute__((packed)) header;

        uint32_t data_size = (uint32_t)(mic_test_buffer_.size() * sizeof(int16_t));
        memcpy(header.riff_tag, "RIFF", 4);
        header.riff_length = 36 + data_size;
        memcpy(header.wave_tag, "WAVE", 4);
        memcpy(header.fmt_tag, "fmt ", 4);
        header.fmt_length = 16;
        header.audio_format = 1;
        header.num_channels = 1;
        header.sample_rate = 16000;
        header.byte_rate = 16000 * 1 * sizeof(int16_t);
        header.block_align = 1 * sizeof(int16_t);
        header.bits_per_sample = 16;
        memcpy(header.data_tag, "data", 4);
        header.data_length = data_size;

        httpd_resp_set_type(req, "audio/wav");
        httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=\"mic_record.wav\"");
        httpd_resp_send_chunk(req, (const char*)&header, sizeof(header));

        const char* pcm_bytes = (const char*)mic_test_buffer_.data();
        size_t remaining = data_size;
        while (remaining > 0) {
            size_t send_len = std::min(remaining, (size_t)2048);
            esp_err_t err = httpd_resp_send_chunk(req, pcm_bytes, send_len);
            if (err != ESP_OK) {
                httpd_resp_send_chunk(req, nullptr, 0);
                return err;
            }
            pcm_bytes += send_len;
            remaining -= send_len;
        }
        httpd_resp_send_chunk(req, nullptr, 0);
        return ESP_OK;
    }

    virtual void StartNetwork() override {
        if (wifi_config_mode_) {
            NoAudioCodec::SetVolumeCap(62);
            ESP_LOGI(TAG, "Entering Wi-Fi Config Mode (16 dBm TX cap, audio cap=62)");
        } else {
            NoAudioCodec::SetVolumeCap(85);
        }
        WifiBoard::StartNetwork();
    }

    virtual void ResetWifiConfiguration() override {
        OnlineMusic::GetInstance().Stop();
        StopFreeRoam();
        DriveMotorsRaw(0, 0);
        NoAudioCodec::SetVolumeCap(62);

        {
            Settings settings("wifi", true);
            settings.SetInt("force_ap", 1);
        }
        if (display_) {
            display_->ShowNotification("Tha tay ra de vao WiFi", 3000);
        }
        // Wait for touch/BOOT pin release (GPIO0 high) so esp_restart() won't enter ROM download mode
        int wait_ms = 0;
        while (gpio_get_level(BOOT_BUTTON_GPIO) == 0 && wait_ms < 3000) {
            vTaskDelay(pdMS_TO_TICKS(50));
            wait_ms += 50;
        }
        if (display_) {
            display_->ShowNotification(Lang::Strings::ENTERING_WIFI_CONFIG_MODE, 2000);
        }
        vTaskDelay(pdMS_TO_TICKS(400));
        esp_restart();
    }

    virtual void SetPowerSaveMode(bool enabled) override {
        WifiBoard::SetPowerSaveMode(enabled);
        if (enabled) {
            ESP_LOGI(TAG, "SetPowerSaveMode(true) -> Stop FreeRoam and motors");
            StopFreeRoam();
            DriveMotorsRaw(0, 0);
            is_moving_forward_.store(false);
        }
    }

    virtual void OnDeviceStateChanged(int state) override {
        static bool wifi_tx_capped = false;
        if (!wifi_tx_capped && state >= 1) {
            if (esp_wifi_set_max_tx_power(68) == ESP_OK) { // 17 dBm max to cut current spikes
                wifi_tx_capped = true;
                ESP_LOGI(TAG, "Wi-Fi max TX power capped to 17 dBm for power stability");
            }
        }
        // Stop music only when waking up from idle (state 2=connecting)
        if (state == 2) {
            OnlineMusic::GetInstance().Stop();
        }
        // Stop free roam whenever waking up or idle
        if (state == 2 || state == 3 || state == 4 || state == 7) {
            if (is_free_roaming_.load()) {
                ESP_LOGI(TAG, "Device state changed to %d -> Stop FreeRoam", state);
                StopFreeRoam();
            }
            DriveMotorsRaw(0, 0);
            is_moving_forward_.store(false);
        }
    }

    static uint16_t LoadWifiCfgHoldMs() {
        uint16_t hold_ms = 1000;
        nvs_handle_t nvs;
        if (nvs_open("robot", NVS_READONLY, &nvs) == ESP_OK) {
            nvs_get_u16(nvs, "wifi_cfg_ms", &hold_ms);
            nvs_close(nvs);
        }
        if (hold_ms < 500) hold_ms = 500;
        if (hold_ms > 60000) hold_ms = 60000;
        hold_ms = (hold_ms / 5) * 5;
        return hold_ms;
    }

    CompactWifiBoard() : boot_button_(BOOT_BUTTON_GPIO, false, LoadWifiCfgHoldMs()) {
        ESP_LOGI(TAG, "Touch/BOOT hold time for WiFi config: %u ms", LoadWifiCfgHoldMs());
        // Clear any mistakenly set MCP endpoint from voice websocket/ota config
        {
            Settings ws_set("websocket", true);
            std::string ws_url = ws_set.GetString("url");
            if (ws_url.find("/mcp/?token=") != std::string::npos) {
                ws_set.EraseKey("url");
                ws_set.EraseKey("version");
            }
            Settings wifi_set("wifi", true);
            std::string ota_url = wifi_set.GetString("ota_url");
            if (ota_url.find("/mcp/?token=") != std::string::npos) {
                wifi_set.EraseKey("ota_url");
            }
        }
        // Cap Wi-Fi max TX power in NVS (i8) so WifiConfigurationAp (AP+STA) and WifiStation never peak at 20 dBm
        {
            nvs_handle_t nvs_wifi;
            if (nvs_open("wifi", NVS_READWRITE, &nvs_wifi) == ESP_OK) {
                int8_t tx_pwr = 0;
                esp_err_t tx_err = nvs_get_i8(nvs_wifi, "max_tx_power", &tx_pwr);
                if (tx_err != ESP_OK || tx_pwr <= 0 || tx_pwr > 64) {
                    if (nvs_set_i8(nvs_wifi, "max_tx_power", 64) == ESP_OK) {
                        nvs_commit(nvs_wifi);
                        ESP_LOGI(TAG, "Saved NVS wifi/max_tx_power=64 (16 dBm) for brownout stability");
                    }
                }
                nvs_close(nvs_wifi);
            }
        }
        // Force default wake word model to wn9_hiesp ("Hi ESP" / "Hai hihi")
        nvs_handle_t nvs_w;
        if (nvs_open("robot", NVS_READWRITE, &nvs_w) == ESP_OK) {
            nvs_set_str(nvs_w, "wake_model", "wn9_hiesp");
            nvs_set_str(nvs_w, "wake_name", "Hi ESP");
            nvs_commit(nvs_w);
            nvs_close(nvs_w);
        }

        // Load mic_gain from NVS "robot"
        uint16_t saved_gain = 100;
        nvs_handle_t nvs_mic;
        if (nvs_open("robot", NVS_READONLY, &nvs_mic) == ESP_OK) {
            nvs_get_u16(nvs_mic, "mic_gain", &saved_gain);
            nvs_close(nvs_mic);
        }
        if (saved_gain < 20 || saved_gain > 400) saved_gain = 100;
        NoAudioCodec::SetMicGain((int)saved_gain);
        ESP_LOGI(TAG, "Initialized Mic Gain from NVS: %d%%", saved_gain);

        WifiConfigurationAp::GetInstance().SetMicTestCallback(
            [this](const std::string& action, const std::string& data) -> std::string {
                return HandleMicTest(action, data);
            }
        );

        WifiConfigurationAp::GetInstance().SetMicWavCallback(
            [this](httpd_req_t* req) -> esp_err_t {
                return HandleMicWav(req);
            }
        );

        InitializeMotors();
        InitializeVl53l0x();
        WifiConfigurationAp::GetInstance().SetRobotTestCallback(
            [this](const std::string& dir, bool inv_l, bool inv_r, bool swap_lr) {
                if (is_free_roaming_.load()) {
                    StopFreeRoam();
                }
                MoveRobot(dir, inv_l, inv_r, swap_lr, 0);
            }
        );
        WifiConfigurationAp::GetInstance().SetDistanceSensorCallback(
            [this](const std::string& action, const std::string& data) -> std::string {
                if (action == "get") {
                    cJSON* root = cJSON_CreateObject();
                    int cur_cm = ReadDistanceCm();
                    cJSON_AddNumberToObject(root, "current_cm", cur_cm);
                    cJSON_AddNumberToObject(root, "baseline_cm", baseline_ground_cm_);
                    cJSON_AddNumberToObject(root, "mode", distance_mode_);
                    cJSON_AddNumberToObject(root, "obs_thresh", obstacle_thresh_cm_);
                    cJSON_AddNumberToObject(root, "cliff_delta", cliff_delta_cm_);
                    char* s = cJSON_PrintUnformatted(root);
                    std::string out(s ? s : "{}");
                    cJSON_free(s);
                    cJSON_Delete(root);
                    return out;
                } else if (action == "set") {
                    cJSON* json = cJSON_Parse(data.c_str());
                    if (json) {
                        cJSON* mode = cJSON_GetObjectItem(json, "sensor_mode");
                        cJSON* obs = cJSON_GetObjectItem(json, "obs_thresh");
                        cJSON* cliff = cJSON_GetObjectItem(json, "cliff_delta");
                        cJSON* base = cJSON_GetObjectItem(json, "baseline_cm");
                        if (cJSON_IsNumber(mode)) distance_mode_ = mode->valueint;
                        if (cJSON_IsNumber(obs)) obstacle_thresh_cm_ = obs->valueint;
                        if (cJSON_IsNumber(cliff)) cliff_delta_cm_ = cliff->valueint;
                        if (cJSON_IsNumber(base) && base->valueint > 0) baseline_ground_cm_ = base->valueint;
                        cJSON_Delete(json);
                    }
                    return "{\"success\":true}";
                } else if (action == "freeroam_start") {
                    StartFreeRoam();
                    return "{\"success\":true,\"free_roam\":true}";
                } else if (action == "freeroam_stop") {
                    StopFreeRoam();
                    return "{\"success\":true,\"free_roam\":false}";
                } else if (action == "freeroam_status") {
                    return std::string("{\"success\":true,\"free_roam\":") + (is_free_roaming_.load() ? "true" : "false") + "}";
                }
                return "{}";
            }
        );
        WifiConfigurationAp::GetInstance().SetBluetoothActionCallback(
            [this](const std::string& action, int index) -> std::string {
                if (action == "scan") {
                    xSemaphoreTake(bt_mutex_, portMAX_DELAY);
                    bt_devices_.clear();
                    bt_scan_done_ = false;
                    xSemaphoreGive(bt_mutex_);
                    SendBtUart("SCAN");
                    return "{\"success\":true}";
                } else if (action == "connect") {
                    SendBtUart("CONNECT:" + std::to_string(index));
                    return "{\"success\":true}";
                } else if (action == "disconnect") {
                    SendBtUart("DISCONNECT");
                    return "{\"success\":true}";
                } else {
                    cJSON* root = cJSON_CreateObject();
                    xSemaphoreTake(bt_mutex_, portMAX_DELAY);
                    cJSON_AddBoolToObject(root, "scanning", !bt_scan_done_ && bt_devices_.empty());
                    cJSON_AddBoolToObject(root, "connected", bt_connected_);
                    cJSON_AddStringToObject(root, "connected_name", bt_connected_name_.c_str());
                    cJSON* arr = cJSON_CreateArray();
                    for (const auto& d : bt_devices_) {
                        cJSON* item = cJSON_CreateObject();
                        cJSON_AddNumberToObject(item, "index", d.index);
                        cJSON_AddStringToObject(item, "mac", d.mac.c_str());
                        cJSON_AddStringToObject(item, "name", d.name.c_str());
                        cJSON_AddItemToArray(arr, item);
                    }
                    xSemaphoreGive(bt_mutex_);
                    cJSON_AddItemToObject(root, "devices", arr);
                    char* s = cJSON_PrintUnformatted(root);
                    std::string out(s);
                    cJSON_free(s);
                    cJSON_Delete(root);
                    return out;
                }
            }
        );
        InitializeDisplayI2c();
        InitializeSsd1306Display();
        InitializeBtUart();
        InitializeButtons();
        InitializeMcpTools();
    }

    virtual Led* GetLed() override {
        static SingleLed led(BUILTIN_LED_GPIO);
        return &led;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }
};

DECLARE_BOARD(CompactWifiBoard);

#include "wifi_board.h"
#include "codecs/no_audio_codec.h"
#include "display/lcd_display.h"
#include "display/oled_display.h"
#include "backlight.h"
#include "robot_t1_face_display.h"
#include "system_reset.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "led/single_led.h"
#include "mcp_server.h"
#include "settings.h"
#include "motor_controller.h"
#include "robot_config_server.h"
#include "power_save_timer.h"

#include <algorithm>
#include <wifi_station.h>
#include <wifi_configuration_ap.h>
#include <esp_log.h>
#include <driver/spi_master.h>
#include <driver/i2c_master.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_sh1106.h>

#define TAG "ROBOT_DAYDONG_S3"

class RobotDaydongS3Board : public WifiBoard {
private:
    i2c_master_bus_handle_t display_i2c_bus_ = nullptr;
    Button boot_button_;
    Display* display_ = nullptr;
    Backlight* backlight_ = nullptr;
    MotorController* motor_controller_ = nullptr;
    RobotConfigServer* config_server_ = nullptr;
    PowerSaveTimer* power_save_timer_ = nullptr;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    int screen_type_ = 1; // 0: OLED 0.96", 1: OLED 1.3" (Mặc định), 2: ST7735 Dọc, 3: ST7735 Ngang, 4: OLED 1.3" SH1106

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_CLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(DISPLAY_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeSt7735Display(bool landscape = false) {
        InitializeSpi();

        ESP_LOGI(TAG, "Initializing ST7735 1.8\" TFT SPI Display (Landscape=%d)", landscape);

        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = DISPLAY_SPI_SCLK_HZ;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(DISPLAY_SPI_HOST, &io_config, &panel_io_));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io_, &panel_config, &panel_));

        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));

        Settings settings("robot_cfg", false);
        bool inv_color = (settings.GetInt("inv_color", 0) == 1);
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_, inv_color));

        int width = DISPLAY_WIDTH;
        int height = DISPLAY_HEIGHT;
        bool swap_xy = landscape;
        bool mirror_x = DISPLAY_MIRROR_X;
        bool mirror_y = DISPLAY_MIRROR_Y;
        int offset_x = settings.GetInt("offset_x", DISPLAY_OFFSET_X);
        int offset_y = settings.GetInt("offset_y", DISPLAY_OFFSET_Y);

        if (landscape) {
            width = DISPLAY_HEIGHT; // 160
            height = DISPLAY_WIDTH; // 128
            mirror_x = true;
            mirror_y = false;
        }

        ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel_, swap_xy));
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel_, mirror_x, mirror_y));

        display_ = new RobotT1FaceDisplay(panel_io_, panel_,
                                    width, height, offset_x, offset_y, mirror_x, mirror_y, swap_xy);

        // Khởi tạo điều khiển đèn nền PWM
        if (DISPLAY_BACKLIGHT_PIN != GPIO_NUM_NC) {
            backlight_ = new PwmBacklight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
            backlight_->RestoreBrightness();
        }
    }

    void InitializeDisplayI2c() {
        i2c_master_bus_config_t bus_config = {
            .i2c_port = (i2c_port_t)0,
            .sda_io_num = OLED_SDA_PIN,
            .scl_io_num = OLED_SCL_PIN,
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

    void InitializeOledDisplay(bool is_13in, bool use_sh1106_driver = false) {
        InitializeDisplayI2c();
        ESP_LOGI(TAG, "Initializing OLED Display (%s, sh1106_drv=%d)",
                 is_13in ? "1.3 inch" : "0.96 inch", (int)use_sh1106_driver);

        esp_lcd_panel_io_i2c_config_t io_config = {
            .dev_addr = 0x3C,
            .on_color_trans_done = nullptr,
            .user_ctx = nullptr,
            .control_phase_bytes = 1,
            .dc_bit_offset = 6,
            .lcd_cmd_bits = 8,
            .lcd_param_bits = 8,
            .flags = {
                .dc_low_on_data = 0,
                .disable_control_phase = 0,
            },
            .scl_speed_hz = 400 * 1000,
        };

        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c_v2(display_i2c_bus_, &io_config, &panel_io_));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = -1;
        panel_config.bits_per_pixel = 1;

        esp_lcd_panel_ssd1306_config_t ssd1306_config = {
            .height = 64,
        };
        panel_config.vendor_config = &ssd1306_config;

        if (use_sh1106_driver) {
            ESP_ERROR_CHECK(esp_lcd_new_panel_sh1106(panel_io_, &panel_config, &panel_));
        } else {
            ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(panel_io_, &panel_config, &panel_));
        }
        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));

        if (esp_lcd_panel_init(panel_) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to initialize OLED display");
            display_ = new NoDisplay();
            return;
        }

        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));
        display_ = new RobotT1OledFaceDisplay(panel_io_, panel_, 128, 64, true, true);
    }

    void InitializePowerSaveTimer() {
        // cpu_max_freq = -1 để giữ WakeNet ("Hi Lily") luôn lắng nghe ngay cả khi màn hình vào chế độ ngủ
        power_save_timer_ = new PowerSaveTimer(-1, 60, -1);
        power_save_timer_->OnEnterSleepMode([this]() {
            ESP_LOGI(TAG, "Entering sleep mode (dim backlight + sleepy eyes)");
            Application::GetInstance().Schedule([this]() {
                if (backlight_) {
                    backlight_->SetBrightness(15);
                }
                if (display_) {
                    display_->SetEmotion("sleepy");
                }
            });
        });
        power_save_timer_->OnExitSleepMode([this]() {
            ESP_LOGI(TAG, "Exiting sleep mode (restore backlight + neutral eyes)");
            Application::GetInstance().Schedule([this]() {
                if (backlight_) {
                    backlight_->RestoreBrightness();
                }
                if (display_) {
                    display_->SetEmotion("neutral");
                }
            });
        });
        power_save_timer_->SetEnabled(true);
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            if (power_save_timer_) {
                power_save_timer_->WakeUp();
            }
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting && !WifiStation::GetInstance().IsConnected()) {
                ResetWifiConfiguration();
            }
            app.ToggleChatState();
        });

        // Giữ nút BOOT (~1.5s) hoặc bấm 3 lần liên tiếp bất cứ lúc nào để vào chế độ phát Wi-Fi cấu hình
        boot_button_.OnLongPress([this]() {
            ESP_LOGI(TAG, "BOOT long press: entering WiFi config mode");
            Application::GetInstance().Schedule([this]() {
                ResetWifiConfiguration();
            });
        });

        boot_button_.OnMultipleClick([this]() {
            ESP_LOGI(TAG, "BOOT triple click: entering WiFi config mode");
            Application::GetInstance().Schedule([this]() {
                ResetWifiConfiguration();
            });
        }, 3);
    }

    void InitializeTools() {
        // Khởi tạo điều khiển động cơ DRV8833
        motor_controller_ = new MotorController(
            MOTOR_LEFT_IN1_PIN, MOTOR_LEFT_IN2_PIN,
            MOTOR_RIGHT_IN3_PIN, MOTOR_RIGHT_IN4_PIN
        );

        // Khởi tạo Web Server cấu hình ở StartNetwork() sau khi lwIP/Wi-Fi đã khởi tạo
        config_server_ = new RobotConfigServer(motor_controller_);

        // Gắn điều khiển chạy thử motor cho giao diện AP 192.168.4.1
        WifiConfigurationAp::GetInstance().SetMotorTestCallback([this](const std::string& cmd) {
            if (!motor_controller_) return;
            if (cmd == "fw") motor_controller_->MoveForward(1000);
            else if (cmd == "bw") motor_controller_->MoveBackward(1000);
            else if (cmd == "left") motor_controller_->TurnLeft(500);
            else if (cmd == "right") motor_controller_->TurnRight(500);
            else if (cmd == "stop") motor_controller_->Stop();
        });

        // Đèn LED mắt
        gpio_config_t led_cfg = {
            .pin_bit_mask = (1ULL << EYE_LED_GPIO),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&led_cfg);
        gpio_set_level(EYE_LED_GPIO, 0);

        auto& mcp = McpServer::GetInstance();
        mcp.AddTool("self.robot.light_on", "Bật đèn mắt robot", PropertyList(), [](const PropertyList& properties) -> ReturnValue {
            gpio_set_level(EYE_LED_GPIO, 1);
            return true;
        });

        mcp.AddTool("self.robot.light_off", "Tắt đèn mắt robot", PropertyList(), [](const PropertyList& properties) -> ReturnValue {
            gpio_set_level(EYE_LED_GPIO, 0);
            return true;
        });

        // Lệnh giọng nói đổi cấu hình màn hình
        mcp.AddTool("self.robot.set_screen_type", "Chuyển đổi loại màn hình (oled13, oled096, sh1106, st7735, st7735_landscape)", PropertyList({
            Property("type", kPropertyTypeString)
        }), [](const PropertyList& properties) -> ReturnValue {
            std::string type = properties["type"].value<std::string>();
            Settings settings("robot_cfg", true);
            if (type.find("sh1106") != std::string::npos) {
                settings.SetInt("screen_type", 4);
                return "Đã đổi cấu hình sang màn hình OLED 1.3 inch (SH1106). Khởi động lại để áp dụng.";
            } else if (type.find("land") != std::string::npos || type.find("ngang") != std::string::npos) {
                settings.SetInt("screen_type", 3);
                return "Đã đổi cấu hình sang màn hình ST7735 nằm ngang (160x128). Khởi động lại để áp dụng.";
            } else if (type.find("st7735") != std::string::npos || type.find("tft") != std::string::npos || type.find("1.8") != std::string::npos) {
                settings.SetInt("screen_type", 2);
                return "Đã đổi cấu hình sang màn hình màu TFT ST7735 1.8 inch (128x160). Khởi động lại để áp dụng.";
            } else if (type.find("0.96") != std::string::npos) {
                settings.SetInt("screen_type", 0);
                return "Đã đổi cấu hình sang màn hình OLED 0.96 inch. Khởi động lại để áp dụng.";
            } else {
                settings.SetInt("screen_type", 1);
                return "Đã đổi cấu hình sang màn hình OLED 1.3 inch (Mặc định). Khởi động lại để áp dụng.";
            }
        });

        // Lệnh giọng nói điều chỉnh độ nhạy gọi wake word "Hi Lily"
        mcp.AddTool("self.robot.set_wake_sensitivity", "Điều chỉnh độ nhạy gọi đánh thức Hi Lily (cao, trung bình, thấp)", PropertyList({
            Property("level", kPropertyTypeString)
        }), [](const PropertyList& properties) -> ReturnValue {
            std::string level = properties["level"].value<std::string>();
            Settings settings("robot_cfg", true);
            if (level.find("cao") != std::string::npos || level.find("high") != std::string::npos || level.find("nhạy") != std::string::npos) {
                settings.SetInt("wake_thresh", 45);
                settings.SetInt("mic_gain", 130);
                return "Đã tăng độ nhạy gọi Hi Lily lên mức rất cao (45%, mic 130%). Hãy khởi động lại để áp dụng.";
            } else if (level.find("thấp") != std::string::npos || level.find("low") != std::string::npos) {
                settings.SetInt("wake_thresh", 70);
                settings.SetInt("mic_gain", 100);
                return "Đã giảm độ nhạy gọi Hi Lily xuống mức ít nhầm lẫn (70%). Hãy khởi động lại để áp dụng.";
            } else {
                settings.SetInt("wake_thresh", 55);
                settings.SetInt("mic_gain", 100);
                return "Đã đặt độ nhạy gọi Hi Lily về mức chuẩn tối ưu (55%). Hãy khởi động lại để áp dụng.";
            }
        });
    }

public:
    RobotDaydongS3Board() : boot_button_(BOOT_BUTTON_GPIO) {
        Settings settings("robot_cfg", false);
        screen_type_ = settings.GetInt("screen_type", 1); // Mặc định OLED 1.3" như cũ

        if (screen_type_ == 2) {
            InitializeSt7735Display(false); // ST7735 Dọc 128x160
        } else if (screen_type_ == 3) {
            InitializeSt7735Display(true);  // ST7735 Ngang 160x128
        } else if (screen_type_ == 4) {
            InitializeOledDisplay(true, true);   // OLED 1.3" SH1106 driver
        } else if (screen_type_ == 0) {
            InitializeOledDisplay(false, false); // OLED 0.96" SSD1306
        } else {
            InitializeOledDisplay(true, false);  // OLED 1.3" mặc định (giống bản gốc)
        }

        InitializeButtons();
        InitializeTools();
        InitializePowerSaveTimer();
    }

    virtual void StartNetwork() override {
        WifiBoard::StartNetwork();
        if (config_server_ && !wifi_config_mode_) {
            config_server_->Start(8080);
        }
    }

    virtual void SetPowerSaveMode(bool enabled) override {
        if (power_save_timer_) {
            if (!enabled) {
                power_save_timer_->WakeUp();
            }
            power_save_timer_->SetEnabled(enabled);
        }
        WifiBoard::SetPowerSaveMode(enabled);
    }

    virtual Backlight* GetBacklight() override {
        return backlight_;
    }

    virtual Led* GetLed() override {
        static SingleLed led(BUILTIN_LED_GPIO);
        return &led;
    }

    virtual AudioCodec* GetAudioCodec() override {
        static NoAudioCodecSimplex audio_codec(AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK, AUDIO_I2S_SPK_GPIO_DOUT,
            AUDIO_I2S_MIC_GPIO_SCK, AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN);
        static bool gain_initialized = false;
        if (!gain_initialized) {
            gain_initialized = true;
            Settings settings("robot_cfg", false);
            int mic_gain = std::clamp<int>(settings.GetInt("mic_gain", 100), 50, 250);
            audio_codec.SetInputGain(mic_gain / 100.0f);
        }
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }
};

DECLARE_BOARD(RobotDaydongS3Board);

#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>
#include <driver/spi_master.h>

// ===== ÂM THANH I2S (MIC INMP441 + DAC MAX98357A) =====
#define AUDIO_INPUT_SAMPLE_RATE  16000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000
#define AUDIO_I2S_METHOD_SIMPLEX

// Mic INMP441
#define AUDIO_I2S_MIC_GPIO_WS   GPIO_NUM_4
#define AUDIO_I2S_MIC_GPIO_SCK  GPIO_NUM_5
#define AUDIO_I2S_MIC_GPIO_DIN  GPIO_NUM_6

// Loa MAX98357A
#define AUDIO_I2S_SPK_GPIO_DOUT GPIO_NUM_7
#define AUDIO_I2S_SPK_GPIO_BCLK GPIO_NUM_15
#define AUDIO_I2S_SPK_GPIO_LRCK GPIO_NUM_16

// ===== MÀN HÌNH TFT 1.8 INCH (128x160 SPI CHIP ST7735) =====
#define DISPLAY_SPI_HOST        SPI3_HOST
#define DISPLAY_CLK_PIN         GPIO_NUM_12  // SCL / SCK
#define DISPLAY_MOSI_PIN        GPIO_NUM_11  // SDA / MOSI
#define DISPLAY_MISO_PIN        GPIO_NUM_NC  // MISO không dùng
#define DISPLAY_DC_PIN          GPIO_NUM_14  // A0 / DC (Data/Command)
#define DISPLAY_RST_PIN         GPIO_NUM_13  // RES / RST (Reset)
#define DISPLAY_CS_PIN          GPIO_NUM_10  // CS (Chip Select)
#define DISPLAY_BACKLIGHT_PIN   GPIO_NUM_21  // BLK / LED (Đèn nền - có thể nối thẳng 3.3V)
#define DISPLAY_BACKLIGHT_OUTPUT_INVERT false

#define DISPLAY_SPI_SCLK_HZ     (27 * 1000 * 1000)

// Thông số hiển thị ST7735 1.8 inch (128x160)
#define DISPLAY_WIDTH           128
#define DISPLAY_HEIGHT          160
#define DISPLAY_MIRROR_X        true
#define DISPLAY_MIRROR_Y        true
#define DISPLAY_SWAP_XY         false
#define DISPLAY_INVERT_COLOR    false
#define DISPLAY_RGB_ORDER       LCD_RGB_ELEMENT_ORDER_RGB
#define DISPLAY_OFFSET_X        0
#define DISPLAY_OFFSET_Y        0
#define DISPLAY_SPI_MODE        0

// Màn hình OLED SSD1306/SH1106 I2C (dự phòng)
#define OLED_SDA_PIN            GPIO_NUM_41
#define OLED_SCL_PIN            GPIO_NUM_42

// ===== ĐIỀU KHIỂN ĐỘNG CƠ DRV8833 (XE DÂY ĐỒNG) =====
#define MOTOR_LEFT_IN1_PIN      GPIO_NUM_1
#define MOTOR_LEFT_IN2_PIN      GPIO_NUM_2
#define MOTOR_RIGHT_IN3_PIN     GPIO_NUM_40
#define MOTOR_RIGHT_IN4_PIN     GPIO_NUM_39

// ===== ĐÈN LED VÀ NÚT BẤM =====
#define BUILTIN_LED_GPIO        GPIO_NUM_48
#define EYE_LED_GPIO            GPIO_NUM_47
#define BOOT_BUTTON_GPIO        GPIO_NUM_0

// LƯU Ý: Phần thẻ nhớ MicroSD đã được LOẠI BỎ hoàn toàn.

#endif // _BOARD_CONFIG_H_

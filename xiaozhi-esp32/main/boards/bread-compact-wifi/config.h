#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>
#include <driver/uart.h>

#define AUDIO_INPUT_SAMPLE_RATE  16000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

// Simplex I2S mode (INMP441 mic + MAX98357A / ESP32-BT speaker)
#define AUDIO_I2S_METHOD_SIMPLEX

#ifdef AUDIO_I2S_METHOD_SIMPLEX
#define AUDIO_I2S_MIC_GPIO_WS    GPIO_NUM_4
#define AUDIO_I2S_MIC_GPIO_SCK   GPIO_NUM_5
#define AUDIO_I2S_MIC_GPIO_DIN   GPIO_NUM_6
#define AUDIO_I2S_SPK_GPIO_DOUT  GPIO_NUM_7
#define AUDIO_I2S_BT_GPIO_DOUT   GPIO_NUM_18
#define AUDIO_I2S_SPK_GPIO_BCLK  GPIO_NUM_15
#define AUDIO_I2S_SPK_GPIO_LRCK  GPIO_NUM_16
#endif

// UART1 to ESP32 Bluetooth A2DP Bridge (S3 TX=43 -> BT RX2=16, S3 RX=44 <- BT TX2=17)
#define BT_UART_NUM              UART_NUM_1
#define BT_UART_TX_PIN           GPIO_NUM_43
#define BT_UART_RX_PIN           GPIO_NUM_44
#define BT_UART_BAUD             115200

// DRV8833 Motor Driver
#define MOTOR_LEFT_IN1           GPIO_NUM_2
#define MOTOR_LEFT_IN2           GPIO_NUM_1
#define MOTOR_RIGHT_IN3          GPIO_NUM_21
#define MOTOR_RIGHT_IN4          GPIO_NUM_8

// VL53L0X Distance Sensor (I2C_NUM_1)
#define VL53L0X_SDA_PIN          GPIO_NUM_40
#define VL53L0X_SCL_PIN          GPIO_NUM_39

// LEDs & Buttons
#define BUILTIN_LED_GPIO         GPIO_NUM_48
#define EYE_LED_1_GPIO           GPIO_NUM_10
#define EYE_LED_2_GPIO           GPIO_NUM_11
#define BOOT_BUTTON_GPIO         GPIO_NUM_0
#define TOUCH_BUTTON_GPIO        GPIO_NUM_NC
#define VOLUME_UP_BUTTON_GPIO    GPIO_NUM_NC
#define VOLUME_DOWN_BUTTON_GPIO  GPIO_NUM_NC

// OLED Display (I2C_NUM_0)
#define DISPLAY_SDA_PIN          GPIO_NUM_41
#define DISPLAY_SCL_PIN          GPIO_NUM_42
#define DISPLAY_WIDTH            128
#define DISPLAY_HEIGHT           64
#define DISPLAY_MIRROR_X         false
#define DISPLAY_MIRROR_Y         false

#endif // _BOARD_CONFIG_H_

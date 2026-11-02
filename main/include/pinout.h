#ifndef PINOUT_H
#define PINOUT_H

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

/**
 * @file pinout.h
 * @brief Asignación congelada de pines con inmunidad de silicio para ESP32 WROOM-32.
 *        Evita pines de Flash SPI (GPIO 6-11) y canales ADC2 (conflicto con Wi-Fi).
 */

/* --- Sensores Analógicos (Exclusivamente ADC1) --- */
#define PIN_LDR_ADC_UNIT        ADC_UNIT_1
#define PIN_LDR_ADC_CHAN        ADC_CHANNEL_6   /* GPIO 34 (Input-Only) */

/* --- Sensores Digitales e Interrupciones --- */
#define PIN_PIR_SENSOR          GPIO_NUM_13     /* Flanco de subida (ISR) */
#define PIN_HC_TRIG             GPIO_NUM_17     /* Salida pulso 10 us */
#define PIN_HC_ECHO             GPIO_NUM_16     /* Entrada temporizada */
#define PIN_IR_RECEIVER         GPIO_NUM_4      /* Periférico RMT RX */
#define PIN_DOORBELL_BTN        GPIO_NUM_19     /* Pull-up interna (ISR) */

/* --- Bus I2C Nativo (Pantalla OLED SSD1306 / SH1106) --- */
#define PIN_I2C_SDA             GPIO_NUM_21
#define PIN_I2C_SCL             GPIO_NUM_22
#define I2C_MASTER_PORT         I2C_NUM_0
#define I2C_MASTER_FREQ_HZ      400000          /* 400 kHz Fast Mode */
#define OLED_I2C_ADDR           0x3C

/* --- Actuadores e Indicadores --- */
#define PIN_RELAY_LOCK          GPIO_NUM_2      /* Cerradura solenoide 12V */
#define PIN_BUZZER_PWM          GPIO_NUM_18     /* Periférico LEDC PWM */
#define PIN_LED_RED             GPIO_NUM_25     /* Indicador Alarma / Bloqueo */
#define PIN_LED_GREEN           GPIO_NUM_26     /* Indicador Acceso Concedido */

#endif /* PINOUT_H */

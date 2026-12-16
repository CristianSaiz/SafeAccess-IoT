#ifndef PINOUT_H
#define PINOUT_H

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

/* Pines del ESP32-WROOM-32. Se evitan los de la flash (GPIO 6-11) y el ADC2,
 * que no se puede leer con el Wi-Fi activo. */

#define PIN_LDR_ADC_UNIT        ADC_UNIT_1
#define PIN_LDR_ADC_CHAN        ADC_CHANNEL_6   /* GPIO 34, solo entrada */

#define PIN_PIR_SENSOR          GPIO_NUM_13     /* Interrupción por flanco de subida */
#define PIN_HC_TRIG             GPIO_NUM_17
#define PIN_HC_ECHO             GPIO_NUM_16     /* Eco de 5 V a través de divisor */
#define PIN_IR_RECEIVER         GPIO_NUM_4      /* RMT RX */
#define PIN_DOORBELL_BTN        GPIO_NUM_19     /* Pull-up interna, flanco de bajada */

/* Pantalla OLED SH1106 / SSD1306 */
#define PIN_I2C_SDA             GPIO_NUM_21
#define PIN_I2C_SCL             GPIO_NUM_22
#define I2C_MASTER_PORT         I2C_NUM_0
#define I2C_MASTER_FREQ_HZ      400000
#define OLED_I2C_ADDR           0x3C

/* Relé de la cerradura: nivel alto = abierta. GPIO 2 es pin de arranque (strapping) */
#define PIN_RELAY_LOCK          GPIO_NUM_2
#define PIN_BUZZER_PWM          GPIO_NUM_18     /* Zumbador pasivo, PWM LEDC */
#define PIN_LED_RED             GPIO_NUM_25     /* Armado / alarma */
#define PIN_LED_GREEN           GPIO_NUM_26     /* Acceso concedido */

#endif /* PINOUT_H */

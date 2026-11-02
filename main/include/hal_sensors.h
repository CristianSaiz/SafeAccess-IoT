#ifndef HAL_SENSORS_H
#define HAL_SENSORS_H

#include <stdbool.h>
#include "esp_err.h"
#include "app_types.h"

/**
 * @brief Inicializa ADC1 con calibración eFuse, GPIOs con ISR (PIR/Timbre),
 *        pines del HC-SR04 y receptor infrarrojo RMT.
 */
esp_err_t hal_sensors_init(QueueHandle_t intr_queue);

/**
 * @brief Lee la tensión de la LDR en milivoltios usando ADC1_CH6 calibrado.
 */
esp_err_t hal_ldr_read_mv(int *out_mv);

/**
 * @brief Dispara pulso de 10 us en HC-SR04 y mide la distancia en centímetros.
 */
esp_err_t hal_ultrasonic_measure_cm(float *out_cm);

/**
 * @brief Comprueba de forma no bloqueante si se ha recibido una trama IR NEC
 *        y acumula dígitos hasta formar un PIN de 4 caracteres.
 */
bool hal_ir_poll_pin(char *out_pin_4digits);

#endif /* HAL_SENSORS_H */

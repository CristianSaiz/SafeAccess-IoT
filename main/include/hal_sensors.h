#ifndef HAL_SENSORS_H
#define HAL_SENSORS_H

#include <stdbool.h>
#include "esp_err.h"
#include "app_types.h"

/**
 * @brief Inicializa el ADC de la LDR, el HC-SR04, las interrupciones del PIR y del
 *        timbre (que se envían a intr_queue) y el receptor IR por RMT.
 */
esp_err_t hal_sensors_init(QueueHandle_t intr_queue);

/**
 * @brief Lee la tensión de la LDR en milivoltios.
 */
esp_err_t hal_ldr_read_mv(int *out_mv);

/**
 * @brief Mide la distancia con el HC-SR04. Devuelve 400 cm si el eco no empieza en 6 ms.
 *        Espera activa: puede tardar hasta unos 31 ms.
 */
esp_err_t hal_ultrasonic_measure_cm(float *out_cm);

/**
 * @brief Sin bloquear, procesa la última trama IR recibida y acumula dígitos.
 *        Devuelve true cuando hay 4 dígitos y los copia en out_pin_4digits (5 bytes).
 */
bool hal_ir_poll_pin(char *out_pin_4digits);

#endif /* HAL_SENSORS_H */

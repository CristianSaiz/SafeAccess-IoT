#ifndef HAL_ACTUATORS_H
#define HAL_ACTUATORS_H

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

/**
 * @brief Configura el relé en GPIO 2, los LEDs en GPIO 25/26 y el PWM LEDC en GPIO 18.
 */
esp_err_t hal_actuators_init(void);

/**
 * @brief Conmuta el estado del relé de la cerradura eléctrica (1 = Abierto, 0 = Cerrado).
 */
esp_err_t hal_relay_set(bool open);

/**
 * @brief Emite un tono PWM en el zumbador pasivo mediante el periférico LEDC.
 */
esp_err_t hal_buzzer_beep(uint32_t freq_hz, uint32_t duration_ms);

/**
 * @brief Actualiza los indicadores LED Rojo (alarma/bloqueado) y Verde (acceso concedido).
 */
esp_err_t hal_leds_set(bool red_on, bool green_on);

#endif /* HAL_ACTUATORS_H */

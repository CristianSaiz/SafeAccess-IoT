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
 * @brief Activa (true, nivel alto en GPIO 2) o desactiva el relé de la cerradura.
 *        Supone un módulo de relé activo a nivel alto.
 */
esp_err_t hal_relay_set(bool open);

/**
 * @brief Emite un tono en el zumbador. Bloquea a la tarea durante duration_ms.
 */
esp_err_t hal_buzzer_beep(uint32_t freq_hz, uint32_t duration_ms);

/**
 * @brief Enciende o apaga los LED rojo (armado / alarma) y verde (acceso concedido).
 */
esp_err_t hal_leds_set(bool red_on, bool green_on);

#endif /* HAL_ACTUATORS_H */

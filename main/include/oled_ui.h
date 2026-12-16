#ifndef OLED_UI_H
#define OLED_UI_H

#include "esp_err.h"

/**
 * @brief Inicializa el bus I2C y la pantalla SH1106 / SSD1306 en 0x3C.
 *        Si la pantalla no responde, el firmware sigue funcionando sin ella.
 */
esp_err_t oled_ui_init(void);

/**
 * @brief Redibuja la pantalla cada 250 ms con el último estado de q_telemetry_ui.
 */
void vTask_OLED_UI(void *pvParameters);

#endif /* OLED_UI_H */

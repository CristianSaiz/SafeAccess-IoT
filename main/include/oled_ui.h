#ifndef OLED_UI_H
#define OLED_UI_H

#include "esp_err.h"

/**
 * @brief Inicializa el bus I2C maestro mediante driver/i2c_master.h y configura
 *        el controlador SSD1306 / SH1106 en 0x3C.
 */
esp_err_t oled_ui_init(void);

/**
 * @brief Tarea de FreeRTOS (Core 1) que lee el estado mediante xQueuePeek()
 *        y refresca la interfaz local sin parpadeos.
 */
void vTask_OLED_UI(void *pvParameters);

#endif /* OLED_UI_H */

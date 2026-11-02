#ifndef TELEGRAM_CAM_H
#define TELEGRAM_CAM_H

#include "esp_err.h"

/**
 * @brief Inicializa el subsistema de videoverificación móvil.
 */
esp_err_t telegram_cam_init(void);

/**
 * @brief Tarea bajo demanda (Core 0): descarga fotograma JPEG del smartphone en RAM
 *        y lo envía mediante multipart/form-data a la API HTTPS de Telegram.
 */
void vTask_Telegram_Photo(void *pvParameters);

#endif /* TELEGRAM_CAM_H */

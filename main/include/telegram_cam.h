#ifndef TELEGRAM_CAM_H
#define TELEGRAM_CAM_H

#include "esp_err.h"

/**
 * @brief Silencia los logs de esp_http_client, que incluirían la URL con el token del bot.
 */
esp_err_t telegram_cam_init(void);

/**
 * @brief Por cada alerta de q_telegram_alerts, descarga una foto de la cámara IP
 *        y la envía a Telegram.
 */
void vTask_Telegram_Photo(void *pvParameters);

#endif /* TELEGRAM_CAM_H */

#ifndef OTA_MANAGER_H
#define OTA_MANAGER_H

#include "esp_err.h"

/**
 * @brief Si la imagen en ejecución está pendiente de verificar tras una OTA,
 *        la marca como válida y cancela el rollback.
 */
esp_err_t ota_manager_verify_boot(void);

/**
 * @brief Espera OTA_REQUEST_BIT y descarga el firmware de OTA_URL.
 *        Ninguna tarea activa ese bit todavía.
 */
void vTask_OTA(void *pvParameters);

#endif /* OTA_MANAGER_H */

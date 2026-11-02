#ifndef OTA_MANAGER_H
#define OTA_MANAGER_H

#include "esp_err.h"

/**
 * @brief Verifica la partición de arranque y confirma la validez de la imagen OTA
 *        cancelando el rollback automático tras comprobar periféricos.
 */
esp_err_t ota_manager_verify_boot(void);

/**
 * @brief Tarea de supervisión de actualización inalámbrica HTTPS Dual-OTA.
 */
void vTask_OTA(void *pvParameters);

#endif /* OTA_MANAGER_H */

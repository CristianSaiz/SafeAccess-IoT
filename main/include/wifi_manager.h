#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include "esp_err.h"
#include "app_types.h"

/**
 * @brief Monta la partición SPIFFS, carga wifi_config.txt e inicializa las interfaces
 *        esp_netif STA y AP una única vez en todo el ciclo de vida del firmware.
 */
esp_err_t wifi_manager_init(void);

/**
 * @brief Obtiene una copia segura de la configuración cargada desde SPIFFS.
 */
void wifi_manager_get_config(sys_config_t *out_cfg);

/**
 * @brief Devuelve la cadena con la dirección IP actual (STA o SoftAP).
 */
const char* wifi_manager_get_ip(void);

/**
 * @brief Tarea de gestión de red (Core 0): intenta conexión STA con Modem-Sleep
 *        y conmuta automáticamente a Failover (SoftAP + HTTP + BLE) tras N fallos.
 */
void vTask_WiFi_Manager(void *pvParameters);

#endif /* WIFI_MANAGER_H */

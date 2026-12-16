#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include "esp_err.h"
#include "app_types.h"

/**
 * @brief Monta SPIFFS, carga wifi_config.txt y prepara la pila de red y el driver Wi-Fi.
 */
esp_err_t wifi_manager_init(void);

/**
 * @brief Copia la configuración cargada.
 */
void wifi_manager_get_config(sys_config_t *out_cfg);

/**
 * @brief IP actual: la obtenida en modo STA o 192.168.4.1 en el punto de acceso.
 */
const char* wifi_manager_get_ip(void);

/**
 * @brief Conecta en modo STA y, tras 5 reintentos fallidos, levanta el punto de acceso
 *        de configuración con el portal HTTP.
 */
void vTask_WiFi_Manager(void *pvParameters);

#endif /* WIFI_MANAGER_H */

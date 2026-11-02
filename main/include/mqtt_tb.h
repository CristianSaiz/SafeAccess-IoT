#ifndef MQTT_TB_H
#define MQTT_TB_H

#include "esp_err.h"

/**
 * @brief Inicializa la configuración del cliente MQTT para ThingsBoard.
 */
esp_err_t mqtt_tb_init(void);

/**
 * @brief Tarea de telemetría periódica en JSON y escucha de comandos RPC ("Abrir Puerta").
 */
void vTask_MQTT_ThingsBoard(void *pvParameters);

#endif /* MQTT_TB_H */

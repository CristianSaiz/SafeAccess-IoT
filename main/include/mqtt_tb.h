#ifndef MQTT_TB_H
#define MQTT_TB_H

/**
 * @brief Publica la telemetría en ThingsBoard cada 3 s y atiende las órdenes RPC
 *        openDoor y setLock.
 */
void vTask_MQTT_ThingsBoard(void *pvParameters);

#endif /* MQTT_TB_H */

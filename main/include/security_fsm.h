#ifndef SECURITY_FSM_H
#define SECURITY_FSM_H

#include "esp_err.h"

/**
 * @brief Inicializa el estado base de la máquina de estados de seguridad.
 */
esp_err_t security_fsm_init(void);

/**
 * @brief Tarea determinista en Core 1: evalúa el filtrado multicapa
 *        (PIR -> HC-SR04 < 100cm -> LDR sabotaje), PIN IR, relé 5s y Task WDT.
 */
void vTask_Security_FSM(void *pvParameters);

#endif /* SECURITY_FSM_H */

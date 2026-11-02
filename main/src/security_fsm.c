#include "security_fsm.h"
#include "app_types.h"
#include "hal_sensors.h"
#include "hal_actuators.h"
#include "wifi_manager.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "SEC_FSM";
#define PROXIMITY_THRESHOLD_CM  100.0f
#define LDR_SABOTAGE_MV_MIN     250
#define RELAY_UNLOCK_TIME_US    (5 * 1000000LL) /* 5 segundos exactos */

esp_err_t security_fsm_init(void)
{
    return ESP_OK;
}

void vTask_Security_FSM(void *pvParameters)
{
    /* Suscripción explícita de la tarea crítica de Core 1 al Task Watchdog Timer */
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    sys_config_t cfg;
    wifi_manager_get_config(&cfg);

    telemetry_msg_t state_msg = {
        .state = SEC_STATE_ARMED_IDLE,
        .distance_cm = 250.0f,
        .ldr_mv = 1800,
        .lock_open = false,
        .sabotage_detected = false,
        .access_count = 0,
        .ip_addr = "0.0.0.0"
    };

    int64_t unlock_deadline_us = 0;
    gpio_intr_event_t intr_evt;
    char rx_pin[5] = {0};

    while (1) {
        /* Alimentar al Task Watchdog Timer (TWDT < 5 s) */
        esp_task_wdt_reset();

        /* 1. Muestreo periódico de sensores físicos en Core 1 */
        hal_ultrasonic_measure_cm(&state_msg.distance_cm);
        hal_ldr_read_mv(&state_msg.ldr_mv);
        strncpy(state_msg.ip_addr, wifi_manager_get_ip(), sizeof(state_msg.ip_addr) - 1);

        /* 2. Evaluación de sabotaje óptico perimetral en LDR */
        if (state_msg.ldr_mv < LDR_SABOTAGE_MV_MIN && !state_msg.lock_open) {
            if (!state_msg.sabotage_detected) {
                state_msg.sabotage_detected = true;
                state_msg.state = SEC_STATE_SABOTAGE_ALERT;
                ESP_LOGW(TAG, "Sabotaje luminico detectado en LDR (%d mV)", state_msg.ldr_mv);
                hal_buzzer_beep(3000, 150);

                intrusion_alert_t alert = {
                    .trigger_distance_cm = state_msg.distance_cm,
                    .trigger_ldr_mv = state_msg.ldr_mv,
                    .is_sabotage = true,
                    .is_doorbell = false,
                    .reason = "Sabotaje luminico perimetral LDR"
                };
                xQueueSend(q_telegram_alerts, &alert, 0);
            }
        } else {
            state_msg.sabotage_detected = false;
        }

        /* 3. Verificación de código PIN por mando IR (TSOP1838) */
        if (hal_ir_poll_pin(rx_pin)) {
            if (strcmp(rx_pin, cfg.ir_pin) == 0) {
                ESP_LOGI(TAG, "PIN IR correcto. Desbloqueando cerradura durante 5 s");
                state_msg.state = SEC_STATE_ACCESS_GRANTED;
                state_msg.lock_open = true;
                state_msg.access_count++;
                unlock_deadline_us = esp_timer_get_time() + RELAY_UNLOCK_TIME_US;
                hal_relay_set(true);
                hal_leds_set(false, true);
                hal_buzzer_beep(2500, 120);
            } else {
                ESP_LOGW(TAG, "PIN IR incorrecto (%s)", rx_pin);
                hal_buzzer_beep(800, 300);
            }
        }

        /* 4. Verificación de comando remoto RPC desde ThingsBoard ("Abrir Puerta") */
        EventBits_t ev = xEventGroupClearBits(eg_system_events, RPC_OPEN_DOOR_BIT);
        if (ev & RPC_OPEN_DOOR_BIT) {
            state_msg.state = SEC_STATE_ACCESS_GRANTED;
            state_msg.lock_open = true;
            state_msg.access_count++;
            unlock_deadline_us = esp_timer_get_time() + RELAY_UNLOCK_TIME_US;
            hal_relay_set(true);
            hal_leds_set(false, true);
            hal_buzzer_beep(2500, 120);
        }

        /* 5. Temporización no bloqueante para cierre automático del relé tras 5 s */
        if (state_msg.lock_open && (esp_timer_get_time() >= unlock_deadline_us)) {
            ESP_LOGI(TAG, "Tiempo de apertura finalizado. Cerrando solenoide.");
            state_msg.lock_open = false;
            state_msg.state = SEC_STATE_ARMED_IDLE;
            hal_relay_set(false);
            hal_leds_set(true, false);
        }

        /* 6. Procesamiento de eventos de interrupción (PIR y Timbre) con timeout de 200 ms */
        if (xQueueReceive(q_gpio_events, &intr_evt, pdMS_TO_TICKS(200)) == pdTRUE) {
            if (intr_evt.type == INTR_EVT_PIR_MOTION && !state_msg.lock_open) {
                state_msg.state = SEC_STATE_VERIFYING_PRESENCE;
                hal_ultrasonic_measure_cm(&state_msg.distance_cm);

                /* Filtro multicapa: PIR activo + Distancia ultrasónica < 100 cm */
                if (state_msg.distance_cm < PROXIMITY_THRESHOLD_CM) {
                    ESP_LOGE(TAG, "INTRUSION CONFIRMADA a %.1f cm (LDR: %d mV)",
                             state_msg.distance_cm, state_msg.ldr_mv);
                    state_msg.state = SEC_STATE_ALARM_INTRUSION;
                    hal_leds_set(true, false);
                    hal_buzzer_beep(3200, 250);

                    intrusion_alert_t alert = {
                        .trigger_distance_cm = state_msg.distance_cm,
                        .trigger_ldr_mv = state_msg.ldr_mv,
                        .is_sabotage = state_msg.sabotage_detected,
                        .is_doorbell = false,
                        .reason = "Intrusion confirmada (PIR + Ultrasonido < 1m)"
                    };
                    xQueueSend(q_telegram_alerts, &alert, 0);
                } else {
                    ESP_LOGI(TAG, "Falsa alarma descartada por filtro ultrasonico (%.1f cm >= 100 cm)",
                             state_msg.distance_cm);
                    state_msg.state = SEC_STATE_ARMED_IDLE;
                }
            } else if (intr_evt.type == INTR_EVT_DOORBELL_PRESS) {
                ESP_LOGI(TAG, "Timbre pulsado en puerta; solicitando captura visual");
                hal_buzzer_beep(1800, 150);
                intrusion_alert_t alert = {
                    .trigger_distance_cm = state_msg.distance_cm,
                    .trigger_ldr_mv = state_msg.ldr_mv,
                    .is_sabotage = false,
                    .is_doorbell = true,
                    .reason = "Llamada manual en timbre de entrada"
                };
                xQueueSend(q_telegram_alerts, &alert, 0);
            }
        }

        /* 7. Difusión 1-a-N sin inanición hacia OLED y MQTT */
        xQueueOverwrite(q_telemetry_ui, &state_msg);
    }
}

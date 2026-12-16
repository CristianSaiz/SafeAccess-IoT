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
#define LDR_SABOTAGE_MV_MIN     250     /* Entrada en sabotaje: por debajo de este valor */
#define LDR_SABOTAGE_MV_CLEAR   400     /* Salida de sabotaje: igual o por encima de este valor */
#define LDR_SABOTAGE_SAMPLES    3       /* Muestras consecutivas para entrar o salir */
#define LDR_SAMPLE_MIN_US       (150 * 1000LL) /* Separación mínima entre muestras; el bucle dura unos 200 ms */
#define INTRUSION_CLEAR_TIME_US (2 * 1000000LL) /* Zona despejada para dar por finalizada la intrusion */
#define RELAY_UNLOCK_TIME_US    (5 * 1000000LL) /* Se comprueba en cada iteración del bucle */

/* Temporizadores y contadores internos de la FSM */
typedef struct {
    int64_t unlock_deadline_us;
    int64_t last_ldr_sample_us;
    int64_t clear_since_us;     /* Inicio de la zona despejada (0 = sin cuenta) */
    int ldr_low_count;
    int ldr_high_count;
} fsm_ctx_t;

static void reset_alarm_counters(fsm_ctx_t *ctx)
{
    ctx->ldr_low_count = 0;
    ctx->ldr_high_count = 0;
    ctx->clear_since_us = 0;
}

/* Acceso autorizado (PIN IR o RPC): resuelve la alarma y abre la cerradura */
static void grant_access(telemetry_msg_t *st, fsm_ctx_t *ctx)
{
    st->state = SEC_STATE_ACCESS_GRANTED;
    st->sabotage_detected = false;
    reset_alarm_counters(ctx);

    st->lock_open = true;
    st->access_count++;
    ctx->unlock_deadline_us = esp_timer_get_time() + RELAY_UNLOCK_TIME_US;
    hal_relay_set(true);
    hal_leds_set(false, true);
    hal_buzzer_beep(2500, 120);
}

/* Sabotaje luminico con histeresis; no se evalua con la cerradura abierta */
static void evaluate_ldr_sabotage(telemetry_msg_t *st, fsm_ctx_t *ctx)
{
    if (st->lock_open) {
        ctx->ldr_low_count = 0;
        ctx->ldr_high_count = 0;
        return;
    }

    /* Los eventos en cola acortan el bucle: se evita contar muestras casi simultaneas */
    int64_t now_us = esp_timer_get_time();
    if (now_us - ctx->last_ldr_sample_us < LDR_SAMPLE_MIN_US) {
        return;
    }
    ctx->last_ldr_sample_us = now_us;

    /* Cualquier muestra fuera del rango buscado rompe la secuencia consecutiva */
    ctx->ldr_low_count  = (st->ldr_mv < LDR_SABOTAGE_MV_MIN) ? ctx->ldr_low_count + 1 : 0;
    ctx->ldr_high_count = (st->ldr_mv >= LDR_SABOTAGE_MV_CLEAR) ? ctx->ldr_high_count + 1 : 0;

    if (!st->sabotage_detected && ctx->ldr_low_count >= LDR_SABOTAGE_SAMPLES) {
        st->sabotage_detected = true;
        /* La primera alarma manda: una intrusion activa se mantiene */
        if (st->state != SEC_STATE_ALARM_INTRUSION) {
            st->state = SEC_STATE_SABOTAGE_ALERT;
        }
        ESP_LOGW(TAG, "Sabotaje luminico detectado en LDR (%d mV)", st->ldr_mv);
        hal_buzzer_beep(3000, 150);

        intrusion_alert_t alert = {
            .trigger_distance_cm = st->distance_cm,
            .trigger_ldr_mv = st->ldr_mv,
            .is_sabotage = true,
            .is_doorbell = false,
            .reason = "Sabotaje luminico perimetral LDR"
        };
        xQueueSend(q_telegram_alerts, &alert, 0);
    } else if (st->sabotage_detected && ctx->ldr_high_count >= LDR_SABOTAGE_SAMPLES) {
        st->sabotage_detected = false;
        ESP_LOGI(TAG, "Sabotaje luminico finalizado (%d mV)", st->ldr_mv);
        if (st->state == SEC_STATE_SABOTAGE_ALERT) {
            st->state = SEC_STATE_ARMED_IDLE;
            hal_leds_set(true, false);
        }
    }
}

/* La intrusion finaliza tras mantenerse la zona despejada de forma continua */
static void evaluate_intrusion_end(telemetry_msg_t *st, fsm_ctx_t *ctx)
{
    if (st->state != SEC_STATE_ALARM_INTRUSION || st->distance_cm < PROXIMITY_THRESHOLD_CM) {
        ctx->clear_since_us = 0;
        return;
    }

    int64_t now_us = esp_timer_get_time();
    if (ctx->clear_since_us == 0) {
        ctx->clear_since_us = now_us;
    } else if (now_us - ctx->clear_since_us >= INTRUSION_CLEAR_TIME_US) {
        ctx->clear_since_us = 0;
        st->state = st->sabotage_detected ? SEC_STATE_SABOTAGE_ALERT : SEC_STATE_ARMED_IDLE;
        ESP_LOGI(TAG, "Fin de intrusion: zona despejada (%.1f cm). %s", st->distance_cm,
                 st->sabotage_detected ? "Sabotaje aun activo" : "Sistema rearmado");
        hal_leds_set(true, false);
    }
}

void vTask_Security_FSM(void *pvParameters)
{
    /* Única tarea vigilada por el TWDT (5 s) */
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

    fsm_ctx_t ctx = {0};
    gpio_intr_event_t intr_evt;
    char rx_pin[5] = {0};

    while (1) {
        esp_task_wdt_reset();

        hal_ultrasonic_measure_cm(&state_msg.distance_cm);
        hal_ldr_read_mv(&state_msg.ldr_mv);
        strncpy(state_msg.ip_addr, wifi_manager_get_ip(), sizeof(state_msg.ip_addr) - 1);

        evaluate_ldr_sabotage(&state_msg, &ctx);
        evaluate_intrusion_end(&state_msg, &ctx);

        if (hal_ir_poll_pin(rx_pin)) {
            if (cfg.ir_pin[0] == '\0') {
                ESP_LOGW(TAG, "PIN IR no configurado: apertura por mando deshabilitada");
                hal_buzzer_beep(800, 300);
            } else if (strcmp(rx_pin, cfg.ir_pin) == 0) {
                ESP_LOGI(TAG, "PIN IR correcto. Desbloqueando cerradura durante 5 s");
                grant_access(&state_msg, &ctx);
            } else {
                ESP_LOGW(TAG, "PIN IR incorrecto (4 digitos recibidos)");
                hal_buzzer_beep(800, 300);
            }
        }

        EventBits_t ev = xEventGroupClearBits(eg_system_events, RPC_OPEN_DOOR_BIT);
        if (ev & RPC_OPEN_DOOR_BIT) {
            ESP_LOGI(TAG, "Apertura remota RPC. Desbloqueando cerradura durante 5 s");
            grant_access(&state_msg, &ctx);
        }

        if (state_msg.lock_open && (esp_timer_get_time() >= ctx.unlock_deadline_us)) {
            ESP_LOGI(TAG, "Tiempo de apertura finalizado. Cerrando solenoide.");
            state_msg.lock_open = false;
            state_msg.state = SEC_STATE_ARMED_IDLE;
            hal_relay_set(false);
            hal_leds_set(true, false);
        }

        /* El timeout de 200 ms marca el ritmo del bucle cuando no hay eventos */
        if (xQueueReceive(q_gpio_events, &intr_evt, pdMS_TO_TICKS(200)) == pdTRUE) {
            if (intr_evt.type == INTR_EVT_PIR_MOTION && !state_msg.lock_open) {
                if (state_msg.state == SEC_STATE_ALARM_INTRUSION ||
                    state_msg.state == SEC_STATE_SABOTAGE_ALERT) {
                    ESP_LOGI(TAG, "Movimiento PIR con alarma ya activa; no se genera nueva alerta");
                } else {
                    state_msg.state = SEC_STATE_VERIFYING_PRESENCE;
                    hal_ultrasonic_measure_cm(&state_msg.distance_cm);

                    /* El PIR solo confirma intrusión si hay algo a menos de 100 cm */
                    if (state_msg.distance_cm < PROXIMITY_THRESHOLD_CM) {
                        ESP_LOGE(TAG, "INTRUSION CONFIRMADA a %.1f cm (LDR: %d mV)",
                                 state_msg.distance_cm, state_msg.ldr_mv);
                        state_msg.state = SEC_STATE_ALARM_INTRUSION;
                        ctx.clear_since_us = 0;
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

        xQueueOverwrite(q_telemetry_ui, &state_msg);
    }
}

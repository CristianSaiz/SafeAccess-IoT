#ifndef APP_TYPES_H
#define APP_TYPES_H

#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"

/* --- Bits de Sincronización de Red (EventGroupHandle_t) --- */
#define WIFI_CONNECTED_BIT      BIT0
#define WIFI_FAILOVER_AP_BIT    BIT1
#define RPC_OPEN_DOOR_BIT       BIT2
#define OTA_REQUEST_BIT         BIT3

/* --- Estados de la Máquina de Estados de Seguridad (Core 1) --- */
typedef enum {
    SEC_STATE_ARMED_IDLE = 0,
    SEC_STATE_VERIFYING_PRESENCE,
    SEC_STATE_ACCESS_GRANTED,
    SEC_STATE_ALARM_INTRUSION,
    SEC_STATE_SABOTAGE_ALERT
} security_state_t;

/* --- Tipos de Evento de Interrupción Hardware --- */
typedef enum {
    INTR_EVT_PIR_MOTION = 0,
    INTR_EVT_DOORBELL_PRESS
} intr_event_type_t;

typedef struct {
    intr_event_type_t type;
    int64_t timestamp_us;
} gpio_intr_event_t;

/* --- Contrato de Telemetría y UI (Cola de longitud 1: Overwrite / Peek) --- */
typedef struct {
    security_state_t state;
    float distance_cm;
    int ldr_mv;
    bool lock_open;
    bool sabotage_detected;
    uint32_t access_count;
    char ip_addr[16];
} telemetry_msg_t;

/* --- Contrato de Alerta para Videoverificación Telegram --- */
typedef struct {
    float trigger_distance_cm;
    int trigger_ldr_mv;
    bool is_sabotage;
    bool is_doorbell;
    char reason[64];
} intrusion_alert_t;

/* --- Estructura de Configuración Persistente (SPIFFS / Portal Cautivo) --- */
typedef struct {
    char wifi_ssid[32];
    char wifi_pass[64];
    char tb_token[64];
    char tg_bot_token[64];
    char tg_chat_id[32];
    char cam_ip[32];
    char ir_pin[16];
    char ota_url[128];
} sys_config_t;

/* --- Handles Globales IPC Expuestos --- */
extern QueueHandle_t q_gpio_events;
extern QueueHandle_t q_telemetry_ui;
extern QueueHandle_t q_telegram_alerts;
extern EventGroupHandle_t eg_system_events;

#endif /* APP_TYPES_H */

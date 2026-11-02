#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_err.h"

#include "app_types.h"
#include "hal_sensors.h"
#include "hal_actuators.h"
#include "oled_ui.h"
#include "wifi_manager.h"
#include "mqtt_tb.h"
#include "telegram_cam.h"
#include "ota_manager.h"
#include "security_fsm.h"

static const char *TAG = "SAFEACCESS_MAIN";

/* Instanciación de Handles IPC Globales */
QueueHandle_t q_gpio_events = NULL;
QueueHandle_t q_telemetry_ui = NULL;
QueueHandle_t q_telegram_alerts = NULL;
EventGroupHandle_t eg_system_events = NULL;

void app_main(void)
{
    ESP_LOGI(TAG, "=== Iniciando Firmware SafeAccess-IoT (ESP32 Dual-Core) ===");

    /* 1. Inicialización de almacenamiento no volátil NVS */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* 2. Creación de Colas IPC y Grupos de Eventos antes de iniciar periféricos */
    q_gpio_events     = xQueueCreate(10, sizeof(gpio_intr_event_t));
    q_telemetry_ui    = xQueueCreate(1, sizeof(telemetry_msg_t)); /* Buzón de longitud 1 */
    q_telegram_alerts = xQueueCreate(4, sizeof(intrusion_alert_t));
    eg_system_events  = xEventGroupCreate();

    configASSERT(q_gpio_events != NULL);
    configASSERT(q_telemetry_ui != NULL);
    configASSERT(q_telegram_alerts != NULL);
    configASSERT(eg_system_events != NULL);

    /* 3. Inicialización Atómica de Periféricos y Subsistemas (Diseño por Contrato) */
    ESP_ERROR_CHECK(hal_actuators_init());
    ESP_ERROR_CHECK(hal_sensors_init(q_gpio_events));
    ESP_ERROR_CHECK(oled_ui_init());
    ESP_ERROR_CHECK(wifi_manager_init());
    ESP_ERROR_CHECK(mqtt_tb_init());
    ESP_ERROR_CHECK(telegram_cam_init());
    ESP_ERROR_CHECK(security_fsm_init());
    ESP_ERROR_CHECK(ota_manager_verify_boot());

    /* 4. Despliegue de Tareas segregadas por afinidad de núcleo (Core 0 vs Core 1) */
    /* --- CORE 1 (APP_CPU): Control Físico Determinista e Interfaz OLED --- */
    xTaskCreatePinnedToCore(vTask_Security_FSM, "vTask_Security_FSM", 4096, NULL, 10, NULL, 1);
    xTaskCreatePinnedToCore(vTask_OLED_UI,      "vTask_OLED_UI",      3072, NULL, 3,  NULL, 1);

    /* --- CORE 0 (PRO_CPU): Red, Cloud ThingsBoard, Videoverificación y OTA --- */
    xTaskCreatePinnedToCore(vTask_WiFi_Manager,     "vTask_WiFi_Mgr",     4096, NULL, 6, NULL, 0);
    xTaskCreatePinnedToCore(vTask_MQTT_ThingsBoard, "vTask_MQTT_TB",      4096, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(vTask_Telegram_Photo,   "vTask_Telegram_Cam", 8192, NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(vTask_OTA,              "vTask_OTA",          8192, NULL, 4, NULL, 0);

    ESP_LOGI(TAG, "Secuencia de arranque completada. Heap libre interno: %lu bytes",
             esp_get_free_internal_heap_size());
}

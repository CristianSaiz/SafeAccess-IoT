#include "mqtt_tb.h"
#include "app_types.h"
#include "wifi_manager.h"
#include "mqtt_client.h"
#include "cJSON.h"
#include "esp_log.h"
#include <string.h>
#include <stdlib.h>

static const char *TAG = "MQTT_TB";
#define RPC_REQUEST_TOPIC   "v1/devices/me/rpc/request/"
static esp_mqtt_client_handle_t s_mqtt_client = NULL;
static bool s_mqtt_connected = false;

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t event = event_data;
    switch ((esp_mqtt_event_id_t)event_id) {
        case MQTT_EVENT_CONNECTED:
            s_mqtt_connected = true;
            esp_mqtt_client_subscribe(s_mqtt_client, RPC_REQUEST_TOPIC "+", 1);
            ESP_LOGI(TAG, "Conectado a ThingsBoard Cloud y suscrito a canal RPC");
            break;

        case MQTT_EVENT_DISCONNECTED:
            s_mqtt_connected = false;
            ESP_LOGW(TAG, "Desconectado de ThingsBoard MQTT");
            break;

        case MQTT_EVENT_DATA:
            /* El topic no termina en '\0' y falta en los fragmentos de un mensaje largo */
            if (event->topic != NULL && event->topic_len >= (int)strlen(RPC_REQUEST_TOPIC) &&
                strncmp(event->topic, RPC_REQUEST_TOPIC, strlen(RPC_REQUEST_TOPIC)) == 0) {
                cJSON *root = cJSON_ParseWithLength(event->data, event->data_len);
                if (root) {
                    cJSON *method = cJSON_GetObjectItem(root, "method");
                    if (cJSON_IsString(method) &&
                        (strcmp(method->valuestring, "openDoor") == 0 ||
                         strcmp(method->valuestring, "setLock") == 0)) {
                        ESP_LOGI(TAG, "Comando RPC remoto recibido: ABRIR PUERTA (5 s)");
                        xEventGroupSetBits(eg_system_events, RPC_OPEN_DOOR_BIT);
                    }
                    cJSON_Delete(root);
                }
            }
            break;

        default:
            break;
    }
}

void vTask_MQTT_ThingsBoard(void *pvParameters)
{
    /* El cliente MQTT se arranca una sola vez, con la primera conexión STA */
    xEventGroupWaitBits(eg_system_events, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);

    sys_config_t cfg;
    wifi_manager_get_config(&cfg);

    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = "mqtt://eu.thingsboard.cloud:1883",
        .credentials.username = cfg.tb_token,
    };
    s_mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    esp_mqtt_client_register_event(s_mqtt_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_mqtt_client_start(s_mqtt_client);

    telemetry_msg_t msg = {0};
    TickType_t xLastWakeTime = xTaskGetTickCount();

    while (1) {
        if (s_mqtt_connected && xQueuePeek(q_telemetry_ui, &msg, pdMS_TO_TICKS(100)) == pdTRUE) {
            cJSON *root = cJSON_CreateObject();
            if (root != NULL) {
                cJSON_AddNumberToObject(root, "distance_cm", (int)msg.distance_cm);
                cJSON_AddNumberToObject(root, "ldr_mv", msg.ldr_mv);
                cJSON_AddBoolToObject(root, "lock_open", msg.lock_open);
                cJSON_AddBoolToObject(root, "sabotage", msg.sabotage_detected);
                cJSON_AddNumberToObject(root, "access_count", msg.access_count);
                cJSON_AddNumberToObject(root, "security_state", msg.state);

                char *json_str = cJSON_PrintUnformatted(root);
                if (json_str != NULL) {
                    esp_mqtt_client_publish(s_mqtt_client, "v1/devices/me/telemetry", json_str, 0, 1, 0);
                    free(json_str);
                }
                cJSON_Delete(root);
            }
        }
        vTaskDelayUntil(&xLastWakeTime, pdMS_TO_TICKS(3000));
    }
}

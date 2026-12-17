#include "telegram_cam.h"
#include "app_types.h"
#include "wifi_manager.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static const char *TAG = "TELEGRAM_CAM";

#define MAX_JPEG_BUFFER_SIZE   (32 * 1024) /* 32 KB máximo en RAM interna */
#define MAX_TG_RETRIES         2
#define TG_POLL_INTERVAL_MS    4000

static int64_t s_last_update_id = 0;
static bool s_first_poll = true;

esp_err_t telegram_cam_init(void)
{
    /* Evita que esp_http_client imprima la URL con el token en caso de error */
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_NONE);
    return ESP_OK;
}

static const char *security_state_to_str(security_state_t st)
{
    switch (st) {
        case SEC_STATE_ARMED_IDLE:         return "ARMADO (Reposo)";
        case SEC_STATE_VERIFYING_PRESENCE: return "VERIFICANDO PRESENCIA";
        case SEC_STATE_ACCESS_GRANTED:     return "ACCESO CONCEDIDO (Abierto)";
        case SEC_STATE_ALARM_INTRUSION:    return "ALARMA INTRUSION";
        case SEC_STATE_SABOTAGE_ALERT:     return "ALERTA SABOTAJE LDR";
        default:                           return "DESCONOCIDO";
    }
}

static esp_err_t download_jpeg_from_smartphone(const char *cam_ip, uint8_t *buf, size_t max_len, size_t *out_len)
{
    char url[96];
    snprintf(url, sizeof(url), "http://%s:8080/shot.jpg", cam_ip);

    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = 4000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return ESP_FAIL;

    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return err;
    }

    esp_http_client_fetch_headers(client);
    int total_read = 0;
    while (total_read < (int)max_len) {
        int r = esp_http_client_read(client, (char *)(buf + total_read), max_len - total_read);
        if (r <= 0) break;
        total_read += r;
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (total_read > 0) {
        *out_len = (size_t)total_read;
        ESP_LOGI(TAG, "Fotograma JPEG descargado en RAM (%u bytes)", (unsigned int)*out_len);
        return ESP_OK;
    }
    return ESP_FAIL;
}

static esp_err_t send_text_to_telegram(const sys_config_t *cfg, const char *text)
{
    char url[192];
    snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/sendMessage", cfg->tg_bot_token);

    cJSON *root = cJSON_CreateObject();
    if (!root) return ESP_ERR_NO_MEM;
    cJSON_AddStringToObject(root, "chat_id", cfg->tg_chat_id);
    cJSON_AddStringToObject(root, "text", text);
    char *post_data = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!post_data) return ESP_ERR_NO_MEM;

    esp_http_client_config_t http_cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 8000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    if (!client) {
        free(post_data);
        return ESP_FAIL;
    }

    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, post_data, (int)strlen(post_data));

    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        int status = esp_http_client_get_status_code(client);
        if (status != 200) {
            ESP_LOGW(TAG, "Respuesta sendMessage HTTP %d", status);
            err = ESP_FAIL;
        }
    }

    esp_http_client_cleanup(client);
    free(post_data);
    return err;
}

static esp_err_t send_multipart_photo_to_telegram(const sys_config_t *cfg, const char *caption,
                                                  const uint8_t *jpeg_buf, size_t jpeg_len)
{
    char url[192];
    snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/sendPhoto", cfg->tg_bot_token);

    const char *boundary = "----SafeAccessIoTBoundary2026";
    char content_type[96];
    snprintf(content_type, sizeof(content_type), "multipart/form-data; boundary=%s", boundary);

    char head_part[512];
    int head_len = snprintf(head_part, sizeof(head_part),
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"chat_id\"\r\n\r\n"
        "%s\r\n"
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"caption\"\r\n\r\n"
        "%s\r\n"
        "--%s\r\n"
        "Content-Disposition: form-data; name=\"photo\"; filename=\"shot.jpg\"\r\n"
        "Content-Type: image/jpeg\r\n\r\n",
        boundary, cfg->tg_chat_id, boundary, caption, boundary);

    char tail_part[64];
    int tail_len = snprintf(tail_part, sizeof(tail_part), "\r\n--%s--\r\n", boundary);

    esp_http_client_config_t http_cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    if (!client) return ESP_FAIL;

    esp_http_client_set_header(client, "Content-Type", content_type);
    int total_len = head_len + (int)jpeg_len + tail_len;

    esp_err_t err = esp_http_client_open(client, total_len);
    if (err == ESP_OK) {
        esp_http_client_write(client, head_part, head_len);
        esp_http_client_write(client, (const char *)jpeg_buf, jpeg_len);
        esp_http_client_write(client, tail_part, tail_len);

        esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (status == 200) {
            ESP_LOGI(TAG, "Foto enviada a Telegram OK (HTTP 200)");
        } else {
            char resp_buf[256] = {0};
            int rlen = esp_http_client_read_response(client, resp_buf, sizeof(resp_buf) - 1);
            if (rlen > 0) resp_buf[rlen] = '\0';
            ESP_LOGE(TAG, "Error Telegram (HTTP %d): %s", status, resp_buf);
            err = ESP_FAIL;
        }
    } else {
        ESP_LOGE(TAG, "Error al abrir conexion TLS con Telegram (%s)", esp_err_to_name(err));
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return err;
}

static void poll_telegram_commands(const sys_config_t *cfg)
{
    char url[256];
    if (s_last_update_id > 0) {
        snprintf(url, sizeof(url),
                 "https://api.telegram.org/bot%s/getUpdates?offset=%lld&limit=1&timeout=0",
                 cfg->tg_bot_token, (long long)(s_last_update_id + 1));
    } else {
        snprintf(url, sizeof(url),
                 "https://api.telegram.org/bot%s/getUpdates?offset=-1&limit=1&timeout=0",
                 cfg->tg_bot_token);
    }

    esp_http_client_config_t http_cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 6000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    if (!client) return;

    if (esp_http_client_open(client, 0) != ESP_OK) {
        esp_http_client_cleanup(client);
        return;
    }

    esp_http_client_fetch_headers(client);
    char resp_buf[1024] = {0};
    int rlen = esp_http_client_read_response(client, resp_buf, sizeof(resp_buf) - 1);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (rlen <= 0) return;
    resp_buf[rlen] = '\0';

    cJSON *root = cJSON_Parse(resp_buf);
    if (!root) return;

    cJSON *result = cJSON_GetObjectItem(root, "result");
    if (cJSON_IsArray(result) && cJSON_GetArraySize(result) > 0) {
        cJSON *item = cJSON_GetArrayItem(result, 0);
        cJSON *upd_id = cJSON_GetObjectItem(item, "update_id");
        if (cJSON_IsNumber(upd_id)) {
            int64_t new_id = (int64_t)upd_id->valuedouble;
            /* En el primer sondeo tras arrancar, sincroniza el puntero sin ejecutar ordenes antiguas */
            if (s_first_poll) {
                s_last_update_id = new_id;
                s_first_poll = false;
                cJSON_Delete(root);
                return;
            }
            if (new_id <= s_last_update_id) {
                cJSON_Delete(root);
                return;
            }
            s_last_update_id = new_id;
        }

        cJSON *msg = cJSON_GetObjectItem(item, "message");
        cJSON *chat = msg ? cJSON_GetObjectItem(msg, "chat") : NULL;
        cJSON *chat_id = chat ? cJSON_GetObjectItem(chat, "id") : NULL;
        cJSON *text = msg ? cJSON_GetObjectItem(msg, "text") : NULL;

        if (cJSON_IsNumber(chat_id) && cJSON_IsString(text)) {
            int64_t incoming_id = (int64_t)chat_id->valuedouble;
            int64_t authorized_id = strtoll(cfg->tg_chat_id, NULL, 10);

            if (incoming_id != authorized_id) {
                ESP_LOGW(TAG, "Comando ignorado de chat no autorizado: %lld", (long long)incoming_id);
                cJSON_Delete(root);
                return;
            }

            if (strncmp(text->valuestring, "/abrir", 6) == 0) {
                ESP_LOGI(TAG, "Comando Telegram /abrir recibido. Desbloqueando cerradura (5 s)");
                xEventGroupSetBits(eg_system_events, RPC_OPEN_DOOR_BIT);
                send_text_to_telegram(cfg, "Cerradura desbloqueada durante 5 segundos.");
            } else if (strncmp(text->valuestring, "/foto", 5) == 0) {
                ESP_LOGI(TAG, "Comando Telegram /foto recibido. Solicitando captura");
                telemetry_msg_t snap = {0};
                xQueuePeek(q_telemetry_ui, &snap, 0);
                intrusion_alert_t alert = {
                    .trigger_distance_cm = snap.distance_cm,
                    .trigger_ldr_mv = snap.ldr_mv,
                    .is_sabotage = false,
                    .is_doorbell = false,
                    .reason = "Captura bajo demanda desde Telegram"
                };
                xQueueSend(q_telegram_alerts, &alert, 0);
            } else if (strncmp(text->valuestring, "/estado", 7) == 0) {
                telemetry_msg_t snap = {0};
                xQueuePeek(q_telemetry_ui, &snap, 0);
                char status_msg[220];
                snprintf(status_msg, sizeof(status_msg),
                         "SafeAccess-IoT\nEstado: %s\nDistancia: %.1f cm\nLuz LDR: %d mV\nPuerta: %s\nAccesos: %lu",
                         security_state_to_str(snap.state),
                         snap.distance_cm,
                         snap.ldr_mv,
                         snap.lock_open ? "ABIERTA" : "CERRADA",
                         (unsigned long)snap.access_count);
                send_text_to_telegram(cfg, status_msg);
            }
        }
    }

    s_first_poll = false;
    cJSON_Delete(root);
}

void vTask_Telegram_Photo(void *pvParameters)
{
    intrusion_alert_t alert;
    sys_config_t cfg;

    while (1) {
        BaseType_t has_alert = xQueueReceive(q_telegram_alerts, &alert, pdMS_TO_TICKS(TG_POLL_INTERVAL_MS));

        if ((xEventGroupGetBits(eg_system_events) & WIFI_CONNECTED_BIT) == 0) {
            if (has_alert == pdTRUE) {
                ESP_LOGW(TAG, "Sin conexion Wi-Fi STA; alerta descartada");
            }
            continue;
        }

        wifi_manager_get_config(&cfg);
        esp_wifi_set_ps(WIFI_PS_NONE);

        if (has_alert == pdTRUE) {
            uint8_t *jpeg_ram_buf = (uint8_t *)malloc(MAX_JPEG_BUFFER_SIZE);
            if (jpeg_ram_buf != NULL) {
                size_t jpeg_size = 0;
                char caption[160];
                snprintf(caption, sizeof(caption),
                         "ALERTA SafeAccess-IoT: %s | Distancia: %.1f cm | Luz LDR: %d mV",
                         alert.reason, alert.trigger_distance_cm, alert.trigger_ldr_mv);

                if (download_jpeg_from_smartphone(cfg.cam_ip, jpeg_ram_buf, MAX_JPEG_BUFFER_SIZE, &jpeg_size) == ESP_OK) {
                    for (int attempt = 1; attempt <= MAX_TG_RETRIES; attempt++) {
                        if (send_multipart_photo_to_telegram(&cfg, caption, jpeg_ram_buf, jpeg_size) == ESP_OK) {
                            break;
                        }
                        if (attempt < MAX_TG_RETRIES) {
                            ESP_LOGW(TAG, "Reintentando envio a Telegram (%d/%d)...", attempt + 1, MAX_TG_RETRIES);
                            vTaskDelay(pdMS_TO_TICKS(500));
                        }
                    }
                } else {
                    ESP_LOGW(TAG, "Smartphone IP Webcam no accesible en %s:8080", cfg.cam_ip);
                }

                free(jpeg_ram_buf);
                ESP_LOGI(TAG, "Heap libre tras envio Telegram: %lu bytes", esp_get_free_internal_heap_size());
            } else {
                ESP_LOGE(TAG, "Fallo al reservar buffer JPEG en Heap interno");
            }
        } else {
            poll_telegram_commands(&cfg);
        }

        esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    }
}
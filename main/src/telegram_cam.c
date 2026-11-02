#include "telegram_cam.h"
#include "app_types.h"
#include "wifi_manager.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static const char *TAG = "TELEGRAM_CAM";
#define MAX_JPEG_BUFFER_SIZE (32 * 1024) /* 32 KB máximo en RAM interna */

esp_err_t telegram_cam_init(void)
{
    return ESP_OK;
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
        .timeout_ms = 8000,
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
        ESP_LOGI(TAG, "Alerta visual enviada a Telegram (HTTP Status: %d)",
                 esp_http_client_get_status_code(client));
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return err;
}

void vTask_Telegram_Photo(void *pvParameters)
{
    intrusion_alert_t alert;
    sys_config_t cfg;

    while (1) {
        if (xQueueReceive(q_telegram_alerts, &alert, portMAX_DELAY) == pdTRUE) {
            if ((xEventGroupGetBits(eg_system_events) & WIFI_CONNECTED_BIT) == 0) {
                ESP_LOGW(TAG, "Sin conexion Wi-Fi STA; alerta Telegram pospuesta");
                continue;
            }

            wifi_manager_get_config(&cfg);
            uint8_t *jpeg_ram_buf = (uint8_t *)malloc(MAX_JPEG_BUFFER_SIZE);
            if (jpeg_ram_buf == NULL) {
                ESP_LOGE(TAG, "Fallo al reservar buffer JPEG en Heap interno");
                continue;
            }

            size_t jpeg_size = 0;
            char caption[160];
            snprintf(caption, sizeof(caption),
                     "ALERTA SafeAccess-IoT: %s | Distancia: %.1f cm | Luz LDR: %d mV",
                     alert.reason, alert.trigger_distance_cm, alert.trigger_ldr_mv);

            if (download_jpeg_from_smartphone(cfg.cam_ip, jpeg_ram_buf, MAX_JPEG_BUFFER_SIZE, &jpeg_size) == ESP_OK) {
                send_multipart_photo_to_telegram(&cfg, caption, jpeg_ram_buf, jpeg_size);
            } else {
                ESP_LOGW(TAG, "Smartphone IP Webcam no accesible en %s:8080", cfg.cam_ip);
            }

            /* Liberación obligatoria del buffer de imagen para prevenir Memory Leaks */
            free(jpeg_ram_buf);
            ESP_LOGI(TAG, "Heap libre tras envio Telegram: %lu bytes", esp_get_free_internal_heap_size());
        }
    }
}

#include "ota_manager.h"
#include "app_types.h"
#include "wifi_manager.h"
#include "esp_ota_ops.h"
#include "esp_https_ota.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"

static const char *TAG = "OTA_MGR";

esp_err_t ota_manager_verify_boot(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t ota_state;
    if (esp_ota_get_state_partition(running, &ota_state) == ESP_OK) {
        if (ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
            ESP_LOGI(TAG, "Confirmando operatividad de particion Dual-OTA (%s)...", running->label);
            ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
        }
    }
    return ESP_OK;
}

void vTask_OTA(void *pvParameters)
{
    while (1) {
        xEventGroupWaitBits(eg_system_events, OTA_REQUEST_BIT, pdTRUE, pdFALSE, portMAX_DELAY);

        sys_config_t cfg;
        wifi_manager_get_config(&cfg);
        ESP_LOGI(TAG, "Iniciando descarga HTTPS Dual-OTA desde: %s", cfg.ota_url);

        esp_http_client_config_t http_cfg = {
            .url = cfg.ota_url,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .timeout_ms = 10000,
        };
        esp_https_ota_config_t ota_cfg = {
            .http_config = &http_cfg,
        };

        if (esp_https_ota(&ota_cfg) == ESP_OK) {
            ESP_LOGI(TAG, "Imagen OTA grabada con exito. Reiniciando a particion gemela...");
            esp_restart();
        } else {
            ESP_LOGE(TAG, "Fallo en actualizacion HTTPS OTA; manteniendo particion activa");
        }
    }
}

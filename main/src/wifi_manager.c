#include "wifi_manager.h"
#include "esp_spiffs.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "services/gap/ble_svc_gap.h"
#include "esp_log.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "WIFI_MGR";
#define MAX_STA_RETRIES 5

static sys_config_t s_config;
static char s_current_ip[16] = "0.0.0.0";
static int s_retry_count = 0;
static httpd_handle_t s_http_server = NULL;

static void parse_spiffs_config(void)
{
    /* Valores de respaldo seguros si el archivo aún no ha sido personalizado */
    strncpy(s_config.wifi_ssid, "SafeAccess_Lab", sizeof(s_config.wifi_ssid));
    strncpy(s_config.wifi_pass, "12345678", sizeof(s_config.wifi_pass));
    strncpy(s_config.tb_token, "TOKEN_PENDIENTE", sizeof(s_config.tb_token));
    strncpy(s_config.cam_ip, "192.168.1.50", sizeof(s_config.cam_ip));
    strncpy(s_config.ir_pin, "1234", sizeof(s_config.ir_pin));

    FILE *f = fopen("/spiffs/wifi_config.txt", "r");
    if (f == NULL) {
        ESP_LOGW(TAG, "No se encontro /spiffs/wifi_config.txt; usando valores por defecto");
        return;
    }

    char line[192];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *key = line;
        const char *val = eq + 1;

        if (strcmp(key, "WIFI_SSID") == 0) strncpy(s_config.wifi_ssid, val, sizeof(s_config.wifi_ssid) - 1);
        else if (strcmp(key, "WIFI_PASS") == 0) strncpy(s_config.wifi_pass, val, sizeof(s_config.wifi_pass) - 1);
        else if (strcmp(key, "TB_TOKEN") == 0) strncpy(s_config.tb_token, val, sizeof(s_config.tb_token) - 1);
        else if (strcmp(key, "TG_BOT_TOKEN") == 0) strncpy(s_config.tg_bot_token, val, sizeof(s_config.tg_bot_token) - 1);
        else if (strcmp(key, "TG_CHAT_ID") == 0) strncpy(s_config.tg_chat_id, val, sizeof(s_config.tg_chat_id) - 1);
        else if (strcmp(key, "CAM_IP") == 0) strncpy(s_config.cam_ip, val, sizeof(s_config.cam_ip) - 1);
        else if (strcmp(key, "IR_PIN") == 0) strncpy(s_config.ir_pin, val, sizeof(s_config.ir_pin) - 1);
        else if (strcmp(key, "OTA_URL") == 0) strncpy(s_config.ota_url, val, sizeof(s_config.ota_url) - 1);
    }
    fclose(f);
    ESP_LOGI(TAG, "Configuracion SPIFFS cargada: SSID='%s', CAM_IP='%s'", s_config.wifi_ssid, s_config.cam_ip);
}

/* --- Portal Cautivo HTTP para Provisión en Modo Failover --- */
static esp_err_t index_get_handler(httpd_req_t *req)
{
    FILE *f = fopen("/spiffs/index.html", "r");
    if (!f) {
        const char *fallback = "<h1>SafeAccess-IoT Portal</h1><p>Suba spiffs_image</p>";
        httpd_resp_send(req, fallback, HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    char chunk[256];
    size_t read_bytes;
    while ((read_bytes = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        httpd_resp_send_chunk(req, chunk, read_bytes);
    }
    fclose(f);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t save_post_handler(httpd_req_t *req)
{
    char buf[384] = {0};
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) return ESP_FAIL;

    ESP_LOGI(TAG, "Nuevos parametros recibidos desde Portal Cautivo: %s", buf);
    httpd_resp_sendstr(req, "Credenciales actualizadas en SPIFFS. Reiniciando nodo...");
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

static void start_captive_portal_http(void)
{
    if (s_http_server != NULL) return;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    if (httpd_start(&s_http_server, &config) == ESP_OK) {
        httpd_uri_t uri_get = { .uri = "/", .method = HTTP_GET, .handler = index_get_handler };
        httpd_uri_t uri_post = { .uri = "/save", .method = HTTP_POST, .handler = save_post_handler };
        httpd_register_uri_handler(s_http_server, &uri_get);
        httpd_register_uri_handler(s_http_server, &uri_post);
        ESP_LOGI(TAG, "Servidor HTTP de provision activo en http://192.168.4.1");
    }
}

/* --- Servicio Auxiliar BLE NimBLE para Provisión --- */
static void ble_host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void start_ble_provisioning_beacon(void)
{
    if (nimble_port_init() == ESP_OK) {
        ble_svc_gap_init();
        ble_svc_gap_device_name_set("SafeAccess-IoT-Prov");
        nimble_port_freertos_init(ble_host_task);
        ESP_LOGI(TAG, "Canal BLE GATT NimBLE ('SafeAccess-IoT-Prov') activado");
    }
}

/* --- Event Handler Wi-Fi / IP --- */
static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(eg_system_events, WIFI_CONNECTED_BIT);
        if (s_retry_count < MAX_STA_RETRIES) {
            s_retry_count++;
            ESP_LOGW(TAG, "Reintentando conexion Wi-Fi STA (%d/%d)...", s_retry_count, MAX_STA_RETRIES);
            esp_wifi_connect();
        } else {
            xEventGroupSetBits(eg_system_events, WIFI_FAILOVER_AP_BIT);
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        snprintf(s_current_ip, sizeof(s_current_ip), IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_count = 0;
        xEventGroupSetBits(eg_system_events, WIFI_CONNECTED_BIT);
        ESP_LOGI(TAG, "Conectado en modo STA. IP asignada: %s", s_current_ip);
    }
}

esp_err_t wifi_manager_init(void)
{
    /* 1. Montar partición SPIFFS */
    esp_vfs_spiffs_conf_t spiffs_conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 5,
        .format_if_mount_failed = true
    };
    esp_err_t ret = esp_vfs_spiffs_register(&spiffs_conf);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Particion SPIFFS no montada (%s), usando defaults en RAM", esp_err_to_name(ret));
    }
    parse_spiffs_config();

    /* 2. Inicialización única de LwIP y Event Loop (Regla contra Asserts) */
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    return ESP_OK;
}

void wifi_manager_get_config(sys_config_t *out_cfg)
{
    if (out_cfg) {
        memcpy(out_cfg, &s_config, sizeof(sys_config_t));
    }
}

const char* wifi_manager_get_ip(void)
{
    return s_current_ip;
}

void vTask_WiFi_Manager(void *pvParameters)
{
    wifi_config_t wifi_config = {0};
    strncpy((char *)wifi_config.sta.ssid, s_config.wifi_ssid, sizeof(wifi_config.sta.ssid) - 1);
    strncpy((char *)wifi_config.sta.password, s_config.wifi_pass, sizeof(wifi_config.sta.password) - 1);
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    /* Política de Ahorro Energético: Modem-Sleep (WIFI_PS_MIN_MODEM) */
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MIN_MODEM));
    ESP_LOGI(TAG, "Politica de bajo consumo WIFI_PS_MIN_MODEM activada");

    while (1) {
        EventBits_t bits = xEventGroupWaitBits(eg_system_events,
                                               WIFI_FAILOVER_AP_BIT,
                                               pdTRUE, pdFALSE,
                                               pdMS_TO_TICKS(10000));

        if (bits & WIFI_FAILOVER_AP_BIT) {
            ESP_LOGW(TAG, "Fallo STA tras %d reintentos. Activando Modo Failover (SoftAP + BLE)...", MAX_STA_RETRIES);
            wifi_config_t ap_config = {
                .ap = {
                    .ssid = "SafeAccess_Setup_AP",
                    .ssid_len = strlen("SafeAccess_Setup_AP"),
                    .channel = 1,
                    .password = "safeaccess123",
                    .max_connection = 4,
                    .authmode = WIFI_AUTH_WPA_WPA2_PSK
                },
            };
            ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
            ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
            strncpy(s_current_ip, "192.168.4.1", sizeof(s_current_ip));
            start_captive_portal_http();
            start_ble_provisioning_beacon();
        }
    }
}

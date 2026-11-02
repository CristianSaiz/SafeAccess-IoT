#include "oled_ui.h"
#include "pinout.h"
#include "app_types.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "OLED_UI";
static i2c_master_bus_handle_t s_i2c_bus = NULL;
static i2c_master_dev_handle_t s_oled_dev = NULL;

static esp_err_t oled_write_cmd(uint8_t cmd)
{
    uint8_t buf[2] = {0x00, cmd};
    return i2c_master_transmit(s_oled_dev, buf, sizeof(buf), 100);
}

esp_err_t oled_ui_init(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_MASTER_PORT,
        .scl_io_num = PIN_I2C_SCL,
        .sda_io_num = PIN_I2C_SDA,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &s_i2c_bus));

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_I2C_ADDR,
        .scl_speed_hz = I2C_MASTER_FREQ_HZ,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_oled_dev));

    /* Secuencia de inicialización compatible con SSD1306 / SH1106 */
    const uint8_t init_cmds[] = {
        0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
        0x8D, 0x14, 0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12,
        0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
    };
    for (size_t i = 0; i < sizeof(init_cmds); i++) {
        if (oled_write_cmd(init_cmds[i]) != ESP_OK) {
            ESP_LOGW(TAG, "OLED no detectada fisicamente en 0x3C (continuando en modo headless)");
            break;
        }
    }
    ESP_LOGI(TAG, "Bus I2C (driver/i2c_master.h) y controlador OLED inicializados");
    return ESP_OK;
}

/* Renderiza barra gráfica de proximidad en la página inferior del OLED */
static void oled_render_proximity_bar(float dist_cm, bool alarm)
{
    if (s_oled_dev == NULL) return;
    uint8_t page_Setup[] = {0x00, 0xB7, 0x02, 0x10};
    i2c_master_transmit(s_oled_dev, page_Setup, sizeof(page_Setup), 50);

    uint8_t line[129];
    line[0] = 0x40; /* Co = 0, D/C# = 1 (Datos GDRAM) */
    uint8_t fill_cols = 0;
    if (dist_cm < 200.0f) {
        fill_cols = (uint8_t)(((200.0f - dist_cm) / 200.0f) * 128.0f);
    }
    for (int i = 1; i <= 128; i++) {
        line[i] = (i <= fill_cols) ? (alarm ? 0xFF : 0x7E) : 0x00;
    }
    i2c_master_transmit(s_oled_dev, line, sizeof(line), 50);
}

void vTask_OLED_UI(void *pvParameters)
{
    telemetry_msg_t msg = {0};
    TickType_t xLastWakeTime = xTaskGetTickCount();

    while (1) {
        if (xQueuePeek(q_telemetry_ui, &msg, pdMS_TO_TICKS(100)) == pdTRUE) {
            oled_render_proximity_bar(msg.distance_cm, (msg.state == SEC_STATE_ALARM_INTRUSION));
            ESP_LOGD(TAG, "[UI] Estado:%d | Dist:%.1fcm | LDR:%dmV | IP:%s",
                     msg.state, msg.distance_cm, msg.ldr_mv, msg.ip_addr);
        }
        vTaskDelayUntil(&xLastWakeTime, pdMS_TO_TICKS(250));
    }
}

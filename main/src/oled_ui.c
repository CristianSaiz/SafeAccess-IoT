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
static bool s_oled_present = false;

#define OLED_WIDTH          128
#define OLED_PAGES          8
#define OLED_RAM_COLS       132     /* GDDRAM del SH1106 (el SSD1306 tiene 128 y reinicia columna) */
#define OLED_COL_OFFSET     2       /* Primera columna visible en SH1106 (0 en SSD1306) */
#define OLED_TIMEOUT_MS     50

#define FONT_WIDTH          5
#define CHAR_WIDTH          (FONT_WIDTH + 1)            /* 1 columna de separacion */
#define TEXT_COLS           (OLED_WIDTH / CHAR_WIDTH)   /* 21 caracteres por linea */

#define PAGE_STATE          0
#define PAGE_DISTANCE       2
#define PAGE_LIGHT          3
#define PAGE_IP             5
#define PAGE_BAR            7
#define PROXIMITY_BAR_MAX_CM 200.0f

/* Fuente 5x7: un byte por columna, bit 0 = fila superior */
static const uint8_t font_digits[10][FONT_WIDTH] = {
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00}, /* 0 1 */
    {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31}, /* 2 3 */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39}, /* 4 5 */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03}, /* 6 7 */
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E}  /* 8 9 */
};

static const uint8_t font_upper[26][FONT_WIDTH] = {
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, /* A B */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* C D */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01}, /* E F */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* G H */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01}, /* I J */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40}, /* K L */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* M N */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06}, /* O P */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46}, /* Q R */
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01}, /* S T */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* U V */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, {0x63, 0x14, 0x08, 0x14, 0x63}, /* W X */
    {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43}  /* Y Z */
};

static const uint8_t font_blank[FONT_WIDTH] = {0x00, 0x00, 0x00, 0x00, 0x00};
static const uint8_t font_dot[FONT_WIDTH]   = {0x00, 0x60, 0x60, 0x00, 0x00};
static const uint8_t font_colon[FONT_WIDTH] = {0x00, 0x36, 0x36, 0x00, 0x00};
static const uint8_t font_low_c[FONT_WIDTH] = {0x38, 0x44, 0x44, 0x44, 0x20};
static const uint8_t font_low_m[FONT_WIDTH] = {0x7C, 0x04, 0x18, 0x04, 0x78};
static const uint8_t font_minus[FONT_WIDTH] = {0x08, 0x08, 0x08, 0x08, 0x08};

/* Solo incluye los caracteres que usa la interfaz; el resto se dibuja en blanco */
static const uint8_t *font_glyph(char c)
{
    if (c >= '0' && c <= '9') return font_digits[c - '0'];
    if (c >= 'A' && c <= 'Z') return font_upper[c - 'A'];
    switch (c) {
        case '.': return font_dot;
        case ':': return font_colon;
        case '-': return font_minus;
        case 'c': return font_low_c;
        case 'm': return font_low_m;
        default:  return font_blank;
    }
}

static esp_err_t oled_write_cmd(uint8_t cmd)
{
    uint8_t buf[2] = {0x00, cmd};
    return i2c_master_transmit(s_oled_dev, buf, sizeof(buf), OLED_TIMEOUT_MS);
}

/* Escribe datos en una pagina a partir de una columna fisica de la GDDRAM */
static esp_err_t oled_write_page(uint8_t page, uint8_t column, const uint8_t *data, size_t len)
{
    if (len > OLED_RAM_COLS) return ESP_ERR_INVALID_SIZE;

    const uint8_t addr_cmds[] = {
        0x00,                           /* Co = 0, D/C# = 0 (Comandos) */
        (uint8_t)(0xB0 | page),
        (uint8_t)(0x00 | (column & 0x0F)),
        (uint8_t)(0x10 | (column >> 4))
    };
    esp_err_t err = i2c_master_transmit(s_oled_dev, addr_cmds, sizeof(addr_cmds), OLED_TIMEOUT_MS);
    if (err != ESP_OK) return err;

    uint8_t buf[1 + OLED_RAM_COLS];
    buf[0] = 0x40; /* Co = 0, D/C# = 1 (Datos GDRAM) */
    memcpy(&buf[1], data, len);
    return i2c_master_transmit(s_oled_dev, buf, len + 1, OLED_TIMEOUT_MS);
}

/* Borra las 8 paginas completas de la GDDRAM, incluidas las columnas no visibles */
static esp_err_t oled_clear(void)
{
    const uint8_t zeros[OLED_RAM_COLS] = {0};
    for (uint8_t page = 0; page < OLED_PAGES; page++) {
        esp_err_t err = oled_write_page(page, 0, zeros, sizeof(zeros));
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

static esp_err_t oled_configure(void)
{
    /* Secuencia de inicialización compatible con SSD1306 / SH1106 */
    const uint8_t init_cmds[] = {
        0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
        0x8D, 0x14, 0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12,
        0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6
    };
    for (size_t i = 0; i < sizeof(init_cmds); i++) {
        esp_err_t err = oled_write_cmd(init_cmds[i]);
        if (err != ESP_OK) return err;
    }
    /* Borrar antes de encender para que no se vea el contenido aleatorio del arranque */
    esp_err_t err = oled_clear();
    if (err != ESP_OK) return err;
    return oled_write_cmd(0xAF); /* Display ON */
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

    s_oled_present = (i2c_master_probe(s_i2c_bus, OLED_I2C_ADDR, OLED_TIMEOUT_MS) == ESP_OK) &&
                     (oled_configure() == ESP_OK);
    if (s_oled_present) {
        ESP_LOGI(TAG, "OLED inicializada en 0x3C");
    } else {
        ESP_LOGW(TAG, "OLED no detectada en 0x3C; se continua sin pantalla");
    }
    return ESP_OK;
}

/* Dibuja una linea de texto solo si ha cambiado respecto a lo ya mostrado */
static void oled_update_line(uint8_t page, const char *text, char shown[TEXT_COLS + 1])
{
    if (strncmp(text, shown, TEXT_COLS) == 0) return;

    uint8_t pixels[OLED_WIDTH] = {0};
    for (int i = 0; i < TEXT_COLS && text[i] != '\0'; i++) {
        memcpy(&pixels[i * CHAR_WIDTH], font_glyph(text[i]), FONT_WIDTH);
    }
    /* Si la escritura falla no se actualiza la cache y se reintenta en el siguiente ciclo */
    if (oled_write_page(page, OLED_COL_OFFSET, pixels, sizeof(pixels)) == ESP_OK) {
        strlcpy(shown, text, TEXT_COLS + 1);
    }
}

/* Renderiza barra gráfica de proximidad en la página inferior del OLED */
static void oled_render_proximity_bar(float dist_cm, bool alarm)
{
    static int s_shown_cols = -1;
    static bool s_shown_alarm = false;

    int fill_cols = 0;
    if (dist_cm < PROXIMITY_BAR_MAX_CM) {
        fill_cols = (int)(((PROXIMITY_BAR_MAX_CM - dist_cm) / PROXIMITY_BAR_MAX_CM) * OLED_WIDTH);
    }
    if (fill_cols == s_shown_cols && alarm == s_shown_alarm) return;

    uint8_t line[OLED_WIDTH];
    for (int i = 0; i < OLED_WIDTH; i++) {
        line[i] = (i < fill_cols) ? (alarm ? 0xFF : 0x7E) : 0x00;
    }
    if (oled_write_page(PAGE_BAR, OLED_COL_OFFSET, line, sizeof(line)) == ESP_OK) {
        s_shown_cols = fill_cols;
        s_shown_alarm = alarm;
    }
}

static const char *oled_state_name(security_state_t state)
{
    switch (state) {
        case SEC_STATE_ARMED_IDLE:          return "ARMADO";
        case SEC_STATE_VERIFYING_PRESENCE:  return "VERIFICANDO";
        case SEC_STATE_ACCESS_GRANTED:      return "ACCESO";
        case SEC_STATE_ALARM_INTRUSION:     return "ALARMA";
        case SEC_STATE_SABOTAGE_ALERT:      return "SABOTAJE";
        default:                            return "---";
    }
}

static void oled_render(const telemetry_msg_t *msg)
{
    /* Contenido visible actualmente; la GDDRAM arranca borrada (lineas vacias) */
    static char s_state[TEXT_COLS + 1];
    static char s_distance[TEXT_COLS + 1];
    static char s_light[TEXT_COLS + 1];
    static char s_ip[TEXT_COLS + 1];
    char text[32];

    snprintf(text, sizeof(text), "ESTADO: %s", oled_state_name(msg->state));
    oled_update_line(PAGE_STATE, text, s_state);

    /* Redondeo a entero: evita redibujar por ruido decimal y el formateo en coma flotante */
    snprintf(text, sizeof(text), "DIST: %d cm", (int)(msg->distance_cm + 0.5f));
    oled_update_line(PAGE_DISTANCE, text, s_distance);

    snprintf(text, sizeof(text), "LUZ: %d mV", msg->ldr_mv);
    oled_update_line(PAGE_LIGHT, text, s_light);

    snprintf(text, sizeof(text), "IP: %.15s", msg->ip_addr);
    oled_update_line(PAGE_IP, text, s_ip);

    oled_render_proximity_bar(msg->distance_cm, (msg->state == SEC_STATE_ALARM_INTRUSION));
}

void vTask_OLED_UI(void *pvParameters)
{
    telemetry_msg_t msg = {0};
    TickType_t xLastWakeTime = xTaskGetTickCount();

    while (1) {
        if (xQueuePeek(q_telemetry_ui, &msg, pdMS_TO_TICKS(100)) == pdTRUE) {
            if (s_oled_present) {
                oled_render(&msg);
            }
            ESP_LOGD(TAG, "[UI] Estado:%d | Dist:%.1fcm | LDR:%dmV | IP:%s",
                     msg.state, msg.distance_cm, msg.ldr_mv, msg.ip_addr);
        }
        vTaskDelayUntil(&xLastWakeTime, pdMS_TO_TICKS(250));
    }
}

#include "hal_sensors.h"
#include "pinout.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "rom/ets_sys.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "driver/rmt_rx.h"
#include <string.h>

static const char *TAG = "HAL_SENSORS";

static adc_oneshot_unit_handle_t s_adc_handle = NULL;
static adc_cali_handle_t s_adc_cali_handle = NULL;
static QueueHandle_t s_intr_queue = NULL;
static rmt_channel_handle_t s_rmt_rx_chan = NULL;
static QueueHandle_t s_rmt_rx_queue = NULL;
static rmt_symbol_word_t s_rmt_raw_symbols[64];

static char s_pin_buffer[5] = {0};
static int s_pin_idx = 0;

/* --- Rutina de Interrupción (ISR) en IRAM: Cero bloqueos, cero logs --- */
static void IRAM_ATTR gpio_isr_handler(void *arg)
{
    uint32_t gpio_num = (uint32_t)arg;
    gpio_intr_event_t evt;
    evt.timestamp_us = esp_timer_get_time();
    evt.type = (gpio_num == PIN_PIR_SENSOR) ? INTR_EVT_PIR_MOTION : INTR_EVT_DOORBELL_PRESS;

    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    if (s_intr_queue != NULL) {
        xQueueSendFromISR(s_intr_queue, &evt, &xHigherPriorityTaskWoken);
    }
    if (xHigherPriorityTaskWoken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

/* --- Callback RMT RX en ISR --- */
static bool IRAM_ATTR rmt_rx_done_callback(rmt_channel_handle_t channel, const rmt_rx_done_event_data_t *edata, void *user_data)
{
    BaseType_t high_task_wakeup = pdFALSE;
    QueueHandle_t rx_q = (QueueHandle_t)user_data;
    xQueueSendFromISR(rx_q, edata, &high_task_wakeup);
    return high_task_wakeup == pdTRUE;
}

esp_err_t hal_sensors_init(QueueHandle_t intr_queue)
{
    if (intr_queue == NULL) return ESP_ERR_INVALID_ARG;
    s_intr_queue = intr_queue;

    /* 1. Configuración ADC1_CH6 (GPIO 34) + Calibración eFuse */
    adc_oneshot_unit_init_cfg_t init_config = {
        .unit_id = PIN_LDR_ADC_UNIT,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config, &s_adc_handle));

    adc_oneshot_chan_cfg_t chan_config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc_handle, PIN_LDR_ADC_CHAN, &chan_config));

#if ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t cali_config = {
        .unit_id = PIN_LDR_ADC_UNIT,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_cali_create_scheme_line_fitting(&cali_config, &s_adc_cali_handle) != ESP_OK) {
        ESP_LOGW(TAG, "eFuse Line Fitting no disponible; se usara conversion lineal");
    }
#endif

    /* 2. Configuración Ultrasonidos HC-SR04 (Trigger GPIO 17, Echo GPIO 16) */
    gpio_config_t trig_conf = {
        .pin_bit_mask = (1ULL << PIN_HC_TRIG),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    ESP_ERROR_CHECK(gpio_config(&trig_conf));
    ESP_ERROR_CHECK(gpio_set_level(PIN_HC_TRIG, 0));

    gpio_config_t echo_conf = {
        .pin_bit_mask = (1ULL << PIN_HC_ECHO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    ESP_ERROR_CHECK(gpio_config(&echo_conf));

    /* 3. Configuración PIR (GPIO 13, POSEDGE) y Timbre (GPIO 19, NEGEDGE con Pull-Up) */
    gpio_config_t pir_conf = {
        .pin_bit_mask = (1ULL << PIN_PIR_SENSOR),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_POSEDGE
    };
    ESP_ERROR_CHECK(gpio_config(&pir_conf));

    gpio_config_t btn_conf = {
        .pin_bit_mask = (1ULL << PIN_DOORBELL_BTN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE
    };
    ESP_ERROR_CHECK(gpio_config(&btn_conf));

    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_PIR_SENSOR, gpio_isr_handler, (void *)PIN_PIR_SENSOR));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_DOORBELL_BTN, gpio_isr_handler, (void *)PIN_DOORBELL_BTN));

    /* 4. Configuración Receptor IR TSOP1838 mediante periférico RMT RX (GPIO 4) */
    rmt_rx_channel_config_t rx_chan_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 1000000, /* 1 MHz: 1 tick = 1 us */
        .mem_block_symbols = 64,
        .gpio_num = PIN_IR_RECEIVER,
    };
    ESP_ERROR_CHECK(rmt_new_rx_channel(&rx_chan_cfg, &s_rmt_rx_chan));
    s_rmt_rx_queue = xQueueCreate(4, sizeof(rmt_rx_done_event_data_t));
    rmt_rx_event_callbacks_t cbs = {
        .on_recv_done = rmt_rx_done_callback,
    };
    ESP_ERROR_CHECK(rmt_rx_register_event_callbacks(s_rmt_rx_chan, &cbs, s_rmt_rx_queue));
    ESP_ERROR_CHECK(rmt_enable(s_rmt_rx_chan));

    rmt_receive_config_t receive_cfg = {
        .signal_range_min_ns = 1250,
        .signal_range_max_ns = 12000000,
    };
    ESP_ERROR_CHECK(rmt_receive(s_rmt_rx_chan, s_rmt_raw_symbols, sizeof(s_rmt_raw_symbols), &receive_cfg));

    ESP_LOGI(TAG, "Sensores inicializados correctamente (ADC1, PIR, HC-SR04, IR RMT)");
    return ESP_OK;
}

esp_err_t hal_ldr_read_mv(int *out_mv)
{
    if (out_mv == NULL || s_adc_handle == NULL) return ESP_ERR_INVALID_ARG;
    int raw = 0;
    esp_err_t err = adc_oneshot_read(s_adc_handle, PIN_LDR_ADC_CHAN, &raw);
    if (err != ESP_OK) return err;

    if (s_adc_cali_handle != NULL) {
        return adc_cali_raw_to_voltage(s_adc_cali_handle, raw, out_mv);
    }
    *out_mv = (raw * 3300) / 4095;
    return ESP_OK;
}

esp_err_t hal_ultrasonic_measure_cm(float *out_cm)
{
    if (out_cm == NULL) return ESP_ERR_INVALID_ARG;

    /* Pulso Trigger de 10 us exactos */
    gpio_set_level(PIN_HC_TRIG, 0);
    ets_delay_us(2);
    gpio_set_level(PIN_HC_TRIG, 1);
    ets_delay_us(10);
    gpio_set_level(PIN_HC_TRIG, 0);

    int64_t start_wait = esp_timer_get_time();
    while (gpio_get_level(PIN_HC_ECHO) == 0) {
        if ((esp_timer_get_time() - start_wait) > 6000) {
            *out_cm = 400.0f; /* Sin obstáculo cercano */
            return ESP_OK;
        }
    }

    int64_t echo_start = esp_timer_get_time();
    while (gpio_get_level(PIN_HC_ECHO) == 1) {
        if ((esp_timer_get_time() - echo_start) > 25000) {
            break;
        }
    }
    int64_t duration_us = esp_timer_get_time() - echo_start;
    *out_cm = (float)duration_us * 0.0343f / 2.0f;
    return ESP_OK;
}

/* Decodificador ligero de comando NEC a dígito numérico ('0'-'9') */
static char decode_nec_symbols(const rmt_symbol_word_t *syms, size_t num)
{
    if (num < 34) return 0;
    uint32_t code = 0;
    for (int i = 1; i <= 32; i++) {
        uint16_t high_us = syms[i].duration1;
        if (high_us > 1200) {
            code |= (1UL << (i - 1));
        }
    }
    uint8_t cmd = (code >> 16) & 0xFF;
    /* Tabla estándar de mandos NEC de kit de laboratorio + fallback modular */
    switch (cmd) {
        case 0x16: return '0';
        case 0x0C: return '1';
        case 0x18: return '2';
        case 0x5E: return '3';
        case 0x08: return '4';
        case 0x1C: return '5';
        case 0x5A: return '6';
        case 0x42: return '7';
        case 0x52: return '8';
        case 0x4A: return '9';
        default:   return '0' + (cmd % 10);
    }
}

bool hal_ir_poll_pin(char *out_pin_4digits)
{
    rmt_rx_done_event_data_t rx_data;
    if (xQueueReceive(s_rmt_rx_queue, &rx_data, 0) == pdTRUE) {
        char digit = decode_nec_symbols(rx_data.received_symbols, rx_data.num_symbols);

        rmt_receive_config_t receive_cfg = {
            .signal_range_min_ns = 1250,
            .signal_range_max_ns = 12000000,
        };
        rmt_receive(s_rmt_rx_chan, s_rmt_raw_symbols, sizeof(s_rmt_raw_symbols), &receive_cfg);

        if (digit >= '0' && digit <= '9') {
            s_pin_buffer[s_pin_idx++] = digit;
            ESP_LOGI(TAG, "Digito IR capturado: %c (%d/4)", digit, s_pin_idx);
            if (s_pin_idx >= 4) {
                s_pin_buffer[4] = '\0';
                strncpy(out_pin_4digits, s_pin_buffer, 5);
                s_pin_idx = 0;
                return true;
            }
        }
    }
    return false;
}

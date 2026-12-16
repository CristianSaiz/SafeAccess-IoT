#include "hal_actuators.h"
#include "pinout.h"
#include "driver/ledc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "HAL_ACTUATORS";

esp_err_t hal_actuators_init(void)
{
    gpio_config_t out_conf = {
        .pin_bit_mask = (1ULL << PIN_RELAY_LOCK) | (1ULL << PIN_LED_RED) | (1ULL << PIN_LED_GREEN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    ESP_ERROR_CHECK(gpio_config(&out_conf));

    /* Cerradura cerrada y LED rojo (armado) desde el arranque */
    ESP_ERROR_CHECK(gpio_set_level(PIN_RELAY_LOCK, 0));
    ESP_ERROR_CHECK(gpio_set_level(PIN_LED_RED, 1));
    ESP_ERROR_CHECK(gpio_set_level(PIN_LED_GREEN, 0));

    /* El zumbador es pasivo: el tono lo genera el PWM */
    ledc_timer_config_t ledc_timer = {
        .speed_mode       = LEDC_LOW_SPEED_MODE,
        .timer_num        = LEDC_TIMER_0,
        .duty_resolution  = LEDC_TIMER_10_BIT,
        .freq_hz          = 2000,
        .clk_cfg          = LEDC_AUTO_CLK
    };
    ESP_ERROR_CHECK(ledc_timer_config(&ledc_timer));

    ledc_channel_config_t ledc_channel = {
        .speed_mode     = LEDC_LOW_SPEED_MODE,
        .channel        = LEDC_CHANNEL_0,
        .timer_sel      = LEDC_TIMER_0,
        .intr_type      = LEDC_INTR_DISABLE,
        .gpio_num       = PIN_BUZZER_PWM,
        .duty           = 0,
        .hpoint         = 0
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ledc_channel));

    ESP_LOGI(TAG, "Actuadores inicializados (Rele GPIO2, Buzzer PWM GPIO18, LEDs GPIO25/26)");
    return ESP_OK;
}

/* Supone un módulo de relé activo a nivel alto. Con uno activo a nivel bajo
 * la cerradura quedaría abierta en reposo. */
esp_err_t hal_relay_set(bool open)
{
    return gpio_set_level(PIN_RELAY_LOCK, open ? 1 : 0);
}

esp_err_t hal_leds_set(bool red_on, bool green_on)
{
    ESP_ERROR_CHECK(gpio_set_level(PIN_LED_RED, red_on ? 1 : 0));
    ESP_ERROR_CHECK(gpio_set_level(PIN_LED_GREEN, green_on ? 1 : 0));
    return ESP_OK;
}

esp_err_t hal_buzzer_beep(uint32_t freq_hz, uint32_t duration_ms)
{
    if (freq_hz > 0) {
        ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, freq_hz);
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 512); /* 50 % con resolución de 10 bits */
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        vTaskDelay(pdMS_TO_TICKS(duration_ms));
    }
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    return ESP_OK;
}

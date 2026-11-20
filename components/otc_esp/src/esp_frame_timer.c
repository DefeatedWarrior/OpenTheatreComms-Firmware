#include "otc/esp_frame_timer.h"

#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TAG "ftimer"

static gptimer_handle_t timer;
static TaskHandle_t waiter;

IRAM_ATTR uint32_t otc_esp_ftimer_now(void)
{
    uint64_t count = 0;
    gptimer_get_raw_count(timer, &count);
    return (uint32_t)count;
}

static IRAM_ATTR bool on_alarm(gptimer_handle_t t, const gptimer_alarm_event_data_t *e, void *ctx)
{
    (void)t;
    (void)e;
    (void)ctx;
    BaseType_t woken = pdFALSE;
    if (waiter != NULL) {
        vTaskNotifyGiveFromISR(waiter, &woken);
    }
    return woken == pdTRUE;
}

esp_err_t otc_esp_ftimer_start(void)
{
    if (timer != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    const gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,
        .intr_priority = 3, /* the highest a C handler may have on these chips */
    };
    ESP_RETURN_ON_ERROR(gptimer_new_timer(&cfg, &timer), TAG, "new timer");
    const gptimer_event_callbacks_t cbs = {.on_alarm = on_alarm};
    ESP_RETURN_ON_ERROR(gptimer_register_event_callbacks(timer, &cbs, NULL), TAG, "callbacks");
    ESP_RETURN_ON_ERROR(gptimer_enable(timer), TAG, "enable");
    return gptimer_start(timer);
}

IRAM_ATTR int32_t otc_esp_ftimer_wait_until(uint32_t at_us)
{
    uint64_t now64 = 0;
    gptimer_get_raw_count(timer, &now64);
    int32_t ahead = (int32_t)(at_us - (uint32_t)now64);
    if (ahead > OTC_ESP_FTIMER_LEAD_US) {
        waiter = xTaskGetCurrentTaskHandle();
        const gptimer_alarm_config_t alarm = {
            .alarm_count = now64 + (uint64_t)(ahead - OTC_ESP_FTIMER_LEAD_US),
        };
        ulTaskNotifyTake(pdTRUE, 0); /* forget a stale wake-up */
        gptimer_set_alarm_action(timer, &alarm);
        /* The timeout only matters if the alarm is somehow lost: never sleep past the moment. */
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ahead / 1000 + 2));
        waiter = NULL;
    }
    for (;;) {
        int32_t late = (int32_t)(otc_esp_ftimer_now() - at_us);
        if (late >= 0) {
            return late;
        }
    }
}

IRAM_ATTR bool otc_esp_ftimer_wait_flag(uint32_t until_us, volatile const bool *flag)
{
    waiter = xTaskGetCurrentTaskHandle();
    ulTaskNotifyTake(pdTRUE, 0); /* forget a stale wake-up */
    while (!*flag) {
        uint64_t now64 = 0;
        gptimer_get_raw_count(timer, &now64);
        int32_t ahead = (int32_t)(until_us - (uint32_t)now64);
        if (ahead <= 0) {
            break;
        }
        const gptimer_alarm_config_t alarm = {.alarm_count = now64 + (uint64_t)ahead};
        gptimer_set_alarm_action(timer, &alarm);
        if (*flag) {
            break; /* set between the check above and the alarm: do not sleep */
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ahead / 1000 + 2));
    }
    gptimer_set_alarm_action(timer, NULL); /* an early wake leaves no alarm behind */
    waiter = NULL;
    return *flag;
}

IRAM_ATTR void otc_esp_ftimer_wake_from_isr(void)
{
    BaseType_t woken = pdFALSE;
    TaskHandle_t w = waiter;
    if (w != NULL) {
        vTaskNotifyGiveFromISR(w, &woken);
    }
    if (woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

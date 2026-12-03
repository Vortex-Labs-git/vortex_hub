/**
 * @file log_task.c
 * @brief Hub log task: sends the hub log to the server
 *
 * Every LOG_TASK_PERIOD_MS, while the server link is up, unsent entries
 * go out on .../error (hub_mqtt.c). An entry is removed only after it
 * was handed to MQTT; otherwise it waits (also across a restart).
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "cJSON.h"

#include "hub_fn/mqtt_client_fn.h"
#include "hub_fn/mqtt_state_fn.h"
#include "log_fn/device_log.h"
#include "log_fn/log_task.h"

#define LOG_TASK_PERIOD_MS   1000
#define LOG_SEND_PER_CYCLE   5

static const char *TAG = "LOG_TASK";


static void log_send_pending(void) {
    if (!mqtt_is_connected()) return;

    DeviceLogEntry entry;
    for (int i = 0; i < LOG_SEND_PER_CYCLE && device_log_peek(&entry); i++) {
        cJSON *json = create_hub_log(&entry);
        bool sent = (json != NULL) && mqtt_publish_message("error", json);
        cJSON_Delete(json);

        if (!sent) return;      /* keep it, retry next cycle */
        device_log_drop();
    }
}


static void log_task(void *pvParameters) {
    (void) pvParameters;

    while (1) {
        log_send_pending();
        vTaskDelay(pdMS_TO_TICKS(LOG_TASK_PERIOD_MS));
    }
}


void log_task_start(void) {
    static bool started = false;
    if (started) return;
    started = true;

    if (xTaskCreate(log_task, "log_task", 4096, NULL, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create log task");
    }
}
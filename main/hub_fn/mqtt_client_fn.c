/**
 * @file mqtt_client_fn.c
 * @brief Hub MQTT: topics, publishing and the 5 s publish task
 *
 * Same functions as the sensor unit / valve, with one difference:
 * the hub does NOT open its own MQTT connection. The server connection
 * of cloud_client.c (client id = hub ID) already carries the device data;
 * the hub's own messages use it too.
 *
 *   hub -> server   vortex_device/vortex_hub/<hub_id>/status       every 5 s
 *                   vortex_device/vortex_hub/<hub_id>/state_data   every 5 s
 *                   vortex_device/vortex_hub/<hub_id>/error        log_fn (log_task)
 *   server -> hub   vortex_device/vortex_hub/<hub_id>/cmd_data     cloud_client subscribes,
 *                                                                  mqtt_bridge -> mqtt_handle_topic()
 *
 *   start_mqtt_client()  topics + publish task  (call before cloud_client_start)
 *   stop_mqtt_client()   stops the publish task
 */

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "hub_fn/mqtt_client_fn.h"
#include "hub_fn/mqtt_state_fn.h"
#include "mqtt_fn/cloud_client.h"
#include "global_fn/global_var.h"


#define PUBLISH_PERIOD_MS   5000
#define PUB_TASK_STACK      6144
#define PUB_TASK_PRIO       4

#define LOG_DATA_MAX        160             // characters of a message shown in the log

static const char *TAG = "MQTT_CLIENT";

static char         base_topic[TOPIC_BASE_LEN];     // vortex_device/vortex_hub/<hub_id>
static TaskHandle_t mqtt_pub_task_handle = NULL;



/*===============================================================
 *                  TOPICS
 *==============================================================*/

const char *mqtt_hub_topic_base(void)
{
    return base_topic;
}

/**
 * @brief True for "vortex_device/vortex_hub/<hub_id>/..." (the hub's own topics)
 */
bool mqtt_is_hub_topic(const char *topic)
{
    size_t len = strlen(base_topic);
    return len > 0 && strncmp(topic, base_topic, len) == 0 && topic[len] == '/';
}



/*===============================================================
 *                  PUBLISH
 *==============================================================*/

/**
 * @brief Publish one JSON message on <base_topic>/<sub_topic>
 *
 * @return true if handed to the MQTT client (the caller frees the JSON)
 */
bool mqtt_publish_message(const char *sub_topic, cJSON *message)
{
    if (message == NULL || !mqtt_is_connected()) {
        return false;
    }

    char *payload = cJSON_PrintUnformatted(message);
    if (payload == NULL) {
        return false;
    }

    char topic[TOPIC_BASE_LEN + 16];
    snprintf(topic, sizeof(topic), "%s/%s", base_topic, sub_topic);

    int  len  = strlen(payload);
    bool sent = cloud_client_publish(topic, payload, strlen(payload), false);
    if (!sent) {
        ESP_LOGE(TAG, "Publish failed: %s", topic);
    }
#if CONFIG_HUB_MQTT_LOG
    else {
        int shown = (len < LOG_DATA_MAX) ? len : LOG_DATA_MAX;
        ESP_LOGI(TAG, "hub -> server %s (%d B)\n%.*s%s", topic, len, shown, payload, (len > shown) ? " ..." : "");
    }
#endif

    cJSON_free(payload);
    return sent;
}

/**
 * @brief True while the server connection (cloud_client) is up
 */
bool mqtt_is_connected(void)
{
    return cloud_client_connected();
}

/**
 * @brief status + state_data (every 5 s)
 */
void mqtt_publish_hub_data(void)
{
    cJSON *state = create_hub_state_data();
    mqtt_publish_message("state_data", state);
    cJSON_Delete(state);

    cJSON *status = create_hub_status();
    mqtt_publish_message("status", status);
    cJSON_Delete(status);
}

static void mqtt_publish_hub_data_task(void *pvParameters)
{
    while (1) {
        if (mqtt_is_connected()) {
            mqtt_publish_hub_data();
        } else {
            ESP_LOGD(TAG, "MQTT not connected, skipping publish");
        }
        vTaskDelay(pdMS_TO_TICKS(PUBLISH_PERIOD_MS));
    }
}



/*===============================================================
 *                  START / STOP
 *==============================================================*/

/**
 * @brief Hub topics + publish task (call before cloud_client_start: it subscribes to cmd_data)
 */
void start_mqtt_client(void)
{
    if (mqtt_pub_task_handle != NULL) {
        ESP_LOGW(TAG, "Hub MQTT already started");
        return;
    }

    snprintf(base_topic, sizeof(base_topic), "vortex_device/%s/%s", HUB_TOPIC_TYPE, hubIdentity.hub_id);
    ESP_LOGI(TAG, "Base topic: %s", base_topic);

    if (xTaskCreate(mqtt_publish_hub_data_task, "mqtt_pub_task", PUB_TASK_STACK, NULL,
                    PUB_TASK_PRIO, &mqtt_pub_task_handle) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create hub publish task");
        mqtt_pub_task_handle = NULL;
    }
}

/**
 * @brief Stop the publish task (the server connection itself belongs to cloud_client)
 */
void stop_mqtt_client(void)
{
    if (mqtt_pub_task_handle != NULL) {
        vTaskDelete(mqtt_pub_task_handle);
        mqtt_pub_task_handle = NULL;
        ESP_LOGI(TAG, "Hub publish task stopped");
    }
}
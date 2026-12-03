/**
 * @file mqtt_state_fn.c
 * @brief Hub MQTT messages: JSON to the server and cmd_data from the server
 *
 *   status      {"event":"hub_status","timestamp","device_id","status":"online","bin_version"}
 *   state_data  {"event":"hub_info","timestamp","device_id","device_name","no_devices",
 *                "devices":[{"device_id","device_type","device_online"}]}
 *   error       {"event":"hub_log","timestamp","device_id","level","msg"}
 *
 *   cmd_data    {"event":"set_hub_basic","timestamp","device_id","device_name",
 *                "ota_update":{"version","url"}}
 *               -> hubCmd.device_name  +  ota_start(url, version)
 *
 * device_type = the device's topic name (wifi_valve, sensor_unit, smart_plug).
 */

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "cJSON.h"

#include "hub_fn/mqtt_state_fn.h"
#include "device_fn/vortex_dev.h"
#include "ota_fn/ota_update_fn.h"
#include "time_fn/time_func.h"
#include "global_fn/global_var.h"


static const char *TAG = "MQTT_STATE";

/* hubCmd is written by the bridge task and read by the publish task / web UI */
static portMUX_TYPE hub_cmd_lock = portMUX_INITIALIZER_UNLOCKED;



/*===============================================================
 *              SERVER -> HUB: cmd_data
 *==============================================================*/

/**
 * @brief cmd_data: hub name + firmware the hub should run
 */
void mqtt_handle_cmd_data(const char *data)
{
    cJSON *json_cmd_data = cJSON_Parse(data);

    if (json_cmd_data == NULL) {
        ESP_LOGE(TAG, "Invalid JSON received");
        return;
    }

    /*----------------- Hub name -----------------*/
    Hub_CmdData next;
    taskENTER_CRITICAL(&hub_cmd_lock);
    next = hubCmd;
    taskEXIT_CRITICAL(&hub_cmd_lock);

    dev_json_string(json_cmd_data, "timestamp",   next.timestamp,   sizeof(next.timestamp));
    dev_json_string(json_cmd_data, "device_name", next.device_name, sizeof(next.device_name));

    taskENTER_CRITICAL(&hub_cmd_lock);
    bool new_name = strcmp(next.device_name, hubCmd.device_name) != 0;
    hubCmd = next;
    taskEXIT_CRITICAL(&hub_cmd_lock);

    if (new_name) {
        ESP_LOGI(TAG, "Hub name from server: \"%s\"", next.device_name);
    }

    /*----------------- OTA Update Request -----------------*/
    cJSON *ota_update = cJSON_GetObjectItem(json_cmd_data, "ota_update");
    if (cJSON_IsObject(ota_update)) {
        cJSON *url     = cJSON_GetObjectItem(ota_update, "url");
        cJSON *version = cJSON_GetObjectItem(ota_update, "version");

        if (cJSON_IsString(url) && cJSON_IsString(version)) {
            ota_start(url->valuestring, version->valuestring);     // runs only for a newer version
        }
    }

    cJSON_Delete(json_cmd_data);
}

/**
 * @brief Any message on the hub's own topics -> handler by "event"
 */
void mqtt_handle_topic(const char *data)
{
    cJSON *json_data = cJSON_Parse(data);

    if (json_data == NULL) {
        ESP_LOGE(TAG, "Invalid JSON received");
        return;
    }

    cJSON *event = cJSON_GetObjectItem(json_data, "event");

    if (!cJSON_IsString(event)) {
        ESP_LOGW(TAG, "Event field missing or not a string");
    } else if (strcmp(event->valuestring, "set_hub_basic") == 0) {
        mqtt_handle_cmd_data(data);
    } else {
        ESP_LOGW(TAG, "Unknown event type: %s", event->valuestring);
    }

    cJSON_Delete(json_data);
}

/**
 * @brief Hub name from the server ("" until the server sent one)
 */
void mqtt_get_hub_name(char *out, size_t out_size)
{
    taskENTER_CRITICAL(&hub_cmd_lock);
    strlcpy(out, hubCmd.device_name, out_size);
    taskEXIT_CRITICAL(&hub_cmd_lock);
}



/*===============================================================
 *              CREATE JSON: HUB STATUS
 *==============================================================*/

/**
 * @brief Create JSON object for hub online status
 */
cJSON* create_hub_status()
{
    cJSON *json = cJSON_CreateObject();

    char timestamp[32];
    get_current_timestamp(timestamp, sizeof(timestamp));

    cJSON_AddStringToObject(json, "event",       "hub_status");
    cJSON_AddStringToObject(json, "timestamp",   timestamp);
    cJSON_AddStringToObject(json, "device_id",   hubIdentity.hub_id);
    cJSON_AddStringToObject(json, "status",      "online");
    cJSON_AddStringToObject(json, "bin_version", esp_app_get_description()->version);

    return json;
}



/*===============================================================
 *              CREATE JSON: HUB STATE DATA
 *==============================================================*/

/**
 * @brief Create JSON object containing:
 *        - hub name (from the server)
 *        - the devices on this hub and whether each is online
 */
cJSON* create_hub_state_data()
{
    cJSON *json = cJSON_CreateObject();

    char timestamp[32];
    char name[sizeof(hubCmd.device_name)];
    get_current_timestamp(timestamp, sizeof(timestamp));
    mqtt_get_hub_name(name, sizeof(name));

    cJSON_AddStringToObject(json, "event",       "hub_info");
    cJSON_AddStringToObject(json, "timestamp",   timestamp);
    cJSON_AddStringToObject(json, "device_id",   hubIdentity.hub_id);
    cJSON_AddStringToObject(json, "device_name", name);
    cJSON_AddNumberToObject(json, "no_devices",  vortex_dev_count());

    cJSON *devices = cJSON_CreateArray();

    for (int i = 0; i < vortex_dev_count(); i++) {
        Vortex_DevStatus *dev = vortex_dev_get(i);
        cJSON *device = cJSON_CreateObject();

        xSemaphoreTake(dev->mutex, portMAX_DELAY);
        cJSON_AddStringToObject(device, "device_id",     dev->device_id);
        cJSON_AddStringToObject(device, "device_type",   vortex_dev_type_topic(dev->type));
        cJSON_AddBoolToObject  (device, "device_online", dev->online);
        xSemaphoreGive(dev->mutex);

        cJSON_AddItemToArray(devices, device);
    }

    cJSON_AddItemToObject(json, "devices", devices);

    return json;
}



/*===============================================================
 *              CREATE JSON: HUB LOG (error / warn / info)
 *==============================================================*/

/**
 * @brief Create JSON object for one hub log entry (sent on .../error)
 *        The timestamp is the time the event happened, not the send time.
 */
cJSON* create_hub_log(const DeviceLogEntry *entry)
{
    if (entry == NULL) return NULL;

    cJSON *json = cJSON_CreateObject();
    if (json == NULL) return NULL;

    cJSON_AddStringToObject(json, "event",     "hub_log");
    cJSON_AddStringToObject(json, "timestamp", entry->timestamp);
    cJSON_AddStringToObject(json, "device_id", hubIdentity.hub_id);
    cJSON_AddStringToObject(json, "level",     entry->level);
    cJSON_AddStringToObject(json, "msg",       entry->msg);

    return json;
}
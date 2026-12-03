/**
 * @file web_json.c
 * @brief JSON replies for the hub page, built from the hub variables
 *
 *   hub_info        {"event","success","hub_id","ap_ssid","firmware","view_only","max_devices"}
 *   hub_basic_info  {"event","hub":{hub_id, ap_ssid, router_ssid, router_connected, router_ip,
 *                                   server_connected, server_uri, clients, channel, uptime_s},
 *                    "devices":[{type, device_id, name, online, last_seen_s, bin_version}]}
 *   set_result      {"event","success","message","restarting"}
 *   auth_required   {"event","message"}
 *
 * last_seen_s = -1 when the device was never seen since boot.
 * Passwords are never put in a reply.
 */

#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "cJSON.h"

#include "web_fn/web_json.h"
#include "global_fn/global_var.h"
#include "device_fn/vortex_dev.h"
#include "wifi_fn/wifi_hub.h"
#include "mqtt_fn/cloud_client.h"
#include "hub_fn/mqtt_state_fn.h"


/*===============================================================
 *                  HELPERS
 *==============================================================*/

/**
 * @brief cJSON object -> text (unformatted), object freed
 */
static char *to_text(cJSON *root)
{
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return text;
}

/**
 * @brief Name to show for a device (call with its mutex held)
 *
 *   valve   name from the server (cmd_data.valve_data.name)
 *   sensor  device_name from the unit
 *   plug    socket names "A · B" from the plug
 */
static void device_name(Vortex_DevStatus *dev, char *out, size_t size)
{
    out[0] = '\0';

    switch (dev->type) {
        case DEV_VALVE:
            strlcpy(out, ((Vortex_VA *)dev)->cmd.name, size);
            break;
        case DEV_SENSOR:
            strlcpy(out, ((Vortex_SU *)dev)->state.device_name, size);
            break;
        case DEV_PLUG: {
            const SP_StateData *s = &((Vortex_SP *)dev)->state;
            if (s->base_A.name[0] && s->base_B.name[0]) {
                snprintf(out, size, "%s · %s", s->base_A.name, s->base_B.name);
            } else {
                strlcpy(out, s->base_A.name[0] ? s->base_A.name : s->base_B.name, size);
            }
            break;
        }
        default:
            break;
    }
}



/*===============================================================
 *                  hub_info (after the passkey)
 *==============================================================*/

char *web_json_hub_info(bool view_only)
{
    cJSON *root = cJSON_CreateObject();

    cJSON_AddStringToObject(root, "event",       "hub_info");
    cJSON_AddBoolToObject  (root, "success",     true);
    cJSON_AddStringToObject(root, "hub_id",      hubIdentity.hub_id);
    cJSON_AddStringToObject(root, "ap_ssid",     hubIdentity.ap_ssid);
    cJSON_AddStringToObject(root, "firmware",    esp_app_get_description()->version);
    cJSON_AddBoolToObject  (root, "view_only",   view_only);
    cJSON_AddNumberToObject(root, "max_devices", HUB_MAX_DEVICES);

    return to_text(root);
}



/*===============================================================
 *                  hub_basic_info (every 2 s)
 *==============================================================*/

static void add_hub(cJSON *root)
{
    cJSON *hub = cJSON_AddObjectToObject(root, "hub");
    char router_ip[16];
    char name[sizeof(hubCmd.device_name)];
    uint8_t channel = 0;
    wifi_second_chan_t second;

    wifi_hub_router_ip(router_ip, sizeof(router_ip));
    mqtt_get_hub_name(name, sizeof(name));
    esp_wifi_get_channel(&channel, &second);

    cJSON_AddStringToObject(hub, "hub_id",           hubIdentity.hub_id);
    cJSON_AddStringToObject(hub, "hub_name",         name);
    cJSON_AddStringToObject(hub, "ap_ssid",          hubIdentity.ap_ssid);
    cJSON_AddStringToObject(hub, "router_ssid",      hubWifi.router_ssid);
    cJSON_AddBoolToObject  (hub, "router_connected", wifi_hub_router_connected());
    cJSON_AddStringToObject(hub, "router_ip",        router_ip);
    cJSON_AddBoolToObject  (hub, "server_connected", cloud_client_connected());
    cJSON_AddStringToObject(hub, "server_uri",       CONFIG_HUB_SERVER_BROKER_URI);
    cJSON_AddNumberToObject(hub, "clients",          wifi_hub_client_count());
    cJSON_AddNumberToObject(hub, "channel",          channel);
    cJSON_AddNumberToObject(hub, "uptime_s",         (double)(esp_timer_get_time() / 1000000));
}

static void add_devices(cJSON *root)
{
    cJSON  *list = cJSON_AddArrayToObject(root, "devices");
    int64_t now  = esp_timer_get_time() / 1000;

    for (int i = 0; i < vortex_dev_count(); i++) {
        Vortex_DevStatus *dev = vortex_dev_get(i);
        cJSON *item = cJSON_CreateObject();
        char name[72];

        xSemaphoreTake(dev->mutex, portMAX_DELAY);

        device_name(dev, name, sizeof(name));
        cJSON_AddStringToObject(item, "type",        vortex_dev_type_name(dev->type));
        cJSON_AddStringToObject(item, "device_id",   dev->device_id);
        cJSON_AddStringToObject(item, "name",        name);
        cJSON_AddBoolToObject  (item, "online",      dev->online);
        cJSON_AddNumberToObject(item, "last_seen_s", dev->last_seen_ms ? (double)((now - dev->last_seen_ms) / 1000) : -1);
        cJSON_AddStringToObject(item, "bin_version", dev->bin_version);

        xSemaphoreGive(dev->mutex);

        cJSON_AddItemToArray(list, item);
    }
}

char *web_json_hub_basic_info(void)
{
    cJSON *root = cJSON_CreateObject();

    cJSON_AddStringToObject(root, "event", "hub_basic_info");
    add_hub(root);
    add_devices(root);

    return to_text(root);
}



/*===============================================================
 *                  SHORT REPLIES
 *==============================================================*/

char *web_json_result(bool success, const char *message, bool restarting)
{
    cJSON *root = cJSON_CreateObject();

    cJSON_AddStringToObject(root, "event",      "set_result");
    cJSON_AddBoolToObject  (root, "success",    success);
    cJSON_AddStringToObject(root, "message",    message);
    cJSON_AddBoolToObject  (root, "restarting", restarting);

    return to_text(root);
}

char *web_json_auth_required(const char *message)
{
    cJSON *root = cJSON_CreateObject();

    cJSON_AddStringToObject(root, "event",   "auth_required");
    cJSON_AddStringToObject(root, "message", message);

    return to_text(root);
}
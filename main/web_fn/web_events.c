/**
 * @file web_events.c
 * @brief WebSocket events of the hub page (same style as the valve app events)
 *
 *   page -> hub                                   hub -> page
 *   request_hub_info {passkey}                    hub_info        (or auth_required)
 *   hub_basic_info                                hub_basic_info  (status + devices, every 2 s)
 *   set_hub_devices  {devices:[{type,device_id}]} set_result      -> NVS, restart
 *   set_hub_wifi     {router_ssid, router_pass,   set_result      -> NVS, restart
 *                     ap_pass}
 *
 * Everything except request_hub_info needs the passkey first.
 * set_... events need the hub Wi-Fi (view_only = false).
 * Passwords are never sent to the page; an empty password keeps the old one.
 */

#include <string.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "cJSON.h"

#include "web_fn/web_events.h"
#include "web_fn/web_json.h"
#include "global_fn/global_var.h"
#include "eeprom_fn/device_storage.h"
#include "eeprom_fn/wifi_storage.h"
#include "log_fn/device_log.h"


#define PASSKEY_VALUE       CONFIG_HUB_WS_PASSKEY
#define RESTART_DELAY_MS    1500            // the reply reaches the page before the restart
#define AP_PASS_MIN         8

static const char *TAG = "WEB_EVENTS";



/*===============================================================
 *                  RESTART (after a reply)
 *==============================================================*/

static char s_restart_reason[64];

static void restart_cb(void *arg)
{
    device_restart(s_restart_reason);       // the reason is logged after the restart
}

/**
 * @brief Restart in RESTART_DELAY_MS (the reply reaches the page first)
 */
static void restart_later(const char *reason)
{
    strlcpy(s_restart_reason, reason, sizeof(s_restart_reason));

    static esp_timer_handle_t timer = NULL;
    const esp_timer_create_args_t args = { .callback = restart_cb, .name = "web_restart" };

    if (timer == NULL && esp_timer_create(&args, &timer) != ESP_OK) {
        device_restart(s_restart_reason);
    }
    esp_timer_start_once(timer, RESTART_DELAY_MS * 1000ULL);
    ESP_LOGW(TAG, "Settings saved, restarting in %d ms", RESTART_DELAY_MS);
}



/*===============================================================
 *                  SET DEVICE LIST
 *==============================================================*/

static bool type_from_name(const char *name, uint8_t *type)
{
    if (strcmp(name, "valve")  == 0) { *type = DEV_VALVE;  return true; }
    if (strcmp(name, "sensor") == 0) { *type = DEV_SENSOR; return true; }
    if (strcmp(name, "plug")   == 0) { *type = DEV_PLUG;   return true; }
    return false;
}

/**
 * @brief {devices:[{type,device_id}]} -> hubDeviceList -> NVS -> restart
 */
static char *set_hub_devices(const cJSON *json)
{
    const cJSON *list = cJSON_GetObjectItem(json, "devices");
    const cJSON *item = NULL;
    HubDeviceList next = { 0 };

    if (!cJSON_IsArray(list)) {
        return web_json_result(false, "The device list is missing.", false);
    }
    if (cJSON_GetArraySize(list) > HUB_MAX_DEVICES) {
        return web_json_result(false, "The hub takes 15 devices at most.", false);
    }

    cJSON_ArrayForEach(item, list) {
        const cJSON *type = cJSON_GetObjectItem(item, "type");
        const cJSON *id   = cJSON_GetObjectItem(item, "device_id");
        HubDeviceEntry *entry = &next.devices[next.count];
        uint8_t t;

        if (!cJSON_IsString(type) || !type_from_name(type->valuestring, &t)) {
            return web_json_result(false, "Unknown device type.", false);
        }
        if (!cJSON_IsString(id) || id->valuestring[0] == '\0' || strlen(id->valuestring) >= DEVICE_ID_LEN
            || strchr(id->valuestring, '/') != NULL || strchr(id->valuestring, ' ') != NULL) {
            return web_json_result(false, "A device ID is empty, too long or has a space or '/'.", false);
        }
        for (int i = 0; i < next.count; i++) {
            if (strcmp(next.devices[i].device_id, id->valuestring) == 0) {
                return web_json_result(false, "A device ID is on the list twice.", false);
            }
        }

        entry->type = t;
        strlcpy(entry->device_id, id->valuestring, sizeof(entry->device_id));
        next.count++;
    }

    hubDeviceList = next;
    if (device_storage_save() != ESP_OK) {
        return web_json_result(false, "Could not save the list. Try again.", false);
    }

    restart_later("device list changed on the hub page");
    return web_json_result(true, "Saved. The hub is restarting.", true);
}



/*===============================================================
 *                  SET WI-FI
 *==============================================================*/

/**
 * @brief Router name/password + hub Wi-Fi password -> NVS -> restart
 *
 *   router_pass ""  keeps the old password, unless the router name changed
 *                   (then "" = open network)
 *   ap_pass     ""  keeps the old hub Wi-Fi password
 */
static char *set_hub_wifi(const cJSON *json)
{
    const cJSON *ssid    = cJSON_GetObjectItem(json, "router_ssid");
    const cJSON *pass    = cJSON_GetObjectItem(json, "router_pass");
    const cJSON *ap_pass = cJSON_GetObjectItem(json, "ap_pass");
    HubWifi next = hubWifi;

    if (!cJSON_IsString(ssid) || strlen(ssid->valuestring) >= sizeof(next.router_ssid)) {
        return web_json_result(false, "Router name is missing or longer than 31 characters.", false);
    }
    if (cJSON_IsString(pass) && strlen(pass->valuestring) >= sizeof(next.router_pass)) {
        return web_json_result(false, "Router password is longer than 63 characters.", false);
    }
    if (cJSON_IsString(ap_pass) && ap_pass->valuestring[0] != '\0'
        && (strlen(ap_pass->valuestring) < AP_PASS_MIN || strlen(ap_pass->valuestring) >= sizeof(next.ap_pass))) {
        return web_json_result(false, "Hub Wi-Fi password needs 8 to 63 characters.", false);
    }

    /*----------------- Router -----------------*/
    bool new_router = strcmp(ssid->valuestring, hubWifi.router_ssid) != 0;
    const char *new_pass = cJSON_IsString(pass) ? pass->valuestring : "";

    strlcpy(next.router_ssid, ssid->valuestring, sizeof(next.router_ssid));
    if (new_router || new_pass[0] != '\0') {
        strlcpy(next.router_pass, new_pass, sizeof(next.router_pass));
    }

    /*----------------- Hub Wi-Fi -----------------*/
    if (cJSON_IsString(ap_pass) && ap_pass->valuestring[0] != '\0') {
        strlcpy(next.ap_pass, ap_pass->valuestring, sizeof(next.ap_pass));
    }

    next.set_wifi = true;
    hubWifi = next;

    if (wifi_storage_save() != ESP_OK) {
        return web_json_result(false, "Could not save the Wi-Fi settings. Try again.", false);
    }

    restart_later("Wi-Fi settings changed on the hub page");
    return web_json_result(true, "Saved. The hub is restarting.", true);
}



/*===============================================================
 *                  MESSAGE FROM THE PAGE
 *==============================================================*/

char *web_events_process(const char *payload, bool *authorized, bool view_only)
{
    cJSON *json  = cJSON_Parse(payload);
    char  *reply = NULL;

    const cJSON *event = cJSON_GetObjectItem(json, "event");
    if (!cJSON_IsString(event)) {
        cJSON_Delete(json);
        return NULL;
    }
    const char *name = event->valuestring;

    /*----------------- Passkey (always allowed, re-runnable) -----------------*/
    if (strcmp(name, "request_hub_info") == 0) {
        const cJSON *passkey = cJSON_GetObjectItem(json, "passkey");
        *authorized = cJSON_IsString(passkey) && strcmp(passkey->valuestring, PASSKEY_VALUE) == 0;

        ESP_LOGI(TAG, "Passkey %s (%s)", *authorized ? "accepted" : "wrong", view_only ? "view only" : "hub Wi-Fi");
        reply = *authorized ? web_json_hub_info(view_only) : web_json_auth_required("Wrong passkey.");
    }
    /*----------------- Needs the passkey -----------------*/
    else if (!*authorized) {
        reply = web_json_auth_required("Enter the passkey.");
    }
    else if (strcmp(name, "hub_basic_info") == 0) {
        reply = web_json_hub_basic_info();
    }
    /*----------------- Needs the hub Wi-Fi -----------------*/
    else if (strcmp(name, "set_hub_devices") == 0 || strcmp(name, "set_hub_wifi") == 0) {
        if (view_only) {
            reply = web_json_result(false, "View only. Join the hub Wi-Fi to change settings.", false);
        } else if (strcmp(name, "set_hub_devices") == 0) {
            reply = set_hub_devices(json);
        } else {
            reply = set_hub_wifi(json);
        }
    }
    else {
        ESP_LOGW(TAG, "Unknown event \"%s\"", name);
    }

    cJSON_Delete(json);
    return reply;
}
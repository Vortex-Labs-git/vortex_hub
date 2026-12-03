#ifndef MQTT_STATE_FN_H
#define MQTT_STATE_FN_H

#include <stddef.h>

#include "mqtt_client_fn.h"
#include "log_fn/device_log.h"


void mqtt_handle_cmd_data(const char *data);
void mqtt_handle_topic(const char *data);

cJSON* create_hub_status();
cJSON* create_hub_state_data();

cJSON* create_hub_log(const DeviceLogEntry *entry);

/* Hub name from the server cmd_data (web UI, state_data) */
void mqtt_get_hub_name(char *out, size_t out_size);

#endif
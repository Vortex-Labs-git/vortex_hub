#ifndef MQTT_CLIENT_FN_H
#define MQTT_CLIENT_FN_H

#include <stdbool.h>
#include "cJSON.h"

#define HUB_TOPIC_TYPE      "vortex_hub"        // vortex_device/vortex_hub/<hub_id>/...

void mqtt_publish_hub_data(void);
bool mqtt_publish_message(const char *sub_topic, cJSON *message);
bool mqtt_is_connected(void);

void start_mqtt_client(void);
void stop_mqtt_client(void);

/* Hub only: the hub shares the server connection of cloud_client.c */
const char *mqtt_hub_topic_base(void);              // "vortex_device/vortex_hub/<hub_id>"
bool        mqtt_is_hub_topic(const char *topic);   // a message for the hub itself (not a device)

#endif
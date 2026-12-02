/**
 * @file vortex_su.c
 * @brief Sensor unit topics -> sensor unit variables (Vortex_SU)
 *
 *   state_data  -> su->state   {"device_name", "no_sensors",
 *                               "data":[{sensor_id,sensor_type,sensor_name,sensor_value}, ...]}
 *   cmd_data    -> su->cmd     {"ota_update":{version,url}}
 *
 *   status -> su->status and error -> su->log are common (vortex_dev.c / vortex_log.c).
 *   No control_data for the sensor unit.
 *
 * All functions run with the device mutex held (vortex_dev takes it).
 */

#include <stdio.h>
#include <string.h>

#include "device_fn/vortex_su.h"
#include "device_fn/vortex_dev.h"



/*===============================================================
 *                  FROM THE SENSOR UNIT
 *==============================================================*/

/**
 * @brief state_data -> su->state (the unit sends every sensor each time: list replaced)
 */
void su_save_state(Vortex_SU *su, const cJSON *root)
{
    SU_StateData *s = &su->state;

    dev_json_string(root, "timestamp",   s->timestamp,   sizeof(s->timestamp));
    dev_json_string(root, "device_name", s->device_name, sizeof(s->device_name));

    const cJSON *list = cJSON_GetObjectItem(root, "data");
    const cJSON *item = NULL;

    if (!cJSON_IsArray(list)) {
        return;
    }

    s->sensor_count = 0;
    cJSON_ArrayForEach(item, list) {
        if (s->sensor_count >= ARRAY_LEN(s->sensors)) break;

        SensorS *sensor = &s->sensors[s->sensor_count++];
        memset(sensor, 0, sizeof(*sensor));

        dev_json_string(item, "sensor_id",    sensor->sensor_id,   sizeof(sensor->sensor_id));
        dev_json_string(item, "sensor_type",  sensor->sensor_type, sizeof(sensor->sensor_type));
        dev_json_string(item, "sensor_name",  sensor->sensor_name, sizeof(sensor->sensor_name));
        dev_json_float (item, "sensor_value", &sensor->sensor_value);
    }
}



/*===============================================================
 *                  FROM THE SERVER
 *==============================================================*/

/**
 * @brief cmd_data -> su->cmd
 */
void su_save_cmd(Vortex_SU *su, const cJSON *root)
{
    SU_CmdData *c = &su->cmd;

    dev_json_string(root, "timestamp", c->timestamp, sizeof(c->timestamp));

    const cJSON *ota = cJSON_GetObjectItem(root, "ota_update");
    dev_json_string(ota, "version", c->ota_version, sizeof(c->ota_version));
    dev_json_string(ota, "url",     c->ota_url,     sizeof(c->ota_url));
}



/*===============================================================
 *                  STATUS LINE
 *==============================================================*/

void su_describe(const Vortex_SU *su, char *out, size_t out_size)
{
    const SU_StateData *s = &su->state;
    size_t used = 0;

    out[0] = '\0';
    for (int i = 0; i < s->sensor_count && used < out_size; i++) {
        used += snprintf(out + used, out_size - used, "%s%s=%.1f",
                         i ? " " : "", s->sensors[i].sensor_id, s->sensors[i].sensor_value);
    }
}
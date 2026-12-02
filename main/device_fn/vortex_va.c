/**
 * @file vortex_va.c
 * @brief Valve topics -> valve variables (Vortex_VA)
 *
 *   state_data    -> va->state     {"get_controller":{schedule,sensor},
 *                                   "get_valvedata":{angle,is_open,is_close},
 *                                   "get_limitdata":{is_open_limit,open_limit,is_close_limit,close_limit}}
 *   cmd_data      -> va->cmd       {"set_controller":{schedule,sensor},
 *                                   "valve_data":{name,set_angle,angle}, "ota_update":{version,url}}
 *   control_data  -> va->control   {"schedule":{"schedule_info":[{"day":"Monday","08:00-08:20":"90"}, ...]},
 *                                   "sensor":{"sensor_rule":{"0-30":"90", ...},
 *                                             "sensor_data":{unit_id,sensor_id,sensor_name,
 *                                                            last_seen,sensor_type,sensor_value}}}
 *
 *   status -> va->status and error -> va->log are common (vortex_dev.c / vortex_log.c).
 *
 * All functions run with the device mutex held (vortex_dev takes it).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "device_fn/vortex_va.h"
#include "device_fn/vortex_dev.h"



/*===============================================================
 *                  FROM THE VALVE
 *==============================================================*/

/**
 * @brief state_data -> va->state
 */
void va_save_state(Vortex_VA *va, const cJSON *root)
{
    VA_StateData *s = &va->state;

    dev_json_string(root, "timestamp", s->timestamp, sizeof(s->timestamp));

    const cJSON *controller = cJSON_GetObjectItem(root, "get_controller");
    dev_json_bool(controller, "schedule", &s->schedule_control);
    dev_json_bool(controller, "sensor",   &s->sensor_control);

    const cJSON *valve = cJSON_GetObjectItem(root, "get_valvedata");
    dev_json_int (valve, "angle",    &s->angle);
    dev_json_bool(valve, "is_open",  &s->is_open);
    dev_json_bool(valve, "is_close", &s->is_close);

    const cJSON *limit = cJSON_GetObjectItem(root, "get_limitdata");
    dev_json_bool(limit, "is_open_limit",  &s->open_limit_available);
    dev_json_bool(limit, "open_limit",     &s->open_limit_click);
    dev_json_bool(limit, "is_close_limit", &s->close_limit_available);
    dev_json_bool(limit, "close_limit",    &s->close_limit_click);
}



/*===============================================================
 *                  FROM THE SERVER: cmd_data
 *==============================================================*/

/**
 * @brief cmd_data -> va->cmd
 */
void va_save_cmd(Vortex_VA *va, const cJSON *root)
{
    VA_CmdData *c = &va->cmd;

    dev_json_string(root, "timestamp", c->timestamp, sizeof(c->timestamp));

    const cJSON *controller = cJSON_GetObjectItem(root, "set_controller");
    dev_json_bool(controller, "schedule", &c->schedule_control);
    dev_json_bool(controller, "sensor",   &c->sensor_control);

    const cJSON *valve = cJSON_GetObjectItem(root, "valve_data");
    dev_json_string(valve, "name",      c->name, sizeof(c->name));
    dev_json_bool  (valve, "set_angle", &c->set_angle);
    dev_json_int   (valve, "angle",     &c->angle);

    const cJSON *ota = cJSON_GetObjectItem(root, "ota_update");
    dev_json_string(ota, "version", c->ota_version, sizeof(c->ota_version));
    dev_json_string(ota, "url",     c->ota_url,     sizeof(c->ota_url));
}



/*===============================================================
 *                  FROM THE SERVER: control_data
 *==============================================================*/

/**
 * @brief {"day":"Monday", "08:00-08:20":"90"} -> day, open 08:00, close 08:20, angle 90
 *
 * @return false if the entry has no "HH:MM-HH:MM" key
 */
static bool va_parse_schedule_entry(const cJSON *entry, ScheduleInfo *out)
{
    const cJSON *item = NULL;

    memset(out, 0, sizeof(*out));
    dev_json_string(entry, "day", out->day, sizeof(out->day));

    cJSON_ArrayForEach(item, entry) {
        const char *dash = strchr(item->string, '-');
        if (!cJSON_IsString(item) || dash == NULL) continue;

        size_t open_len = (size_t)(dash - item->string);
        if (open_len >= sizeof(out->open)) open_len = sizeof(out->open) - 1;
        memcpy(out->open, item->string, open_len);
        out->open[open_len] = '\0';

        strlcpy(out->close, dash + 1, sizeof(out->close));
        out->angle = atoi(item->valuestring);
        return true;
    }
    return false;
}

/**
 * @brief schedule.schedule_info -> c->schedule_info (whole list replaced)
 */
static void va_parse_schedule(const cJSON *root, VA_ControlData *c)
{
    const cJSON *schedule = cJSON_GetObjectItem(root, "schedule");
    const cJSON *list     = cJSON_GetObjectItem(schedule, "schedule_info");
    const cJSON *entry    = NULL;

    c->schedule_count = 0;
    cJSON_ArrayForEach(entry, list) {
        if (c->schedule_count >= ARRAY_LEN(c->schedule_info)) break;
        if (va_parse_schedule_entry(entry, &c->schedule_info[c->schedule_count])) {
            c->schedule_count++;
        }
    }
}

/**
 * @brief sensor.sensor_rule {"0-30":"90"} -> low 0, high 30, angle 90 (whole list replaced)
 */
static void va_parse_rules(const cJSON *sensor, VA_ControlData *c)
{
    const cJSON *rules = cJSON_GetObjectItem(sensor, "sensor_rule");
    const cJSON *item  = NULL;

    c->sensor_rule_count = 0;
    cJSON_ArrayForEach(item, rules) {
        if (c->sensor_rule_count >= ARRAY_LEN(c->sensor_rules)) break;

        SensorRule *rule = &c->sensor_rules[c->sensor_rule_count];
        char *end = NULL;

        rule->low = (int)strtol(item->string, &end, 10);         // also "-10-5"
        if (end == item->string || *end != '-') continue;
        rule->high  = (int)strtol(end + 1, NULL, 10);
        rule->angle = cJSON_IsString(item) ? atoi(item->valuestring)
                    : cJSON_IsNumber(item) ? item->valueint : 0;

        c->sensor_rule_count++;
    }
}

/**
 * @brief sensor.sensor_data -> c->sensor_data ({} = no sensor linked)
 */
static void va_parse_sensor_data(const cJSON *sensor, VA_ControlData *c)
{
    const cJSON *data = cJSON_GetObjectItem(sensor, "sensor_data");
    SensorData  *out  = &c->sensor_data;

    memset(out, 0, sizeof(*out));

    dev_json_string(data, "unit_id",      out->unit_id,     sizeof(out->unit_id));
    dev_json_string(data, "sensor_id",    out->sensor_id,   sizeof(out->sensor_id));
    dev_json_string(data, "sensor_name",  out->sensor_name, sizeof(out->sensor_name));
    dev_json_string(data, "last_seen",    out->last_seen,   sizeof(out->last_seen));
    dev_json_string(data, "sensor_type",  out->sensor_type, sizeof(out->sensor_type));
    dev_json_float (data, "sensor_value", &out->sensor_value);
}

/**
 * @brief control_data -> va->control (whole schedule / rules / linked sensor replaced)
 */
void va_save_control(Vortex_VA *va, const cJSON *root)
{
    VA_ControlData *c = &va->control;
    const cJSON *sensor = cJSON_GetObjectItem(root, "sensor");

    dev_json_string(root, "timestamp", c->timestamp, sizeof(c->timestamp));

    va_parse_schedule(root, c);
    va_parse_rules(sensor, c);
    va_parse_sensor_data(sensor, c);
}



/*===============================================================
 *                  STATUS LINE
 *==============================================================*/

void va_describe(const Vortex_VA *va, char *out, size_t out_size)
{
    const VA_StateData   *s = &va->state;
    const VA_ControlData *c = &va->control;
    const char *mode = s->sensor_control ? "sensor" : s->schedule_control ? "schedule" : "manual";

    snprintf(out, out_size, "angle %d%s, %s, %d schedule(s), %d rule(s)%s%s",
             s->angle, s->is_open ? " (open)" : s->is_close ? " (closed)" : "",
             mode, c->schedule_count, c->sensor_rule_count,
             c->sensor_data.sensor_id[0] ? ", sensor " : "", c->sensor_data.sensor_id);
}
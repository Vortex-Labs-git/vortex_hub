/**
 * @file vortex_sp.c
 * @brief Smart plug topics -> plug variables (Vortex_SP)
 *
 * Every message has one block per socket: "base_A" and "base_B".
 *
 *   state_data    -> sp->state     {"base_X":{"get_controller":{schedule,sensor},
 *                                             "get_data":{name,state}, "get_current"}}
 *   cmd_data      -> sp->cmd       {"base_X":{"set_controller":{schedule,sensor}, "set_data":{name,state}},
 *                                   "ota_update":{version,url}}
 *   control_data  -> sp->control   {"base_X":{"schedule":{"schedule_info":[{"day":"Monday",
 *                                                         "08:00:00":"08:20:00","step":"20:0"}, ...]},
 *                                             "sensor":{"sensor_rule":{"0-30":"1", ...},
 *                                                       "sensor_data":{unit_id,sensor_id,sensor_name,
 *                                                                      last_seen,sensor_type,sensor_value}}}}
 *
 *   status -> sp->status and error -> sp->log are common (vortex_dev.c / vortex_log.c).
 *
 * All functions run with the device mutex held (vortex_dev takes it).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "device_fn/vortex_sp.h"
#include "device_fn/vortex_dev.h"


static const char *BASE_KEY[SP_BASES] = { "base_A", "base_B" };



/*===============================================================
 *                  SOCKET HELPERS (b = 0 -> base_A, 1 -> base_B)
 *==============================================================*/

static GetData_Plug *state_base(SP_StateData *s, int b)
{
    return (b == 0) ? &s->base_A : &s->base_B;
}

static SetData_Plug *cmd_base(SP_CmdData *c, int b)
{
    return (b == 0) ? &c->base_A : &c->base_B;
}

static ControlData_Plug *control_base(SP_ControlData *c, int b)
{
    return (b == 0) ? &c->base_A : &c->base_B;
}



/*===============================================================
 *                  FROM THE PLUG
 *==============================================================*/

/**
 * @brief state_data -> sp->state
 */
void sp_save_state(Vortex_SP *sp, const cJSON *root)
{
    dev_json_string(root, "timestamp", sp->state.timestamp, sizeof(sp->state.timestamp));

    for (int b = 0; b < SP_BASES; b++) {
        const cJSON *base = cJSON_GetObjectItem(root, BASE_KEY[b]);
        if (!cJSON_IsObject(base)) continue;

        GetData_Plug *s = state_base(&sp->state, b);

        const cJSON *controller = cJSON_GetObjectItem(base, "get_controller");
        dev_json_bool(controller, "schedule", &s->schedule_control);
        dev_json_bool(controller, "sensor",   &s->sensor_control);

        const cJSON *data = cJSON_GetObjectItem(base, "get_data");
        dev_json_string(data, "name",  s->name, sizeof(s->name));
        dev_json_bool  (data, "state", &s->state);

        dev_json_float(base, "get_current", &s->current);
    }
}



/*===============================================================
 *                  FROM THE SERVER: cmd_data
 *==============================================================*/

/**
 * @brief cmd_data -> sp->cmd
 */
void sp_save_cmd(Vortex_SP *sp, const cJSON *root)
{
    dev_json_string(root, "timestamp", sp->cmd.timestamp, sizeof(sp->cmd.timestamp));

    for (int b = 0; b < SP_BASES; b++) {
        const cJSON *base = cJSON_GetObjectItem(root, BASE_KEY[b]);
        if (!cJSON_IsObject(base)) continue;

        SetData_Plug *c = cmd_base(&sp->cmd, b);

        const cJSON *controller = cJSON_GetObjectItem(base, "set_controller");
        dev_json_bool(controller, "schedule", &c->schedule_control);
        dev_json_bool(controller, "sensor",   &c->sensor_control);

        const cJSON *data = cJSON_GetObjectItem(base, "set_data");
        dev_json_string(data, "name",  c->name, sizeof(c->name));
        dev_json_bool  (data, "state", &c->state);
    }

    const cJSON *ota = cJSON_GetObjectItem(root, "ota_update");
    dev_json_string(ota, "version", sp->cmd.ota_version, sizeof(sp->cmd.ota_version));
    dev_json_string(ota, "url",     sp->cmd.ota_url,     sizeof(sp->cmd.ota_url));
}



/*===============================================================
 *                  FROM THE SERVER: control_data
 *==============================================================*/

/**
 * @brief {"day":"Monday", "08:00:00":"08:20:00", "step":"20:0"} -> day, on, off, step
 *
 * @return false if the entry has no time key
 */
static bool sp_parse_schedule_entry(const cJSON *entry, ScheduleInfo_Plug *out)
{
    const cJSON *item = NULL;

    memset(out, 0, sizeof(*out));
    dev_json_string(entry, "day",  out->day,  sizeof(out->day));
    dev_json_string(entry, "step", out->step, sizeof(out->step));

    cJSON_ArrayForEach(item, entry) {
        if (!cJSON_IsString(item) || strcmp(item->string, "day") == 0 || strcmp(item->string, "step") == 0) {
            continue;
        }
        strlcpy(out->on,  item->string,      sizeof(out->on));        // key   = ON time
        strlcpy(out->off, item->valuestring, sizeof(out->off));       // value = OFF time
        return true;
    }
    return false;
}

/**
 * @brief schedule.schedule_info -> c->schedule_info (whole list replaced)
 */
static void sp_parse_schedule(const cJSON *base, ControlData_Plug *c)
{
    const cJSON *schedule = cJSON_GetObjectItem(base, "schedule");
    const cJSON *list     = cJSON_GetObjectItem(schedule, "schedule_info");
    const cJSON *entry    = NULL;

    c->schedule_count = 0;
    cJSON_ArrayForEach(entry, list) {
        if (c->schedule_count >= ARRAY_LEN(c->schedule_info)) break;
        if (sp_parse_schedule_entry(entry, &c->schedule_info[c->schedule_count])) {
            c->schedule_count++;
        }
    }
}

/**
 * @brief sensor.sensor_rule {"0-30":"1"} -> low 0, high 30, angle 1 (1 = ON, 0 = OFF)
 */
static void sp_parse_rules(const cJSON *sensor, ControlData_Plug *c)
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
static void sp_parse_sensor_data(const cJSON *sensor, ControlData_Plug *c)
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
 * @brief control_data -> sp->control (per socket: schedule / rules / linked sensor replaced)
 */
void sp_save_control(Vortex_SP *sp, const cJSON *root)
{
    dev_json_string(root, "timestamp", sp->control.timestamp, sizeof(sp->control.timestamp));

    for (int b = 0; b < SP_BASES; b++) {
        const cJSON *base = cJSON_GetObjectItem(root, BASE_KEY[b]);
        if (!cJSON_IsObject(base)) continue;

        ControlData_Plug *c = control_base(&sp->control, b);
        const cJSON *sensor = cJSON_GetObjectItem(base, "sensor");

        strlcpy(c->timestamp, sp->control.timestamp, sizeof(c->timestamp));

        sp_parse_schedule(base, c);
        sp_parse_rules(sensor, c);
        sp_parse_sensor_data(sensor, c);
    }
}



/*===============================================================
 *                  STATUS LINE
 *==============================================================*/

void sp_describe(const Vortex_SP *sp, char *out, size_t out_size)
{
    const SP_StateData *s = &sp->state;

    snprintf(out, out_size, "A %s %.0fmA, B %s %.0fmA",
             s->base_A.state ? "ON" : "OFF", s->base_A.current,
             s->base_B.state ? "ON" : "OFF", s->base_B.current);
}
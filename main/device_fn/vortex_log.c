/**
 * @file vortex_log.c
 * @brief Device log (topic .../error) -> Vortex_DevLogs (last log of the device)
 *
 * New firmware (same as the server's device_log.py):
 *   {"event":"<device>_log", "level":"error|warn|info", "msg":"...", "timestamp":"..."}
 *
 * Old firmware, current error state every 5 s:
 *   valve / plug   {"error":"..."}                               ("" = no error)
 *   sensor unit    {"error":[{"sensor_id":"S02","error":"..."}]}  -> "S02: ...; S04: ..."
 */

#include <stdio.h>
#include <string.h>

#include "device_fn/vortex_log.h"
#include "device_fn/vortex_dev.h"



/*===============================================================
 *                  SAVE
 *==============================================================*/

void dev_log_save(Vortex_DevLogs *log, const cJSON *root)
{
    dev_json_string(root, "timestamp", log->timestamp, sizeof(log->timestamp));

    const cJSON *msg = cJSON_GetObjectItem(root, "msg");

    if (!cJSON_IsString(msg)) {
        /* Old firmware: {"error":"..."} ("" = no error), no "msg" / "level" */
        dev_json_string(root, "error", log->msg, sizeof(log->msg));
        strlcpy(log->level, log->msg[0] ? "error" : "", sizeof(log->level));
        return;
    }

    strlcpy(log->msg, msg->valuestring, sizeof(log->msg));
    strlcpy(log->level, "info", sizeof(log->level));
    dev_json_string(root, "level", log->level, sizeof(log->level));
}
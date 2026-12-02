#ifndef VORTEX_LOG_H
#define VORTEX_LOG_H

#include "cJSON.h"
#include "global_fn/global_var.h"


/* .../error message -> Vortex_DevLogs */
void dev_log_save(Vortex_DevLogs *log, const cJSON *root);

#endif // VORTEX_LOG_H
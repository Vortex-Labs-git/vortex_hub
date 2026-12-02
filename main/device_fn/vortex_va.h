#ifndef VORTEX_VA_H
#define VORTEX_VA_H

#include <stddef.h>

#include "cJSON.h"
#include "global_fn/global_var.h"

#define ARRAY_LEN(a)    ((int)(sizeof(a) / sizeof((a)[0])))     // entries in a fixed array

/* One function per topic. Called by vortex_dev with the device mutex held */
void va_save_state(Vortex_VA *va, const cJSON *root);       // state_data   -> va->state
void va_save_cmd(Vortex_VA *va, const cJSON *root);         // cmd_data     -> va->cmd
void va_save_control(Vortex_VA *va, const cJSON *root);     // control_data -> va->control

void va_describe(const Vortex_VA *va, char *out, size_t out_size);

#endif // VORTEX_VA_H
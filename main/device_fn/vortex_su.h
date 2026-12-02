#ifndef VORTEX_SU_H
#define VORTEX_SU_H

#include <stddef.h>

#include "cJSON.h"
#include "global_fn/global_var.h"

/* One function per topic. Called by vortex_dev with the device mutex held */
void su_save_state(Vortex_SU *su, const cJSON *root);       // state_data -> su->state
void su_save_cmd(Vortex_SU *su, const cJSON *root);         // cmd_data   -> su->cmd

void su_describe(const Vortex_SU *su, char *out, size_t out_size);

#endif // VORTEX_SU_H
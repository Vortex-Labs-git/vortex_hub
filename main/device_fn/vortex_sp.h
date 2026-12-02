#ifndef VORTEX_SP_H
#define VORTEX_SP_H

#include <stddef.h>

#include "cJSON.h"
#include "global_fn/global_var.h"

/* One function per topic. Called by vortex_dev with the device mutex held */
void sp_save_state(Vortex_SP *sp, const cJSON *root);       // state_data   -> sp->state
void sp_save_cmd(Vortex_SP *sp, const cJSON *root);         // cmd_data     -> sp->cmd
void sp_save_control(Vortex_SP *sp, const cJSON *root);     // control_data -> sp->control

void sp_describe(const Vortex_SP *sp, char *out, size_t out_size);

#endif // VORTEX_SP_H
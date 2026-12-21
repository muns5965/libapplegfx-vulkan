/* libapplegfx-vulkan — compute 0x20 operand interpretation switch (LAGFX_DROP_TASK_OPERAND). See drop_task_operand.h. SPDX-License-Identifier: MIT */
#include "drop_task_operand.h"
#include "../common/log.h"
#include <stdlib.h>
#include <string.h>

lagfx_drop_operand_mode_t lagfx_drop_operand_mode_parse(const char *value, bool *unknown) {
    if (unknown) *unknown = false;
    if (!value || !*value || !strcmp(value, "slot_shr1")) return LAGFX_DROP_OPERAND_SLOT_SHR1;
    if (!strcmp(value, "task")) return LAGFX_DROP_OPERAND_TASK;
    if (unknown) *unknown = true;
    return LAGFX_DROP_OPERAND_SLOT_SHR1;
}

lagfx_drop_operand_mode_t lagfx_drop_operand_mode(lagfx_protocol_t *p) {
    if (p && p->drop_operand_mode) return (lagfx_drop_operand_mode_t)p->drop_operand_mode;
    const char *e = getenv("LAGFX_DROP_TASK_OPERAND");
    bool unknown = false;
    lagfx_drop_operand_mode_t m = lagfx_drop_operand_mode_parse(e, &unknown);
    if (unknown) LAGFX_WARN("LAGFX_DROP_TASK_OPERAND=\"%s\" is not slot_shr1|task: using the default slot_shr1", e);
    if (p) {
        p->drop_operand_mode = (uint8_t)m;
        if (m == LAGFX_DROP_OPERAND_TASK) LAGFX_LOG("compute 0x20 drop-task-cache operand interpretation: operand=%s (LAGFX_DROP_TASK_OPERAND, experiment)", lagfx_drop_operand_mode_name(m));
        else LAGFX_LOG("compute 0x20 drop-task-cache operand interpretation: operand=%s", lagfx_drop_operand_mode_name(m));
    }
    return m;
}

lagfx_drop_operand_mode_t lagfx_drop_operand_mode_peek(const lagfx_protocol_t *p) {
    if (p && p->drop_operand_mode) return (lagfx_drop_operand_mode_t)p->drop_operand_mode;
    return lagfx_drop_operand_mode_parse(getenv("LAGFX_DROP_TASK_OPERAND"), NULL);
}

const char *lagfx_drop_operand_mode_name(lagfx_drop_operand_mode_t m) { return m == LAGFX_DROP_OPERAND_TASK ? "task" : "slot_shr1"; }

uint32_t lagfx_drop_task_from_operand_mode(lagfx_drop_operand_mode_t m, uint32_t operand) { return m == LAGFX_DROP_OPERAND_TASK ? operand : operand >> 1; }

uint32_t lagfx_drop_task_from_operand(lagfx_protocol_t *p, uint32_t operand) { return lagfx_drop_task_from_operand_mode(lagfx_drop_operand_mode(p), operand); }

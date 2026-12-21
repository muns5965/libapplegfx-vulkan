/*
 * libapplegfx-vulkan — compute 0x20 (drop-task-cache) operand interpretation, A/B experiment switch.
 *
 * LAGFX_DROP_TASK_OPERAND (read once per protocol state, stored in lagfx_protocol_t.drop_operand_mode):
 *   unset / "slot_shr1"  (default, unchanged behaviour)  task = operand >> 1   (the operand is a slot index, like CmdDefineHostTask 0x38)
 *   "task"                                                task = operand       (the operand is the task id itself)
 *   anything else: treated as the default, one library-log warning.
 * Only 0x20 is affected. 0x38 (slot >> 1), 0x25, 0x44 and exec are NOT. EXACTLY ONE task is the target in either mode.
 * Every consumer of the 0x20 task (the handler, the g7-cmdfull / g7-task-drop / cleanup-burst diagnostics) goes through lagfx_drop_task_from_operand() so the log
 * always names the task that was really dropped.
 * SPDX-License-Identifier: MIT
 */
#ifndef LAGFX_PROTOCOL_DROP_TASK_OPERAND_H
#define LAGFX_PROTOCOL_DROP_TASK_OPERAND_H

#include "state.h"

typedef enum {
    LAGFX_DROP_OPERAND_UNSET = 0,       /* only inside lagfx_protocol_t before the first use */
    LAGFX_DROP_OPERAND_SLOT_SHR1 = 1,   /* default */
    LAGFX_DROP_OPERAND_TASK = 2
} lagfx_drop_operand_mode_t;

/* Parses a LAGFX_DROP_TASK_OPERAND value (NULL / "" / "slot_shr1" -> default, "task" -> TASK). *unknown = true for any other value (the default is returned). Pure, no logging. */
lagfx_drop_operand_mode_t lagfx_drop_operand_mode_parse(const char *value, bool *unknown);
/* The mode of this protocol state: reads the environment on first use and stores it (one warning for an unknown value). NULL p: the environment value without storing. */
lagfx_drop_operand_mode_t lagfx_drop_operand_mode(lagfx_protocol_t *p);
/* The same mode without storing or logging anything (diagnostics that run before the handler: the stored value when there is one, else the environment value). */
lagfx_drop_operand_mode_t lagfx_drop_operand_mode_peek(const lagfx_protocol_t *p);
const char *lagfx_drop_operand_mode_name(lagfx_drop_operand_mode_t m);   /* "slot_shr1" | "task" */
/* The task id a 0x20 operand names in the given mode. */
uint32_t lagfx_drop_task_from_operand_mode(lagfx_drop_operand_mode_t m, uint32_t operand);
/* ... in the mode of p (the single place the 0x20 handler and its diagnostics use). */
uint32_t lagfx_drop_task_from_operand(lagfx_protocol_t *p, uint32_t operand);
/* Task ids are valid below LAGFX_MAX_TASK_ID; the drop of an id outside is still issued (as before) but is reported as out of range. */
static inline bool lagfx_drop_task_in_range(uint32_t task) { return task < LAGFX_MAX_TASK_ID; }

#endif

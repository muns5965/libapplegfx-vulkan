/* Metal colour load action -> Vulkan load op: Clear and Load never change; DontCare becomes LOAD only with the A/B switch. SPDX-License-Identifier: MIT */
#include "protocol/color_load_op.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    assert(lagfx_color_load_op(2, 0) == VK_ATTACHMENT_LOAD_OP_CLEAR && lagfx_color_load_op(2, 1) == VK_ATTACHMENT_LOAD_OP_CLEAR);   /* Clear is never turned into Load */
    assert(lagfx_color_load_op(1, 0) == VK_ATTACHMENT_LOAD_OP_LOAD && lagfx_color_load_op(1, 1) == VK_ATTACHMENT_LOAD_OP_LOAD);
    assert(lagfx_color_load_op(0, 0) == VK_ATTACHMENT_LOAD_OP_DONT_CARE);                     /* default: unchanged behaviour */
    assert(lagfx_color_load_op(0, 1) == VK_ATTACHMENT_LOAD_OP_LOAD);                           /* the switch keeps the contents */
    assert(lagfx_color_load_op(0, 2) == VK_ATTACHMENT_LOAD_OP_CLEAR && lagfx_color_load_op(1, 2) == VK_ATTACHMENT_LOAD_OP_LOAD && lagfx_color_load_op(2, 2) == VK_ATTACHMENT_LOAD_OP_CLEAR);   /* mode 2: only DontCare changes */
    assert(lagfx_color_load_op(7, 0) == VK_ATTACHMENT_LOAD_OP_DONT_CARE);                     /* unknown action: as before */
    unsetenv("LAGFX_COLOR_DONTCARE_LOAD"); assert(!lagfx_color_dontcare_mode());
    setenv("LAGFX_COLOR_DONTCARE_LOAD", "1", 1); assert(lagfx_color_dontcare_mode() == 1); setenv("LAGFX_COLOR_DONTCARE_LOAD", "2", 1); assert(lagfx_color_dontcare_mode() == 2); setenv("LAGFX_COLOR_DONTCARE_LOAD", "3", 1); assert(lagfx_color_dontcare_mode() == 0);
    setenv("LAGFX_COLOR_DONTCARE_LOAD", "11", 1); assert(!lagfx_color_dontcare_mode());
    puts("PASS: colour load op mapping"); return 0;
}

/* Metal colour load action -> Vulkan load op: Clear and Load never change; DontCare becomes LOAD only with the A/B switch. SPDX-License-Identifier: MIT */
#include "protocol/color_load_op.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    assert(lagfx_color_load_op(2, false) == VK_ATTACHMENT_LOAD_OP_CLEAR && lagfx_color_load_op(2, true) == VK_ATTACHMENT_LOAD_OP_CLEAR);   /* Clear is never turned into Load */
    assert(lagfx_color_load_op(1, false) == VK_ATTACHMENT_LOAD_OP_LOAD && lagfx_color_load_op(1, true) == VK_ATTACHMENT_LOAD_OP_LOAD);
    assert(lagfx_color_load_op(0, false) == VK_ATTACHMENT_LOAD_OP_DONT_CARE);                     /* default: unchanged behaviour */
    assert(lagfx_color_load_op(0, true) == VK_ATTACHMENT_LOAD_OP_LOAD);                           /* the switch keeps the contents */
    assert(lagfx_color_load_op(7, false) == VK_ATTACHMENT_LOAD_OP_DONT_CARE);                     /* unknown action: as before */
    unsetenv("LAGFX_COLOR_DONTCARE_LOAD"); assert(!lagfx_color_dontcare_load_enabled());
    setenv("LAGFX_COLOR_DONTCARE_LOAD", "1", 1); assert(lagfx_color_dontcare_load_enabled());
    setenv("LAGFX_COLOR_DONTCARE_LOAD", "11", 1); assert(!lagfx_color_dontcare_load_enabled());
    puts("PASS: colour load op mapping"); return 0;
}

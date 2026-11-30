/* Layout of the current public header: the part that existed in the original must print identically (see layout_old.c). Also pins the new ext struct. */
#include "libapplegfx-vulkan.h"
_Static_assert(sizeof(lagfx_device_ext_t) == 64, "ext v1 size");
_Static_assert(offsetof(lagfx_device_ext_t, struct_size) == 0, "ext struct_size");
_Static_assert(offsetof(lagfx_device_ext_t, ring_page_shift) == 4, "ext ring_page_shift");
_Static_assert(offsetof(lagfx_device_ext_t, protocol_mode) == 8, "ext protocol_mode");
_Static_assert(offsetof(lagfx_device_ext_t, flags) == 12, "ext flags");
_Static_assert(offsetof(lagfx_device_ext_t, display_command) == 16, "ext display_command");
_Static_assert(offsetof(lagfx_device_ext_t, get_surface_desc) == 24, "ext get_surface_desc");
_Static_assert(offsetof(lagfx_device_ext_t, reserved_ext) == 32, "ext reserved_ext");
_Static_assert(LAGFX_DEVICE_EXT_V1_MIN_SIZE == offsetof(lagfx_device_ext_t, flags), "ext min size");
_Static_assert(offsetof(lagfx_device_descriptor_t, reserved) == offsetof(lagfx_device_descriptor_t, ext) + sizeof(void *), "ext is the old reserved[0] slot, reserved[2] follows");
#define RESERVED0 ext   /* the old reserved[0] slot */
#include "layout_dump.inc"

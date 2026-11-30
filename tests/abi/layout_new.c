/* Layout of the current public header: the part that existed in the original must print identically (see layout_old.c). Also pins the new ext struct. */
#include "libapplegfx-vulkan.h"
_Static_assert(sizeof(lagfx_device_ext_t) == 72, "ext v1 size (LP64)");
_Static_assert(offsetof(lagfx_device_ext_t, struct_size) == 0, "ext struct_size");
_Static_assert(offsetof(lagfx_device_ext_t, magic) == 4, "ext magic");
_Static_assert(offsetof(lagfx_device_ext_t, ring_page_shift) == 8, "ext ring_page_shift");
_Static_assert(offsetof(lagfx_device_ext_t, protocol_mode) == 12, "ext protocol_mode");
_Static_assert(offsetof(lagfx_device_ext_t, flags) == 16, "ext flags");
_Static_assert(offsetof(lagfx_device_ext_t, display_command) == 24, "ext display_command");
_Static_assert(offsetof(lagfx_device_ext_t, get_surface_desc) == 32, "ext get_surface_desc");
_Static_assert(offsetof(lagfx_device_ext_t, reserved_ext) == 40, "ext reserved_ext");
_Static_assert(LAGFX_DEVICE_EXT_V1_MIN_SIZE == offsetof(lagfx_device_ext_t, flags), "ext min size");
_Static_assert(sizeof(((lagfx_device_descriptor_t *)0)->reserved) == 3 * sizeof(void *), "reserved[3] as in the original header");
#define RESERVED0 reserved   /* the original reserved[3] array */
#include "layout_dump.inc"

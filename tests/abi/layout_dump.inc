/* Included after exactly one of the two headers (the vendored upstream copy or the current one). Prints sizeof/offsetof of every struct that exists in the
 * ORIGINAL public header plus the enum values; the two outputs must be byte-identical. */
#include <stdio.h>
#define S(T) printf("sizeof(%s)=%zu alignof=%zu\n", #T, sizeof(T), _Alignof(T))
#define O(T, F) printf("offsetof(%s,%s)=%zu\n", #T, #F, offsetof(T, F))
#define E(V) printf("%s=%d\n", #V, (int)(V))
int main(void) {
    S(lagfx_physical_range_t); O(lagfx_physical_range_t, guest_physical_address); O(lagfx_physical_range_t, length);
    S(lagfx_shell_callbacks_t);
    O(lagfx_shell_callbacks_t, opaque); O(lagfx_shell_callbacks_t, create_task); O(lagfx_shell_callbacks_t, destroy_task);
    O(lagfx_shell_callbacks_t, map_memory); O(lagfx_shell_callbacks_t, unmap_memory); O(lagfx_shell_callbacks_t, read_memory);
    O(lagfx_shell_callbacks_t, write_memory); O(lagfx_shell_callbacks_t, raise_interrupt);
    S(lagfx_display_mode_t); O(lagfx_display_mode_t, width_px); O(lagfx_display_mode_t, height_px); O(lagfx_display_mode_t, refresh_rate_hz);
    S(lagfx_coord_t); O(lagfx_coord_t, x); O(lagfx_coord_t, y);
    S(lagfx_display_callbacks_t); O(lagfx_display_callbacks_t, opaque); O(lagfx_display_callbacks_t, frame_ready);
    O(lagfx_display_callbacks_t, mode_changed); O(lagfx_display_callbacks_t, cursor_glyph); O(lagfx_display_callbacks_t, cursor_moved); O(lagfx_display_callbacks_t, cursor_show);
    S(lagfx_display_descriptor_t); O(lagfx_display_descriptor_t, name); O(lagfx_display_descriptor_t, size_mm_width);
    O(lagfx_display_descriptor_t, size_mm_height); O(lagfx_display_descriptor_t, modes); O(lagfx_display_descriptor_t, mode_count);
    O(lagfx_display_descriptor_t, callbacks);
    S(lagfx_device_descriptor_t);
    O(lagfx_device_descriptor_t, shell); O(lagfx_device_descriptor_t, mmio_region_size); O(lagfx_device_descriptor_t, shell_vulkan_instance);
    O(lagfx_device_descriptor_t, thread_count); O(lagfx_device_descriptor_t, RESERVED0); printf("end_of_struct_reserved_slots=%zu\n", sizeof(lagfx_device_descriptor_t) - offsetof(lagfx_device_descriptor_t, RESERVED0));
    E(LAGFX_OK); E(LAGFX_ERR_INVALID_ARG); E(LAGFX_ERR_OUT_OF_MEMORY); E(LAGFX_ERR_VULKAN_INIT); E(LAGFX_ERR_PROTOCOL); E(LAGFX_ERR_INTERNAL);
    E(LAGFX_ERR_NO_FRAME); E(LAGFX_ERR_BACKEND); E(LAGFX_ERR_NOT_FOUND);
    E(LAGFX_SHADER_BLIT); E(LAGFX_SHADER_CLEAR); E(LAGFX_SHADER_COMPOSITE_OVER); E(LAGFX_SHADER_CURSOR); E(LAGFX_SHADER_COLOR_FILL);
    S(lagfx_status_t); S(lagfx_shader_kind_t);
    return 0;
}

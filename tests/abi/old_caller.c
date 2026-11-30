/* Compiled against the ORIGINAL public header only. Plays an old binary (e.g. mos-qemu's apple-gfx-pci-linux built before the ext existed): memset the
 * descriptor to 0, set the upstream fields, call the library the old way. The test driver (abi-old-caller-unit.c, current headers) inspects the device. */
#include "upstream_v1.h"
#include <stdlib.h>
#include <string.h>

static lagfx_task_t *ct(void *o, uint64_t sz, void **out) { (void)o; (void)sz; *out = NULL; return NULL; }
static void dt(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool mp(void *o, lagfx_task_t *t, uint64_t v, const lagfx_physical_range_t *r, size_t n, bool ro) { (void)o; (void)t; (void)v; (void)r; (void)n; (void)ro; return false; }
static bool um(void *o, lagfx_task_t *t, uint64_t v, uint64_t l) { (void)o; (void)t; (void)v; (void)l; return false; }
static bool rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; (void)g; (void)l; (void)d; return false; }
static bool wr(void *o, uint64_t g, uint64_t l, const void *s) { (void)o; (void)g; (void)l; (void)s; return false; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }

/* Allocate EXACTLY sizeof(old descriptor) on the heap and poison the bytes after nothing: the library must not read past the struct. */
lagfx_device_t *old_caller_new_device(char **err, size_t *sizeof_desc_out) {
    lagfx_device_descriptor_t *d = malloc(sizeof *d);
    memset(d, 0, sizeof *d);
    d->shell.opaque = (void *)0x1234u;
    d->shell.create_task = ct; d->shell.destroy_task = dt; d->shell.map_memory = mp; d->shell.unmap_memory = um;
    d->shell.read_memory = rd; d->shell.write_memory = wr; d->shell.raise_interrupt = irq;
    d->mmio_region_size = 0; d->thread_count = 2;
    *sizeof_desc_out = sizeof *d;
    lagfx_device_t *dev = lagfx_device_new(d, err);
    free(d);   /* the library must not keep the pointer */
    return dev;
}

/* Every function of the original header resolves against the new library (link-time proof that no exported symbol was dropped or renamed). */
void *const old_caller_symbols[] = {
    (void *)lagfx_task_create, (void *)lagfx_task_destroy, (void *)lagfx_task_map_host_memory, (void *)lagfx_task_unmap, (void *)lagfx_task_get_base_ptr,
    (void *)lagfx_device_new, (void *)lagfx_device_free, (void *)lagfx_device_reset, (void *)lagfx_mmio_read, (void *)lagfx_mmio_write,
    (void *)lagfx_display_new, (void *)lagfx_display_free, (void *)lagfx_display_cursor_position, (void *)lagfx_display_read_frame,
    (void *)lagfx_timer_tick_vblank, (void *)lagfx_device_register_shader_catalog,
    (void *)lagfx_version_major, (void *)lagfx_version_minor, (void *)lagfx_version_patch, (void *)lagfx_build_info,
};
const unsigned old_caller_nsymbols = sizeof old_caller_symbols / sizeof old_caller_symbols[0];

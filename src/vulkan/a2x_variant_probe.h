/* SPDX-License-Identifier: MIT */
/* libapplegfx-vulkan — A2Xghfc variant compile probe: internal hook (see a2x_variant_probe.c). */
#ifndef LIBAPPLEGFX_VULKAN_A2X_VARIANT_PROBE_H
#define LIBAPPLEGFX_VULKAN_A2X_VARIANT_PROBE_H
/* Called once at the end of lagfx_vk_init(). Returns at once (one getenv) unless LAGFX_A2X_VARIANT_PROBE=1|only. */
void lagfx_a2x_probe_hook(void);
/* Test seam: called with the row id right before the driver call (after the START marker), in the process that makes the call. A test installs a fake builder that hangs or crashes for chosen rows. NULL = production. */
extern void (*lagfx_a2x_probe_test_before_build)(const char *row_id);
#endif

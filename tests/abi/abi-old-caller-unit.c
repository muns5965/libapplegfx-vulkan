/* ABI compatibility of lagfx_device_new for callers built against the ORIGINAL header (old_caller.c) and for the versioned ext (current header).
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "device.h"
#include "protocol/state.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern lagfx_device_t *old_caller_new_device(char **err, size_t *sizeof_desc_out);
extern void *const old_caller_symbols[];
extern const unsigned old_caller_nsymbols;

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } else printf("ok: %s\n", m); } while (0)

static bool rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; (void)g; (void)l; (void)d; return false; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static void dcmd(void *o, uint32_t c, const uint8_t *cmd, uint32_t l) { (void)o; (void)c; (void)cmd; (void)l; }
static bool gsd(void *o, uint32_t m, uint8_t *out, size_t cap, size_t *n) { (void)o; (void)m; (void)out; (void)cap; (void)n; return false; }

static lagfx_device_descriptor_t base(void) {
    lagfx_device_descriptor_t d; memset(&d, 0, sizeof d);
    d.shell.read_memory = rd; d.shell.raise_interrupt = irq; d.thread_count = 2;
    return d;
}
static int expect_fail(const lagfx_device_ext_t *e, const char *what) {
    lagfx_device_descriptor_t d = base();
    char *err = NULL;
    lagfx_device_t *dev = lagfx_device_new_v2(&d, e, &err);
    int ok = !dev && err && err[0];
    if (dev) lagfx_device_free(dev);
    printf("%s -> %s (%s)\n", what, ok ? "rejected" : "NOT rejected", err ? err : "no message");
    free(err);
    return ok;
}

int main(void) {
    CHECK(old_caller_nsymbols == 20, "old header exports 20 functions, all resolve (link-time)");
    for (unsigned i = 0; i < old_caller_nsymbols; i++) if (!old_caller_symbols[i]) { CHECK(0, "null symbol"); }
    CHECK(lagfx_abi_version() == LAGFX_API_VERSION && LAGFX_API_VERSION == 1u, "lagfx_abi_version()");

    /* (a) old-header caller */
    char *err = NULL; size_t old_sz = 0;
    lagfx_device_t *dev = old_caller_new_device(&err, &old_sz);
    if (!dev) { printf("SKIP: no Vulkan device (%s)\n", err ? err : "?"); free(err); return 77; }
    CHECK(old_sz == sizeof(lagfx_device_descriptor_t), "old descriptor size == new descriptor size");
    lagfx_protocol_t *p = (lagfx_protocol_t *)dev->protocol_state;
    CHECK(p && p->protocol_mode == LAGFX_PROTO_X86, "old caller: protocol x86");
    CHECK(p && lagfx_ring_page_shift(p) == 12u && p->ring_page_shift == 0u, "old caller: default 4 KiB ring shift");
    CHECK(!dev->shell_ext.display_command && !dev->shell_ext.get_surface_desc, "old caller: no ext callbacks");
        CHECK(dev->desc.shell.read_memory != NULL && dev->desc.thread_count == 2u, "old caller: shell / thread_count fields read at the upstream offsets");
    lagfx_device_free(dev);

    /* (c) ext path */
    {
        lagfx_device_ext_t e = LAGFX_DEVICE_EXT_INIT;
        e.protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE; e.ring_page_shift = 14; e.display_command = dcmd; e.get_surface_desc = gsd;
        lagfx_device_descriptor_t d = base();
        lagfx_device_t *a = lagfx_device_new_v2(&d, &e, &err);
        CHECK(a != NULL, "ext arm64 device created");
        if (a) {
            lagfx_protocol_t *q = (lagfx_protocol_t *)a->protocol_state;
            CHECK(q->protocol_mode == LAGFX_PROTO_ARM64_VMAPPLE && lagfx_ring_page_shift(q) == 14u, "ext: arm64 + 16 KiB shift applied");
            CHECK(a->shell_ext.display_command == dcmd && a->shell_ext.get_surface_desc == gsd, "ext: callbacks taken from ext");
            lagfx_device_free(a);
        }
    }
    {   /* a smaller (V1-minimum) ext: the callbacks it does not cover are ignored even if the memory behind holds garbage */
        union { lagfx_device_ext_t e; uint8_t raw[sizeof(lagfx_device_ext_t)]; } u; memset(&u, 0, sizeof u);
        u.e.struct_size = LAGFX_DEVICE_EXT_V1_MIN_SIZE; u.e.magic = LAGFX_EXT_MAGIC; u.e.protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE; u.e.ring_page_shift = 14;
        u.e.display_command = dcmd; u.e.get_surface_desc = gsd;   /* NOT covered by struct_size */
        lagfx_device_descriptor_t d = base();
        lagfx_device_t *a = lagfx_device_new_v2(&d, &u.e, &err);
        CHECK(a && ((lagfx_protocol_t *)a->protocol_state)->protocol_mode == 1u && !a->shell_ext.display_command && !a->shell_ext.get_surface_desc, "short ext: only covered fields read");
        lagfx_device_free(a);
    }
    {   /* a larger (newer) ext struct is accepted, the tail ignored */
        union { lagfx_device_ext_t e; uint8_t raw[sizeof(lagfx_device_ext_t) + 64]; } u; memset(&u, 0xA5, sizeof u);
        memset(&u.e, 0, sizeof u.e); u.e.struct_size = sizeof u; u.e.magic = LAGFX_EXT_MAGIC;
        lagfx_device_descriptor_t d = base();
        lagfx_device_t *a = lagfx_device_new_v2(&d, &u.e, &err);
        CHECK(a && ((lagfx_protocol_t *)a->protocol_state)->protocol_mode == 0u, "larger ext accepted");
        lagfx_device_free(a);
    }
    /* explicit rejection */
    {
        lagfx_device_ext_t e; memset(&e, 0, sizeof e);
        CHECK(expect_fail(&e, "all-zero ext (no struct_size, no magic)"), "all-zero ext rejected");
        e.magic = LAGFX_EXT_MAGIC; CHECK(expect_fail(&e, "ext struct_size 0 with magic"), "struct_size 0 rejected");
        e.struct_size = LAGFX_DEVICE_EXT_V1_MIN_SIZE - 4; CHECK(expect_fail(&e, "ext struct_size too small"), "struct_size < minimum rejected");
        e = (lagfx_device_ext_t)LAGFX_DEVICE_EXT_INIT; e.magic ^= 1u; CHECK(expect_fail(&e, "ext with a wrong magic"), "wrong magic rejected");
        e = (lagfx_device_ext_t)LAGFX_DEVICE_EXT_INIT; e.protocol_mode = 7; CHECK(expect_fail(&e, "unknown protocol_mode 7"), "unknown protocol_mode rejected");
        e = (lagfx_device_ext_t)LAGFX_DEVICE_EXT_INIT; e.ring_page_shift = 13; CHECK(expect_fail(&e, "unknown ring_page_shift 13"), "unknown ring_page_shift rejected");
        e = (lagfx_device_ext_t)LAGFX_DEVICE_EXT_INIT; e.flags = 1; CHECK(expect_fail(&e, "ext flags != 0"), "nonzero flags rejected");
    }
    /* reserved[] garbage (an old caller that did not zero the descriptor): lagfx_device_new reads no reserved field, exactly like the original library -> x86 defaults, no crash */
    {
        lagfx_device_descriptor_t d = base();
        d.reserved[0] = (void *)(uintptr_t)0xdeadbeefcafe0000ull; d.reserved[1] = (void *)(uintptr_t)0xa5a5a5a5a5a5a5a5ull; d.reserved[2] = (void *)(uintptr_t)0x1;
        lagfx_device_t *g = lagfx_device_new(&d, &err);
        CHECK(g != NULL, "garbage in reserved[0..2]: lagfx_device_new still succeeds (the fields are not read)");
        if (g) {
            lagfx_protocol_t *q = (lagfx_protocol_t *)g->protocol_state;
            CHECK(q->protocol_mode == LAGFX_PROTO_X86 && lagfx_ring_page_shift(q) == 12u && !g->shell_ext.display_command && !g->shell_ext.get_surface_desc, "garbage reserved: x86 / 4 KiB / no callbacks");
            lagfx_device_free(g);
        }
        lagfx_device_t *n = lagfx_device_new_v2(&(lagfx_device_descriptor_t){ .shell = base().shell, .thread_count = 1 }, NULL, &err);
        CHECK(n != NULL, "lagfx_device_new_v2 with ext == NULL works like lagfx_device_new");
        if (n) lagfx_device_free(n);
    }
    printf("%s\n", fails ? "FAILED" : "PASS");
    return fails ? 1 : 0;
}

/* LAGFX_ARM64_GPU_PROFILE: the CmdGetDeviceInfo2 reply of the ARM64 (VMAPPLE) protocol, through the REAL handler (no Vulkan device: the MSAA host clamp is not involved).
 * Checks: default / unset / unknown leave the reply byte-for-byte identical; each profile changes ONLY key 0x17 and/or 0x18 (to 0); 0x21 and 0x25 never change; the x86 reply never changes;
 * the pure helpers (parse/apply). SPDX-License-Identifier: MIT */
#include "protocol/gpu_profile.h"
#include "protocol/protocol.h"
#include "protocol/state.h"
#include "device.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM_SIZE (2u * 1024u * 1024u)
static uint8_t *g_mem;
static bool rd(void *o, uint64_t gpa, uint64_t n, void *dst) { (void)o; if (gpa + n > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, n); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t n, const void *src) { (void)o; if (gpa + n > MEM_SIZE) return false; memcpy(g_mem + gpa, src, n); return true; }

/* runs the real handler and copies the TLV reply (up to the sentinel, sentinel included) into out; returns the number of pairs */
static size_t reply(uint32_t mode, const char *profile, lagfx_devinfo_pair_t *out, size_t cap) {
    if (profile) setenv("LAGFX_ARM64_GPU_PROFILE", profile, 1); else unsetenv("LAGFX_ARM64_GPU_PROFILE");
    memset(g_mem, 0xab, MEM_SIZE);
    lagfx_device_t *dev = calloc(1, sizeof *dev);
    dev->desc.shell.read_memory = rd; dev->desc.shell.write_memory = wr;
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = dev; p->ring_page_shift = 14; p->protocol_mode = mode;
    const uint32_t resp_pfn = 40, kind = 0x2a, qw = 0x200;
    uint8_t pay[12]; memcpy(pay, &kind, 4); memcpy(pay + 4, &qw, 4); memcpy(pay + 8, &resp_pfn, 4);
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h); h.payload = pay; h.payload_size = sizeof pay;
    assert(lagfx_op_get_device_info_2(p, &h) == LAGFX_HANDLER_OK);
    const uint64_t gpa = lagfx_pfn_to_gpa(p, resp_pfn);
    size_t n = 0;
    for (; n < cap; n++) { memcpy(&out[n], g_mem + gpa + n * 8u, 8); if (out[n].key == 0u) { n++; break; } }
    free(dev); free(p);
    return n;
}
static uint32_t val(const lagfx_devinfo_pair_t *t, size_t n, uint32_t key) { for (size_t i = 0; i < n; i++) if (t[i].key == key) return t[i].value; return 0xdeadbeefu; }

int main(void) {
    g_mem = malloc(MEM_SIZE);
    static lagfx_devinfo_pair_t base[512], t[512];
    const size_t nb = reply(LAGFX_PROTO_ARM64_VMAPPLE, NULL, base, 512);
    assert(nb > 20 && base[nb - 1].key == 0u);
    assert(val(base, nb, 0x17) == 1u && val(base, nb, 0x18) == 1u);   /* the historical ARM64 answer */
    const uint32_t f21 = val(base, nb, 0x21), f25 = val(base, nb, 0x25);
    assert(f21 == 0xfffu && f25 == 0x3f1u);

    /* default, empty and unknown text: byte-for-byte the same reply */
    const char *same[] = { "default", "", "NO_TILE", "no tile", "tile" };
    for (size_t k = 0; k < sizeof same / sizeof same[0]; k++) { size_t n = reply(LAGFX_PROTO_ARM64_VMAPPLE, same[k], t, 512); assert(n == nb && memcmp(t, base, nb * 8u) == 0); }

    /* each profile: only 0x17 / 0x18 differ, to 0 */
    struct { const char *name; uint32_t v17, v18; } cases[] = { { "no_tile", 0, 1 }, { "no_imageblock", 1, 0 }, { "no_tile_imageblock", 0, 0 } };
    for (size_t k = 0; k < 3; k++) {
        size_t n = reply(LAGFX_PROTO_ARM64_VMAPPLE, cases[k].name, t, 512);
        assert(n == nb);
        for (size_t i = 0; i < nb; i++) {
            assert(t[i].key == base[i].key);
            if (t[i].key == 0x17u) assert(t[i].value == cases[k].v17);
            else if (t[i].key == 0x18u) assert(t[i].value == cases[k].v18);
            else assert(t[i].value == base[i].value);
        }
        assert(val(t, n, 0x21) == f21 && val(t, n, 0x25) == f25);
    }

    /* the x86 reply never changes, whatever the variable says */
    static lagfx_devinfo_pair_t x0[512], x1[512];
    const size_t nx0 = reply(LAGFX_PROTO_X86, NULL, x0, 512), nx1 = reply(LAGFX_PROTO_X86, "no_tile_imageblock", x1, 512);
    assert(nx0 == nx1 && memcmp(x0, x1, nx0 * 8u) == 0);

    /* pure helpers */
    bool ok = true;
    assert(lagfx_gpu_profile_parse(NULL, &ok) == LAGFX_GPU_PROFILE_DEFAULT && ok);
    assert(lagfx_gpu_profile_parse("bogus", &ok) == LAGFX_GPU_PROFILE_DEFAULT && !ok);
    assert(lagfx_gpu_profile_parse("no_tile_imageblock", &ok) == LAGFX_GPU_PROFILE_NO_TILE_IMAGEBLOCK && ok);
    lagfx_devinfo_pair_t small[] = { { 0x17, 1 }, { 0x18, 0 }, { 0x00, 0 }, { 0x17, 1 } };   /* nothing after the sentinel is touched; a value already 0 is not counted */
    assert(lagfx_gpu_profile_apply(small, 4, LAGFX_GPU_PROFILE_NO_TILE_IMAGEBLOCK) == 1u && small[0].value == 0u && small[3].value == 1u);
    assert(lagfx_gpu_profile_apply(NULL, 4, LAGFX_GPU_PROFILE_NO_TILE) == 0u);
    free(g_mem);
    puts("arm64-gpu-profile-unit: ALL PASS");
    return 0;
}

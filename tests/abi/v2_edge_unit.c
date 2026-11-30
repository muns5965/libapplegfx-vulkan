/* lagfx_device_new_v2 edge cases not covered by abi-old-caller-unit / abi-ext-path-unit: NULL desc, NULL errp on every rejection, ext shorter than a field
 * that holds garbage (flags beyond struct_size are not read), struct_size huge, ext in a page followed by a PROT_NONE page (nothing past struct_size is read).
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "device.h"
#include "protocol/state.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } else printf("ok: %s\n", m); } while (0)
static bool rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; (void)g; (void)l; (void)d; return false; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_device_descriptor_t base(void) { lagfx_device_descriptor_t d; memset(&d, 0, sizeof d); d.shell.read_memory = rd; d.shell.raise_interrupt = irq; d.thread_count = 1; return d; }

int main(void) {
    char *err = NULL;
    lagfx_device_descriptor_t d = base();
    CHECK(lagfx_device_new_v2(NULL, NULL, &err) == NULL && err && err[0], "v2(NULL desc) -> NULL + message"); free(err); err = NULL;
    CHECK(lagfx_device_new_v2(NULL, NULL, NULL) == NULL, "v2(NULL desc, NULL errp) -> NULL");
    { lagfx_device_ext_t e; memset(&e, 0, sizeof e); CHECK(lagfx_device_new_v2(&d, &e, NULL) == NULL, "v2 rejection with errp == NULL does not crash"); }
    { lagfx_device_ext_t e = LAGFX_DEVICE_EXT_INIT; e.protocol_mode = 9; CHECK(lagfx_device_new_v2(&d, &e, NULL) == NULL, "v2 bad protocol_mode with errp == NULL"); }

    lagfx_device_t *dev = lagfx_device_new_v2(&d, NULL, &err);
    if (!dev) { printf("SKIP: no Vulkan device (%s)\n", err ? err : "?"); free(err); return fails ? 1 : 77; }
    lagfx_device_free(dev);

    /* ext of exactly V1_MIN_SIZE at the end of a page; the next page is PROT_NONE: reading flags / callbacks / reserved_ext would fault */
    long pg = sysconf(_SC_PAGESIZE);
    uint8_t *mem = mmap(NULL, 2 * (size_t)pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    mprotect(mem + pg, (size_t)pg, PROT_NONE);
    lagfx_device_ext_t *e = (lagfx_device_ext_t *)(mem + pg - LAGFX_DEVICE_EXT_V1_MIN_SIZE);
    memset(e, 0, LAGFX_DEVICE_EXT_V1_MIN_SIZE);
    e->struct_size = LAGFX_DEVICE_EXT_V1_MIN_SIZE; e->magic = LAGFX_EXT_MAGIC; e->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE; e->ring_page_shift = 14;
    dev = lagfx_device_new_v2(&d, e, &err);
    CHECK(dev != NULL, "ext of exactly V1_MIN_SIZE at a guard page: nothing past struct_size is read");
    if (dev) { lagfx_protocol_t *p = dev->protocol_state; CHECK(p->protocol_mode == 1u && lagfx_ring_page_shift(p) == 14u, "its fields applied"); lagfx_device_free(dev); }

    /* flags garbage beyond struct_size is ignored; flags inside struct_size must be 0 */
    union { lagfx_device_ext_t e; uint8_t raw[sizeof(lagfx_device_ext_t)]; } u; memset(&u, 0, sizeof u);
    u.e.struct_size = LAGFX_DEVICE_EXT_V1_MIN_SIZE; u.e.magic = LAGFX_EXT_MAGIC; u.e.flags = 0xffffffffu;
    dev = lagfx_device_new_v2(&d, &u.e, &err);
    CHECK(dev != NULL, "flags != 0 beyond struct_size is not read (accepted)"); if (dev) lagfx_device_free(dev);
    u.e.struct_size = (uint32_t)(offsetof(lagfx_device_ext_t, flags) + sizeof u.e.flags);
    dev = lagfx_device_new_v2(&d, &u.e, &err);
    CHECK(dev == NULL, "flags != 0 inside struct_size is rejected"); free(err); err = NULL; if (dev) lagfx_device_free(dev);

    /* huge struct_size from a newer caller: accepted, only known fields read (the real struct is smaller than struct_size claims, so keep the claimed size modest) */
    union { lagfx_device_ext_t e; uint8_t raw[sizeof(lagfx_device_ext_t) + 256]; } big; memset(&big, 0, sizeof big);
    big.e.struct_size = sizeof big; big.e.magic = LAGFX_EXT_MAGIC; big.raw[sizeof(lagfx_device_ext_t) + 8] = 0xee;
    dev = lagfx_device_new_v2(&d, &big.e, &err);
    CHECK(dev != NULL, "longer ext accepted, trailing bytes ignored"); if (dev) lagfx_device_free(dev);

    /* a caller that built a v2 ext but zeroed the descriptor and left shell callbacks NULL */
    lagfx_device_descriptor_t z; memset(&z, 0, sizeof z);
    lagfx_device_ext_t ok = LAGFX_DEVICE_EXT_INIT;
    dev = lagfx_device_new_v2(&z, &ok, &err);
    CHECK(dev != NULL, "v2 with an all-zero descriptor"); if (dev) lagfx_device_free(dev);
    CHECK(lagfx_abi_version() == 1u, "lagfx_abi_version() == 1");
    printf("%s\n", fails ? "FAILED" : "PASS");
    return fails ? 1 : 0;
}

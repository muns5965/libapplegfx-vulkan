/*
 * libapplegfx-vulkan — persistent pipeline cache (LAGFX_PIPELINE_CACHE, src/vulkan/pipeline_cache.c): blob-header identity check, edge cases (lavapipe).
 * tests/pipe-cache-header-lavapipe.c
 *
 * SPDX-License-Identifier: MIT
 *
 * Expected values come from outside the code under test: the Vulkan spec's VkPipelineCacheHeaderVersionOne layout (headerSize, headerVersion = 1, vendorID, deviceID,
 * pipelineCacheUUID[16]) and the device's own VkPhysicalDeviceProperties (vk->phys_props), NOT from a blob this code wrote (tests/pipeline_build_test.c reads the identity back out of the file).
 *   1. what the driver itself writes for this device carries exactly phys_props.vendorID / deviceID / pipelineCacheUUID, headerVersion 1
 *   2. file container (magic / length / FNV-1a, re-implemented here) around a header made from phys_props: accepted (last_load 1)
 *   3. one field wrong at a time: deviceID, vendorID, one UUID byte, headerVersion != 1, headerSize < 32 (bad), headerSize > payload, payload shorter than the header, empty payload:
 *      each is rejected BEFORE the driver sees it (last_load 2, identity reject counter +1) and the file is rewritten with the driver's own blob at release
 *   4. no identity registered: the file is not judged here (the driver's own check stays the only one) -> accepted
 *   5. HOST MEASUREMENT (printed, not asserted as a speed-up): the size of the cache payload after a real pipeline build. lavapipe keeps no compiled code in its cache blob, so a warm
 *      cache cannot shorten a lavapipe build: the compile-time reduction on a real driver (Adreno / Turnip) cannot be measured on this host.
 */
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_cache.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_total, g_fail;
#define CHECK(cond, ...) do { g_total++; if (!(cond)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint64_t fnv(const uint8_t *p, size_t n) { uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull; return h; }
static void p32(uint8_t *b, uint32_t v) { for (int i = 0; i < 4; i++) b[i] = (uint8_t)(v >> (8 * i)); }
static void p64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; i++) b[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t g32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static void write_container(const char *path, const uint8_t *payload, size_t n) {
    uint8_t *f = malloc(24 + n + 1);
    memcpy(f, "LAGFXPC1", 8); p64(f + 8, n); p64(f + 16, fnv(payload, n)); if (n) memcpy(f + 24, payload, n);
    FILE *fp = fopen(path, "wb"); if (fp) { fwrite(f, 1, 24 + n, fp); fclose(fp); }
    free(f);
}
static void header(uint8_t h[32], uint32_t hs, uint32_t hv, uint32_t ven, uint32_t dev, const uint8_t uu[16]) { p32(h, hs), p32(h + 4, hv), p32(h + 8, ven), p32(h + 12, dev); memcpy(h + 16, uu, 16); }
static long fsize(const char *p) { FILE *f = fopen(p, "rb"); if (!f) return -1; fseek(f, 0, SEEK_END); long n = ftell(f); fclose(f); return n; }

int main(void) {
    struct lagfx_vk_state *vk = NULL; lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    char path[] = "/tmp/pipe-cache-hdr-XXXXXX";
    int fd = mkstemp(path); if (fd < 0) return 1; close(fd); unlink(path);
    unsetenv("LAGFX_PIPELINE_CACHE");
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { printf("no usable Vulkan device: skip\n"); return 77; }
    VkDevice dev = vk->device;
    const uint32_t ven = vk->phys_props.vendorID, did = vk->phys_props.deviceID; const uint8_t *uu = vk->phys_props.pipelineCacheUUID;
    setenv("LAGFX_PIPELINE_CACHE", path, 1);

    /* 1. the driver's own blob header == the physical device identity (what instance.c registers) */
    {
        VkPipelineCacheCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO }; VkPipelineCache pc; size_t sz = 0;
        CHECK(vkCreatePipelineCache(dev, &ci, NULL, &pc) == VK_SUCCESS && vkGetPipelineCacheData(dev, pc, &sz, NULL) == VK_SUCCESS && sz >= 32, "fresh cache data size %zu", sz);
        uint8_t *d = malloc(sz); vkGetPipelineCacheData(dev, pc, &sz, d);
        CHECK(g32(d) >= 32 && g32(d + 4) == 1 && g32(d + 8) == ven && g32(d + 12) == did && !memcmp(d + 16, uu, 16), "driver blob header: size %u version %u vendor %x/%x device %x/%x", g32(d), g32(d + 4), g32(d + 8), ven, g32(d + 12), did);
        printf("pipe-cache: host blob header: headerSize=%u version=%u vendor=0x%x device=0x%x, empty-cache blob %zu bytes\n", g32(d), g32(d + 4), g32(d + 8), g32(d + 12), sz);
        free(d); vkDestroyPipelineCache(dev, pc, NULL);
    }
    lagfx_pcache_test_reset();
    lagfx_pcache_set_identity(dev, ven, did, uu);
    struct { const char *name; uint32_t hs, hv, ven, did; int uub; size_t plen; int accept; } k[] = {
        { "matching header",            32, 1, ven,     did,     -1, 32, 1 },
        { "matching header + tail",     32, 1, ven,     did,     -1, 64, 1 },
        { "headerSize larger than 32 but within payload", 48, 1, ven, did, -1, 64, 1 },
        { "other deviceID",             32, 1, ven,     did ^ 1, -1, 32, 0 },
        { "other vendorID",             32, 1, ven ^ 1, did,     -1, 32, 0 },
        { "one UUID byte differs (last)", 32, 1, ven,   did,     15, 32, 0 },
        { "headerVersion 2",            32, 2, ven,     did,     -1, 32, 0 },
        { "headerVersion 0",            32, 0, ven,     did,     -1, 32, 0 },
        { "headerSize 16 (too small)",  16, 1, ven,     did,     -1, 32, 0 },
        { "headerSize beyond payload",  96, 1, ven,     did,     -1, 32, 0 },
        { "payload 31 bytes",           32, 1, ven,     did,     -1, 31, 0 },
        { "payload 16 bytes",           32, 1, ven,     did,     -1, 16, 0 },
        { "empty payload",              32, 1, ven,     did,     -1, 0,  0 },
    };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        uint8_t payload[64]; memset(payload, 0xab, sizeof payload);
        uint8_t u2[16]; memcpy(u2, uu, 16); if (k[i].uub >= 0) u2[k[i].uub] ^= 0x5a;
        uint8_t h[32]; header(h, k[i].hs, k[i].hv, k[i].ven, k[i].did, u2);
        if (k[i].plen >= 32) memcpy(payload, h, 32); else memcpy(payload, h, k[i].plen);
        write_container(path, payload, k[i].plen);
        lagfx_pcache_test_reset(); lagfx_pcache_set_identity(dev, ven, did, uu);
        const uint32_t r0 = lagfx_pcache_test_identity_rejects();
        VkPipelineCache c = lagfx_pcache_for(dev);
        const int ll = lagfx_pcache_test_last_load(); const uint32_t r1 = lagfx_pcache_test_identity_rejects();
        CHECK(c != VK_NULL_HANDLE, "[%s] a cache is created either way", k[i].name);
        if (k[i].accept) CHECK(ll == 1 && r1 == r0, "[%s] accepted: last_load=%d rejects %u->%u", k[i].name, ll, r0, r1);
        else CHECK(ll == 2 && r1 == r0 + 1u, "[%s] rejected before the driver: last_load=%d rejects %u->%u", k[i].name, ll, r0, r1);
        lagfx_pcache_release(dev);   /* saves the driver's own blob over it */
        if (!k[i].accept) {
            lagfx_pcache_test_reset(); lagfx_pcache_set_identity(dev, ven, did, uu);
            VkPipelineCache c2 = lagfx_pcache_for(dev);
            CHECK(c2 != VK_NULL_HANDLE && lagfx_pcache_test_last_load() == 1, "[%s] the rejected file was replaced by a valid one at release", k[i].name);
            lagfx_pcache_release(dev);
        }
    }
    /* container damage is rejected without the identity check being involved */
    { uint8_t h[32]; header(h, 32, 1, ven, did, uu); write_container(path, h, 32);
      FILE *fp = fopen(path, "r+b"); if (fp) { fseek(fp, 30, SEEK_SET); fputc(0x77, fp); fclose(fp); }   /* flip a payload byte: checksum */
      lagfx_pcache_test_reset(); lagfx_pcache_set_identity(dev, ven, did, uu);
      CHECK(lagfx_pcache_for(dev) != VK_NULL_HANDLE && lagfx_pcache_test_last_load() == 2 && lagfx_pcache_test_identity_rejects() == 0, "bad checksum: rejected by the container check (identity counter untouched)");
      lagfx_pcache_release(dev); }
    /* 4. no identity registered: a header of another GPU is NOT judged here */
    { uint8_t h[32]; header(h, 32, 1, ven ^ 7, did, uu); write_container(path, h, 32);
      lagfx_pcache_test_reset();
      CHECK(lagfx_pcache_for(dev) != VK_NULL_HANDLE && lagfx_pcache_test_identity_rejects() == 0, "no identity registered: nothing rejected by this layer (the driver's own check decides)");
      lagfx_pcache_release(dev); }
    /* 5. host measurement */
    {
        unlink(path); lagfx_pcache_test_reset(); lagfx_pcache_set_identity(dev, ven, did, uu);
        VkPipelineCache c = lagfx_pcache_for(dev); size_t sz = 0;
        CHECK(c != VK_NULL_HANDLE && vkGetPipelineCacheData(dev, c, &sz, NULL) == VK_SUCCESS, "cache query");
        lagfx_pcache_note_build(dev, 1500);
        printf("pipe-cache: payload bytes of an unused cache on this host: %zu; file %ld bytes (24 container + payload)\n", sz, fsize(path));
        lagfx_pcache_release(dev);
    }
    unlink(path);
    lagfx_vk_shutdown(vk);
    printf("pipe-cache-header: %d checks, %d failed\n", g_total, g_fail);
    return g_fail ? 1 : 0;
}

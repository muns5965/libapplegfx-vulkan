/* Staging-buffer memory type choice (lagfx_vk_pick_staging_type). Property tables are COPIED from real device logs (g7-vkdev "mem types" lines), not invented:
 *   system Qualcomm driver, S26 run 20261208-12xxxx (/tmp/ex3 export):  11 types, cached+coherent at 6 and 7, memoryTypeBits 0x41 for the staging buffer -> expected 6
 *   Turnip A8xx, S26 run 20261208-140838-347:  4 types: type0 HV|COH (uncached), type1 HV|COH|CACHED, type2 HV|CACHED, type3 lazily; memoryTypeBits 0x7 -> expected 1 (the run chose 0: CPU reads of
 *   that uncached type were ~49x slower per MB than the system driver's cached type).
 * Scope: host, pure function; no device. Expected values are written here from the log tables, not computed by the code under test. Mutation: LAGFX_TEST_MUTATION=1 makes the test pick the old
 * (first HOST_VISIBLE|COHERENT) rule and the checks must FAIL. SPDX-License-Identifier: MIT */
#include "vulkan/devinfo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HV VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
#define CO VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
#define CA VK_MEMORY_PROPERTY_HOST_CACHED_BIT
#define DL VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
#define LZ VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT
static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_fail = 1; } } while (0)
static uint32_t old_rule(const VkPhysicalDeviceMemoryProperties *mp, uint32_t bits) {
    for (uint32_t i = 0; i < mp->memoryTypeCount; i++) if ((bits & (1u << i)) && (mp->memoryTypes[i].propertyFlags & (HV | CO)) == (HV | CO)) return i;
    return UINT32_MAX;
}
static uint32_t pick(const VkPhysicalDeviceMemoryProperties *mp, uint32_t bits, int mut) { return mut ? old_rule(mp, bits) : lagfx_vk_pick_staging_type(mp, bits); }
int main(void) {
    const char *m = getenv("LAGFX_TEST_MUTATION"); int mut = m && m[0] == '1';
    unsetenv("LAGFX_STAGING_NOCACHED");
    VkPhysicalDeviceMemoryProperties sys; memset(&sys, 0, sizeof sys); sys.memoryTypeCount = 11;
    const uint32_t sf[11] = { DL, DL, DL, DL | HV | CA, DL | HV | CO, DL | HV | CO, DL | HV | CO | CA, DL | HV | CO | CA, DL, DL | LZ, DL | LZ };
    for (int i = 0; i < 11; i++) sys.memoryTypes[i].propertyFlags = sf[i];
    VkPhysicalDeviceMemoryProperties tu; memset(&tu, 0, sizeof tu); tu.memoryTypeCount = 4;
    const uint32_t tf[4] = { DL | HV | CO, DL | HV | CO | CA, DL | HV | CA, DL | LZ };
    for (int i = 0; i < 4; i++) tu.memoryTypes[i].propertyFlags = tf[i];
    uint32_t r;
    r = pick(&sys, 0x41, mut); CHECK(r == 6, "system driver staging type %u (want 6: cached+coherent)", r);
    r = pick(&tu, 0x7, mut);   CHECK(r == 1, "Turnip staging type %u (want 1: HOST_CACHED; 0 is the uncached type the slow run used)", r);
    r = pick(&tu, 0x1, mut);   CHECK(r == 0, "only the uncached type allowed by memoryTypeBits: must still be used (got %u)", r);
    r = pick(&tu, 0x8, mut);   CHECK(r == UINT32_MAX, "no host-visible coherent type allowed: must report none (got %u)", r);
    if (!mut) {
        setenv("LAGFX_STAGING_NOCACHED", "1", 1);
        r = lagfx_vk_pick_staging_type(&tu, 0x7); CHECK(r == 0, "LAGFX_STAGING_NOCACHED=1 must restore the old choice (got %u)", r);
        setenv("LAGFX_STAGING_NOCACHED", "true", 1);
        r = lagfx_vk_pick_staging_type(&tu, 0x7); CHECK(r == 1, "only exactly \"1\" disables the cached preference (got %u)", r);
        unsetenv("LAGFX_STAGING_NOCACHED");
    }
    if (!g_fail) printf("PASS staging-memtype-unit\n");
    return g_fail;
}

/* extmem_probe - does THIS Vulkan driver let a process import host memory (and, on Android, an AHardwareBuffer)? A probe, not an implementation: no lagfx code, no VM, no guest.
 * Reports per physical device, one line each (prefix `extmem:`), with SEPARATE questions that are never merged into one verdict:
 *   support   the device extensions exist (VK_EXT_external_memory_host, VK_KHR_external_memory, ..._fd, ..._dma_buf, VK_ANDROID_external_memory_android_hardware_buffer) and minImportedHostPointerAlignment
 *   types     vkGetMemoryHostPointerPropertiesEXT: which memory types an imported host pointer may use (flags: DEVICE_LOCAL / HOST_VISIBLE / HOST_COHERENT / HOST_CACHED), and the refusal of a misaligned pointer
 *   import    an actual vkAllocateMemory(VkImportMemoryHostPointerInfoEXT) + vkBindBufferMemory for 4 KiB, 16 KiB, 1 MiB and 16,588,800 bytes (one 1080p RGBA16F surface), per usable memory type
 *   coherence host write -> GPU read (vkCmdCopyBuffer into a plain buffer) and GPU write (vkCmdFillBuffer) -> host read, through the imported pointer, after a fence; says whether the type is HOST_COHERENT
 *   alias     the same pages mapped twice (memfd + MAP_SHARED + mremap alias, the way src/memory/task.c builds guest memory): write through alias B, GPU reads through an import of alias A
 *   image     vkGetPhysicalDeviceImageFormatProperties2 with HOST_ALLOCATION_BIT_EXT for a 1920x1080 RGBA16F colour image, linear and optimal tiling (can an IMAGE be backed by imported host memory at all?)
 *   ahb       (Android builds only) AHardwareBuffer_allocate + vkGetAndroidHardwareBufferPropertiesANDROID + import as image memory
 * What it can NOT tell: that the guest-memory path would work (a pass here uses ONE contiguous, aligned, anonymous or memfd mapping; guest surfaces are scattered 16 KiB pages), anything about a driver
 * other than the one it ran on (a lavapipe pass is not evidence for Adreno / Turnip), performance, or behaviour under memory pressure. Coherence results are what ONE run saw; a pass is not a proof.
 * usage: extmem_probe [-d device_index] [-v]    exit 0 always unless the loader / an instance cannot be created (a refused import is a RESULT, not a failure).
 * Last line: `extmem-summary: ...` (device list with the per-question verdicts).  SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#ifdef __ANDROID__
#include <android/hardware_buffer.h>
#include <vulkan/vulkan_android.h>
#endif

#ifndef VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME
#error "vulkan headers without VK_EXT_external_memory_host"
#endif

static int verbose;
static VkInstance inst; static VkPhysicalDevice phys; static VkDevice dev; static VkQueue q; static uint32_t qfi; static VkCommandPool pool;
static PFN_vkGetMemoryHostPointerPropertiesEXT pGetHostPtrProps;
static VkPhysicalDeviceMemoryProperties mp;
#define SURF_BYTES 16588800ull   /* 1920 x 1080 x 8 */

static int has_ext(const VkExtensionProperties *e, uint32_t n, const char *name) { for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, name)) return 1; return 0; }
static const char *vkr(VkResult r) {
    switch (r) { case VK_SUCCESS: return "VK_SUCCESS"; case VK_ERROR_OUT_OF_HOST_MEMORY: return "OUT_OF_HOST_MEMORY"; case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "INVALID_EXTERNAL_HANDLE"; case VK_ERROR_FORMAT_NOT_SUPPORTED: return "FORMAT_NOT_SUPPORTED"; case VK_ERROR_FEATURE_NOT_PRESENT: return "FEATURE_NOT_PRESENT";
        case VK_ERROR_INITIALIZATION_FAILED: return "INITIALIZATION_FAILED"; case VK_ERROR_DEVICE_LOST: return "DEVICE_LOST"; case VK_ERROR_MEMORY_MAP_FAILED: return "MEMORY_MAP_FAILED";
        case VK_ERROR_EXTENSION_NOT_PRESENT: return "EXTENSION_NOT_PRESENT"; case VK_ERROR_UNKNOWN: return "UNKNOWN"; default: return "OTHER"; }
}
static void flags_str(VkMemoryPropertyFlags f, char *o, size_t n) {
    snprintf(o, n, "%s%s%s%s%s", f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT ? "DEVICE_LOCAL," : "", f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT ? "HOST_VISIBLE," : "", f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT ? "HOST_COHERENT," : "",
             f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT ? "HOST_CACHED," : "", f & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT ? "LAZY," : "");
    size_t l = strlen(o); if (l && o[l - 1] == ',') o[l - 1] = 0; if (!o[0]) snprintf(o, n, "none");
}
static uint32_t pick_memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
static int mkbuf(VkDeviceSize size, VkBufferUsageFlags usage, int ext, VkBuffer *b, VkMemoryRequirements *rq) {
    VkExternalMemoryBufferCreateInfo ei = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT };
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, ext ? &ei : 0, 0, size, usage, VK_SHARING_MODE_EXCLUSIVE, 0, 0 };
    if (vkCreateBuffer(dev, &bi, 0, b) != VK_SUCCESS) return -1;
    vkGetBufferMemoryRequirements(dev, *b, rq);
    return 0;
}
/* plain host-visible buffer + mapping (the read-back / source side) */
static int plain(VkDeviceSize size, VkBuffer *b, VkDeviceMemory *m, uint8_t **map) {
    VkMemoryRequirements rq;
    if (mkbuf(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, b, &rq)) return -1;
    uint32_t t = pick_memtype(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (t == UINT32_MAX) return -1;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, rq.size, t };
    if (vkAllocateMemory(dev, &ai, 0, m) != VK_SUCCESS || vkBindBufferMemory(dev, *b, *m, 0) != VK_SUCCESS) return -1;
    return vkMapMemory(dev, *m, 0, VK_WHOLE_SIZE, 0, (void **)map) == VK_SUCCESS ? 0 : -1;
}
static int run_cb(void (*rec)(VkCommandBuffer, void *), void *u) {
    VkCommandBufferAllocateInfo ca = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer cb; if (vkAllocateCommandBuffers(dev, &ca, &cb) != VK_SUCCESS) return -1;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, 0 };
    vkBeginCommandBuffer(cb, &bi); rec(cb, u); vkEndCommandBuffer(cb);
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; VkFence f; vkCreateFence(dev, &fi, 0, &f);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &cb, 0, 0 };
    int rc = vkQueueSubmit(q, 1, &si, f) == VK_SUCCESS && vkWaitForFences(dev, 1, &f, VK_TRUE, 5000000000ull) == VK_SUCCESS ? 0 : -1;
    vkDestroyFence(dev, f, 0); vkFreeCommandBuffers(dev, pool, 1, &cb);
    return rc;
}
typedef struct { VkBuffer a, b; VkDeviceSize n; uint32_t fill; int mode; } cp_t;
static void rec_cp(VkCommandBuffer cb, void *u) {
    cp_t *c = u;
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, 0, 0, 0);
    if (c->mode == 0) { VkBufferCopy r = { 0, 0, c->n }; vkCmdCopyBuffer(cb, c->a, c->b, 1, &r); }
    else vkCmdFillBuffer(cb, c->a, 0, c->n, c->fill);
    VkMemoryBarrier mb2 = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb2, 0, 0, 0, 0);
}
static void *amap(size_t n, size_t align) {   /* anonymous, aligned */
    size_t tot = n + align; uint8_t *p = mmap(0, tot, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 0;
    uint8_t *a = (uint8_t *)(((uintptr_t)p + align - 1) & ~(uintptr_t)(align - 1));
    if (a > p) munmap(p, (size_t)(a - p));
    if (a + n < p + tot) munmap(a + n, (size_t)(p + tot - (a + n)));
    return a;
}
/* import `ptr` (n bytes) as a buffer's memory in memory type t */
static VkResult import_buf(void *ptr, VkDeviceSize n, uint32_t type_bits_host, VkBuffer *b, VkDeviceMemory *m, uint32_t *used_type) {
    VkMemoryRequirements rq;
    if (mkbuf(n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 1, b, &rq)) return VK_ERROR_INITIALIZATION_FAILED;
    const uint32_t bits = type_bits_host & rq.memoryTypeBits;
    if (!bits) { vkDestroyBuffer(dev, *b, 0); *b = 0; return VK_ERROR_FORMAT_NOT_SUPPORTED; }
    uint32_t t = 0; while (!(bits & (1u << t))) t++;
    VkImportMemoryHostPointerInfoEXT ih = { VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, ptr };
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ih, n, t };
    VkResult r = vkAllocateMemory(dev, &ai, 0, m);
    if (r == VK_SUCCESS) r = vkBindBufferMemory(dev, *b, *m, 0);
    if (used_type) *used_type = t;
    return r;
}
static int check_roundtrip(void *ptr, VkDeviceSize n, uint32_t host_bits, int coherent_known, const char *what, char *res, size_t rn) {
    VkBuffer ib = 0, rb = 0; VkDeviceMemory im = 0, rm = 0; uint8_t *rmap = 0; uint32_t t = 0;
    VkResult r = import_buf(ptr, n, host_bits, &ib, &im, &t);
    if (r != VK_SUCCESS) { snprintf(res, rn, "import_failed(%s)", vkr(r)); return -1; }
    if (plain(n, &rb, &rm, &rmap)) { snprintf(res, rn, "no_plain_buffer"); return -1; }
    uint8_t *p = ptr; for (VkDeviceSize i = 0; i < n; i++) p[i] = (uint8_t)(i * 131u + 7u);
    memset(rmap, 0, n);
    cp_t c = { ib, rb, n, 0, 0 };
    int h2g = run_cb(rec_cp, &c) == 0 && !memcmp(rmap, p, n);
    memset(p, 0, n);
    cp_t f = { ib, 0, n, 0xA5A5A5A5u, 1 };
    int g2h = run_cb(rec_cp, &f) == 0; if (g2h) for (VkDeviceSize i = 0; i < n; i++) if (p[i] != 0xA5) { g2h = 0; break; }
    snprintf(res, rn, "host->gpu=%s gpu->host=%s memtype=%u coherent_flag=%d (%s; one run, no flush/invalidate issued)", h2g ? "OK" : "MISMATCH", g2h ? "OK" : "MISMATCH", t,
             !!(mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT), what);
    (void)coherent_known;
    vkDestroyBuffer(dev, ib, 0); vkFreeMemory(dev, im, 0); vkDestroyBuffer(dev, rb, 0); vkUnmapMemory(dev, rm); vkFreeMemory(dev, rm, 0);
    return h2g && g2h ? 0 : 1;
}

static void probe_device(uint32_t di, VkPhysicalDevice pd, char *summary, size_t sn) {
    phys = pd;
    VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pd, &pr);
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(pd, 0, &ne, 0);
    VkExtensionProperties *ex = calloc(ne ? ne : 1, sizeof *ex); vkEnumerateDeviceExtensionProperties(pd, 0, &ne, ex);
    const int e_host = has_ext(ex, ne, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME), e_ext = has_ext(ex, ne, "VK_KHR_external_memory"), e_fd = has_ext(ex, ne, "VK_KHR_external_memory_fd"),
              e_dma = has_ext(ex, ne, "VK_EXT_external_memory_dma_buf"), e_ahb = has_ext(ex, ne, "VK_ANDROID_external_memory_android_hardware_buffer"), e_ded = has_ext(ex, ne, "VK_KHR_dedicated_allocation");
    printf("extmem: device=%u name=\"%s\" type=%d api=%u.%u.%u driver_vendor=0x%x\n", di, pr.deviceName, (int)pr.deviceType, VK_VERSION_MAJOR(pr.apiVersion), VK_VERSION_MINOR(pr.apiVersion), VK_VERSION_PATCH(pr.apiVersion), pr.vendorID);
    printf("extmem: device=%u support VK_EXT_external_memory_host=%d VK_KHR_external_memory=%d VK_KHR_external_memory_fd=%d VK_EXT_external_memory_dma_buf=%d VK_ANDROID_external_memory_android_hardware_buffer=%d VK_KHR_dedicated_allocation=%d\n", di, e_host, e_ext, e_fd, e_dma, e_ahb, e_ded);
    uint64_t align = 0;
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT hp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT };
    if (e_host) {
        VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &hp };
        PFN_vkGetPhysicalDeviceProperties2 g = (PFN_vkGetPhysicalDeviceProperties2)vkGetInstanceProcAddr(inst, "vkGetPhysicalDeviceProperties2");
        if (g) { g(pd, &p2); align = hp.minImportedHostPointerAlignment; }
    }
    printf("extmem: device=%u minImportedHostPointerAlignment=%llu\n", di, (unsigned long long)align);
    const char *v_types = "n/a", *v_import = "n/a", *v_coh = "n/a", *v_alias = "n/a", *v_img_lin = "n/a", *v_img_opt = "n/a", *v_ahb = e_ahb ? "ext_present_import_not_tried" : "ext_absent";
    static char imp_buf[160], coh_buf[300], alias_buf[300];
    imp_buf[0] = coh_buf[0] = alias_buf[0] = 0;
    if (e_host && e_ext && align) {
        uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, 0);
        VkQueueFamilyProperties *qf = calloc(nq, sizeof *qf); vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qf);
        qfi = UINT32_MAX; for (uint32_t i = 0; i < nq; i++) if (qf[i].queueFlags & (VK_QUEUE_TRANSFER_BIT | VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) { qfi = i; break; }
        free(qf);
        float prio = 1; VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, qfi, 1, &prio };
        const char *dx[3] = { "VK_KHR_external_memory", VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME, "VK_KHR_dedicated_allocation" }; uint32_t ndx = e_ded ? 3 : 2;
        VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, 0, 0, 1, &qi, 0, 0, ndx, dx, 0 };
        VkResult dr = qfi == UINT32_MAX ? VK_ERROR_INITIALIZATION_FAILED : vkCreateDevice(pd, &dci, 0, &dev);
        if (dr != VK_SUCCESS) { printf("extmem: device=%u create_device_with_external_memory_host FAILED %s\n", di, vkr(dr)); v_types = "device_create_failed"; }
        else {
            vkGetDeviceQueue(dev, qfi, 0, &q);
            VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qfi }; vkCreateCommandPool(dev, &pi, 0, &pool);
            pGetHostPtrProps = (PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(dev, "vkGetMemoryHostPointerPropertiesEXT");
            const size_t n1 = (size_t)((SURF_BYTES + align - 1) / align * align);
            uint8_t *reg = amap(n1, 65536 > align ? 65536 : align);
            uint32_t hbits = 0;
            if (!reg || !pGetHostPtrProps) v_types = "no_entry_point_or_mmap";
            else {
                VkMemoryHostPointerPropertiesEXT hpp = { VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT };
                VkResult r = pGetHostPtrProps(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, reg, &hpp);
                if (r != VK_SUCCESS) { printf("extmem: device=%u types vkGetMemoryHostPointerPropertiesEXT(aligned) -> %s\n", di, vkr(r)); v_types = "query_failed"; }
                else {
                    hbits = hpp.memoryTypeBits; v_types = hbits ? "ok" : "no_type";
                    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if (hbits & (1u << i)) { char fs[96]; flags_str(mp.memoryTypes[i].propertyFlags, fs, sizeof fs); printf("extmem: device=%u types imported-host-pointer memory type %u heap=%u flags=%s\n", di, i, mp.memoryTypes[i].heapIndex, fs); }
                    VkMemoryHostPointerPropertiesEXT mis = { VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT };
                    r = pGetHostPtrProps(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, reg + 4, &mis);
                    printf("extmem: device=%u types misaligned pointer (+4) -> %s (the spec requires a multiple of minImportedHostPointerAlignment)\n", di, vkr(r));
                }
                if (hbits) {
                    static const size_t sizes[4] = { 4096, 16384, 1u << 20, 0 };
                    int okn = 0, tried = 0;
                    for (int k = 0; k < 4; k++) {
                        size_t n = k == 3 ? n1 : (sizes[k] + align - 1) / align * align;
                        VkBuffer b = 0; VkDeviceMemory m = 0; uint32_t t = 0;
                        VkResult r = import_buf(reg, n, hbits, &b, &m, &t); tried++;
                        printf("extmem: device=%u import size=%zu (aligned up to %zu) -> %s%s\n", di, k == 3 ? (size_t)SURF_BYTES : sizes[k], n, vkr(r), r == VK_SUCCESS ? "" : " (a refusal is a result, not an error of the probe)");
                        if (r == VK_SUCCESS) okn++;
                        if (b) vkDestroyBuffer(dev, b, 0); if (m) vkFreeMemory(dev, m, 0);
                    }
                    snprintf(imp_buf, sizeof imp_buf, "%d_of_%d", okn, tried); v_import = imp_buf;
                    char res[260]; int rc = check_roundtrip(reg, n1, hbits, 0, "anonymous mmap, 16.6 MB", res, sizeof res);
                    printf("extmem: device=%u coherence %s\n", di, res);
                    snprintf(coh_buf, sizeof coh_buf, "%s", rc == 0 ? "roundtrip_ok_one_run" : rc > 0 ? "MISMATCH" : "not_run"); v_coh = coh_buf;
                    /* alias: memfd, two mappings of the same pages (A = import, B = write side) */
                    long fd = syscall(SYS_memfd_create, "extmem", 0);
                    if (fd < 0) v_alias = "memfd_unavailable";
                    else {
                        size_t an = (size_t)((1u << 20) / align * align); if (!an) an = align;
                        if (ftruncate((int)fd, (off_t)an) == 0) {
                            uint8_t *A = mmap(0, an, PROT_READ | PROT_WRITE, MAP_SHARED, (int)fd, 0), *B = mmap(0, an, PROT_READ | PROT_WRITE, MAP_SHARED, (int)fd, 0);
                            if (A != MAP_FAILED && B != MAP_FAILED && ((uintptr_t)A % align) == 0) {
                                VkBuffer ib = 0, rb = 0; VkDeviceMemory im = 0, rm = 0; uint8_t *rmap = 0; uint32_t bits2 = 0;
                                VkMemoryHostPointerPropertiesEXT h2 = { VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT };
                                VkResult r2 = pGetHostPtrProps(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, A, &h2); bits2 = h2.memoryTypeBits;
                                if (r2 != VK_SUCCESS) { snprintf(alias_buf, sizeof alias_buf, "memfd_pointer_refused(%s)", vkr(r2)); }
                                else {
                                    VkResult r = import_buf(A, an, bits2, &ib, &im, 0);
                                    if (r != VK_SUCCESS) snprintf(alias_buf, sizeof alias_buf, "memfd_import_failed(%s)", vkr(r));
                                    else if (plain(an, &rb, &rm, &rmap)) snprintf(alias_buf, sizeof alias_buf, "no_plain_buffer");
                                    else {
                                        for (size_t i = 0; i < an; i++) B[i] = (uint8_t)(i * 17u + 3u);   /* written through the OTHER mapping */
                                        memset(rmap, 0, an); cp_t c = { ib, rb, an, 0, 0 };
                                        int ok = run_cb(rec_cp, &c) == 0 && !memcmp(rmap, B, an);
                                        snprintf(alias_buf, sizeof alias_buf, "write_via_alias_B -> gpu_read_of_import_of_A: %s (MAP_SHARED memfd, same-process aliases; mremap-MAP_FIXED guest layout NOT reproduced)", ok ? "OK" : "MISMATCH");
                                    }
                                }
                                if (ib) vkDestroyBuffer(dev, ib, 0); if (im) vkFreeMemory(dev, im, 0); if (rb) vkDestroyBuffer(dev, rb, 0); if (rm) { vkUnmapMemory(dev, rm); vkFreeMemory(dev, rm, 0); }
                            } else snprintf(alias_buf, sizeof alias_buf, "mmap_failed_or_misaligned");
                            if (A != MAP_FAILED) munmap(A, an); if (B != MAP_FAILED) munmap(B, an);
                        } else snprintf(alias_buf, sizeof alias_buf, "ftruncate_failed");
                        close((int)fd); v_alias = alias_buf;
                    }
                    printf("extmem: device=%u alias %s\n", di, alias_buf);
                }
            }
            if (reg) munmap(reg, n1);
            vkDestroyCommandPool(dev, pool, 0); vkDeviceWaitIdle(dev); vkDestroyDevice(dev, 0); dev = 0;
        }
    } else printf("extmem: device=%u types/import/coherence/alias NOT RUN: VK_EXT_external_memory_host=%d VK_KHR_external_memory=%d alignment=%llu\n", di, e_host, e_ext, (unsigned long long)align);
    /* images: can an image be backed by imported host memory? (instance-level query, no device needed) */
    {
        PFN_vkGetPhysicalDeviceImageFormatProperties2 g = (PFN_vkGetPhysicalDeviceImageFormatProperties2)vkGetInstanceProcAddr(inst, "vkGetPhysicalDeviceImageFormatProperties2");
        for (int lin = 0; lin < 2 && g; lin++) {
            VkPhysicalDeviceExternalImageFormatInfo ei = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT };
            VkPhysicalDeviceImageFormatInfo2 fi = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &ei, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_TYPE_2D, lin ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 0 };
            VkExternalImageFormatProperties eo = { VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES }; VkImageFormatProperties2 fo = { VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &eo };
            VkResult r = g(pd, &fi, &fo);
            static char ib[2][160];
            if (r == VK_SUCCESS) snprintf(ib[lin], sizeof ib[lin], "supported externalMemoryFeatures=0x%x(importable=%d exportable=%d dedicated_only=%d) maxExtent=%ux%u", eo.externalMemoryProperties.externalMemoryFeatures,
                !!(eo.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT), !!(eo.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT),
                !!(eo.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT), fo.imageFormatProperties.maxExtent.width, fo.imageFormatProperties.maxExtent.height);
            else snprintf(ib[lin], sizeof ib[lin], "NOT_SUPPORTED(%s)", vkr(r));
            printf("extmem: device=%u image RGBA16F 1920x1080-class colour attachment, %s tiling, HOST_ALLOCATION handle: %s\n", di, lin ? "LINEAR" : "OPTIMAL", ib[lin]);
            if (lin) v_img_lin = r == VK_SUCCESS ? "supported" : "not_supported"; else v_img_opt = r == VK_SUCCESS ? "supported" : "not_supported";
        }
    }
#ifdef __ANDROID__
    if (e_ahb) {
        AHardwareBuffer_Desc d = { 1920, 1080, 1, AHARDWAREBUFFER_FORMAT_R16G16B16A16_FLOAT, AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, 0, 0, 0 };
        AHardwareBuffer *hb = 0; int ar = AHardwareBuffer_allocate(&d, &hb);
        printf("extmem: device=%u ahb AHardwareBuffer_allocate(1920x1080 R16G16B16A16_FLOAT, GPU_COLOR_OUTPUT|GPU_SAMPLED|CPU_READ|CPU_WRITE) -> %d\n", di, ar);
        v_ahb = ar == 0 ? "allocated_vk_import_not_tried" : "allocate_failed";
        if (hb) {
            AHardwareBuffer_Desc got; AHardwareBuffer_describe(hb, &got); printf("extmem: device=%u ahb stride_pixels=%u (bytes per row %u)\n", di, got.stride, got.stride * 8u);
            /* the Vulkan side: a second logical device with the AHB extension chain, vkGetAndroidHardwareBufferPropertiesANDROID, then a dedicated import as a colour image. SOURCE-ONLY until built with the NDK
             * and run on a device (this block was syntax-checked against stub headers on a Linux host, nothing more). CPU lock / GPU read-back coherence of the AHB is NOT tried here. */
            static char ab[240]; ab[0] = 0;
            if (!has_ext(ex, ne, "VK_KHR_external_memory") || !has_ext(ex, ne, "VK_KHR_dedicated_allocation") || !has_ext(ex, ne, "VK_KHR_sampler_ycbcr_conversion") || !has_ext(ex, ne, "VK_EXT_queue_family_foreign") || !has_ext(ex, ne, "VK_KHR_maintenance1") || !has_ext(ex, ne, "VK_KHR_get_memory_requirements2") || !has_ext(ex, ne, "VK_KHR_bind_memory2"))
                snprintf(ab, sizeof ab, "a prerequisite device extension of the AHB chain is missing");
            else {
                uint32_t nq2 = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq2, 0); float pr2 = 1; VkDeviceQueueCreateInfo qi2 = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, 0, 1, &pr2 }; (void)nq2;
                const char *ax[8] = { "VK_ANDROID_external_memory_android_hardware_buffer", "VK_KHR_external_memory", "VK_KHR_dedicated_allocation", "VK_KHR_sampler_ycbcr_conversion", "VK_EXT_queue_family_foreign", "VK_KHR_maintenance1", "VK_KHR_get_memory_requirements2", "VK_KHR_bind_memory2" };
                VkDeviceCreateInfo dc2 = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, 0, 0, 1, &qi2, 0, 0, 8, ax, 0 };
                VkDevice d2 = 0; VkResult r = vkCreateDevice(pd, &dc2, 0, &d2);
                if (r != VK_SUCCESS) snprintf(ab, sizeof ab, "create_device(%s)", vkr(r));
                else {
                    PFN_vkGetAndroidHardwareBufferPropertiesANDROID gp = (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vkGetDeviceProcAddr(d2, "vkGetAndroidHardwareBufferPropertiesANDROID");
                    VkAndroidHardwareBufferFormatPropertiesANDROID fp = { VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID };
                    VkAndroidHardwareBufferPropertiesANDROID bp = { VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, &fp };
                    r = gp ? gp(d2, hb, &bp) : VK_ERROR_EXTENSION_NOT_PRESENT;
                    if (r != VK_SUCCESS) snprintf(ab, sizeof ab, "properties(%s)", vkr(r));
                    else {
                        VkExternalMemoryImageCreateInfo ei = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID };
                        VkImageCreateInfo ic2 = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ei, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, { 1920, 1080, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED };
                        VkImage im = 0; r = vkCreateImage(d2, &ic2, 0, &im);
                        if (r != VK_SUCCESS) snprintf(ab, sizeof ab, "create_image(%s) vkFormat_of_buffer=%d allocationSize=%llu", vkr(r), (int)fp.format, (unsigned long long)bp.allocationSize);
                        else {
                            VkMemoryDedicatedAllocateInfo da = { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, 0, im, 0 };
                            VkImportAndroidHardwareBufferInfoANDROID ia = { VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, &da, hb };
                            uint32_t mt = 0; while (mt < 32 && !(bp.memoryTypeBits & (1u << mt))) mt++;
                            VkMemoryAllocateInfo ma = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ia, bp.allocationSize, mt };
                            VkDeviceMemory dm = 0; r = mt < 32 ? vkAllocateMemory(d2, &ma, 0, &dm) : VK_ERROR_FORMAT_NOT_SUPPORTED;
                            if (r == VK_SUCCESS) r = vkBindImageMemory(d2, im, dm, 0);
                            snprintf(ab, sizeof ab, "import_as_image=%s memtype=%u vkFormat_of_buffer=%d externalFormat=%llu allocationSize=%llu", vkr(r), mt, (int)fp.format, (unsigned long long)fp.externalFormat, (unsigned long long)bp.allocationSize);
                            if (dm) vkFreeMemory(d2, dm, 0); vkDestroyImage(d2, im, 0);
                        }
                    }
                    vkDestroyDevice(d2, 0);
                }
            }
            printf("extmem: device=%u ahb vulkan_import: %s\n", di, ab);
            v_ahb = strstr(ab, "import_as_image=VK_SUCCESS") ? "import_as_image_ok_one_run(coherence_not_tried)" : "import_failed_or_prereq_missing";
            AHardwareBuffer_release(hb);
        }
    }
#endif
    snprintf(summary + strlen(summary), sn - strlen(summary), "%sdev%u[%s: ext_host=%d align=%llu types=%s import=%s coherence=%s alias=%s image_linear_host_alloc=%s image_optimal_host_alloc=%s ahb=%s]", strlen(summary) ? " " : "", di, pr.deviceName,
             e_host, (unsigned long long)align, v_types, v_import, v_coh[0] ? v_coh : "n/a", v_alias[0] ? v_alias : "n/a", v_img_lin, v_img_opt, v_ahb);
    free(ex);
}

int main(int argc, char **argv) {
    int only = -1;
    for (int i = 1; i < argc; i++) { if (!strcmp(argv[i], "-d") && i + 1 < argc) only = atoi(argv[++i]); else if (!strcmp(argv[i], "-v")) verbose = 1; }
    (void)verbose;
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "extmem_probe", 1, "none", 1, VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ic = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &ai, 0, 0, 0, 0 };
    if (vkCreateInstance(&ic, 0, &inst) != VK_SUCCESS) { printf("extmem: cannot create a Vulkan 1.1 instance\n"); return 1; }
    uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, 0);
    VkPhysicalDevice *pd = calloc(n ? n : 1, sizeof *pd); vkEnumeratePhysicalDevices(inst, &n, pd);
    char summary[1500]; summary[0] = 0;
    printf("extmem: devices=%u (a result here is for THIS driver only; lavapipe / desktop results are not evidence for Adreno or Turnip)\n", n);
    for (uint32_t i = 0; i < n; i++) if (only < 0 || (uint32_t)only == i) probe_device(i, pd[i], summary, sizeof summary);
    printf("extmem-summary: %s\n", summary);
    return 0;
}

/* DESIGN PROTOTYPE TEST (not product code): what would the "write-back destination = imported guest pages" copy have to do to leave the guest's pages byte-identical to
 * the current path (image -> staging buffer -> lagfx_guest_surface_xfer_rows -> shell->write_memory)?  docs/zero-copy-plan-2026-12.md section 3.
 *
 * Reference ("current path"): vkCmdCopyImageToBuffer into a tight host staging buffer, then the REAL library function lagfx_guest_surface_xfer_rows(to_guest) into a fake guest RAM A.
 * Candidate ("import path"): a test-local planner splits the surface into the rows that lie wholly inside ONE run of consecutive present guest-physical 16 KiB pages (flat fake RAM, so
 * consecutive GPA == contiguous host VA) and imports each such run with VK_EXT_external_memory_host as a TRANSFER_DST buffer; those rows are written by vkCmdCopyImageToBuffer straight
 * into the imported memory (bufferOffset / bufferRowLength = row_bytes / bpp). Every other row (straddles a run boundary, touches an absent page, odd pitch) falls back to the staging +
 * xfer_rows path. The two guest RAMs (and the byte counters) must be identical, including the row padding, the first-offset gap, neighbouring sentinel bytes and absent pages.
 *
 * Also: a mutated plan (wrong bufferRowLength) must be DETECTED, i.e. the comparison is sensitive.
 * lavapipe (llvmpipe) only: an import is host memory there, so success says NOTHING about Adreno / Turnip (cache coherence, pinning, alignment, remap lifetime are device questions).
 * Exit 77 (meson: skipped) when the device lacks VK_EXT_external_memory_host.
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "vulkan/surface_writeback.h"
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PG 16384ull
#define LIST_GPA 0x10000ull
#define PAGES_GPA 0x100000ull

static VkInstance inst; static VkPhysicalDevice phys; static VkDevice dev; static VkQueue q; static uint32_t qfi; static VkCommandPool pool;
static VkPhysicalDeviceMemoryProperties mp; static VkDeviceSize ialign;
static PFN_vkGetMemoryHostPointerPropertiesEXT pHPP;

static uint32_t pick(uint32_t bits, VkMemoryPropertyFlags want) { for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i; return UINT32_MAX; }
static void mkbuf(VkDeviceSize n, VkBufferUsageFlags u, VkBuffer *b, VkDeviceMemory *m, uint8_t **map) {
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, n, u, VK_SHARING_MODE_EXCLUSIVE, 0, 0 };
    assert(vkCreateBuffer(dev, &bi, 0, b) == VK_SUCCESS);
    VkMemoryRequirements rq; vkGetBufferMemoryRequirements(dev, *b, &rq);
    uint32_t t = pick(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT); assert(t != UINT32_MAX);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, rq.size, t };
    assert(vkAllocateMemory(dev, &ai, 0, m) == VK_SUCCESS && vkBindBufferMemory(dev, *b, *m, 0) == VK_SUCCESS);
    void *p = 0; assert(vkMapMemory(dev, *m, 0, VK_WHOLE_SIZE, 0, &p) == VK_SUCCESS); *map = p; memset(p, 0, (size_t)n);
}
static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VkCommandBuffer cb; assert(vkAllocateCommandBuffers(dev, &ai, &cb) == VK_SUCCESS);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, 0 }; assert(vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS); return cb;
}
static void end_wait(VkCommandBuffer cb) {
    assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &cb, 0, 0 }; assert(vkQueueSubmit(q, 1, &si, 0) == VK_SUCCESS && vkQueueWaitIdle(q) == VK_SUCCESS);
    vkFreeCommandBuffers(dev, pool, 1, &cb);
}
static void barrier(VkCommandBuffer cb) { VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, 0, 0, 0); }

typedef struct { uint32_t w, h, bpp, fourcc; VkFormat fmt; uint64_t row, first, alloc; } cfg_t;

/* the "GPU image": a deterministic pattern, uploaded once; pattern byte depends on (x, y, byte) so a shifted row / wrong pitch is visible */
static void pat(uint32_t x, uint32_t y, uint32_t bpp, uint8_t *o) { for (uint32_t k = 0; k < bpp; k++) o[k] = (uint8_t)(x * 31u + y * 17u + k * 5u + (x >> 7) + (y >> 5) + 1u); }
static VkImage mkimage(const cfg_t *c, VkDeviceMemory *im) {
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D, c->fmt, { c->w, c->h, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED };
    VkImage img; assert(vkCreateImage(dev, &ii, 0, &img) == VK_SUCCESS);
    VkMemoryRequirements rq; vkGetImageMemoryRequirements(dev, img, &rq);
    uint32_t t = pick(rq.memoryTypeBits, 0); VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, rq.size, t };
    assert(vkAllocateMemory(dev, &ai, 0, im) == VK_SUCCESS && vkBindImageMemory(dev, img, *im, 0) == VK_SUCCESS);
    VkBuffer sb; VkDeviceMemory sm; uint8_t *sp; mkbuf((VkDeviceSize)c->w * c->h * c->bpp, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &sm, &sp);
    for (uint32_t y = 0; y < c->h; y++) for (uint32_t x = 0; x < c->w; x++) pat(x, y, c->bpp, sp + ((size_t)y * c->w + x) * c->bpp);
    VkCommandBuffer cb = begin();
    VkImageMemoryBarrier b1 = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, img, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b1);
    VkBufferImageCopy r = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { c->w, c->h, 1 } };
    vkCmdCopyBufferToImage(cb, sb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    VkImageMemoryBarrier b2 = b1; b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b2.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b2.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b2);
    end_wait(cb); vkDestroyBuffer(dev, sb, 0); vkUnmapMemory(dev, sm); vkFreeMemory(dev, sm, 0);
    return img;
}

/* ---- fake guest RAM: flat, 64 KiB aligned, gpa -> g_mem + gpa (the "shell maps guest RAM flat" ASSUMPTION of the plan) ---- */
typedef struct { uint8_t *mem; uint64_t size; uint64_t wbytes; } ram_t;
static bool rd(void *o, uint64_t g, uint64_t l, void *d) { ram_t *r = o; if (g + l > r->size) return false; memcpy(d, r->mem + g, l); return true; }
static bool wr(void *o, uint64_t g, uint64_t l, const void *s) { ram_t *r = o; if (g + l > r->size) return false; memcpy(r->mem + g, s, l); r->wbytes += l; return true; }

/* layouts of the page list: how guest pages i = 0..np-1 map to GPA pages */
typedef enum { L_CONTIG, L_SHUFFLED, L_RUNS40, L_HOLES } layout_t;
static uint64_t gpa_of(layout_t L, uint32_t i, uint32_t np) {
    switch (L) {
    case L_CONTIG: case L_HOLES: return PAGES_GPA + (uint64_t)i * PG;
    case L_SHUFFLED: return PAGES_GPA + (uint64_t)(((uint64_t)i * 7919ull) % np) * PG;
    case L_RUNS40: { uint32_t nr = (np + 39u) / 40u, run = i / 40u, in = i % 40u; uint32_t slot = (run * 5u + 1u) % nr; if (nr % 5u == 0) slot = nr - 1u - run; return PAGES_GPA + ((uint64_t)slot * 40u + in) * PG + 0; }
    }
    return 0;
}
static ram_t make_ram(const cfg_t *c, layout_t L, uint32_t np) {
    ram_t r; r.size = PAGES_GPA + ((uint64_t)np + 80u) * PG; r.mem = aligned_alloc(65536, (r.size + 65535) & ~65535ull); assert(r.mem); r.wbytes = 0;
    memset(r.mem, 0xA5, r.size);   /* sentinel everywhere: padding, gaps, foreign pages */
    uint32_t *list = (uint32_t *)(r.mem + LIST_GPA);
    for (uint32_t i = 0; i < np; i++) list[i] = (uint32_t)(gpa_of(L, i, np) >> 12) | ((L == L_HOLES && i % 17u == 5u) ? 0u : 1u);
    (void)c; return r;
}

typedef struct { uint64_t gpa; uint32_t pg0, pg1; } run_t;   /* guest pages [pg0, pg1) are consecutive present pages starting at GPA gpa */
#define MAXRUN 4096

/* STAGING path: image rows [y0, y1) -> tight staging -> real library xfer_rows. Returns bytes written. */
static void stage_rows(VkImage img, const cfg_t *c, const lagfx_shell_callbacks_t *sh, const lagfx_guest_surface_t *gs, uint32_t y0, uint32_t y1, lagfx_guest_surface_xfer_stats_t *st) {
    if (y0 >= y1) return;
    VkBuffer b; VkDeviceMemory m; uint8_t *mapped; const size_t rowb = (size_t)c->w * c->bpp;
    mkbuf(rowb * c->h, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b, &m, &mapped);
    VkCommandBuffer cb = begin();
    VkBufferImageCopy r = { (VkDeviceSize)y0 * rowb, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, (int32_t)y0, 0 }, { c->w, y1 - y0, 1 } };
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b, 1, &r); barrier(cb); end_wait(cb);
    lagfx_guest_surface_xfer_stats_t s; memset(&s, 0, sizeof s);
    assert(lagfx_guest_surface_xfer_rows(sh, gs, mapped, c->w, c->h, rowb, y0, y1, true, &s) == LAGFX_OK);
    st->bytes += s.bytes; st->pages_skipped += s.pages_skipped; st->chunks_skipped += s.chunks_skipped;
    vkDestroyBuffer(dev, b, 0); vkUnmapMemory(dev, m); vkFreeMemory(dev, m, 0);
}

typedef struct { uint32_t imported_rows, fallback_rows, runs_used; uint64_t imported_bytes; int whole_fallback; } plan_stat_t;

/* IMPORT path (prototype planner). mutate: 1 = bufferRowLength = width (ignores the guest pitch), 2 = bufferOffset one texel too large. */
static void import_path(VkImage img, const cfg_t *c, const lagfx_shell_callbacks_t *sh, const lagfx_guest_surface_t *gs, ram_t *ram, uint32_t y0, uint32_t y1, int mutate,
                        lagfx_guest_surface_xfer_stats_t *st, plan_stat_t *ps) {
    memset(ps, 0, sizeof *ps);
    if (c->row % c->bpp || c->first % c->bpp) { ps->whole_fallback = 1; ps->fallback_rows = y1 - y0; stage_rows(img, c, sh, gs, y0, y1, st); return; }   /* texel-block alignment of bufferOffset / row length */
    uint32_t *list = (uint32_t *)(ram->mem + LIST_GPA);   /* the planner reads the page list through the same bytes the shell would give */
    static run_t runs[MAXRUN]; uint32_t nr = 0, np = gs->npages;
    for (uint32_t i = 0; i < np; i++) {
        if (!(list[i] & 1u)) continue;
        uint64_t g = (uint64_t)(list[i] & ~1u) << 12;
        if (nr && runs[nr - 1].pg1 == i && runs[nr - 1].gpa + (uint64_t)(i - runs[nr - 1].pg0) * PG == g) runs[nr - 1].pg1 = i + 1;
        else runs[nr++] = (run_t){ g, i, i + 1 };
    }
    /* rows -> run index (or -1) */
    int *rrun = malloc(sizeof(int) * c->h);
    for (uint32_t y = y0; y < y1; y++) {
        uint64_t a = c->first + (uint64_t)y * c->row, e = a + (uint64_t)c->w * c->bpp - 1u; uint32_t pa = (uint32_t)(a >> 14), pe = (uint32_t)(e >> 14); rrun[y] = -1;
        for (uint32_t k = 0; k < nr; k++) if (pa >= runs[k].pg0 && pe < runs[k].pg1) { rrun[y] = (int)k; break; }
    }
    VkBuffer bufs[MAXRUN]; VkDeviceMemory mems[MAXRUN]; uint32_t nb = 0; int ok = 1;
    VkCommandBuffer cb = begin();
    uint32_t y = y0;
    uint8_t *fb = calloc(c->h, 1);   /* 1 = row handled by fallback */
    while (y < y1) {
        if (rrun[y] < 0) { fb[y++] = 1; continue; }
        uint32_t ye = y + 1; while (ye < y1 && rrun[ye] == rrun[y]) ye++;
        const run_t *R = &runs[rrun[y]]; uint8_t *host = ram->mem + R->gpa; VkDeviceSize rbytes = (VkDeviceSize)(R->pg1 - R->pg0) * PG;
        if (((uintptr_t)host % ialign) || (rbytes % ialign)) { for (uint32_t z = y; z < ye; z++) fb[z] = 1; y = ye; continue; }   /* import alignment (pointer AND size) */
        VkExternalMemoryBufferCreateInfo ei = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT };
        VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &ei, 0, rbytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, 0 };
        VkBuffer b; if (vkCreateBuffer(dev, &bi, 0, &b) != VK_SUCCESS) { for (uint32_t z = y; z < ye; z++) fb[z] = 1; y = ye; continue; }
        VkMemoryRequirements rq; vkGetBufferMemoryRequirements(dev, b, &rq);
        VkMemoryHostPointerPropertiesEXT hp = { VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT };
        VkDeviceMemory m = 0; uint32_t bits = 0;
        if (pHPP(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, host, &hp) == VK_SUCCESS) bits = hp.memoryTypeBits & rq.memoryTypeBits;
        VkImportMemoryHostPointerInfoEXT ih = { VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, host };
        uint32_t t = 0; while (bits && !(bits & (1u << t))) t++;
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ih, rbytes, t };
        if (!bits || rq.size > rbytes || vkAllocateMemory(dev, &ai, 0, &m) != VK_SUCCESS || vkBindBufferMemory(dev, b, m, 0) != VK_SUCCESS) {   /* ANY refusal: this run falls back, nothing is half-done */
            if (m) vkFreeMemory(dev, m, 0);
            vkDestroyBuffer(dev, b, 0); for (uint32_t z = y; z < ye; z++) fb[z] = 1; y = ye; continue;
        }
        bufs[nb] = b; mems[nb] = m; nb++;
        const uint64_t run_off = (uint64_t)R->pg0 << 14;
        VkBufferImageCopy r = { c->first + (uint64_t)y * c->row - run_off + (mutate == 2 ? c->bpp : 0), mutate == 1 ? c->w : (uint32_t)(c->row / c->bpp), 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, (int32_t)y, 0 }, { c->w, ye - y, 1 } };
        vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b, 1, &r);
        ps->imported_rows += ye - y; ps->imported_bytes += (uint64_t)(ye - y) * c->w * c->bpp; ps->runs_used++;
        y = ye;
    }
    barrier(cb); end_wait(cb);   /* the fence: only after this point is the guest memory defined (the host-visible-coherent case; see the plan, section 1) */
    for (uint32_t i = 0; i < nb; i++) { vkDestroyBuffer(dev, bufs[i], 0); vkFreeMemory(dev, mems[i], 0); }
    /* fallback rows: maximal consecutive runs through the staging path */
    for (uint32_t z = y0; z < y1;) { if (!fb[z]) { z++; continue; } uint32_t ze = z; while (ze < y1 && fb[ze]) ze++; ps->fallback_rows += ze - z; stage_rows(img, c, sh, gs, z, ze, st); z = ze; }
    st->bytes += ps->imported_bytes; (void)ok;
    free(rrun); free(fb);
}

static int run_case(const char *name, const cfg_t *c, layout_t L, uint32_t y0, uint32_t y1, int mutate, int expect_equal) {
    uint64_t length = (c->alloc + c->first + 0x3fffull) & ~0x3fffull; uint32_t np = (uint32_t)(length >> 14);
    VkDeviceMemory im; VkImage img = mkimage(c, &im);
    ram_t A = make_ram(c, L, np), B = make_ram(c, L, np);
    uint8_t d[LAGFX_SURF_DESC_BYTES]; memset(d, 0, sizeof d);
    uint32_t l = (uint32_t)(LIST_GPA >> 12) | 1u, f = (uint32_t)c->first; uint64_t v;
    memcpy(d, &l, 4); memcpy(d + 4, &c->fourcc, 4); memcpy(d + 0x18, &c->alloc, 8); v = c->w; memcpy(d + 0x20, &v, 8); v = c->h; memcpy(d + 0x28, &v, 8); memcpy(d + 0x30, &c->row, 8); memcpy(d + 0x60, &f, 4);
    lagfx_guest_surface_t gs; assert(lagfx_guest_surface_decode_any(d, sizeof d, &gs) == LAGFX_OK);
    lagfx_shell_callbacks_t shA, shB; memset(&shA, 0, sizeof shA); memset(&shB, 0, sizeof shB);
    shA.opaque = &A; shA.read_memory = rd; shA.write_memory = wr; shB.opaque = &B; shB.read_memory = rd; shB.write_memory = wr;
    if (y1 > c->h) y1 = c->h;
    lagfx_guest_surface_xfer_stats_t sa, sb; memset(&sa, 0, sizeof sa); memset(&sb, 0, sizeof sb); plan_stat_t ps;
    stage_rows(img, c, &shA, &gs, y0, y1, &sa);                                  /* current path */
    import_path(img, c, &shB, &gs, &B, y0, y1, mutate, &sb, &ps);                /* candidate */
    int same_mem = !memcmp(A.mem, B.mem, A.size);
    int same_stats = sa.bytes == sb.bytes && sa.pages_skipped == sb.pages_skipped && sa.chunks_skipped == sb.chunks_skipped;
    /* the payload really arrived (not a vacuous comparison): every pixel of the band is where the guest layout puts it in the reference RAM */
    uint32_t *list = (uint32_t *)(A.mem + LIST_GPA); uint64_t wrong = 0, checked = 0;
    for (uint32_t y = y0; y < y1; y++) for (uint32_t x = 0; x < c->w; x++) {
        uint64_t off = c->first + (uint64_t)y * c->row + (uint64_t)x * c->bpp; uint32_t pg = (uint32_t)(off >> 14); if (!(list[pg] & 1u) || ((off + c->bpp - 1) >> 14) != pg) continue;
        uint8_t want[8]; pat(x, y, c->bpp, want); checked++; if (memcmp(A.mem + (((uint64_t)(list[pg] & ~1u)) << 12) + (off & 0x3fff), want, c->bpp)) wrong++;
    }
    printf("proto: %-44s rows %u..%u imported_rows=%u fallback_rows=%u runs_used=%u whole_fallback=%d | ref_bytes=%llu cand_bytes=%llu skipped=%llu/%llu | guest memory %s, stats %s, ref payload ok=%d/%llu%s\n",
           name, y0, y1, ps.imported_rows, ps.fallback_rows, ps.runs_used, ps.whole_fallback, (unsigned long long)sa.bytes, (unsigned long long)sb.bytes, (unsigned long long)sa.pages_skipped, (unsigned long long)sb.pages_skipped,
           same_mem ? "IDENTICAL" : "DIFFERENT", same_stats ? "equal" : "DIFFER", (int)(wrong == 0), (unsigned long long)checked, mutate ? " [MUTATED PLAN]" : "");
    assert(wrong == 0 && checked > 0);
    if (expect_equal) assert(same_mem && same_stats);
    else assert(!same_mem);   /* the mutated plan must be noticed */
    free(A.mem); free(B.mem); vkDestroyImage(dev, img, 0); vkFreeMemory(dev, im, 0);
    return ps.imported_rows ? 1 : 0;
}

int main(void) {
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "extmem-wb-dest-proto", 1, "none", 1, VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ic = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &ai, 0, 0, 0, 0 };
    if (vkCreateInstance(&ic, 0, &inst) != VK_SUCCESS) { printf("proto: SKIP no Vulkan instance\n"); return 77; }
    uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, 0); if (!n) { printf("proto: SKIP no device\n"); return 77; }
    VkPhysicalDevice *pd = calloc(n, sizeof *pd); vkEnumeratePhysicalDevices(inst, &n, pd); phys = pd[0]; free(pd);
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(phys, 0, &ne, 0); VkExtensionProperties *ex = calloc(ne, sizeof *ex); vkEnumerateDeviceExtensionProperties(phys, 0, &ne, ex);
    int h = 0, k = 0; for (uint32_t i = 0; i < ne; i++) { if (!strcmp(ex[i].extensionName, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME)) h = 1; if (!strcmp(ex[i].extensionName, "VK_KHR_external_memory")) k = 1; } free(ex);
    if (!h || !k) { printf("proto: SKIP VK_EXT_external_memory_host=%d VK_KHR_external_memory=%d\n", h, k); return 77; }
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT hpr = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT }; VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &hpr };
    vkGetPhysicalDeviceProperties2(phys, &p2); ialign = hpr.minImportedHostPointerAlignment; vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    printf("proto: device \"%s\" minImportedHostPointerAlignment=%llu (lavapipe: NOT evidence for any GPU)\n", p2.properties.deviceName, (unsigned long long)ialign);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(phys, &nq, 0); VkQueueFamilyProperties *qf = calloc(nq, sizeof *qf); vkGetPhysicalDeviceQueueFamilyProperties(phys, &nq, qf);
    qfi = UINT32_MAX; for (uint32_t i = 0; i < nq; i++) if (qf[i].queueFlags & VK_QUEUE_TRANSFER_BIT) { qfi = i; break; } free(qf); assert(qfi != UINT32_MAX);
    float prio = 1; VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, qfi, 1, &prio };
    const char *dx[2] = { "VK_KHR_external_memory", VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, 0, 0, 1, &qi, 0, 0, 2, dx, 0 };
    assert(vkCreateDevice(phys, &dci, 0, &dev) == VK_SUCCESS); vkGetDeviceQueue(dev, qfi, 0, &q);
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qfi }; assert(vkCreateCommandPool(dev, &pi, 0, &pool) == VK_SUCCESS);
    pHPP = (PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(dev, "vkGetMemoryHostPointerPropertiesEXT"); assert(pHPP && ialign && ialign <= PG);

    const uint32_t RGHA = LAGFX_FOURCC_RGHA, BGRA = LAGFX_FOURCC_BGRA;
    int any_import = 0;
    cfg_t big   = { 1920, 1080, 8, RGHA, VK_FORMAT_R16G16B16A16_SFLOAT, 1920 * 8, 0, 1920ull * 8 * 1080 };                 /* the real display surface, tight rows */
    cfg_t pad   = { 1920, 1080, 8, RGHA, VK_FORMAT_R16G16B16A16_SFLOAT, 1920 * 8 + 128, 2048, (1920ull * 8 + 128) * 1080 };  /* padded pitch + first-page offset */
    cfg_t small = { 37, 23, 4, BGRA, VK_FORMAT_B8G8R8A8_UNORM, 37 * 4 + 12, 20, (37ull * 4 + 12) * 23 };
    cfg_t odd   = { 37, 23, 4, BGRA, VK_FORMAT_B8G8R8A8_UNORM, 37 * 4 + 2, 0, (37ull * 4 + 2) * 23 };                          /* pitch not a texel multiple: whole-surface fallback */
    cfg_t oddf  = { 64, 40, 8, RGHA, VK_FORMAT_R16G16B16A16_SFLOAT, 64 * 8 + 16, 6, (64ull * 8 + 16) * 40 };                  /* first offset not a texel multiple: whole-surface fallback */
    any_import |= run_case("1080p RGhA tight, contiguous", &big, L_CONTIG, 0, 1080, 0, 1);
    any_import |= run_case("1080p RGhA padded pitch+first, contiguous", &pad, L_CONTIG, 0, 1080, 0, 1);
    any_import |= run_case("1080p RGhA padded, contiguous, band 300..420", &pad, L_CONTIG, 300, 420, 0, 1);
    any_import |= run_case("1080p RGhA padded, 40-page runs shuffled", &pad, L_RUNS40, 0, 1080, 0, 1);
    any_import |= run_case("1080p RGhA padded, fully shuffled pages", &pad, L_SHUFFLED, 0, 1080, 0, 1);
    any_import |= run_case("1080p RGhA tight, contiguous with absent pages", &big, L_HOLES, 0, 1080, 0, 1);
    any_import |= run_case("37x23 BGRA padded, contiguous", &small, L_CONTIG, 0, 23, 0, 1);
    run_case("37x23 BGRA pitch % bpp != 0 (fallback)", &odd, L_CONTIG, 0, 23, 0, 1);
    run_case("64x40 RGhA first % bpp != 0 (fallback)", &oddf, L_CONTIG, 0, 40, 0, 1);
    run_case("37x23 BGRA, one row band", &small, L_CONTIG, 11, 12, 0, 1);
    /* sensitivity: a plan that ignores the guest pitch / is one texel off must be seen as DIFFERENT guest memory */
    run_case("MUTATION bufferRowLength=width (padded)", &pad, L_CONTIG, 0, 1080, 1, 0);
    run_case("MUTATION bufferOffset+1 texel", &small, L_CONTIG, 0, 23, 2, 0);
    assert(any_import);   /* at least one case really used the import path (else the equivalence above would be vacuous) */
    printf("proto: all cases passed (guest memory byte-identical, incl. padding / gaps / absent pages / sentinel bytes; mutations detected)\n");
    vkDestroyCommandPool(dev, pool, 0); vkDestroyDevice(dev, 0); vkDestroyInstance(inst, 0);
    return 0;
}

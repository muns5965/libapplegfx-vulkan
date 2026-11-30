/* '422f' explicit layout mode + YCbCr -> RGB (src/vulkan/planar422.c): the strict "consistent" layout (Y, then full-height interleaved CbCr packed behind it) against the default for the one
 * observed size (512x512, row 512, alloc 524288), BT.601 / BT.709 x full / video range against an independent double-precision reference over whole 512x512 surfaces (every Y, Cb, Cr
 * value pair exercised), odd widths, and (with a Vulkan device) the GPU images' RGBA8 equal to the guest-memory conversion.
 * SPDX-License-Identifier: MIT. The Vulkan part exits 77 (skip) without a device; the CPU part always runs. */
#include "vulkan/planar422.h"
#ifdef LAGFX_HAVE_VULKAN
#include <vulkan/vulkan.h>
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t *b; uint64_t n; } mem_t;
static bool mem_rw(void *c, uint64_t off, uint64_t len, void *buf, bool to_guest) {
    mem_t *m = c;
    if (off > m->n || len > m->n - off) return false;
    if (to_guest) memcpy(m->b + off, buf, (size_t)len); else memcpy(buf, m->b + off, (size_t)len);
    return true;
}
static double rnd_clamp(double v) { v = floor(v + 0.5); return v < 0 ? 0 : v > 255 ? 255 : v; }
/* independent reference (double, textbook constants Kr/Kb) */
static void ref_rgb(bool b709, bool video, int y, int cb, int cr, int rgb[3]) {
    const double kr = b709 ? 0.2126 : 0.299, kb = b709 ? 0.0722 : 0.114, kg = 1.0 - kr - kb;
    double Y = y, U = cb - 128.0, V = cr - 128.0;
    if (video) Y = (Y - 16.0) * 255.0 / 219.0, U = U * 255.0 / 224.0, V = V * 255.0 / 224.0;
    double r = Y + 2.0 * (1.0 - kr) * V, b = Y + 2.0 * (1.0 - kb) * U, g = (Y - kr * r - kb * b) / kg;
    rgb[0] = (int)rnd_clamp(r); rgb[1] = (int)rnd_clamp(g); rgb[2] = (int)rnd_clamp(b);
}

static void test_layout(void) {
    lagfx_p422_layout_t d, c;
    unsetenv("LAGFX_422F_CBCR_OFFSET"); unsetenv("LAGFX_422F_LAYOUT");
    assert(lagfx_p422_layout_mode_from_env() == LAGFX_P422_LAYOUT_DEFAULT);
    /* the observed surface: 512x512, row 512, alloc 524288, first offset 0 */
    assert(lagfx_p422_layout_build(LAGFX_P422_LAYOUT_DEFAULT, 512, 512, 0, 512, 524288, &d));
    assert(lagfx_p422_layout_build(LAGFX_P422_LAYOUT_CONSISTENT, 512, 512, 0, 512, 524288, &c));
    assert(c.c_off == 262144 && c.c_pitch == 512 && c.y_off == 0 && c.y_pitch == 512 && c.alloc == 524288);
    assert(!memcmp(&d, &c, sizeof d));
    puts("PASS: for the observed 512x512 / row 512 / alloc 524288 surface the consistent layout equals the default layout field for field (Y 0..262144, CbCr 262144..524288)");
    /* with a non-zero first offset the same holds */
    assert(lagfx_p422_layout_build(LAGFX_P422_LAYOUT_DEFAULT, 512, 512, 4096, 512, 4096 + 524288, &d) && lagfx_p422_layout_build(LAGFX_P422_LAYOUT_CONSISTENT, 512, 512, 4096, 512, 4096 + 524288, &c) && !memcmp(&d, &c, sizeof d));
    /* the consistent mode ignores the offset selector; the default follows it (a size whose packed CbCr offset is not 4 KiB aligned: 500 x 300 row 512 -> packed 153600 = 37.5 * 4096) */
    setenv("LAGFX_422F_CBCR_OFFSET", "align4k", 1);
    assert(lagfx_p422_layout_build(LAGFX_P422_LAYOUT_DEFAULT, 500, 300, 0, 512, 400000, &d) && d.c_off == 155648);
    assert(lagfx_p422_layout_build(LAGFX_P422_LAYOUT_CONSISTENT, 500, 300, 0, 512, 400000, &c) && c.c_off == 153600);
    unsetenv("LAGFX_422F_CBCR_OFFSET");
    /* strict: CbCr plane must end inside the allocation; the row must hold a CbCr row */
    assert(!lagfx_p422_layout_build(LAGFX_P422_LAYOUT_CONSISTENT, 512, 512, 0, 512, 524287, &c));
    assert(!lagfx_p422_layout_build(LAGFX_P422_LAYOUT_CONSISTENT, 512, 512, 0, 511, 600000, &c));
    assert(!lagfx_p422_layout_build(LAGFX_P422_LAYOUT_CONSISTENT, 0, 512, 0, 512, 524288, &c));
    setenv("LAGFX_422F_LAYOUT", "consistent", 1); assert(lagfx_p422_layout_mode_from_env() == LAGFX_P422_LAYOUT_CONSISTENT);
    setenv("LAGFX_422F_LAYOUT", "bogus", 1); assert(lagfx_p422_layout_mode_from_env() == LAGFX_P422_LAYOUT_DEFAULT);
    unsetenv("LAGFX_422F_LAYOUT");
    puts("PASS: consistent mode ignores LAGFX_422F_CBCR_OFFSET (default follows it), refuses an allocation that is too small / a row too short / a zero size, env parse");
}

static void test_csc_exhaustive(void) {
    /* every (Cb, Cr) pair at several Y values: pure function vs the reference; tolerance 1 (float32 vs double rounding at .5 boundaries) */
    const bool mats[2] = { false, true }, rngs[2] = { false, true };
    unsigned maxdiff = 0; unsigned long n = 0;
    for (int mi = 0; mi < 2; mi++) for (int ri = 0; ri < 2; ri++) {
        lagfx_p422_csc_t c = { mats[mi] ? LAGFX_P422_BT709 : LAGFX_P422_BT601, rngs[ri] ? LAGFX_P422_RANGE_VIDEO : LAGFX_P422_RANGE_FULL };
        for (int y = 0; y < 256; y += 5) for (int cb = 0; cb < 256; cb++) for (int cr = 0; cr < 256; cr++) {
            uint8_t o[3]; int r[3];
            lagfx_p422_yuv_to_rgb8(&c, (uint8_t)y, (uint8_t)cb, (uint8_t)cr, o);
            ref_rgb(mats[mi], rngs[ri], y, cb, cr, r);
            for (int k = 0; k < 3; k++) { unsigned d = (unsigned)abs((int)o[k] - r[k]); if (d > maxdiff) maxdiff = d; }
            n++;
        }
    }
    printf("INFO: %lu YCbCr triples x 4 modes, max channel difference vs the double reference = %u\n", n, maxdiff);
    assert(maxdiff <= 1u);
    /* anchors: full range BT.601 white / black / mid-grey / pure red-ish; video range black = 16, white = 235 */
    uint8_t o[3]; lagfx_p422_csc_t f = { LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL }, v = { LAGFX_P422_BT601, LAGFX_P422_RANGE_VIDEO };
    lagfx_p422_yuv_to_rgb8(&f, 255, 128, 128, o); assert(o[0] == 255 && o[1] == 255 && o[2] == 255);
    lagfx_p422_yuv_to_rgb8(&f, 0, 128, 128, o); assert(!o[0] && !o[1] && !o[2]);
    lagfx_p422_yuv_to_rgb8(&f, 128, 128, 128, o); assert(o[0] == 128 && o[1] == 128 && o[2] == 128);
    lagfx_p422_yuv_to_rgb8(&v, 16, 128, 128, o); assert(!o[0] && !o[1] && !o[2]);
    lagfx_p422_yuv_to_rgb8(&v, 235, 128, 128, o); assert(o[0] == 255 && o[1] == 255 && o[2] == 255);
    lagfx_p422_yuv_to_rgb8(&f, 76, 85, 255, o); assert(o[0] >= 254 && o[1] <= 2 && o[2] <= 2);   /* BT.601 red */
    puts("PASS: BT.601 / BT.709 x full / video range match an independent double-precision reference (|diff| <= 1) over all Cb x Cr pairs; anchors black / grey / white / red");
    setenv("LAGFX_422F_MATRIX", "709", 1); setenv("LAGFX_422F_RANGE", "video", 1);
    lagfx_p422_csc_t e = lagfx_p422_csc_from_env(); assert(e.matrix == LAGFX_P422_BT709 && e.range == LAGFX_P422_RANGE_VIDEO);
    unsetenv("LAGFX_422F_MATRIX"); unsetenv("LAGFX_422F_RANGE");
    e = lagfx_p422_csc_from_env(); assert(e.matrix == LAGFX_P422_BT601 && e.range == LAGFX_P422_RANGE_FULL);
    puts("PASS: defaults BT.601 + full range (fourcc 422f = FullRange); env selects 709 / video");
}

static uint32_t g_seed = 7;
static uint8_t rnd(void) { g_seed = g_seed * 1664525u + 1013904223u; return (uint8_t)(g_seed >> 24); }
static mem_t make_surface(const lagfx_p422_layout_t *l) {
    mem_t m = { malloc((size_t)l->alloc), l->alloc }; assert(m.b);
    for (uint64_t i = 0; i < l->alloc; i++) m.b[i] = 0xEE;
    for (uint32_t pl = 0; pl < 2; pl++) {
        uint64_t off = pl ? l->c_off : l->y_off, pitch = pl ? l->c_pitch : l->y_pitch, rb = lagfx_p422_row_bytes(l, pl);
        for (uint32_t y = 0; y < l->height; y++) for (uint64_t x = 0; x < rb; x++) m.b[off + y * pitch + x] = rnd();
    }
    return m;
}
static unsigned check_surface(const lagfx_p422_layout_t *l, const mem_t *m, const lagfx_p422_csc_t *c, const uint8_t *rgba, bool bgra) {
    unsigned bad = 0; const bool b709 = c->matrix == LAGFX_P422_BT709, video = c->range == LAGFX_P422_RANGE_VIDEO;
    for (uint32_t y = 0; y < l->height; y++) for (uint32_t x = 0; x < l->width; x++) {
        int Y = m->b[l->y_off + y * l->y_pitch + x];
        const uint8_t *cc = m->b + l->c_off + y * l->c_pitch + (x / 2u) * 2u;   /* FULL-height chroma: row y, sample x / 2 */
        int r[3]; ref_rgb(b709, video, Y, cc[0], cc[1], r);
        const uint8_t *o = rgba + ((size_t)y * l->width + x) * 4u;
        int got[3] = { bgra ? o[2] : o[0], o[1], bgra ? o[0] : o[2] };
        for (int k = 0; k < 3; k++) if (abs(got[k] - r[k]) > 1) bad++;
        if (o[3] != 255) bad++;
    }
    return bad;
}
static void test_surface_512(void) {
    lagfx_p422_layout_t l;
    assert(lagfx_p422_layout_build(LAGFX_P422_LAYOUT_CONSISTENT, 512, 512, 0, 512, 524288, &l));
    mem_t m = make_surface(&l);
    uint8_t *rgba = malloc(512u * 512u * 4u); assert(rgba);
    const lagfx_p422_csc_t modes[4] = { { LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL }, { LAGFX_P422_BT601, LAGFX_P422_RANGE_VIDEO }, { LAGFX_P422_BT709, LAGFX_P422_RANGE_FULL }, { LAGFX_P422_BT709, LAGFX_P422_RANGE_VIDEO } };
    unsigned bad = 0;
    for (int i = 0; i < 4; i++) for (int bgra = 0; bgra < 2; bgra++) {
        assert(lagfx_p422_read_rgba8(mem_rw, &m, &l, &modes[i], bgra != 0, rgba, 512u * 512u * 4u));
        bad += check_surface(&l, &m, &modes[i], rgba, bgra != 0);
    }
    printf("INFO: 512x512 surface: 4 colour modes x {RGBA, BGRA}: %u channel mismatches\n", bad);
    assert(bad == 0);
    /* chroma sharing: pixels 2k and 2k+1 of a row use the SAME CbCr sample (4:2:2 = horizontal subsampling, full vertical resolution) */
    memset(m.b, 128, 262144); for (int y = 0; y < 512; y++) { m.b[262144 + y * 512] = (uint8_t)y; m.b[262144 + y * 512 + 1] = 128; }
    assert(lagfx_p422_read_rgba8(mem_rw, &m, &l, &modes[0], false, rgba, 512u * 512u * 4u));
    for (int y = 0; y < 512; y++) { const uint8_t *a = rgba + ((size_t)y * 512) * 4, *b = a + 4; assert(!memcmp(a, b, 4)); assert(abs((int)a[2] - (int)rnd_clamp(128 + 1.772 * ((y & 255) - 128))) <= 1); }
    assert(!lagfx_p422_read_rgba8(mem_rw, &m, &l, &modes[0], false, rgba, 100));   /* output too small */
    mem_t small = { m.b, 1000 }; assert(!lagfx_p422_read_rgba8(mem_rw, &small, &l, &modes[0], false, rgba, 512u * 512u * 4u));   /* guest read fails */
    puts("PASS: 512x512 whole-surface conversion (guest memory -> RGBA / BGRA) equals the reference in all four colour modes; chroma is per row (full height) and shared by pixel pairs");
    /* odd width 7 x 5 with padding: the last chroma sample covers the last (odd) pixel */
    lagfx_p422_layout_t o = { .width = 7, .height = 5, .y_off = 16, .y_pitch = 32, .c_off = 16 + 32 * 5, .c_pitch = 16, .alloc = 16 + 32 * 5 + 16 * 5 };
    mem_t om = make_surface(&o); uint8_t orgba[7 * 5 * 4];
    assert(lagfx_p422_read_rgba8(mem_rw, &om, &o, &modes[0], false, orgba, sizeof orgba));
    assert(check_surface(&o, &om, &modes[0], orgba, false) == 0);
    puts("PASS: odd width 7 with row padding converts correctly (chroma sample 3 serves pixels 6)");
    free(m.b); free(om.b); free(rgba);
}

#ifdef LAGFX_HAVE_VULKAN
static int test_gpu(void) {
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst; if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) { puts("SKIP: no Vulkan instance"); return 77; }
    uint32_t nd = 0; vkEnumeratePhysicalDevices(inst, &nd, NULL); if (!nd) { puts("SKIP: no Vulkan device"); return 77; }
    VkPhysicalDevice *pds = malloc(nd * sizeof *pds); vkEnumeratePhysicalDevices(inst, &nd, pds);
    VkPhysicalDevice pd = pds[0];
    for (uint32_t i = 0; i < nd; i++) { VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pds[i], &pr); if (pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { pd = pds[i]; break; } }
    free(pds);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, NULL);
    VkQueueFamilyProperties *qp = malloc(nq * sizeof *qp); vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    uint32_t qf = ~0u; for (uint32_t i = 0; i < nq; i++) if (qp[i].queueFlags & (VK_QUEUE_TRANSFER_BIT | VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) { qf = i; break; }
    free(qp); assert(qf != ~0u);
    float prio = 1.f; VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
    VkDevice dev; if (vkCreateDevice(pd, &dci, NULL, &dev) != VK_SUCCESS) { puts("SKIP: no device"); return 77; }
    VkQueue q; vkGetDeviceQueue(dev, qf, 0, &q);
    lagfx_p422_layout_t l; char why[160];
    assert(lagfx_p422_layout_build(LAGFX_P422_LAYOUT_CONSISTENT, 512, 512, 0, 512, 524288, &l));
    lagfx_p422_t *p = lagfx_p422_create(pd, dev, q, qf, &l, why, sizeof why);
    if (!p) { printf("SKIP: R8 / R8G8 planes unavailable (%s)\n", why); return 77; }
    mem_t m = make_surface(&l);
    assert(lagfx_p422_upload(p, mem_rw, &m, LAGFX_P422_PLANES_ALL));
    uint8_t *cpu = malloc(512u * 512u * 4u), *gpu = malloc(512u * 512u * 4u);
    const lagfx_p422_csc_t modes[2] = { { LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL }, { LAGFX_P422_BT709, LAGFX_P422_RANGE_VIDEO } };
    for (int i = 0; i < 2; i++) {
        assert(lagfx_p422_read_rgba8(mem_rw, &m, &l, &modes[i], true, cpu, 512u * 512u * 4u));
        assert(lagfx_p422_image_rgba8(p, &modes[i], true, gpu, 512u * 512u * 4u));
        assert(!memcmp(cpu, gpu, 512u * 512u * 4u));
    }
    assert(lagfx_p422_dirty(p) == 0);
    puts("PASS: the GPU images (R8 + R8G8 on the device) after upload convert to exactly the RGBA8 the guest bytes give, 512x512, BT.601 full and BT.709 video; dirty flags untouched");
    lagfx_p422_free(p); free(m.b); free(cpu); free(gpu);
    vkDeviceWaitIdle(dev);
    return 0;
}
#endif

int main(void) {
    test_layout();
    test_csc_exhaustive();
    test_surface_512();
#ifdef LAGFX_HAVE_VULKAN
    return test_gpu();
#else
    puts("SKIP: built without Vulkan (GPU part)"); return 0;
#endif
}

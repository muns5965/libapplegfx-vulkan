/* Same scenario as arm64-root-redefine-lavapipe.c (task 2 gets a NEW root_page_pfn via the real 0x38 / 0x44 handlers, 0x20 replayed as channel_compute_dispatcher.c does), but for TEXTURES through the real mirror
 * create / lookup / upload / write-back paths of arm64_resources.c (lagfx_a64_res_begin / _object / _end, target_begin, sync_to_guest, readback). Mirror backend only: arm64_objects.c's cache has no texture create op
 * in the product to test. Guest RAM holds TWO address spaces (root A, root B) with IDENTICAL object tables / payload / descriptors (64x64 R8G8B8A8Unorm); only the DATA page differs (A = 0xAA, B = 0xBB).
 * Observed: identity (gen, VkImage, VkImageView), the image's real texels (GPU readback), the guest-layout copy o->map, and the real bytes of the guest data pages of both spaces after write-back.
 * (VkImage handles are printed but never compared: a freed image handle can be handed out again; S3 shows a new generation on the same handle.)
 * "Correct" = after a root change the texture is a NEW object (new generation / VkImage) whose texels come from address space B, and GPU bytes produced against A never land in B's pages.
 * Cases that expose a still-open defect are EXPECTEDFAIL; none is open now: the mirror fix (obj root_pfn, arm64_resources.c) turned the former texture/render-target EXPECTEDFAILs into PASS. lavapipe (CPU Vulkan) only. SPDX-License-Identifier: MIT */
#include "protocol/state.h"
#include "protocol/protocol.h"
#include "protocol/arm64_resources.h"
#include "protocol/arm64_objects.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/arm64_exec_decode.h"
#include "protocol/opcodes.h"
#include "dispatchers/channel_0_dispatcher.h"
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM_SIZE 0x800000u
#define PFN_ROOT(s) ((s) ? 19u : 16u)
#define PFN_TOP(s)  ((s) ? 20u : 17u)
#define PFN_LEAF(s) ((s) ? 21u : 18u)
#define PFN_DATA(s) ((s) ? 80u : 32u)
#define NVPN 40u
#define VA_TBL 0x100u
#define VA_PAY 0x4000u
#define VPN_BUF 10u
#define REF_R 5u
#define REF_T 6u
#define TEXDIM 64u
#define TEXPAGE_VA (VA_PAY + 0x400)
#define BYTE_A 0xAAu
#define BYTE_B 0xBBu

extern uint32_t lagfx_a64_res_sync_to_guest(lagfx_protocol_t *p, uint32_t task, const uint32_t *refs, uint32_t n);

static uint8_t *g_mem;
static lagfx_device_t *g_dev;
static int g_unexpected_pass, g_failed;
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static void put32(uint64_t gpa, uint32_t v) { memcpy(g_mem + gpa, &v, 4); }

static lagfx_device_t *make_device(void) {
    lagfx_device_descriptor_t d; memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xfeedu;
    d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map; d.shell.unmap_memory = cb_unmap;
    d.shell.read_memory = rd; d.shell.write_memory = wr; d.shell.raise_interrupt = irq;
    static lagfx_device_ext_t ext = LAGFX_DEVICE_EXT_INIT;
    d.thread_count = 2;
    char *err = NULL;
    return lagfx_device_new_v2(&d, &ext, &err);
}
static uint8_t *va_ptr(int s, uint64_t va) { return g_mem + ((uint64_t)(PFN_DATA(s) + (va >> 14)) << 14) + (va & 0x3fff); }
static void va_write(int s, uint64_t va, const void *src, uint32_t n) { memcpy(va_ptr(s, va), src, n); }   /* callers stay inside one 16 KiB page */
static void build_spaces(void) {
    memset(g_mem, 0, MEM_SIZE);
    for (int s = 0; s < 2; s++) {
        put32((uint64_t)PFN_ROOT(s) << 14, PFN_TOP(s)); put32(((uint64_t)PFN_ROOT(s) << 14) + 4, 2);
        put32((uint64_t)PFN_TOP(s) << 14, PFN_LEAF(s));
        for (uint32_t v = 0; v < NVPN; v++) put32(((uint64_t)PFN_LEAF(s) << 14) + 4u * v, PFN_DATA(s) + v);
        /* the same object table entry and payload header in BOTH spaces: type 1 buffer, 0x4000 bytes, data page VPN_BUF */
        uint8_t hh[16] = {0}; uint64_t len = 0x4000; uint32_t vp = VPN_BUF; memcpy(hh, &len, 8); memcpy(hh + 8, &vp, 4);
        va_write(s, VA_PAY + 0x200, hh, 16);
        uint64_t addr = VA_PAY + 0x200; uint32_t e[3] = { 1u | 16u << 8, (uint32_t)addr, (uint32_t)(addr >> 32) };
        va_write(s, VA_TBL + REF_R * 12u, e, 12);
        memset(va_ptr(s, (uint64_t)VPN_BUF << 14), s ? BYTE_B : BYTE_A, 0x4000);
        /* ref REF_T: type 2 texture 64x64 R8G8B8A8Unorm (Metal 70), 1 mip, 1 slice, tightly packed in the SAME data page VPN_BUF (REF_R, the buffer, is not used here).
         * Payload layout as tests/arm64-texfmt-unit.c put_fmt_tex: {len, vpage, mips u16, slices u16, ..., stride@+24, blk_h@+0x15+12, mip table @+0x18+12, tag 0x14 record + description}. Identical in both spaces. */
        uint8_t t[512]; memset(t, 0, sizeof t);
        uint64_t tlen = 0x4000, stride = 0x4000; uint32_t tvp = VPN_BUF; uint16_t m16 = 1, s16 = 1;
        memcpy(t, &tlen, 8); memcpy(t + 8, &tvp, 4); memcpy(t + 12, &m16, 2); memcpy(t + 14, &s16, 2); memcpy(t + 24, &stride, 8);
        { uint8_t *mp = t + 12 + 0x18; uint64_t off = 0, row = TEXDIM * 4; uint32_t mw = TEXDIM, mh = TEXDIM, md = 1;
          memcpy(mp, &off, 8); memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
        uint32_t rec = 12 + 0x18 + 36u, tag = 0x14; memcpy(t + rec, &tag, 4);
        uint8_t *d = t + rec + 12; d[0] = 2; d[2] = 70; d[3] = 0;
        uint32_t w = TEXDIM, h = TEXDIM, dep = 1; memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &dep, 4);
        uint16_t m2 = 1, sm = 1, ar = 1; memcpy(d + 16, &m2, 2); memcpy(d + 18, &sm, 2); memcpy(d + 20, &ar, 2);
        uint32_t tsize = rec + 12 + 28; va_write(s, TEXPAGE_VA, t, tsize);
        uint32_t te[3] = { 2u | tsize << 8, (uint32_t)TEXPAGE_VA, 0 }; va_write(s, VA_TBL + REF_T * 12u, te, 12);
    }
}

/* ---- the commands ---- */
static void cmd_0x38(lagfx_protocol_t *p, uint32_t task, uint32_t root) {
    uint8_t b[16] = {0}; uint32_t slot = task << 1; memcpy(b, &slot, 4); memcpy(b + 12, &root, 4);
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h); h.opcode = 0x38; h.length = 12 + 16; h.payload = b; h.payload_size = 16;
    if (!lagfx_define_host_task(p, &h)) { puts("FATAL: 0x38 refused"); exit(2); }
}
static void cmd_0x44(lagfx_protocol_t *p, uint32_t task) {
    uint32_t w[7] = { task, VA_TBL, 0, 0x2000, 0, 0, 0 };   /* objects at VA 0x100, len 0 (unbounded), placement unused */
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h); h.opcode = 0x44; h.length = 12 + 28; h.payload = (const uint8_t *)w; h.payload_size = 28;
    if (!lagfx_define_task_lists(p, &h)) { puts("FATAL: 0x44 refused"); exit(2); }
}
static void cmd_0x20(lagfx_protocol_t *p, uint32_t arg) {   /* channel_compute_dispatcher.c: tasks[arg >> 1] */
    uint32_t tid = arg >> 1;
    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, tid);
    if (t && t->live) t->active_objects.count = 0;
    lagfx_a64_exec_drop_task(p, tid);
}


static uint32_t page_changed(int s) {   /* bytes of the data page (VPN_BUF) of address space s that differ from what build_spaces put there */
    const uint8_t orig = s ? BYTE_B : BYTE_A; const uint8_t *q = va_ptr(s, (uint64_t)VPN_BUF << 14); uint32_t n = 0;
    for (uint32_t i = 0; i < 0x4000; i++) n += q[i] != orig;
    return n;
}
static uint8_t page_byte(int s) { return *va_ptr(s, (uint64_t)VPN_BUF << 14); }

/* ---- observation of the mirror TEXTURE (task, REF_T): identity + the image's actual texels (readback) + the guest-layout copy o->map ---- */
typedef struct { bool ok; uint64_t id; const void *o; VkImage img; VkImageView view; uint8_t map0, texel; bool uniform; } tobs_t;
/* flags: resource list flags for REF_T (1 guest wrote, 2 GPU changes, 4 sync back); clear >= 0: a GPU clear of the whole image to that byte is recorded in the exec (vkCmdClearColorImage); target: target_begin / target_end around it */
static tobs_t observe(lagfx_protocol_t *p, uint32_t task, uint32_t flags, int clear, bool target) {
    tobs_t r; memset(&r, 0, sizeof r);
    uint32_t res[2] = { REF_T, flags };
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, task, (const uint8_t *)res, 1);
    if (!x) return r;
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, REF_T);
    if (o && o->img) {
        r.ok = true; r.id = o->gen; r.o = o; r.img = o->img;
        VkCommandBuffer cb = lagfx_a64_res_cmdbuf(x);
        if (target) { VkImageView v = VK_NULL_HANDLE; uint32_t w = 0, h = 0; if (lagfx_a64_res_target_begin(x, o, &v, &w, &h)) { r.view = v; lagfx_a64_res_target_end(x, o); } }
        if (clear >= 0) {
            VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
            float f = (float)clear / 255.0f; VkClearColorValue cv = { .float32 = { f, f, f, f } };
            VkImageSubresourceRange rng = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cb, o->img, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &rng);
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        }
    }
    lagfx_a64_status_t st = lagfx_a64_res_end(x);
    while (st == LAGFX_A64_PENDING) st = lagfx_a64_res_poll(p, 100);
    if (!r.ok) return r;
    r.map0 = ((const lagfx_a64_obj_t *)r.o)->map[0];
    static uint8_t px[TEXDIM * TEXDIM * 4]; uint32_t w = 0, h = 0;
    if (lagfx_a64_res_readback(p, task, REF_T, px, sizeof px, &w, &h)) {
        r.texel = px[0]; r.uniform = true;
        for (size_t i = 0; i < sizeof px; i++) if (px[i] != px[0]) r.uniform = false;
    } else { r.texel = 0xEE; }   /* readback refused */
    return r;
}

typedef struct { tobs_t old1, old2, old3, new1, new2, new3; uint32_t synced; uint8_t pa, pb; uint32_t chA, chB; } outcome_t;
typedef enum { WB_NONE, WB_SYNC, WB_EXEC4 } wb_t;
typedef struct { int drop_arg; bool root_change, send44; int gpu_clear; /* old task-2 exec clears the image to this byte with flag 2; -1 none */ bool target_new; uint32_t new_flags; wb_t wb; } sc_t;

static outcome_t scenario(const sc_t *sc) {
    build_spaces();
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = g_dev; p->ring_page_shift = 14; p->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE;
    outcome_t out; memset(&out, 0, sizeof out);
    for (uint32_t t = 1; t <= 3; t++) { cmd_0x38(p, t, PFN_ROOT(0)); cmd_0x44(p, t); }
    out.old1 = observe(p, 1, 0, -1, false);
    out.old2 = observe(p, 2, sc->gpu_clear >= 0 ? 2u : 0u, sc->gpu_clear, false);
    out.old3 = observe(p, 3, 0, -1, false);
    if (sc->drop_arg >= 0) cmd_0x20(p, (uint32_t)sc->drop_arg);
    if (sc->root_change) cmd_0x38(p, 2, PFN_ROOT(1));
    if (sc->send44) cmd_0x44(p, 2);
    out.new1 = observe(p, 1, 0, -1, false);
    out.new2 = observe(p, 2, sc->new_flags | (sc->wb == WB_EXEC4 ? 4u : 0u), -1, sc->target_new);
    out.new3 = observe(p, 3, 0, -1, false);
    if (sc->wb == WB_SYNC) { uint32_t ref = REF_T; out.synced = lagfx_a64_res_sync_to_guest(p, 2, &ref, 1); }
    out.pa = page_byte(0); out.pb = page_byte(1); out.chA = page_changed(0); out.chB = page_changed(1);
    return out;   /* p leaked on purpose, like the other tests */
}

static const char *show(const tobs_t *o, char *buf, size_t n) {
    if (!o->ok) snprintf(buf, n, "none");
    else snprintf(buf, n, "id#%llu img=%p view=%p texel=0x%02x%s map0=0x%02x", (unsigned long long)o->id, (void *)o->img, (void *)o->view, o->texel, o->uniform ? "" : "(nonuniform)", o->map0);
    return buf;
}
static void verdict(const char *name, bool cond, bool xfail, const char *assertion, const outcome_t *o, bool pages) {
    char a[160], b[160], pg[96] = "";
    if (pages) snprintf(pg, sizeof pg, " | guest pages: A[0]=0x%02x (%u bytes changed) B[0]=0x%02x (%u bytes changed) synced=%u", o->pa, o->chA, o->pb, o->chB, o->synced);
    const char *v = cond ? (xfail ? "UNEXPECTEDPASS" : "PASS") : (xfail ? "EXPECTEDFAIL" : "FAIL");
    printf("%s: %s | task2 old[%s] -> new[%s]%s%s%s\n", v, name, show(&o->old2, a, sizeof a), show(&o->new2, b, sizeof b), pg, cond ? "" : " | failing assertion: ", cond ? "" : assertion);
    if (cond && xfail) g_unexpected_pass++;
    if (!cond && !xfail) g_failed++;
}
#define FRESH(o) ((o)->new2.ok && (o)->new2.id != (o)->old2.id && (o)->new2.texel == BYTE_B && (o)->new2.map0 == BYTE_B)
#define SAME(o)  ((o)->new2.ok && (o)->new2.id == (o)->old2.id)
#define NEWID(o) ((o)->new2.ok && (o)->new2.id != (o)->old2.id)

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    if (!g_dev) { puts("FATAL: no device"); return 2; }
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    outcome_t o; sc_t sc;
#define FA "new2.id != old2.id && texel == 0xBB && guest-layout copy == 0xBB"

    /* ---- (1) sampled texture, identical descriptors, texels A vs B ---- */
    sc = (sc_t){ -1, false, false, -1, false, 0, WB_NONE }; o = scenario(&sc);
    verdict("S1 control no root change: same texture object, texels A", SAME(&o) && o.new2.texel == BYTE_A && o.new2.map0 == BYTE_A, false, "identity changed or texel != 0xAA without a root change", &o, false);
    sc = (sc_t){ -1, true, true, -1, false, 0, WB_NONE }; o = scenario(&sc);
    verdict("S2 root A->B, same task/ref, no 0x20, with 0x44: new texture from B", FRESH(&o), false, FA, &o, false);
    sc = (sc_t){ -1, true, false, -1, false, 0, WB_NONE }; o = scenario(&sc);
    verdict("S2b root A->B, no 0x20, WITHOUT 0x44", FRESH(&o), false, FA, &o, false);
    sc = (sc_t){ -1, true, true, -1, false, 1, WB_NONE }; o = scenario(&sc);
    verdict("S2u root A->B, 0x44, relisted with flag 0x01 (guest wrote it): new texture from B", FRESH(&o), false, FA, &o, false);
    sc = (sc_t){ 4, true, true, -1, false, 0, WB_NONE }; o = scenario(&sc);   /* slot 4 -> task 2 itself */
    verdict("S3 0x20 arg=4 (drops task 2 itself) then root A->B, 0x44: new texture from B", FRESH(&o), false, FA, &o, false);
    sc = (sc_t){ 2, true, true, -1, false, 0, WB_NONE }; o = scenario(&sc);   /* 0x20 arg=2 -> task 1; then task 2 redefined */
    verdict("S4 0x20 arg=2 (drops task 1) then task 2 root A->B, 0x44: new texture from B", FRESH(&o), false, FA " (task 2's pre-0x20 object survived)", &o, false);
    verdict("S4' same run: task 1 (really dropped) texture rebuilt", o.new1.ok && o.new1.id != o.old1.id && o.new1.texel == BYTE_A, false, "task 1 texture not rebuilt after 0x20 arg=2", &o, false);
    verdict("S5 same run: task 3 (never touched) keeps texture and texels A", o.new3.ok && o.new3.id == o.old3.id && o.new3.texel == BYTE_A, false, "task 3 texture changed although untouched", &o, false);
    sc = (sc_t){ -1, true, true, -1, false, 0, WB_NONE }; o = scenario(&sc);
    verdict("S5b root change of task 2 only: tasks 1 and 3 keep their textures and texels A", o.new1.id == o.old1.id && o.new3.id == o.old3.id && o.new1.texel == BYTE_A && o.new3.texel == BYTE_A, false, "task 1 / 3 texture changed although neither was touched", &o, false);

    /* ---- (2) GPU-written texture (vkCmdClearColorImage to 0xCC, flag 0x02), root change, write-back ---- */
    sc = (sc_t){ -1, false, true, 0xCC, false, 0, WB_SYNC }; o = scenario(&sc);
    verdict("G0 control no root change, GPU clear 0xCC then sync_to_guest: A's pages get 0xCC, B untouched", o.synced == 1 && o.chA == 0x4000 && o.pa == 0xCC && o.chB == 0, false, "write-back without root change did not put 0xCC on every byte of page A / touched page B", &o, true);
    sc = (sc_t){ -1, true, true, 0xCC, false, 0, WB_SYNC }; o = scenario(&sc);
    verdict("G1 GPU clear 0xCC in A, root A->B, sync_to_guest: page B must not receive A-space GPU bytes", o.chB == 0 && NEWID(&o), false, "page B untouched (0 bytes changed) and the texture is a new object", &o, true);
    sc = (sc_t){ -1, true, true, 0xCC, false, 0, WB_EXEC4 }; o = scenario(&sc);
    verdict("G2 same, write-back by exec flag 0x04 after the root change", o.chB == 0 && NEWID(&o), false, "page B untouched (0 bytes changed) and the texture is a new object", &o, true);
    sc = (sc_t){ 4, true, true, 0xCC, false, 0, WB_SYNC }; o = scenario(&sc);
    verdict("G3 0x20 arg=4 (drops task 2) after the GPU clear, root A->B, sync_to_guest: nothing written to B", o.chB == 0, false, "page B received bytes although the old object was dropped by 0x20", &o, true);
    sc = (sc_t){ 2, true, true, 0xCC, false, 0, WB_SYNC }; o = scenario(&sc);
    verdict("G4 0x20 arg=2 (drops task 1) after the GPU clear on task 2, root A->B, sync_to_guest", o.chB == 0 && NEWID(&o), false, "page B untouched (0 bytes changed) and the texture is a new object", &o, true);

    /* ---- (3) render target (target_begin / target_end) object reuse after a root change ---- */
    sc = (sc_t){ -1, false, false, -1, true, 0, WB_NONE }; o = scenario(&sc);
    verdict("R0 control no root change: target_begin gives the same image", SAME(&o) && o.new2.view != VK_NULL_HANDLE && o.new2.texel == BYTE_A, false, "no target view / identity changed / texel != 0xAA", &o, false);
    sc = (sc_t){ -1, true, true, -1, true, 0, WB_NONE }; o = scenario(&sc);
    verdict("R1 root A->B, 0x44: target_begin returns a NEW image (own view) with B's texels", FRESH(&o) && o.new2.view != VK_NULL_HANDLE, false, FA, &o, false);
    sc = (sc_t){ -1, true, true, 0xCC, true, 0, WB_NONE }; o = scenario(&sc);
    verdict("R2 target GPU-cleared 0xCC in A, root A->B, target_begin: new image, content from B not 0xCC", FRESH(&o), false, FA " (old image content 0xCC survives)", &o, false);
    sc = (sc_t){ -1, false, false, 0xCC, true, 0, WB_NONE }; o = scenario(&sc);
    verdict("R3 control no root change, GPU-cleared 0xCC target kept (GPU bytes win over guest A)", SAME(&o) && o.new2.texel == 0xCC, false, "identity changed or GPU bytes lost without a root change", &o, false);

    printf("summary: unexpected_pass=%d failed=%d\n", g_unexpected_pass, g_failed);
    lagfx_device_free(g_dev); free(g_mem);
    return (g_unexpected_pass || g_failed) ? 1 : 0;
}

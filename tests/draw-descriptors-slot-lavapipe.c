/*
 * libapplegfx-vulkan — which guest buffer becomes the vertex shader's mvp: lagfx_build_draw_descriptor_set() on fake guest memory (lavapipe)
 * tests/draw-descriptors-slot-lavapipe.c
 *
 * The PRODUCT function (src/handlers/compute/draw_descriptors.c) is called, not a copy: a fake guest address space (flat RAM behind shell.read_memory, a task page table,
 * object slots in the task heap, placement descriptors {size,pfn,flags}) and a task whose bindings.vertex_buffers[] / pending_pipeline are set the way the command decoder
 * leaves them. The VkBuffer the function binds to descriptor binding 0 is read back and compared with the matrices the guest put in each slot.
 * UberCompositeVertex declares its mvp as [[buffer(1)]] (spv_binding_metal = 1) with stage-in vertex data at slot 0; the old comment in the function says the matrix was
 * once seen at SetVertexBuffers[2]. Both numberings are exercised.
 *
 * ASSERTED (the unambiguous product contract): slot 1 only -> that matrix; slots 1 and 2 both set -> slot 1 (buffer(1)); swapping the two slots' matrices swaps what is
 * bound; a changed offset inside one buffer picks the bytes at that offset; changed guest bytes between two builds are seen by the second build (no stale copy).
 * REPORTED (INFO, not asserted: heuristics the function keeps on purpose): what is bound when slot 1 is empty and only slot 2 has a matrix; what is bound when the AIR
 * metadata is absent (spv_binding_metal = -1) and the stage-in data at slot 0 happens to pass lagfx_looks_like_mvp_matrix().
 * NOT COVERED: setVertexBytes data (draw_emit.c uploads it as vertex streams, not through this function), the commands that fill bindings.* (compute_inner_ops.c), Adreno.
 * Without a Vulkan device the test skips (77).
 * SPDX-License-Identifier: MIT
 */
#include "libapplegfx-vulkan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LAGFX_HAVE_VULKAN
int main(void) { return 77; }
#else
#include <vulkan/vulkan.h>
#include "../src/device.h"
#include "../src/protocol/state.h"
#include "../src/handlers/compute/compute_draw_internal.h"
#include "vulkan/instance.h"
#include "air2spv/spv_reflect.h"

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

#define RAM_BYTES (16u << 20)
static uint8_t *g_ram;
static bool rd_mem(void *o, uint64_t gpa, uint64_t len, void *buf) { (void)o; if (gpa + len > RAM_BYTES) return false; memcpy(buf, g_ram + gpa, (size_t)len); return true; }
static bool wr_mem(void *o, uint64_t gpa, uint64_t len, const void *buf) { (void)o; if (gpa + len > RAM_BYTES) return false; memcpy(g_ram + gpa, buf, (size_t)len); return true; }
static void le32(uint8_t *b, uint32_t v) { for (int i = 0; i < 4; i++) b[i] = (uint8_t)(v >> (8 * i)); }
static void le64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; i++) b[i] = (uint8_t)(v >> (8 * i)); }

/* fake guest layout (all task VAs are identity-mapped for pfn 1..1023, 4 MiB): task root header pfn 0x10, leaf table pfn 0x11, object heap pfn 0x20 (12-byte slots),
 * placement descriptors at 0x30000 + 0x100 * object, buffer data at pfn 0x100 + 0x10 * object (64 KiB apart, so the 64 KiB read of one never sees another) */
#define HEAP_PFN 0x20u
#define DESC_VA(o) (0x30000u + 0x100u * (o))
#define DATA_PFN(o) (0x100u + 0x10u * (o))

static void guest_init(void) {
    memset(g_ram, 0, RAM_BYTES);
    le32(g_ram + 0x10000, 0x11u); le32(g_ram + 0x10004, 1u);               /* header: l1 pfn, levels = 1 (one leaf level) */
    for (uint32_t i = 1; i < 1024; i++) le32(g_ram + 0x11000 + i * 4u, i);  /* VA page i -> GPA page i */
}
/* object `o`: a buffer whose placement descriptor has one range {size, pfn} */
static void guest_object(uint32_t o) {
    uint8_t *s = g_ram + ((uint64_t)HEAP_PFN << 12) + (uint64_t)o * 12u;
    s[0] = 0x01; le64(s + 4, DESC_VA(o));
    uint8_t *d = g_ram + DESC_VA(o);
    le64(d, 0x10000u); le32(d + 8, DATA_PFN(o)); le32(d + 12, 1u);          /* size 64 KiB, pfn, flags = 1 (the CA pool shape) */
}
static uint8_t *obj_data(uint32_t o) { return g_ram + ((uint64_t)DATA_PFN(o) << 12); }

typedef struct { float c[16]; } mat_t;
static void ortho(mat_t *m, float W, float H, float tx, float ty) { memset(m, 0, sizeof *m); m->c[0] = 2.0f / W; m->c[5] = 2.0f / H; m->c[10] = 1.0f; m->c[12] = tx; m->c[13] = ty; m->c[15] = 1.0f; }

static struct lagfx_vk_state *g_vk;
static VkDescriptorSetLayout g_dsl;

/* build the descriptor set for binding 0 and return the first 64 bytes of the VkBuffer bound there; -1 = the function failed */
static int bound64(lagfx_protocol_t *p, lagfx_task_entry_t *t, uint8_t out[64]) {
    uint8_t bno[1] = { 0 }, bkind[1] = { (uint8_t)LAGFX_SPV_BINDING_STORAGE_BUFFER };
    uint64_t cxs[1] = { 0 };
    VkBuffer bufs[8]; VkDeviceMemory mems[8]; uint32_t n = 0;
    VkDescriptorSet ds = lagfx_build_draw_descriptor_set(p, t, g_vk, g_dsl, bno, bkind, cxs, 1, bufs, mems, &n);
    if (ds == VK_NULL_HANDLE || n < 1) return -1;
    void *map = NULL;
    int rc = vkMapMemory(g_vk->device, mems[0], 0, 64, 0, &map) == VK_SUCCESS ? 0 : -1;
    if (rc == 0) { memcpy(out, map, 64); vkUnmapMemory(g_vk->device, mems[0]); }
    for (uint32_t k = 0; k < n; k++) { vkDestroyBuffer(g_vk->device, bufs[k], NULL); vkFreeMemory(g_vk->device, mems[k], NULL); }
    vkFreeDescriptorSets(g_vk->device, g_vk->draw_desc_pool, 1, &ds);
    return rc;
}

static const char *who(const uint8_t *b, const mat_t *A, const mat_t *B, const mat_t *S) {
    if (!memcmp(b, A, 64)) return "A";
    if (!memcmp(b, B, 64)) return "B";
    if (S && !memcmp(b, S, 64)) return "stage-in";
    static const uint8_t z[64];
    if (!memcmp(b, z, 64)) return "zero";
    return "other";
}

static void bind_slot(lagfx_task_entry_t *t, uint32_t slot, uint32_t ref, uint64_t off) {
    t->bindings.vertex_buffers[slot].ref = ref; t->bindings.vertex_buffers[slot].valid = ref != 0; t->bindings.vertex_buffers[slot].offset = off;
}

int main(void) {
    struct lagfx_vk_state *vk = NULL;
    lagfx_device_descriptor_t desc; memset(&desc, 0, sizeof desc);
    desc.shell.read_memory = rd_mem; desc.shell.write_memory = wr_mem;
    if (lagfx_vk_init(&vk, &desc) != LAGFX_OK || !vk || !vk->initialized) { printf("no usable Vulkan device: skip\n"); return 77; }
    if (vk->draw_desc_pool == VK_NULL_HANDLE) { printf("no draw descriptor pool on this device: skip\n"); return 77; }
    g_vk = vk;
    VkDescriptorSetLayoutBinding lb = { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_ALL };
    VkDescriptorSetLayoutCreateInfo li = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb };
    if (vkCreateDescriptorSetLayout(vk->device, &li, NULL, &g_dsl) != VK_SUCCESS) { printf("FAIL: layout\n"); return 1; }

    g_ram = calloc(1, RAM_BYTES);
    lagfx_device_t *dev = calloc(1, sizeof *dev);
    dev->magic = LAGFX_DEVICE_MAGIC; dev->desc = desc; dev->vk = vk;
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = dev; p->protocol_mode = 0;
    lagfx_task_entry_t *t = &p->tasks[0];
    t->live = true; t->id = 1; t->root_page_pfn = 0x10; t->heap_pfn = HEAP_PFN;
    t->pending_pipeline.n_vtx_inputs = 3;                 /* UberCompositeVertex: position, uv, one float */
    for (int i = 0; i < 32; i++) t->pending_pipeline.spv_binding_metal[i] = -1;
    t->pending_pipeline.spv_binding_metal[0] = 1;         /* binding 0 = [[buffer(1)]] (tests/air2spv-arg-bindings-unit.c) */

    guest_init();
    for (uint32_t o = 1; o <= 4; o++) guest_object(o);
    mat_t A, B, S, Z; memset(&Z, 0, sizeof Z);
    ortho(&A, 1920, 1080, -1.0f, -1.0f);                  /* object 2 */
    ortho(&B, 1920, 1080, -0.5f, -0.25f);                 /* object 3 */
    memset(&S, 0, sizeof S); for (int i = 0; i < 16; i++) S.c[i] = 0.25f * (float)(i + 1) / 16.0f;   /* object 1: stage-in floats that pass lagfx_looks_like_mvp_matrix() */
    memcpy(obj_data(1), &S, 64); memcpy(obj_data(2), &A, 64); memcpy(obj_data(3), &B, 64);
    uint8_t got[64];

    printf("draw-descriptors-slot: product function on fake guest memory (A = obj 2, B = obj 3, stage-in = obj 1)\n");

    /* 1. slot 0 stage-in, slot 1 = A only */
    bind_slot(t, 0, 1, 0); bind_slot(t, 1, 2, 0); bind_slot(t, 2, 0, 0);
    CHECK(bound64(p, t, got) == 0, "build failed");
    printf("  slot1=A                         bound: %s\n", who(got, &A, &B, &S));
    CHECK(!memcmp(got, &A, 64), "slot 1 only: expected A, got %s", who(got, &A, &B, &S));

    /* 2. slots 1 and 2 both set: [[buffer(1)]] wins */
    bind_slot(t, 2, 3, 0);
    CHECK(bound64(p, t, got) == 0, "build failed");
    printf("  slot1=A slot2=B                 bound: %s   (AIR: buffer(1) -> A; old comment: [2] -> B)\n", who(got, &A, &B, &S));
    CHECK(!memcmp(got, &A, 64), "slots 1+2: expected A (buffer(1)), got %s", who(got, &A, &B, &S));

    /* 3. swap the matrices between the slots: the bound matrix follows slot 1 */
    bind_slot(t, 1, 3, 0); bind_slot(t, 2, 2, 0);
    CHECK(bound64(p, t, got) == 0, "build failed");
    printf("  slot1=B slot2=A (swapped)       bound: %s\n", who(got, &A, &B, &S));
    CHECK(!memcmp(got, &B, 64), "swapped: expected B, got %s", who(got, &A, &B, &S));

    /* 4. same buffer, offset inside it (A at 0, B at 256) */
    memcpy(obj_data(4), &A, 64); memcpy(obj_data(4) + 256, &B, 64);
    bind_slot(t, 1, 4, 0);
    CHECK(bound64(p, t, got) == 0, "build failed");
    CHECK(!memcmp(got, &A, 64), "offset 0: expected A, got %s", who(got, &A, &B, &S));
    bind_slot(t, 1, 4, 256);
    CHECK(bound64(p, t, got) == 0, "build failed");
    printf("  one buffer, offset 0 then 256   bound: %s at 256\n", who(got, &A, &B, &S));
    CHECK(!memcmp(got, &B, 64), "offset 256: expected B, got %s", who(got, &A, &B, &S));

    /* 5. guest rewrites the bytes between two builds (same ref, same offset): the second build must see the new matrix */
    bind_slot(t, 1, 2, 0);
    CHECK(bound64(p, t, got) == 0 && !memcmp(got, &A, 64), "before rewrite: A");
    memcpy(obj_data(2), &B, 64);
    CHECK(bound64(p, t, got) == 0, "build failed");
    printf("  payload rewritten A -> B        bound: %s\n", who(got, &A, &B, &S));
    CHECK(!memcmp(got, &B, 64), "rewritten payload: expected B, got %s", who(got, &A, &B, &S));
    memcpy(obj_data(2), &A, 64);

    /* CHARACTERIZATION a (asserted so a change is deliberate, and so the mutation script can see these branches): slot 1 empty, matrix only at slot 2.
     * Default = legacy heuristic fallback: the stage-in bytes get bound as "the matrix" (a candidate defect, kept for compatibility, counted as AUTHBIND-MISS).
     * LAGFX_STRICT_BUFFER_SLOT=1 binds nothing instead. */
    bind_slot(t, 1, 0, 0); bind_slot(t, 2, 3, 0);
    uint64_t am0, ac0, am1, ac1;
    lagfx_authbind_stats(&am0, &ac0);
    CHECK(bound64(p, t, got) == 0, "build failed");
    lagfx_authbind_stats(&am1, &ac1);
    CHECK(am1 == am0 + 1, "slot 1 empty: exactly one AUTHBIND-MISS expected, got %llu", (unsigned long long)(am1 - am0));
    CHECK(!strcmp(who(got, &A, &B, &S), "stage-in"), "default with slot 1 empty: characterization is 'stage-in bytes bound' (legacy fallback), got %s", who(got, &A, &B, &S));
    setenv("LAGFX_STRICT_BUFFER_SLOT", "1", 1);
    lagfx_authbind_stats(&am0, &ac0);
    CHECK(bound64(p, t, got) == 0, "build failed");
    lagfx_authbind_stats(&am1, &ac1);
    CHECK(am1 == am0 + 1, "strict: the miss is counted too");
    CHECK(!memcmp(got, &Z, 64), "strict mode: an empty buffer(1) must bind nothing, got %s", who(got, &A, &B, &S));
    bind_slot(t, 1, 2, 0);   /* strict mode does not change a present slot, and no miss is counted */
    lagfx_authbind_stats(&am0, &ac0);
    CHECK(bound64(p, t, got) == 0 && !memcmp(got, &A, 64), "strict mode with slot 1 present: expected A");
    lagfx_authbind_stats(&am1, &ac1);
    CHECK(am1 == am0, "a present slot is not a miss");
    unsetenv("LAGFX_STRICT_BUFFER_SLOT");
    /* a slot flagged valid but with ref 0 is not a usable buffer: same as empty (default: legacy fallback, counted) */
    bind_slot(t, 1, 0, 0); t->bindings.vertex_buffers[1].valid = true; bind_slot(t, 2, 3, 0);
    lagfx_authbind_stats(&am0, &ac0);
    CHECK(bound64(p, t, got) == 0, "build failed");
    lagfx_authbind_stats(&am1, &ac1);
    CHECK(am1 == am0 + 1 && !strcmp(who(got, &A, &B, &S), "stage-in"), "valid slot with ref 0 must count as a miss and not bind object 0, got %s (miss delta %llu)", who(got, &A, &B, &S), (unsigned long long)(am1 - am0));
    t->bindings.vertex_buffers[1].valid = false;

    /* CHARACTERIZATION b: AIR metadata absent, slot 1 = A, slot 2 = B, slot 0 stage-in data passes the mvp signature.
     * Default: the content scan (MTXSCAN) picks the stage-in bytes (a candidate defect for any pipeline without metadata); MTXSCAN disabled: the +1 stage-in skip picks A. */
    t->pending_pipeline.spv_binding_metal[0] = -1;
    bind_slot(t, 1, 2, 0); bind_slot(t, 2, 3, 0);
    CHECK(bound64(p, t, got) == 0, "build failed");
    CHECK(!strcmp(who(got, &A, &B, &S), "stage-in"), "no AIR metadata, mvp-like stage-in: characterization 'stage-in' (MTXSCAN), got %s", who(got, &A, &B, &S));
    setenv("LAGFX_DISABLE_M2_MTXSCAN", "1", 1);
    CHECK(bound64(p, t, got) == 0, "build failed");
    CHECK(!memcmp(got, &A, 64), "no AIR metadata, MTXSCAN off: the +1 stage-in skip must pick slot 1 (A), got %s", who(got, &A, &B, &S));
    unsetenv("LAGFX_DISABLE_M2_MTXSCAN");
    /* c: metadata absent and the stage-in bytes are NOT matrix-like (positions): the scan must not take them, the matrix at slot 1 is found */
    { uint8_t keep[64]; memcpy(keep, obj_data(1), 64);
      float pos[16]; for (int i = 0; i < 16; i++) pos[i] = 100.0f + (float)i * 37.0f;
      memcpy(obj_data(1), pos, 64);
      CHECK(bound64(p, t, got) == 0, "build failed");
      CHECK(!memcmp(got, &A, 64), "no AIR metadata, non-matrix stage-in: expected A, got %s", who(got, &A, &B, &S));
      memcpy(obj_data(1), keep, 64); }

    /* AUTHBIND-CONFLICT: the multi-stream composite family (two float2 stage-in streams at slots 0 and 1, lldb: mvp at slot 2) with an AIR that says buffer(1). The bound bytes follow
     * the AIR (unchanged behaviour), the conflict is counted. A normal pipeline (one stream) is not counted. */
    t->pending_pipeline.spv_binding_metal[0] = 1;
    bind_slot(t, 0, 1, 0); bind_slot(t, 1, 2, 0); bind_slot(t, 2, 3, 0);
    uint64_t m0, c0, m1, c1;
    lagfx_authbind_stats(&m0, &c0);
    t->pending_pipeline.n_vtx_inputs = 3; t->pending_pipeline.vtx_in_comp[0] = 4; t->pending_pipeline.vtx_in_comp[1] = 2;   /* interleaved family: not multi-stream */
    CHECK(bound64(p, t, got) == 0, "build failed");
    lagfx_authbind_stats(&m1, &c1);
    CHECK(c1 == c0, "a non-multi-stream pipeline must not count a conflict (%llu -> %llu)", (unsigned long long)c0, (unsigned long long)c1);
    t->pending_pipeline.vtx_in_comp[0] = 2; t->pending_pipeline.vtx_in_comp[1] = 2;                                            /* pos2 + tex2: multi-stream */
    CHECK(bound64(p, t, got) == 0, "build failed");
    lagfx_authbind_stats(&m1, &c1);
    printf("  multi-stream (pos@0 tex@1 mvp@2), AIR buffer(1)  bound: %s   conflicts counted: %llu\n", who(got, &A, &B, &S), (unsigned long long)(c1 - c0));
    CHECK(c1 == c0 + 1, "multi-stream pipeline with the AIR matrix at buffer(1): expected one AUTHBIND-CONFLICT, got %llu", (unsigned long long)(c1 - c0));
    CHECK(!memcmp(got, &A, 64), "behaviour must be unchanged by the diagnostic (still the AIR slot)");
    t->pending_pipeline.spv_binding_metal[0] = 2;   /* AIR says buffer(2): agrees with the lldb layout, no conflict */
    CHECK(bound64(p, t, got) == 0, "build failed");
    lagfx_authbind_stats(&m1, &c1);
    CHECK(c1 == c0 + 1 && !memcmp(got, &B, 64), "AIR buffer(2) on a multi-stream pipeline: B, no further conflict");

    vkDestroyDescriptorSetLayout(vk->device, g_dsl, NULL);
    printf("%s (%d failure%s)\n", g_fail ? "FAILED" : "PASS", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
#endif

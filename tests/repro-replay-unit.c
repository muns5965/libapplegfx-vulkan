/* pipeline-repro --draw with REAL inputs from a Render Replay capture: the capture draw is found for the bundle (host memory only), lagfx_repro_inputs_ex moves items from SYNTHETIC to REAL,
 * and (lavapipe, skipped without a device) the draw really uses the captured vertex / index data. SPDX-License-Identifier: MIT */
#include "vulkan/repro_draw.h"
#ifndef LAGFX_HAVE_VULKAN
int main(void) { return 77; }
#else
#include "vulkan/instance.h"
#include "vulkan/repro_replay.h"
#include "arm64-exec-run-shaders.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); fails++; } } while (0)

static char g_dir[64];
static void wblob(const char *name, const void *p, size_t n) { char path[200]; snprintf(path, sizeof path, "%s/%s", g_dir, name); FILE *f = fopen(path, "wb"); if (f) { fwrite(p, 1, n, f); fclose(f); } }
static FILE *g_idx;
static void blobline(unsigned id, const char *file, size_t n) { fprintf(g_idx, "cap_blob id=%u file=%s bytes=%zu full=%zu trunc=0 hash=0\n", id, file, n, n); }

static lagfx_repro_input_t *find(lagfx_repro_input_t *in, uint32_t n, const char *item) { for (uint32_t i = 0; i < n; i++) if (!strcmp(in[i].item, item)) return &in[i]; return NULL; }
static int kind(lagfx_repro_input_t *in, uint32_t n, const char *item) { lagfx_repro_input_t *e = find(in, n, item); return e ? (int)e->kind : -1; }

typedef struct { char buf[8192]; } lines_t;
static void emit(void *u, const char *l) { lines_t *s = u; size_t n = strlen(s->buf); snprintf(s->buf + n, sizeof s->buf - n, "%s\n", l); }

/* writes the capture: pass 1 (PW x PH), draw n=7 pipe_ref 9 (indexed or not), vertex buffer ref 5 holding `nv` vec2 vertices, optional index buffer, + (with_binds) a UBO / texture / sampler bind */
static void write_capture(const float *vtx, uint32_t nv, bool indexed, const uint16_t *idx, uint32_t nidx, bool with_binds, uint32_t PW, uint32_t PH, const char *sc) {
    char path[200];
    snprintf(path, sizeof path, "%s/index.txt", g_dir);
    g_idx = fopen(path, "w");
    fprintf(g_idx, "cap_header version=1 byte_order=le\n");
    wblob("vs.bin", k_vs_spv, sizeof k_vs_spv), wblob("fs.bin", k_fs_spv, sizeof k_fs_spv), wblob("vb.bin", vtx, nv * 8u);
    blobline(1, "vb.bin", nv * 8u), blobline(2, "vs.bin", sizeof k_vs_spv), blobline(3, "fs.bin", sizeof k_fs_spv);
    if (indexed) { wblob("ib.bin", idx, nidx * 2u); blobline(4, "ib.bin", nidx * 2u); }
    uint8_t ubo[32]; for (int i = 0; i < 32; i++) ubo[i] = (uint8_t)(i + 1);
    uint8_t tex[4 * 4 * 4]; for (int i = 0; i < 64; i++) tex[i] = (uint8_t)(0xa0 + i);
    if (with_binds) { wblob("ubo.bin", ubo, 32), wblob("tex.bin", tex, sizeof tex); blobline(5, "ubo.bin", 32), blobline(6, "tex.bin", sizeof tex); }
    fprintf(g_idx, "cap_pass id=1 seq=1 exec=1 task=1 w=%u h=%u ncolor=1 depth=0 stencil=0\n", PW, PH);
    fprintf(g_idx, "cap_buf id=1 task=1 ref=5 gen=1 length=%u off=0 len=%u blob=1 pass=1\n", nv * 8u, nv * 8u);
    if (indexed) fprintf(g_idx, "cap_buf id=2 task=1 ref=6 gen=1 length=%u off=0 len=%u blob=4 pass=1\n", nidx * 2u, nidx * 2u);
    if (with_binds) {
        fprintf(g_idx, "cap_buf id=3 task=1 ref=7 gen=1 length=64 off=16 len=32 blob=5 pass=1\n");   /* the blob holds bytes [16, 48) of a 64-byte object */
        fprintf(g_idx, "cap_img id=1 task=1 ref=8 gen=1 vkfmt=37 mtlfmt=70 w=4 h=4 d=1 mips=1 layers=1 bpp=4 layout=tight row=16 blob=6 len=64 pass=1 use=tex\n");
        fprintf(g_idx, "cap_samp id=1 ref=9 gen=1 min=1 mag=0 mip=1 mip_enabled=0 addr_u=2 addr_v=0 addr_w=0 lod_min=0 lod_max=0 lod_bias=0 aniso=1 compare_enable=0 compare_op=0 border=0 unnorm=0\n");
    }
    fprintf(g_idx, "cap_draw n=7 seq=2 skip=- pass=1 task=1 tag=0 prim=3 indexed=%d count=%u instances=1 first_vertex=0 base_vertex=0 base_instance=0 index_start=0 index_type=0 index_off=0 index_buf=%d pipe_ref=9 pipe_hash=1 vs_spv=2 fs_spv=3 "
                    "vtx_buf_slot=0 vtx_buf=1 vtx_off=0 vtx_stride=8 vp=0,0,%u,%u,0,1 sc=%s cull=0 winding=1 nbind=%d\n", indexed, indexed ? nidx : nv, indexed ? 2 : 0, PW, PH, sc, with_binds ? 3 : 0);
    if (with_binds) {
        fprintf(g_idx, "cap_bind draw=7 binding=0 kind=buffer stage=fs idx=0 writable=0 buf=3 off=16 range=32 img=0 samp=0\n");
        fprintf(g_idx, "cap_bind draw=7 binding=23 kind=image stage=fs idx=0 writable=0 buf=0 off=0 range=0 img=1 samp=0\n");
        fprintf(g_idx, "cap_bind draw=7 binding=36 kind=sampler stage=fs idx=0 writable=0 buf=0 off=0 range=0 img=0 samp=1\n");
    }
    fclose(g_idx);
}

static void fill_bundle(lagfx_bundle_t *b) {
    memset(b, 0, sizeof *b);
    b->desc.n_vtx_inputs = 1, b->desc.vtx_in_loc[0] = 0, b->desc.vtx_in_comp[0] = 2, b->desc.vtx_stride = 8, b->desc.color_format = VK_FORMAT_B8G8R8A8_UNORM, b->desc.raster_samples = 1;
    b->vs_bytes = sizeof k_vs_spv, b->fs_bytes = sizeof k_fs_spv;
    b->vs_spv = malloc(b->vs_bytes), b->fs_spv = malloc(b->fs_bytes);
    memcpy(b->vs_spv, k_vs_spv, b->vs_bytes), memcpy(b->fs_spv, k_fs_spv, b->fs_bytes);
    snprintf(b->vs_entry, sizeof b->vs_entry, "main"), snprintf(b->fs_entry, sizeof b->fs_entry, "main");
    b->have_exec = true, b->exec.pipe_ref = 9, b->exec.first_draw = 3;
}

int main(void) {
    snprintf(g_dir, sizeof g_dir, "/tmp/repro-replay-XXXXXX");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); return 1; }
    static lagfx_bundle_t b;
    fill_bundle(&b);
    const float tri_cover[6] = { -1.f, -1.f, 3.f, -1.f, -1.f, 3.f }, tri_off[6] = { 5.f, 5.f, 6.f, 5.f, 5.f, 6.f };
    lagfx_repro_input_t in[LAGFX_REPRO_MAX_INPUTS];
    uint32_t ns0 = 0, ns = 0, n;
    static lagfx_replay_t rp;

    /* ---- 1. host only: the draw is found, the inputs are REAL where the capture is complete ---- */
    write_capture(tri_cover, 3, false, NULL, 0, false, 32, 24, "0,0,0,0");
    CHECK(lagfx_replay_dir_has_capture(g_dir), "dir has capture");
    CHECK(lagfx_replay_load(g_dir, &b, -1, &rp) && rp.ok, "load: %s", rp.why);
    CHECK(rp.draw.n == 7 && rp.draw.count == 3 && rp.pass_w == 32 && rp.pass_h == 24 && rp.vtx_ok && rp.vtx_len == 24 && !memcmp(rp.vtx, tri_cover, 24), "draw / vertex data restored");
    n = lagfx_repro_inputs(&b, in, &ns0);
    CHECK(kind(in, n, "draw arguments") == LAGFX_RI_SYNTHETIC && kind(in, n, "vertex buffer") == LAGFX_RI_SYNTHETIC && kind(in, n, "viewport") == LAGFX_RI_SYNTHETIC, "without a capture: SYNTHETIC");
    n = lagfx_repro_inputs_ex(&b, &rp, in, &ns);
    CHECK(kind(in, n, "draw arguments") == LAGFX_RI_REAL && kind(in, n, "vertex buffer") == LAGFX_RI_REAL && kind(in, n, "viewport") == LAGFX_RI_REAL && kind(in, n, "scissor") == LAGFX_RI_REAL &&
          kind(in, n, "index buffer") == LAGFX_RI_REAL, "capture: draw args / vertex / viewport / scissor / index REAL");
    CHECK(kind(in, n, "render-target size") == LAGFX_RI_REAL && kind(in, n, "attachment initial contents") == LAGFX_RI_SYNTHETIC, "target REAL from the pass; initial contents still SYNTHETIC");
    CHECK(ns == ns0 - 5 || ns < ns0, "fewer SYNTHETIC items (%u -> %u)", ns0, ns);
    { uint32_t w, h; CHECK(lagfx_repro_target_ex(&b, &rp, &w, &h) && w == 32 && h == 24, "target from the capture pass"); }
    /* the shaders must match: a bundle with other SPIR-V gets nothing */
    { lagfx_bundle_t b2 = b; uint8_t sp[sizeof k_fs_spv]; memcpy(sp, k_fs_spv, sizeof sp); sp[sizeof sp - 4] ^= 1; b2.fs_spv = sp;
      static lagfx_replay_t r2; CHECK(!lagfx_replay_load(g_dir, &b2, -1, &r2) && !r2.ok && strstr(r2.why, "SPIR-V"), "different SPIR-V: not used (%s)", r2.why); lagfx_replay_free(&r2); }
    { lagfx_bundle_t b3 = b; b3.exec.pipe_ref = 77; static lagfx_replay_t r3; CHECK(!lagfx_replay_load(g_dir, &b3, -1, &r3) && strstr(r3.why, "pipe_ref"), "other pipe_ref: no draw"); lagfx_replay_free(&r3); }
    { static lagfx_replay_t r4; CHECK(!lagfx_replay_load(g_dir, &b, 99, &r4), "draw number 99 does not exist"); lagfx_replay_free(&r4); CHECK(lagfx_replay_load(g_dir, &b, 7, &r4) && r4.ok, "explicit draw 7"); lagfx_replay_free(&r4); }
    lagfx_replay_free(&rp);

    /* ---- 2. indexed draw + buffer / texture / sampler bindings (host only) ---- */
    const uint16_t idx[3] = { 2, 1, 0 };
    write_capture(tri_cover, 3, true, idx, 3, true, 16, 16, "1,2,3,4");
    lagfx_bundle_t bb = b;
    bb.n_sets = 1, bb.n_dsl = 3;
    bb.dsl[0] = (VkDescriptorSetLayoutBinding){ .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1 };
    bb.dsl[1] = (VkDescriptorSetLayoutBinding){ .binding = 23, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 16 };
    bb.dsl[2] = (VkDescriptorSetLayoutBinding){ .binding = 36, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 16 };
    CHECK(lagfx_replay_load(g_dir, &bb, -1, &rp) && rp.ok && rp.draw.indexed && rp.idx_ok && !memcmp(rp.idx, idx, 6) && rp.nbind == 3, "indexed load: %s", rp.why);
    CHECK(rp.draw.sc[0] == 1 && rp.draw.sc[3] == 4, "scissor parsed");
    const lagfx_replay_bind_t *rb = lagfx_replay_find_bind(&rp, 0);
    CHECK(rb && rb->ok && rb->kind == LAGFX_RB_BUFFER && rb->len == 32 && rb->data[0] == 1 && rb->data[31] == 32, "UBO bytes = the bound window [off 16, +32) of the snapshot");
    rb = lagfx_replay_find_bind(&rp, 23);
    CHECK(rb && rb->ok && rb->kind == LAGFX_RB_IMAGE && rb->w == 4 && rb->h == 4 && rb->vkfmt == 37 && rb->data[0] == 0xa0 && rb->data[63] == (uint8_t)(0xa0 + 63), "texture level 0 pixels");
    rb = lagfx_replay_find_bind(&rp, 36);
    CHECK(rb && rb->ok && rb->kind == LAGFX_RB_SAMPLER && rb->samp.min_filter == 1 && rb->samp.addr_u == 2, "sampler state");
    n = lagfx_repro_inputs_ex(&bb, &rp, in, &ns);
    CHECK(kind(in, n, "uniform/storage buffer contents") == LAGFX_RI_REAL && kind(in, n, "texture contents") == LAGFX_RI_REAL && kind(in, n, "sampler state") == LAGFX_RI_REAL, "buffer / texture / sampler REAL");
    n = lagfx_repro_inputs(&bb, in, &ns0);
    CHECK(kind(in, n, "uniform/storage buffer contents") == LAGFX_RI_SYNTHETIC && kind(in, n, "texture contents") == LAGFX_RI_SYNTHETIC, "same bundle without capture: SYNTHETIC");
    /* an unrestorable binding keeps its class SYNTHETIC: bind a binding the capture does not have */
    bb.dsl[0].binding = 4;
    n = lagfx_repro_inputs_ex(&bb, &rp, in, &ns);
    CHECK(kind(in, n, "uniform/storage buffer contents") == LAGFX_RI_SYNTHETIC && strstr(find(in, n, "uniform/storage buffer contents")->detail, "not in the capture"), "binding missing from the capture -> SYNTHETIC");
    lagfx_replay_free(&rp);

    /* ---- 3. lavapipe: the draw uses the captured data ---- */
    struct lagfx_vk_state *vk = NULL;
    lagfx_device_descriptor_t desc;
    memset(&desc, 0, sizeof desc);
    if (lagfx_vk_init(&vk, &desc) != LAGFX_OK || !vk || !vk->initialized) printf("no usable Vulkan device: GPU part skipped\n");
    else {
        b.desc.caps_enabled = vk->caps_enabled;
        struct { const char *name; const float *v; bool indexed; const char *sc; int expect_changed; const char *needle; } cs[] = {
            { "covering triangle, real", tri_cover, false, "0,0,0,0", 1, "of 768 pixels" },        /* 32x24 target from the capture pass */
            { "off-screen triangle (the synthetic covering one would change the target)", tri_off, false, "0,0,0,0", 0, NULL },
            { "covering triangle, indexed", tri_cover, true, "0,0,0,0", 1, "of 768 pixels" },
            { "covering triangle, scissor 2x3", tri_cover, false, "4,5,2,3", 1, "6 of 768 pixels" },
        };
        for (unsigned i = 0; i < sizeof cs / sizeof cs[0]; i++) {
            write_capture(cs[i].v, 3, cs[i].indexed, idx, 3, false, 32, 24, cs[i].sc);
            static lagfx_replay_t r;
            CHECK(lagfx_replay_load(g_dir, &b, -1, &r) && r.ok, "%s: load %s", cs[i].name, r.why);
            static lines_t L; memset(&L, 0, sizeof L);
            lagfx_repro_draw_io_t io = { .emit = emit, .user = &L, .timeout_ms = 20000, .replay = &r };
            lagfx_repro_draw_result_t res;
            lagfx_repro_draw(vk, &b, vk->empty_layout, VK_NULL_HANDLE, &io, &res);
            CHECK(res.verdict == LAGFX_RD_OK, "%s: verdict %d\n%s", cs[i].name, (int)res.verdict, L.buf);
            CHECK((res.out_changed_mask & 1u) == (unsigned)cs[i].expect_changed, "%s: changed mask %u\n%s", cs[i].name, res.out_changed_mask, L.buf);
            CHECK(strstr(L.buf, "DRAW INPUT draw arguments") && strstr(strstr(L.buf, "DRAW INPUT draw arguments"), "REAL"), "%s: draw arguments reported REAL\n%s", cs[i].name, L.buf);
            if (cs[i].needle) CHECK(strstr(L.buf, cs[i].needle), "%s: expected '%s'\n%s", cs[i].name, cs[i].needle, L.buf);
            CHECK(strstr(L.buf, "DRAW REPLAY: using"), "%s: replay reported", cs[i].name);
            lagfx_replay_free(&r);
        }
        /* control: no capture = the synthetic 64x64 covering triangle changes the target */
        static lines_t L; memset(&L, 0, sizeof L);
        lagfx_repro_draw_io_t io = { .emit = emit, .user = &L, .timeout_ms = 20000 };
        lagfx_repro_draw_result_t res;
        lagfx_repro_draw(vk, &b, vk->empty_layout, VK_NULL_HANDLE, &io, &res);
        CHECK(res.verdict == LAGFX_RD_OK && (res.out_changed_mask & 1u) && strstr(L.buf, "of 4096 pixels"), "control without a capture\n%s", L.buf);
        lagfx_vk_shutdown(vk);
    }
    char cmd[128]; snprintf(cmd, sizeof cmd, "rm -rf %s", g_dir); if (system(cmd)) {}
    if (fails) { fprintf(stderr, "%d check(s) failed\n", fails); return 1; }
    puts("repro-replay unit: all checks passed");
    return 0;
}
#endif

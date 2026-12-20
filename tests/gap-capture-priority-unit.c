/* Gap-capture priority (observation only): the essential data of a post-gap draw (vertex / index / constant buffers, vertex + fragment SPIR-V, bindings, draw meta) has its own budget
 * inside the gap reserve, and the gap passes have their own pass / draw allowance, so that neither large 1920x1080 RGBA16Float images nor an exhausted ordinary named-draw allowance can
 * take them away. The checks are on what the capture FILES hold (vertex bytes, SPIR-V magic, constant-buffer bytes, input-texture meta, output attachment images), not on "N passes taken". */
#define MEM_SIZE (72u << 20)
#define NVPN 3900u
#define main capture_unit_main
#include "arm64-capture-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#define GP_W 1920u
#define GP_H 1080u
#define REF_A   10u      /* colour attachment 0, RGBA16Float 1920x1080 */
#define REF_B   11u      /* colour attachment 1 */
#define REF_TIN 12u      /* the large texture the composite draw reads */
#define REF_CB  13u      /* constant (binding) buffer read by the fragment shader */
#define VPN_A   100u
#define VPN_B   1200u
#define VPN_TIN 2300u
#define VPN_CB  14u
#define GP_IMG_BYTES ((uint64_t)GP_W * GP_H * 8u)   /* 16,588,800 B per image */

static int g_gp;
static VkDescriptorSetLayout g_gp_dsl; static VkPipelineLayout g_gp_pl;
static bool gp_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    if (!resolver(c, p, t, ref, e, out)) return false;
    if (!g_gp) return true;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_gp_dsl) {   /* fragment: binding 0 = sampled image (the large input texture), binding 1 = storage buffer (constants); the trivial MRT shader does not use them, the capture still records them */
        VkDescriptorSetLayoutBinding lb[2] = { { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT },
                                               { .binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = lb };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_gp_dsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_gp_dsl };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_gp_pl) == VK_SUCCESS);
    }
    out->desc.layout = g_gp_pl, out->dsl = g_gp_dsl;
    out->n_bind = 2;
    out->bind[0].binding = 0, out->bind[0].kind = LAGFX_A64_BIND_IMAGE, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
    out->bind[1].binding = 1, out->bind[1].kind = LAGFX_A64_BIND_BUFFER, out->bind[1].stage = 1, out->bind[1].metal_index = 0;
    return true;
}

static void gp_tex(uint32_t ref, uint32_t pay_off, uint32_t vpn0) {
    uint8_t t[220]; memset(t, 0, sizeof t);
    uint64_t tlen = GP_IMG_BYTES; uint32_t tvp = vpn0;
    memcpy(t, &tlen, 8); memcpy(t + 8, &tvp, 4);
    t[12] = 1;
    { uint8_t *mp = t + 12 + 0x18; uint64_t row = GP_W * 8u; uint32_t mw = GP_W, mh = GP_H, md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec = 12 + 0x18 + 36, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 2; d[2] = 115;                         /* RGBA16Float */
    uint32_t w = GP_W, h = GP_H, one = 1;
    memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &one, 4);
    d[16] = 1; d[18] = 1;
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + pay_off, t, tsize);
    entry(ref, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + pay_off);
}
static const uint8_t k_cb_pat[32] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xf0, 0x0f, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
static void gp_objects(void) {
    build_objects();                               /* the small 16x16 targets, the vertex / index buffers and the pipeline refs of the ordinary passes */
    gp_tex(REF_A, 0x500, VPN_A); gp_tex(REF_B, 0x600, VPN_B); gp_tex(REF_TIN, 0x700, VPN_TIN);
    for (uint64_t o = 0; o < GP_IMG_BYTES; o += 8) { uint64_t v = 0x3c003c003c003c00ull ^ (o * 0x9e3779b97f4a7c15ull); memcpy(g_mem + ((uint64_t)(DATA_PFN0 + VPN_TIN) << 14) + o, &v, 8); }   /* non-trivial input */
    va_write((uint64_t)VPN_CB << 14, k_cb_pat, sizeof k_cb_pat);
    put_buffer_object(REF_CB, 0x800, 0x4000, VPN_CB);
}
/* one composite-like pass: two RGBA16Float 1920x1080 attachments, the fragment stage reads the large texture and a constant buffer */
static void gp_pass(lagfx_protocol_t *p, uint16_t load) {
    const uint32_t refs[2] = { REF_A, REF_B }; const uint16_t loads[2] = { load, load }; const double cl[2][4] = { { 1, 0, 0, 1 }, { 0, 0, 1, 1 } };
    cb_reset(); cb_pass_n(refs, loads, cl); cb_viewport(GP_W, GP_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
    { uint8_t r[12]; uint32_t idx = 0, cnt = 1, tr = REF_TIN; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &tr, 4); cb_cmd(114, r, 12); }                                   /* fragment texture 0 */
    { uint8_t r[20]; uint32_t idx = 0, cnt = 1, br = REF_CB; uint64_t off = 0; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &br, 4); memcpy(r + 12, &off, 8); cb_cmd(110, r, 20); }   /* fragment buffer 0 */
    cb_draw(0, 3);
    uint32_t len = cb_finish();
    uint32_t w[3 + 2 * 7 + 4], n = 0;
    const uint32_t res[7][2] = { { REF_A, 2 }, { REF_B, 2 }, { REF_TIN, 1 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { REF_IB, 1 }, { REF_CB, 1 } };
    w[n++] = 1; w[n++] = 7; w[n++] = 1;
    for (int i = 0; i < 7; i++) w[n++] = res[i][0], w[n++] = res[i][1];
    uint64_t off = VA_CMD, l = len;
    memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}

static bool gp_spv_ok(const lagfx_cap_t *c, uint32_t blob) {
    const lagfx_cap_blob_t *b = lagfx_cap_find_blob(c, blob);
    if (!blob || !b || b->bytes < 8) return false;
    size_t n; uint8_t *d = lagfx_cap_read_blob(c, blob, &n);
    bool ok = d && n >= 4 && d[0] == 0x03 && d[1] == 0x02 && d[2] == 0x23 && d[3] == 0x07;   /* SPIR-V magic 0x07230203 */
    free(d); return ok;
}

/* mode 0: default reserve (64 MiB, essential 4, images 60). mode 1: LAGFX_GAPCAP_RESERVE_MB=24 (essential 4, images 20: the images cannot all fit). Both with the ordinary named-draw allowance already spent. */
static void test_gap_priority(int mode) {
    setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE", "0", 1);
    setenv("LAGFX_ARM64_DUMP_PASS", "1,2", 1); setenv("LAGFX_ARM64_DUMP_PASS_DRAWS", "2", 1);     /* two named passes: the named draw allowance (2) is spent before the gap */
    if (mode == 1) setenv("LAGFX_GAPCAP_RESERVE_MB", "24", 1);
    if (mode == 2) setenv("LAGFX_GAPCAP_MAX_PASSES", "1", 1);                                      /* the gap passes' own pass allowance */
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_GAPDIAG_GAP_MS", "100", 1); lagfx_gap_reset(); g_gn = 0; lagfx_gap_set_sink(gl_sink);
    memset(&g_blend, 0, sizeof g_blend);
    g_blend.set = 1, g_blend.enable = 0, g_blend.mrt = 1, g_blend.sf = VK_BLEND_FACTOR_ONE, g_blend.df = VK_BLEND_FACTOR_ZERO, g_blend.saf = VK_BLEND_FACTOR_ONE, g_blend.daf = VK_BLEND_FACTOR_ZERO;
    g_blend.op = g_blend.aop = VK_BLEND_OP_ADD, g_blend.mask = g_blend.mask1 = 0xf;
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); gp_objects(); lagfx_a64_exec_set_pipeline_resolver(p, gp_resolver, NULL);
    g_gp = 0;
    for (int i = 0; i < 2; i++) run_pass(p);                                                       /* passes 1, 2 are named and spend the named draw allowance (2) */
    assert(p->diag2.exec.pipe.cap_draws == 2);
    gap_cmd(1000, 1, 3, 0x38); gap_cmd(1005, 1, 2, 0x44); gap_cmd(2000, 1, 4, 0x0a);
    g_gp = 1;
    gp_pass(p, 2); gp_pass(p, 1);                                                                  /* the two post-gap composite passes */
    for (int i = 0; i < 3; i++) gap_cmd(2010 + (uint64_t)i, 1, 4, 0x08);
    g_gp = 0;
    const uint32_t gap_passes = mode == 2 ? 1u : 2u;
    { const char *cl = gl_find("g7-gap-capture: CLOSED"); char want[64]; snprintf(want, sizeof want, "%u passes taken", gap_passes); assert(cl && strstr(cl, want)); }   /* the window's own count; the files below are what is asserted */
    if (mode != 2) assert(p->diag2.exec.pipe.cap_draws == 2u + gap_passes);                          /* gap draws are taken although the named draw allowance (2) is spent */
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    if (mode == 2) { assert(c && c->ndraws >= 2u + gap_passes); lagfx_cap_free(c); free(p); puts("PASS: gap priority mode 2: LAGFX_GAPCAP_MAX_PASSES=1 limits the gap path to one pass"); goto cleanup; }                          /* the 2nd window pass went to the ordinary budget (not asserted further): the pass allowance cut the gap path to 1 */
    assert(c && c->ndraws == 2u + gap_passes && c->npasses == 2u + gap_passes);
    uint32_t img_dropped = 0, img_stored = 0;
    for (size_t k = 2; k < c->ndraws; k++) {
        const lagfx_cap_draw_t *d = &c->draws[k];
        const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, d->vtx_buf);                              /* vertex buffer bytes */
        assert(vb && vb->blob && vb->ref == REF_VB);
        size_t n; uint8_t *vd = lagfx_cap_read_blob(c, vb->blob, &n);
        const float v[8] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f, 0.0f, 0.0f };
        assert(vd && n >= sizeof v && !memcmp(vd, v, sizeof v)); free(vd);
        assert(gp_spv_ok(c, d->vs_spv) && gp_spv_ok(c, d->fs_spv));                                 /* vertex + fragment SPIR-V */
        assert(d->nbind == 2 && d->vp[2] == (float)GP_W && d->vp[3] == (float)GP_H && d->n_vtx_in == 1 && d->vtx_stride == 8);   /* draw meta */
        bool saw_img = false, saw_cb = false;
        for (uint32_t b = 0; b < d->nbind; b++) {
            const lagfx_cap_bind_t *bd = &c->binds[d->first_bind + b];
            if (!strcmp(bd->kind, "image")) {                                                       /* the large input texture: meta present (its blob is image-budget data) */
                const lagfx_cap_img_t *im = lagfx_cap_find_img(c, bd->img);
                assert(im && im->ref == REF_TIN && im->w == GP_W && im->h == GP_H && im->bpp == 8); saw_img = true;
                if (im->blob) { img_stored++; } else img_dropped++;
            } else if (!strcmp(bd->kind, "buffer")) {                                               /* the constant buffer: bytes present */
                const lagfx_cap_buf_t *cb = lagfx_cap_find_buf(c, bd->buf);
                assert(cb && cb->ref == REF_CB && cb->blob);
                size_t n2; uint8_t *cd = lagfx_cap_read_blob(c, cb->blob, &n2);
                assert(cd && n2 >= sizeof k_cb_pat && !memcmp(cd, k_cb_pat, sizeof k_cb_pat)); free(cd); saw_cb = true;
            }
        }
        assert(saw_img && saw_cb);
    }
    for (size_t k = 2; k < c->natts; k++) {                                                          /* attachments: 2 per gap pass, 1920x1080 RGBA16Float; pre / post images are IMAGE-budget data (may be dropped once the images fill their share) */
        const lagfx_cap_att_t *a = &c->atts[k];
        assert(a->w == GP_W && a->h == GP_H && a->bpp == 8);
        const uint32_t ids[2] = { a->pre, a->post };
        for (int j = 0; j < 2; j++) {
            if (j == 0 && a->load == 2u) { continue; }                                               /* a cleared attachment has no pre-image to keep */
            const lagfx_cap_img_t *im = lagfx_cap_find_img(c, ids[j]);
            if (!ids[j]) { img_dropped++; continue; }                                                 /* the image snapshot budget (the same share) refused the copy: no record at all (unchanged behaviour) */
            assert(im && im->w == GP_W && im->h == GP_H);                                            /* a written record carries its meta */
            if (im->blob) { const lagfx_cap_blob_t *bl = lagfx_cap_find_blob(c, im->blob); assert(bl && bl->hash && bl->bytes == GP_IMG_BYTES); img_stored++; } else img_dropped++;
        }
    }
    assert(c->natts == 2u + 2u * gap_passes);
    /* the image budget: all stored gap image blobs together stay inside reserve - essential; essentials were never charged to it */
    uint64_t blob_total = 0; for (size_t k = 0; k < c->nblobs; k++) if (c->blobs[k].bytes >= GP_IMG_BYTES) blob_total += c->blobs[k].bytes;
    const uint64_t img_budget = (mode == 1 ? 20ull : 60ull) << 20;
    assert(blob_total <= img_budget);
    if (mode == 1) assert(img_dropped > 0);                                       /* the reserve was exhausted by images, the essential data above is still all there */
    if (mode == 0) assert(blob_total >= 2 * GP_IMG_BYTES);
    lagfx_cap_free(c); free(p);
    printf("PASS: gap priority mode %d: vertex / SPIR-V / constant buffer / bindings / draw meta present, image blobs %llu B of %llu B budget (%u dropped), named draws spent\n", mode, (unsigned long long)blob_total, (unsigned long long)img_budget, img_dropped);
cleanup:
    unsetenv("LAGFX_ARM64_DUMP_FOCUS"); unsetenv("LAGFX_ARM64_DUMP_COMPOSITE"); unsetenv("LAGFX_ARM64_DUMP_PASS"); unsetenv("LAGFX_ARM64_DUMP_PASS_DRAWS"); unsetenv("LAGFX_GAPCAP_RESERVE_MB"); unsetenv("LAGFX_GAPCAP_MAX_PASSES"); unsetenv("LAGFX_GAPDIAG_GAP_MS");
    lagfx_gap_set_sink(NULL); lagfx_gap_reset(); cap_env_off(); memset(&g_blend, 0, sizeof g_blend);
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    for (int mode = 0; mode < 3; mode++) test_gap_priority(mode);
    if (g_gp_pl) vkDestroyPipelineLayout(g_dev->vk->device, g_gp_pl, NULL);
    if (g_gp_dsl) vkDestroyDescriptorSetLayout(g_dev->vk->device, g_gp_dsl, NULL);
    if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
    if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
    if (g_fs_mrt) vkDestroyShaderModule(g_dev->vk->device, g_fs_mrt, NULL);
    lagfx_device_free(g_dev);
    free(g_mem);
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif

/* ARM64 compute dispatch, field level (docs/field-audit-compute.md): the fields of a type-1 segment with NON-default values, executed through the real exec path on lavapipe against a CPU model that is
 * independent of the executor. Kernels are hand-written SPIR-V (tests/arm64-compute-fields-{idk,tgk}.spvasm) injected through the compute resolver (the AIR path is not exercised here); the guest-visible
 * result is read from guest memory after the flag-0x04 write-back. Wire layouts of the records are the ASSUMED ones of arm64_compute.h (nothing here is device-verified); Metal semantics in the model are INFER:
 *   - thread_position_in_grid = global invocation id, thread_index_in_threadgroup = LocalInvocationIndex = (z * ly + y) * lx + x;
 *   - a threadgroup memory length is a byte count; a length that is 0, not a multiple of the element size, or absent for a kernel that needs one is refused and counted (skip_tgmem), never guessed;
 *   - a zero-sized grid runs nothing (Metal: no-op); it is counted as skip_local here (documented, not drawn from Metal).
 * SPDX-License-Identifier: MIT */
#define main compute_unit_main
#include "arm64-compute-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "arm64-compute-fields-shaders.h"
#define P_IDK 3u
#define P_TGK 4u
#define P_CMP 5u
#define REF_I REF_IN
#define REF_O REF_OUT
static unsigned g_fail, g_cases;
static bool fields_resolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx; (void)p; (void)task;
    const uint32_t *s; size_t n;
    memset(out, 0, sizeof *out);
    if (ref == P_IDK) s = k_cf_idk_spv, n = sizeof k_cf_idk_spv;
    else if (ref == P_TGK) s = k_cf_tgk_spv, n = sizeof k_cf_tgk_spv;
    else if (ref == P_CMP) s = k_cmp_spv, n = sizeof k_cmp_spv;
    else return false;
    out->spv = malloc(n); memcpy(out->spv, s, n); out->spv_len = n; strcpy(out->entry, "main");
    if (ref == P_CMP) {
        out->n_bind = 2;
        out->bind[0] = (lagfx_a64_bind_t){ .binding = 0, .kind = LAGFX_A64_BIND_BUFFER, .metal_index = 0, .writable = 0 };
        out->bind[1] = (lagfx_a64_bind_t){ .binding = 1, .kind = LAGFX_A64_BIND_BUFFER, .metal_index = 1, .writable = 1 };
    } else {
        out->n_bind = 1;
        out->bind[0] = (lagfx_a64_bind_t){ .binding = 0, .kind = LAGFX_A64_BIND_BUFFER, .metal_index = 0, .writable = 1 };
    }
    return true;
}
static void rec_bufn(uint32_t first, uint32_t n, const uint32_t *refs, const uint64_t *offs) {
    uint8_t r[8 + 12 * 4]; w32(r, first); w32(r + 4, n);
    for (uint32_t i = 0; i < n; i++) w32(r + 8 + 12 * i, refs[i]), w64(r + 12 + 12 * i, offs[i]);
    rec(203, r, 8 + 12 * n);
}
static void rec_disp3(uint32_t tag, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t t0, uint64_t t1, uint64_t t2) {
    uint8_t r[48]; w64(r, a0); w64(r + 8, a1); w64(r + 16, a2); w64(r + 24, t0); w64(r + 32, t1); w64(r + 40, t2); rec(tag, r, 48);
}
static void rec_tg(uint64_t len, uint32_t idx) { uint8_t r[12]; w64(r, len); w32(r + 8, idx); rec(211, r, 12); }
static void rec_off(uint32_t idx, uint64_t off) { uint8_t r[12]; w32(r, idx); w64(r + 4, off); rec(207, r, 12); }

static uint32_t g_in[4096], g_out[4096];
static lagfx_protocol_t *begin(void) {
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_buffer_object(REF_I, 0x000, 0x4000, VPN_IN); put_buffer_object(REF_O, 0x020, 0x4000, VPN_OUT);
    for (uint32_t i = 0; i < 4096; i++) g_in[i] = i * 11u + 1u;
    va_write((uint64_t)VPN_IN << 14, g_in, sizeof g_in);
    memset(g_out, 0xEE, sizeof g_out); va_write((uint64_t)VPN_OUT << 14, g_out, sizeof g_out);
    const uint32_t pr[3] = { P_IDK, P_TGK, P_CMP };
    for (int i = 0; i < 3; i++) { uint8_t pl[16] = {0}; w32(pl, 0x33); w32(pl + 4, 16); w32(pl + 8, pr[i]); va_write(VA_PAY + 0x100 + 0x20u * (uint32_t)i, pl, 16); entry(pr[i], LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x100 + 0x20u * (uint32_t)i); }
    lagfx_a64_exec_set_compute_resolver(p, fields_resolver, NULL);
    g_segn = 8;
    return p;
}
static void run(lagfx_protocol_t *p) {
    put_seg(1);
    exec_compute(p, 1, g_segn);
    memcpy(g_out, g_mem + ((uint64_t)(DATA_PFN0 + VPN_OUT) << 14), sizeof g_out);
}
typedef struct { uint64_t dispatches, groups, nonuniform, local, tgmem, unbound, unaligned, pipe_build, bad_rec, rec_unsupported, rec_ignored, rec_bad; } want_t;
static void finish(lagfx_protocol_t *p, const char *what, const want_t *w, const uint32_t *want_out, uint32_t n_want_prefix) {
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    unsigned bad = 0;
    for (uint32_t i = 0; i < 4096; i++) {
        const uint32_t exp = i < n_want_prefix && want_out ? want_out[i] : 0xEEEEEEEEu;
        if (g_out[i] != exp && bad++ < 3) fprintf(stderr, "  [%s] word %u got %08x want %08x\n", what, i, g_out[i], exp);
    }
    const bool ctr = C->dispatches == w->dispatches && C->groups == w->groups && C->skip_nonuniform == w->nonuniform && C->skip_local == w->local && C->skip_tgmem == w->tgmem &&
                     C->skip_unbound == w->unbound && C->skip_unaligned == w->unaligned && C->skip_pipe_build == w->pipe_build && C->skip_bad_rec == w->bad_rec &&
                     C->rec_unsupported == w->rec_unsupported && C->rec_ignored == w->rec_ignored && C->rec_bad == w->rec_bad;
    if (!ctr) fprintf(stderr, "  [%s] counters: dispatches=%llu groups=%llu nonuniform=%llu local=%llu tgmem=%llu unbound=%llu unaligned=%llu pipe_build=%llu bad_rec=%llu rec_unsupported=%llu rec_ignored=%llu rec_bad=%llu\n", what,
                      (unsigned long long)C->dispatches, (unsigned long long)C->groups, (unsigned long long)C->skip_nonuniform, (unsigned long long)C->skip_local, (unsigned long long)C->skip_tgmem, (unsigned long long)C->skip_unbound,
                      (unsigned long long)C->skip_unaligned, (unsigned long long)C->skip_pipe_build, (unsigned long long)C->skip_bad_rec, (unsigned long long)C->rec_unsupported, (unsigned long long)C->rec_ignored, (unsigned long long)C->rec_bad);
    g_cases++;
    if (bad || !ctr) { g_fail++; fprintf(stderr, "FAIL %s (%u wrong words, counters %s)\n", what, bad, ctr ? "ok" : "differ"); }
    pfree(p);
}

/* ---- IDK model ---- */
static uint32_t idk_model(uint32_t *o, uint32_t gx, uint32_t gy, uint32_t gz, uint32_t lx, uint32_t ly, uint32_t lz, uint32_t base) {
    const uint32_t nx = gx * lx, ny = gy * ly, nz = gz * lz;
    for (uint32_t z = 0; z < nz; z++) for (uint32_t y = 0; y < ny; y++) for (uint32_t x = 0; x < nx; x++) {
        const uint32_t li = ((z % lz) * ly + (y % ly)) * lx + (x % lx);
        o[base + (z * ny + y) * nx + x] = x | y << 8 | z << 16 | li << 24;
    }
    return nx * ny * nz;
}
static void idk_case(const char *what, uint32_t tag, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t t0, uint64_t t1, uint64_t t2, bool concurrent, want_t w, bool runs) {
    lagfx_protocol_t *p = begin();
    rec_pipe(P_IDK); { const uint32_t r = REF_O; const uint64_t o = 0; rec_bufn(0, 1, &r, &o); }
    if (concurrent) { uint8_t r[4]; w32(r, 1); rec(219, r, 4); }
    rec_disp3(tag, a0, a1, a2, t0, t1, t2);
    run(p);
    static uint32_t m[4096]; uint32_t n = 0;
    if (runs) {
        const bool th = tag == 202;
        const uint32_t gx = th ? (uint32_t)(a0 / t0) : (uint32_t)a0, gy = th ? (uint32_t)(a1 / t1) : (uint32_t)a1, gz = th ? (uint32_t)(a2 / t2) : (uint32_t)a2;
        n = idk_model(m, gx, gy, gz, (uint32_t)t0, (uint32_t)t1, (uint32_t)t2, 0);
        w.groups = (uint64_t)gx * gy * gz;
    }
    finish(p, what, &w, m, n);
}
static void test_grid(void) {
    const want_t ok = { .dispatches = 1 };
    idk_case("dispatchThreadgroups 3x2x2 groups, 4x2x2 threads", 200, 3, 2, 2, 4, 2, 2, false, ok, true);
    idk_case("dispatchThreadgroups 1 group of 8x4x2", 200, 1, 1, 1, 8, 4, 2, false, ok, true);
    idk_case("dispatchThreadgroups 5 groups of 1x1x1", 200, 5, 1, 1, 1, 1, 1, false, ok, true);
    idk_case("dispatchThreadgroups 2x3x1 groups, 16x1x1", 200, 2, 3, 1, 16, 1, 1, false, ok, true);
    idk_case("dispatchThreadgroups 1x2x3 groups, 1x1x4", 200, 1, 2, 3, 1, 1, 4, false, ok, true);
    idk_case("dispatchThreads 12x4x2 / 4x2x2", 202, 12, 4, 2, 4, 2, 2, false, ok, true);
    idk_case("dispatchThreads 8x8x1 / 4x4x1", 202, 8, 8, 1, 4, 4, 1, false, ok, true);
    idk_case("dispatchType concurrent (tag 219 = 1): same result", 202, 12, 4, 2, 4, 2, 2, true, ok, true);
    want_t nu = { .nonuniform = 1 };
    idk_case("dispatchThreads 10x4x2 / 4x2x2: non-uniform in x, refused", 202, 10, 4, 2, 4, 2, 2, false, nu, false);
    idk_case("dispatchThreads 12x4x3 / 4x2x2: non-uniform in z, refused", 202, 12, 4, 3, 4, 2, 2, false, nu, false);
    idk_case("dispatchThreads 12x5x2 / 4x2x2: non-uniform in y, refused", 202, 12, 5, 2, 4, 2, 2, false, nu, false);
    want_t lo = { .local = 1 };
    idk_case("dispatchThreadgroups with a zero group count in y: runs nothing (counted skip_local)", 200, 3, 0, 1, 4, 1, 1, false, lo, false);
    idk_case("dispatchThreadgroups with a zero threadgroup size in z: refused", 200, 3, 1, 1, 4, 1, 0, false, lo, false);
    idk_case("dispatchThreads with a zero grid in x: refused", 202, 0, 4, 1, 4, 1, 1, false, lo, false);
    idk_case("threadgroup 2048x1x1 over maxComputeWorkGroupSize / invocations: refused", 200, 1, 1, 1, 2048, 1, 1, false, lo, false);
    idk_case("threadgroup 33x33x1 = 1089 invocations > 1024: refused", 200, 1, 1, 1, 33, 33, 1, false, lo, false);
    idk_case("threadgroup size above 32 bits: refused", 200, 1, 1, 1, 0x100000001ull, 1, 1, false, lo, false);
    idk_case("group count above 32 bits: refused", 200, 0x100000001ull, 1, 1, 1, 1, 1, false, lo, false);
    const uint32_t lim = g_dev->vk->phys_props.limits.maxComputeWorkGroupCount[2];
    if (lim < 0x7fffffffu) idk_case("group count one above maxComputeWorkGroupCount[2]: refused", 200, 1, 1, (uint64_t)lim + 1u, 1, 1, 1, false, lo, false);
    /* indirect dispatches have no layout: counted, not executed, and they do not taint the state: the direct dispatch after them runs */
    for (int k = 0; k < 2; k++) {
        lagfx_protocol_t *p = begin();
        rec_pipe(P_IDK); { const uint32_t r = REF_O; const uint64_t o = 0; rec_bufn(0, 1, &r, &o); }
        { uint8_t r[16] = {0}; w32(r, 1); rec(k ? 230 : 201, r, 16); }
        rec_disp3(200, 2, 1, 1, 4, 1, 1);
        run(p);
        static uint32_t m[4096]; const uint32_t n = idk_model(m, 2, 1, 1, 4, 1, 1, 0);
        want_t w = { .dispatches = 1, .groups = 2, .rec_unsupported = 1 };
        finish(p, k ? "indirect dispatchThreads (230) skipped, counted, next direct dispatch runs" : "indirect dispatchThreadgroups (201) skipped, counted, next direct dispatch runs", &w, m, n);
    }
}

/* ---- buffers: CMP kernel o[g] = a[g] * 3 + 7 with binding 0 = in (Metal slot 0), binding 1 = out (slot 1) ---- */
static void cmp_model(uint32_t *o, uint32_t in_off, uint32_t out_off, uint32_t n) { for (uint32_t g = 0; g < n; g++) o[out_off / 4u + g] = g_in[in_off / 4u + g] * 3u + 7u; }
static void test_buffers(void) {
    const VkDeviceSize al = g_dev->vk->phys_props.limits.minStorageBufferOffsetAlignment ? g_dev->vk->phys_props.limits.minStorageBufferOffsetAlignment : 1;
    static uint32_t m[4096];
    {   lagfx_protocol_t *p = begin(); memset(m, 0xEE, sizeof m);
        rec_pipe(P_CMP); { const uint32_t r[2] = { REF_I, REF_O }; const uint64_t o[2] = { 0x400, 0x800 }; rec_bufn(0, 2, r, o); } rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p); cmp_model(m, 0x400, 0x800, 256); want_t w = { .dispatches = 1, .groups = 4 }; finish(p, "buffer offsets 0x400 (in) / 0x800 (out) in one tag-203 record", &w, m, 0x800 / 4 + 256);
    }
    {   lagfx_protocol_t *p = begin(); memset(m, 0xEE, sizeof m);
        rec_pipe(P_CMP); { const uint32_t r = REF_I; const uint64_t o = 0x100; rec_bufn(0, 1, &r, &o); } { const uint32_t r = REF_O; const uint64_t o = 0; rec_bufn(1, 1, &r, &o); }
        rec_off(1, 0xc00); rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p); cmp_model(m, 0x100, 0xc00, 256); want_t w = { .dispatches = 1, .groups = 4 }; finish(p, "tag 207 setBufferOffset overrides the offset of tag 203 (out 0 -> 0xc00)", &w, m, 0xc00 / 4 + 256);
    }
    {   lagfx_protocol_t *p = begin(); memset(m, 0xEE, sizeof m);
        rec_pipe(P_CMP); { const uint32_t r[2] = { REF_I, REF_O }; const uint64_t o[2] = { 0, 0 }; rec_bufn(0, 2, r, o); }
        rec_off(9, 0x400); rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p); cmp_model(m, 0, 0, 256); want_t w = { .dispatches = 1, .groups = 4, .rec_ignored = 1 }; finish(p, "tag 207 for a slot that is not bound: dropped (counted), nothing moves", &w, m, 256);
    }
    {   lagfx_protocol_t *p = begin(); memset(m, 0xEE, sizeof m);   /* a tag 207 BEFORE the buffer is bound does not stick to the binding made later */
        rec_pipe(P_CMP); rec_off(1, 0x400); { const uint32_t r[2] = { REF_I, REF_O }; const uint64_t o[2] = { 0, 0x40 }; rec_bufn(0, 2, r, o); }
        rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p); cmp_model(m, 0, 0x40, 256); want_t w = { .dispatches = 1, .groups = 4, .rec_ignored = 1 }; finish(p, "tag 207 before the bind is dropped; the later bind's offset 0x40 is used", &w, m, 0x40 / 4 + 256);
    }
    {   lagfx_protocol_t *p = begin(); memset(m, 0xEE, sizeof m);   /* rebind between two dispatches of one segment: each dispatch sees the state at its own record */
        rec_pipe(P_CMP); { const uint32_t r[2] = { REF_I, REF_O }; const uint64_t o[2] = { 0, 0 }; rec_bufn(0, 2, r, o); } rec_disp3(200, 4, 1, 1, 64, 1, 1);
        { const uint32_t r = REF_O; const uint64_t o = 0x1000; rec_bufn(1, 1, &r, &o); } { const uint32_t r = REF_I; const uint64_t o = 0x800; rec_bufn(0, 1, &r, &o); } rec_disp3(200, 2, 1, 1, 64, 1, 1);
        run(p); cmp_model(m, 0, 0, 256); cmp_model(m, 0x800, 0x1000, 128); want_t w = { .dispatches = 2, .groups = 6 }; finish(p, "two dispatches, buffers rebound in between (out 0 then 0x1000, in 0 then 0x800)", &w, m, 0x1000 / 4 + 128);
    }
    {   lagfx_protocol_t *p = begin(); memset(m, 0xEE, sizeof m);   /* a kernel switch inside one segment: the second dispatch uses the other pipeline with slot 0 re-pointed */
        rec_pipe(P_CMP); { const uint32_t r[2] = { REF_I, REF_O }; const uint64_t o[2] = { 0, 0 }; rec_bufn(0, 2, r, o); } rec_disp3(200, 4, 1, 1, 64, 1, 1);
        rec_pipe(P_IDK); { const uint32_t r = REF_O; const uint64_t o = 0x2000; rec_bufn(0, 1, &r, &o); } rec_disp3(200, 2, 2, 1, 2, 2, 2);
        run(p); cmp_model(m, 0, 0, 256); idk_model(m, 2, 2, 1, 2, 2, 2, 0x2000 / 4); want_t w = { .dispatches = 2, .groups = 4 + 4 }; finish(p, "two kernels in one segment (setPipelineState between dispatches)", &w, m, 0x2000 / 4 + 4 * 4 * 2);
    }
    {   lagfx_protocol_t *p = begin();   /* a slot that was never bound */
        rec_pipe(P_CMP); { const uint32_t r = REF_O; const uint64_t o = 0; rec_bufn(1, 1, &r, &o); } rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p); want_t w = { .unbound = 1 }; finish(p, "input slot 0 never bound: refused (skip_unbound)", &w, NULL, 0);
    }
    {   lagfx_protocol_t *p = begin();   /* offset == buffer length */
        rec_pipe(P_CMP); { const uint32_t r[2] = { REF_I, REF_O }; const uint64_t o[2] = { 0, 0x4000 }; rec_bufn(0, 2, r, o); } rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p); want_t w = { .unbound = 1 }; finish(p, "offset equal to the buffer length: refused (skip_unbound)", &w, NULL, 0);
    }
    {   lagfx_protocol_t *p = begin();   /* ref 0 = unbind */
        rec_pipe(P_CMP); { const uint32_t r[2] = { REF_I, REF_O }; const uint64_t o[2] = { 0, 0 }; rec_bufn(0, 2, r, o); } { const uint32_t r = 0; const uint64_t o = 0; rec_bufn(0, 1, &r, &o); } rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p); want_t w = { .unbound = 1 }; finish(p, "slot 0 bound then re-bound to ref 0: unbound, refused", &w, NULL, 0);
    }
    for (uint32_t off = 4; off <= 16; off += 12) {   /* offsets 4 and 16: valid for Metal compute (4-byte aligned), run only where the device's storage-buffer offset alignment allows them */
        lagfx_protocol_t *p = begin(); memset(m, 0xEE, sizeof m);
        rec_pipe(P_CMP); { const uint32_t r[2] = { REF_I, REF_O }; const uint64_t o[2] = { off, 0 }; rec_bufn(0, 2, r, o); } rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p);
        const bool ok = off % al == 0;
        if (ok) cmp_model(m, off, 0, 256);
        want_t w = ok ? (want_t){ .dispatches = 1, .groups = 4 } : (want_t){ .unaligned = 1 };
        finish(p, off == 4 ? "input offset 4 (device alignment decides: refused as skip_unaligned when not a multiple)" : "input offset 16 (device alignment decides)", &w, ok ? m : NULL, ok ? 256 : 0);
    }
}

/* ---- threadgroup memory (tag 211) with the TGK kernel: scratch[] elements are 4 bytes, SpecId 3 = length ---- */
static void tg_model(uint32_t *o, uint32_t base, uint32_t groups, uint32_t len_elems) { for (uint32_t g = 0; g < groups; g++) for (uint32_t l = 0; l < 64; l++) o[base + g * 64 + l] = g * 1000u + (l + 1u) % 64u + len_elems * 100000u; }
static void test_tgmem(void) {
    static uint32_t m[4096];
    const uint64_t shared = g_dev->vk->phys_props.limits.maxComputeSharedMemorySize;
    struct { const char *what; bool set; uint64_t len; uint32_t idx; int expect; } L[] = {   /* expect: 0 runs, 1 skip_tgmem, 2 skip_pipe_build */
        { "threadgroup memory 256 bytes = 64 elements", true, 256, 0, 0 },
        { "threadgroup memory 512 bytes = 128 elements", true, 512, 0, 0 },
        { "threadgroup memory 4096 bytes = 1024 elements", true, 4096, 0, 0 },
        { "length 258 (not a multiple of the 4-byte element): refused", true, 258, 0, 1 },
        { "length 0: refused", true, 0, 0, 1 },
        { "no tag 211 for a kernel with a threadgroup argument: refused", false, 0, 0, 1 },
        { "length given for index 1, the kernel's argument is index 0: refused", true, 256, 1, 1 },
        { "length 1 << 40: refused (element count above 32 bits)", true, 1ull << 40, 0, 1 },
    };
    for (unsigned i = 0; i < sizeof L / sizeof *L; i++) {
        lagfx_protocol_t *p = begin(); memset(m, 0xEE, sizeof m);
        rec_pipe(P_TGK); { const uint32_t r = REF_O; const uint64_t o = 0; rec_bufn(0, 1, &r, &o); }
        if (L[i].set) rec_tg(L[i].len, L[i].idx);
        rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p);
        want_t w = L[i].expect == 0 ? (want_t){ .dispatches = 1, .groups = 4 } : (want_t){ .tgmem = 1 };
        if (L[i].expect == 0) tg_model(m, 0, 4, (uint32_t)(L[i].len / 4u));
        finish(p, L[i].what, &w, L[i].expect == 0 ? m : NULL, L[i].expect == 0 ? 256 : 0);
    }
    {   /* a length over the device's shared memory: the pipeline cannot be built; refused (skip_pipe_build), never clamped */
        const uint64_t len = (shared + 4096u) & ~15ull;
        lagfx_protocol_t *p = begin();
        rec_pipe(P_TGK); { const uint32_t r = REF_O; const uint64_t o = 0; rec_bufn(0, 1, &r, &o); } rec_tg(len, 0); rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p); want_t w = { .pipe_build = 1 }; finish(p, "length above maxComputeSharedMemorySize: refused (skip_pipe_build)", &w, NULL, 0);
    }
    {   /* the length is part of the pipeline: two dispatches of one segment with 256 and 512 bytes get their own specialization */
        lagfx_protocol_t *p = begin(); memset(m, 0xEE, sizeof m);
        rec_pipe(P_TGK); { const uint32_t r = REF_O; const uint64_t o = 0; rec_bufn(0, 1, &r, &o); } rec_tg(256, 0); rec_disp3(200, 4, 1, 1, 64, 1, 1);
        { const uint32_t r = REF_O; const uint64_t o = 0x1000; rec_bufn(0, 1, &r, &o); } rec_tg(512, 0); rec_disp3(200, 2, 1, 1, 64, 1, 1);
        run(p); tg_model(m, 0, 4, 64); tg_model(m, 0x1000 / 4, 2, 128); want_t w = { .dispatches = 2, .groups = 6 }; finish(p, "two dispatches with different threadgroup lengths (256 then 512) in one segment", &w, m, 0x1000 / 4 + 128);
    }
    {   /* a length for a kernel without threadgroup arguments is harmless */
        lagfx_protocol_t *p = begin(); static uint32_t mm[4096];
        rec_pipe(P_IDK); { const uint32_t r = REF_O; const uint64_t o = 0; rec_bufn(0, 1, &r, &o); } rec_tg(1024, 3); rec_disp3(200, 2, 1, 1, 4, 1, 1);
        run(p); const uint32_t n = idk_model(mm, 2, 1, 1, 4, 1, 1, 0); want_t w = { .dispatches = 1, .groups = 2 }; finish(p, "tag 211 for a kernel without threadgroup arguments: ignored, kernel runs", &w, mm, n);
    }
    {   /* malformed tag 211: index >= 31 (rec_bad), the dispatch then lacks a length */
        lagfx_protocol_t *p = begin();
        rec_pipe(P_TGK); { const uint32_t r = REF_O; const uint64_t o = 0; rec_bufn(0, 1, &r, &o); } rec_tg(256, 31); rec_disp3(200, 4, 1, 1, 64, 1, 1);
        run(p); want_t w = { .tgmem = 1, .rec_bad = 1 }; finish(p, "tag 211 with index 31 (out of the table): malformed, counted, no length", &w, NULL, 0);
    }
}

int main(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1);
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { printf("SKIP: no Vulkan device\n"); return 77; }
    test_grid();
    test_buffers();
    test_tgmem();
    printf("%s: %u cases, %u failed\n", g_fail ? "FAIL" : "PASS", g_cases, g_fail);
    return g_fail ? 1 : 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif

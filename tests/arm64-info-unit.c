/* ARM64 information segments: lagfx_info_dispatch_a64 writes the InfoDecoder reply into the buffer object named by buffer_id (task object table -> buffer header ->
 * first page), with the bounds rules and the failures that must NOT write. Fake guest memory + virtual task page table (as arm64-exec-decode-unit).
 * SPDX-License-Identifier: MIT */
#include "dispatchers/channel_compute_dispatcher.h"
#include "dispatchers/ring_common.h"
#include "protocol/state.h"
#include "protocol/arm64_exec_decode.h"
#include "handlers/compute/info_replies.h"
#include "protocol/state_ids.h"
#include "device.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM_SIZE   (2u << 20)
#define SHARED_PFN 1u
#define TABLE_PFN  2u
#define RING_PFN0  4u
#define ROOT_PFN   16u   /* task root page {top table, depth} */
#define TOP_PFN    17u   /* depth 2: top table -> leaf table 18 */
#define LEAF_PFN   18u
#define DATA_PFN0  32u   /* task vpn i -> PFN 32 + i for the mapped ones */
#define NVPN       24u

static uint8_t *g_mem;
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static void put32(uint64_t gpa, uint32_t v) { memcpy(g_mem + gpa, &v, 4); }
static uint32_t g_wp;

static void submit(lagfx_protocol_t *p, uint16_t op, uint16_t arg8, const uint32_t *words, uint32_t nwords) {
    uint32_t len = 12u + nwords * 4u;
    uint64_t ring = (uint64_t)RING_PFN0 << 14;
    uint8_t cmd[2048]; memset(cmd, 0, sizeof cmd);
    assert(len <= sizeof cmd);
    memcpy(cmd, &op, 2); memcpy(cmd + 2, &arg8, 2); memcpy(cmd + 4, &len, 4);
    uint32_t stamp = g_wp + 1u; memcpy(cmd + 8, &stamp, 4);
    if (nwords) memcpy(cmd + 12, words, nwords * 4u);
    assert(g_wp % 0x10000u + len <= 0x10000u);   /* these tests never wrap the ring */
    memcpy(g_mem + ring + (g_wp % 0x10000u), cmd, len);
    g_wp += len;
    put32(((uint64_t)SHARED_PFN << 14) + LAGFX_RING_FIFO_DESC_BASE_OFFSET + 0x00, g_wp);
    p->current_chan_id = 1;
    channel_compute_dispatcher_drain(p, 1);
}

/* guest memory with a task page table: vpn 0..NVPN-1 -> data pages, except vpn 3 (unmapped) and vpn 5 (mapped with bit 31 set) */
static lagfx_protocol_t *mk(uint32_t mode) {
    memset(g_mem, 0, MEM_SIZE); g_wp = 0;
    lagfx_device_t *dev = calloc(1, sizeof *dev);
    dev->desc.shell.read_memory = rd; dev->desc.shell.write_memory = wr; dev->desc.shell.raise_interrupt = irq;
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = dev;
    p->ring_page_shift = 14; p->protocol_mode = mode;
    p->ring_shared_page_pfn = SHARED_PFN;
    uint64_t d = ((uint64_t)SHARED_PFN << 14) + LAGFX_RING_FIFO_DESC_BASE_OFFSET;
    put32(d + 0x0c, 1); put32(d + 0x10, TABLE_PFN);
    for (uint32_t i = 0; i < 4; i++) put32(((uint64_t)TABLE_PFN << 14) + 4u * i, RING_PFN0 + i);
    put32((uint64_t)ROOT_PFN << 14, TOP_PFN); put32(((uint64_t)ROOT_PFN << 14) + 4, 2);
    put32((uint64_t)TOP_PFN << 14, LEAF_PFN);                       /* top index 0 -> leaf table */
    for (uint32_t v = 0; v < NVPN; v++) {
        if (v == 3) continue;
        put32(((uint64_t)LEAF_PFN << 14) + 4u * v, (DATA_PFN0 + v) | (v == 5 ? 0x80000000u : 0));
    }
    return p;
}

/* host-side write into task space (through the same table; asserts the page is mapped) */
static void va_write(uint64_t va, const void *src, uint32_t n) {
    const uint8_t *s = src;
    while (n) {
        uint32_t vpn = (uint32_t)(va >> 14), in = (uint32_t)(va & 0x3fff), c = 0x4000 - in < n ? 0x4000 - in : n;
        assert(vpn < NVPN && vpn != 3);
        memcpy(g_mem + ((uint64_t)(DATA_PFN0 + vpn) << 14) + in, s, c);
        va += c; s += c; n -= c;
    }
}

static lagfx_task_entry_t *def_task(lagfx_protocol_t *p, uint32_t task) {
    uint32_t w[4] = { task * 2u, 0, 0, ROOT_PFN };
    submit(p, 0x38, 0, w, 4);
    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, task);
    assert(t && t->live && t->root_page_pfn == ROOT_PFN);
    return t;
}


#define OBJ_VA   (0x4000ull * 8)    /* object table (12-byte entries) */
#define HDR_VA   (0x4000ull * 9)    /* buffer headers, 16 B each */
#define DATA_VPN 12u                /* buffer 11's data page */

static void obj(uint32_t ref, uint32_t type, uint32_t size, uint64_t at) {
    uint32_t e[3] = { type | size << 8, (uint32_t)at, (uint32_t)(at >> 32) };
    va_write(OBJ_VA + 12ull * ref, e, 12);
}
static void hdr_set(uint32_t idx, uint64_t len, uint32_t page) { uint8_t h[16] = {0}; memcpy(h, &len, 8); memcpy(h + 8, &page, 4); va_write(HDR_VA + 16ull * idx, h, 16); }
static uint32_t rd32(uint64_t va) { uint32_t v; memcpy(&v, g_mem + ((uint64_t)(DATA_PFN0 + (uint32_t)(va >> 14)) << 14) + (va & 0x3fff), 4); return v; }
static uint8_t *body(uint8_t *b, uint32_t ref, uint32_t buf, uint64_t off) { memcpy(b, &ref, 4); memcpy(b + 4, &buf, 4); memcpy(b + 8, &off, 8); return b; }

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    t->lists_set = true; t->objects_addr = OBJ_VA; t->objects_len = 64u * 12u;
    obj(10, 7, 0, 0);                                  /* the pipeline ref (not used as a target) */
    obj(11, 1, 0, HDR_VA);                             /* buffer, header 0: 0x1000 bytes at page DATA_VPN */
    hdr_set(0, 0x1000, DATA_VPN);
    obj(12, 2, 0, HDR_VA);                             /* a texture: not a valid reply target */
    obj(13, 19, 0, HDR_VA + 16);                       /* buffer v2 with a 0x20-byte length */
    hdr_set(1, 0x20, DATA_VPN + 1);
    obj(14, 1, 0, HDR_VA + 32);                        /* buffer whose first page is unmapped (vpn 3) */
    hdr_set(2, 0x1000, 3);
    obj(15, 1, 0, HDR_VA + 48);                        /* buffer without a page */
    hdr_set(3, 0x1000, 0);
    uint8_t b[32];
    const uint64_t D = (uint64_t)DATA_VPN << 14;

    /* the logged tag 450 payload: ref 10, buffer 11, offset 0 -> ComputePipelineStateInfo reply (0x1c bytes): max threads 1024, execution width 32 */
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 11, 0), 16) == 1);
    assert(rd32(D) == 1024u && rd32(D + 8) == 32u && rd32(D + 4) == 0 && rd32(D + 0x1c) == 0);
    /* tag 460 (0x1cc, ref / objectType / buffer / offset 0x1c) right behind it, as logged: written at +0x1c, the first reply untouched */
    uint32_t w460[5] = { 10, 10, 11, 0x1c, 0 };
    assert(lagfx_info_dispatch_a64(p, t, 460, (const uint8_t *)w460, 20) == 1);
    assert(rd32(D) == 1024u && rd32(D + 8) == 32u);
    /* a no-reply opcode (0x1c5) and a body too short for its layout answer nothing and write nothing */
    uint32_t before = rd32(D + 0x40);
    assert(lagfx_info_dispatch_a64(p, t, 0x1c5, body(b, 10, 11, 0x40), 16) == 0);
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 11, 0x40), 8) == 0);
    assert(rd32(D + 0x40) == before);
    /* failures that must not write: texture target, out-of-range buffer id, offset past the length, reply straddling the length, unmapped page, no page */
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 12, 0), 16) == -1);
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 64, 0), 16) == -1);
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 11, 0x1000), 16) == -1);
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 11, 0x1000 - 8), 16) == -1);
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 14, 0), 16) == -1);
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 15, 0), 16) == -1);
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 11, ~0ull), 16) == -1);          /* offset overflow */
    /* buffer type 19 with a 0x20 length: a 0x1c reply at 0 fits, at 8 does not */
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 13, 0), 16) == 1 && rd32(((uint64_t)(DATA_VPN + 1) << 14) + 8) == 32u);
    assert(lagfx_info_dispatch_a64(p, t, 450, body(b, 10, 13, 8), 16) == -1);

    /* tags 466 / 467 / 468: {ref, buffer, offset} -> {u64 id, u64 index}; the id decodes to (kind, task, ref), kinds 1 / 2 / 3, never 0 */
    for (uint32_t k = 1; k <= 3; k++) {
        uint64_t o = 0x100u * k;
        assert(lagfx_info_dispatch_a64(p, t, 465 + k, body(b, 10 + k, 11, o), 16) == 1);
        uint64_t id, idx; memcpy(&id, g_mem + ((uint64_t)(DATA_PFN0 + DATA_VPN) << 14) + o, 8); memcpy(&idx, g_mem + ((uint64_t)(DATA_PFN0 + DATA_VPN) << 14) + o + 8, 8);
        uint32_t kind, task, ref;
        assert(id != 0 && lagfx_info_state_id_decode(id, &kind, &task, &ref) && kind == k && task == 1u && ref == 10u + k && idx == 10u + k);
    }
    assert(!lagfx_info_state_id_decode(0, NULL, NULL, NULL) && !lagfx_info_state_id_decode(4ull << 56, NULL, NULL, NULL));
    assert(lagfx_info_state_id(1, 1, 7) != lagfx_info_state_id(2, 1, 7) && lagfx_info_state_id(1, 1, 7) != lagfx_info_state_id(1, 2, 7) && lagfx_info_state_id(1, 1, 7) != lagfx_info_state_id(1, 1, 8));
    assert(lagfx_info_dispatch_a64(p, t, 466, body(b, 10, 11, 0), 8) == 0);                  /* short body: nothing */
    assert(lagfx_info_dispatch_a64(p, t, 466, body(b, 10, 11, 0x1000 - 8), 16) == -1);     /* reply straddles the buffer end */
    assert(lagfx_info_dispatch_a64(p, t, 465, body(b, 10, 11, 0), 16) == 0);                 /* 465 is nothing in Apple's host either */

    /* tags 451 / 469 without a device: the formula. 64x64 RGBA8 (MTLPixelFormat 70), 1 level: 16 KiB; v1 at body+0, ref at 0x20, offset at 0x24 */
    {
        uint8_t r1[0x2c]; memset(r1, 0, sizeof r1);
        r1[0] = 2; r1[2] = 70; uint32_t w = 64, h = 64, one = 1; memcpy(r1 + 4, &w, 4); memcpy(r1 + 8, &h, 4); memcpy(r1 + 12, &one, 4); r1[16] = 1; r1[20] = 1;
        uint32_t bref = 11; uint64_t boff = 0x200; memcpy(r1 + 0x20, &bref, 4); memcpy(r1 + 0x24, &boff, 8);
        assert(lagfx_info_dispatch_a64(p, t, 451, r1, sizeof r1) == 1);
        uint64_t sz, al; memcpy(&sz, g_mem + ((uint64_t)(DATA_PFN0 + DATA_VPN) << 14) + 0x200, 8); memcpy(&al, g_mem + ((uint64_t)(DATA_PFN0 + DATA_VPN) << 14) + 0x208, 8);
        assert(sz == 64u * 64u * 4u && al == 4096u);
        w = h = 256; memcpy(r1 + 4, &w, 4); memcpy(r1 + 8, &h, 4); r1[16] = 3;                      /* 256x256, 3 levels: 256K + 64K + 16K */
        assert(lagfx_info_dispatch_a64(p, t, 451, r1, sizeof r1) == 1);
        memcpy(&sz, g_mem + ((uint64_t)(DATA_PFN0 + DATA_VPN) << 14) + 0x200, 8);
        assert(sz == (256u * 256u + 128u * 128u + 64u * 64u) * 4u);
        assert(lagfx_info_dispatch_a64(p, t, 451, r1, 0x2b) == 0);                                  /* body shorter than descriptor + ref + offset */
        /* v2 (tag 469): format at 1..2, usage @3, w @7, h @11, depth @15, mips @19, samples @21, layers @23; ref at 0x28, offset at 0x2c (body 0x34) */
        uint8_t r2[0x34]; memset(r2, 0, sizeof r2);
        r2[0] = 2; r2[1] = 70; w = 100; h = 50; memcpy(r2 + 7, &w, 4); memcpy(r2 + 11, &h, 4); memcpy(r2 + 15, &one, 4); r2[19] = 1; r2[23] = 2;   /* 100x50 x2 layers */
        memcpy(r2 + 0x28, &bref, 4); boff = 0x300; memcpy(r2 + 0x2c, &boff, 8);
        assert(lagfx_info_dispatch_a64(p, t, 469, r2, sizeof r2) == 1);
        memcpy(&sz, g_mem + ((uint64_t)(DATA_PFN0 + DATA_VPN) << 14) + 0x300, 8); memcpy(&al, g_mem + ((uint64_t)(DATA_PFN0 + DATA_VPN) << 14) + 0x308, 8);
        assert(sz == 40960u && al == 4096u);                                                        /* 100*50*4*2 = 40000, rounded up to the 4096 alignment */
    }
    /* handle registry (state_ids.c): ids answered for 466 / 467 / 468 resolve only while the pipeline object they were issued for is unchanged and its task lives */
    {
        uint64_t ids[3], got; uint32_t kind, tk, rf; lagfx_sid_stats_t st;
        obj(20, 7, 0x100, 0x5000); obj(21, 7, 0x100, 0x5100); obj(22, 7, 0x40, 0x5200);   /* serialized objects: render pipeline, compute pipeline, depth-stencil state */
        for (uint32_t k = 1; k <= 3; k++) {
            assert(lagfx_info_dispatch_a64(p, t, 465 + k, body(b, 19 + k, 11, 0x400u + 0x10u * k), 16) == 1);
            memcpy(&ids[k - 1], g_mem + ((uint64_t)(DATA_PFN0 + DATA_VPN) << 14) + 0x400u + 0x10u * k, 8);
            assert(ids[k - 1] == lagfx_info_state_id(k, 1, 19 + k));
        }
        for (uint32_t k = 1; k <= 3; k++) {
            kind = tk = rf = 0;
            assert(lagfx_state_ids_resolve(p, ids[k - 1], k, &kind, &tk, &rf) == LAGFX_SID_OK && kind == k && tk == 1u && rf == 19 + k);   /* kind, task and ref come back */
            assert(lagfx_state_ids_resolve(p, ids[k - 1], 0, NULL, NULL, NULL) == LAGFX_SID_OK);                                           /* any kind */
            assert(lagfx_state_ids_resolve(p, ids[k - 1], k % 3 + 1, NULL, NULL, NULL) == LAGFX_SID_KIND_MISMATCH);                         /* the wrong kind */
        }
        lagfx_state_ids_stats(p, &st); assert(st.issued == 3 && st.live == 3 && st.resolved == 6 && st.rej_kind == 3);
        /* forged / never issued: not ours, a kind that was not issued for the ref, a ref / task never answered */
        assert(lagfx_state_ids_resolve(p, 0, 0, NULL, NULL, NULL) == LAGFX_SID_NOT_HANDLE);
        assert(lagfx_state_ids_resolve(p, 4ull << 56 | 1ull << 32 | 20u, 0, NULL, NULL, NULL) == LAGFX_SID_NOT_HANDLE);
        assert(lagfx_state_ids_resolve(p, lagfx_info_state_id(2, 1, 20), 0, NULL, NULL, NULL) == LAGFX_SID_UNKNOWN);          /* ref 20 was issued as kind 1 only */
        assert(lagfx_state_ids_resolve(p, lagfx_info_state_id(1, 1, 23), 1, NULL, NULL, NULL) == LAGFX_SID_UNKNOWN);          /* a ref nobody asked about */
        assert(lagfx_state_ids_resolve(p, lagfx_info_state_id(1, 2, 20), 1, NULL, NULL, NULL) == LAGFX_SID_UNKNOWN);          /* the same ref of another task */
        /* direct issue: an id that does not name (kind, task, ref) is refused, nothing is recorded */
        assert(!lagfx_state_ids_issue(p, t, 1, 20, lagfx_info_state_id(2, 1, 20)) && !lagfx_state_ids_issue(p, t, 1, 20, lagfx_info_state_id(1, 2, 20)) && !lagfx_state_ids_issue(p, t, 1, 20, lagfx_info_state_id(1, 1, 21)));
        lagfx_state_ids_stats(p, &st); assert(st.live == 3);
        /* a reply for a ref that is no serialized object is still written (the guest gets its handle) but is not registered, so it never resolves */
        assert(lagfx_info_dispatch_a64(p, t, 466, body(b, 11, 11, 0x500), 16) == 1);
        memcpy(&got, g_mem + ((uint64_t)(DATA_PFN0 + DATA_VPN) << 14) + 0x500, 8);
        assert(got == lagfx_info_state_id(1, 1, 11) && lagfx_state_ids_resolve(p, got, 1, NULL, NULL, NULL) == LAGFX_SID_UNKNOWN);
        lagfx_state_ids_stats(p, &st); assert(st.issue_unregistered == 7 && st.live == 3 && st.rej_unknown == 4 && st.rej_not_handle == 2);
        /* stale: the guest rewrote the entry (a new pipeline at the same ref) / released the ref / put another kind of object there */
        obj(20, 7, 0x100, 0x5300);
        assert(lagfx_state_ids_resolve(p, ids[0], 1, NULL, NULL, NULL) == LAGFX_SID_STALE);
        assert(lagfx_state_ids_resolve(p, ids[1], 2, NULL, NULL, NULL) == LAGFX_SID_OK);   /* the neighbours are untouched */
        obj(21, 0, 0, 0);
        assert(lagfx_state_ids_resolve(p, ids[1], 2, NULL, NULL, NULL) == LAGFX_SID_STALE);
        obj(22, 1, 0x40, HDR_VA);
        assert(lagfx_state_ids_resolve(p, ids[2], 3, NULL, NULL, NULL) == LAGFX_SID_STALE);
        /* the id is the same for the same (kind, task, ref): asking again after the rewrite refreshes the snapshot and the handle resolves again */
        assert(lagfx_info_dispatch_a64(p, t, 466, body(b, 20, 11, 0x600), 16) == 1);
        assert(lagfx_state_ids_resolve(p, ids[0], 1, NULL, NULL, NULL) == LAGFX_SID_OK);
        /* a ref past the table / an unreadable table: not resolvable (the entry cannot be read), the registry does not crash */
        lagfx_task_entry_t *lt = lagfx_protocol_find_task(p, 1u);
        lt->objects_len = 20u * 12u;   /* ref 20 is now out of the list */
        assert(lagfx_state_ids_resolve(p, ids[0], 1, NULL, NULL, NULL) == LAGFX_SID_UNREADABLE);
        lt->objects_len = 64u * 12u;
        assert(lagfx_state_ids_resolve(p, ids[0], 1, NULL, NULL, NULL) == LAGFX_SID_OK);
        /* the task is torn down without the registry hearing of it (a stale slot): TASK_GONE; then the drop removes the handles */
        lt->live = false;
        assert(lagfx_state_ids_resolve(p, ids[0], 1, NULL, NULL, NULL) == LAGFX_SID_TASK_GONE);
        lt->live = true;
        assert(lagfx_state_ids_drop_task(p, 2u) == 0 && lagfx_state_ids_resolve(p, ids[0], 1, NULL, NULL, NULL) == LAGFX_SID_OK);   /* another task's drop leaves them */
        lagfx_state_ids_stats(p, &st); uint32_t live_before = st.live;
        assert(lagfx_state_ids_drop_task(p, 1u) == live_before && live_before >= 1u);
        assert(lagfx_state_ids_resolve(p, ids[0], 1, NULL, NULL, NULL) == LAGFX_SID_UNKNOWN);
        lagfx_state_ids_stats(p, &st); assert(st.live == 0 && st.dropped == live_before);
        /* a protocol that never issued one: nothing resolves; free is safe twice */
        lagfx_state_ids_free(p); lagfx_state_ids_free(p);
        assert(lagfx_state_ids_resolve(p, ids[0], 1, NULL, NULL, NULL) == LAGFX_SID_UNKNOWN);
        printf("PASS: gpuResourceID handle registry (issue, kind / task / forgery / stale / torn-down rejection)\n");
    }
    /* task without an object table, NULL arguments */
    lagfx_task_entry_t z = *t; z.lists_set = false;
    assert(lagfx_info_dispatch_a64(p, &z, 450, body(b, 10, 11, 0), 16) == -1);
    assert(lagfx_info_dispatch_a64(p, NULL, 450, b, 16) == -1 && lagfx_info_dispatch_a64(p, t, 450, NULL, 16) == -1);
    printf("arm64-info-unit: OK\n");
    return 0;
}

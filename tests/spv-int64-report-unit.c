/*
 * libapplegfx-vulkan — regression test for lagfx_spv_int64_report's access-chain index counter (src/vulkan/caps.c)
 * SPDX-License-Identifier: MIT
 *
 * SPIR-V numbers: OpAccessChain 65, OpInBoundsAccessChain 66, OpPtrAccessChain 67, OpArrayLength 68, OpInBoundsPtrAccessChain 70. The counter used to treat 68 as a chain and miss 70.
 * Hand-assembled module, no Vulkan device needed.
 */
#include "vulkan/caps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static size_t emit(uint32_t *w, size_t n, uint32_t op, const uint32_t *ops, uint32_t cnt) {
    w[n] = ((cnt + 1u) << 16) | op;
    for (uint32_t i = 0; i < cnt; i++) w[n + 1u + i] = ops[i];
    return n + 1u + cnt;
}

/* ids: 1 = uint64 type, 2 = uint32 type, 3 = 64-bit constant (the index), 4 = pointer type, 5 = base variable, 6 = result of the chain / length, 7 = 32-bit constant */
static unsigned idx_count(unsigned chain_op, int chain_with_member_literal_equal_to_value_id) {
    uint32_t w[128]; size_t n = 5;
    w[0] = 0x07230203u; w[1] = 0x00010500u; w[2] = 0; w[3] = 16; w[4] = 0;
    { const uint32_t o[] = { 1, 64, 0 }; n = emit(w, n, 21, o, 3); }            /* OpTypeInt 64 unsigned */
    { const uint32_t o[] = { 2, 32, 0 }; n = emit(w, n, 21, o, 3); }            /* OpTypeInt 32 unsigned */
    { const uint32_t o[] = { 1, 3, 5, 0 }; n = emit(w, n, 43, o, 4); }          /* OpConstant %uint64 %3 = 5 (two words) */
    { const uint32_t o[] = { 2, 7, 0 }; n = emit(w, n, 43, o, 3); }             /* OpConstant %uint32 %7 = 0 */
    if (chain_op == 68u) {
        /* OpArrayLength %uint32 %6 %5 <member literal> : the literal equals the id of the 64-bit value (3) on purpose: it is NOT an index */
        const uint32_t o[] = { 2, 6, 5, chain_with_member_literal_equal_to_value_id ? 3u : 0u };
        n = emit(w, n, 68, o, 4);
    } else {
        const uint32_t o[] = { 4, 6, 5, 7, 3 };                                 /* chain: type, result, base, element/index0 = %7 (32-bit), index1 = %3 (64-bit) */
        n = emit(w, n, chain_op, o, 5);
    }
    char buf[256];
    lagfx_spv_int64_report(w, n * 4u, buf, sizeof buf);
    const char *k = strstr(buf, "access_chain_indices=");
    return k ? (unsigned)atoi(k + strlen("access_chain_indices=")) : 9999u;
}

int main(void) {
    CHECK(idx_count(65, 0) == 1, "OpAccessChain with a 64-bit index counts once, got %u", idx_count(65, 0));
    CHECK(idx_count(66, 0) == 1, "OpInBoundsAccessChain counts once, got %u", idx_count(66, 0));
    CHECK(idx_count(67, 0) == 1, "OpPtrAccessChain counts once, got %u", idx_count(67, 0));
    CHECK(idx_count(70, 0) == 1, "OpInBoundsPtrAccessChain (70) counts once, got %u", idx_count(70, 0));
    CHECK(idx_count(68, 1) == 0, "OpArrayLength (68) is not a chain: its member literal equal to a 64-bit value id must not count, got %u", idx_count(68, 1));
    printf(g_fail ? "FAILED (%d)\n" : "OK\n", g_fail);
    return g_fail ? 1 : 0;
}

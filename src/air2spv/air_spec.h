/*
 * libapplegfx-vulkan — config-driven specialization of an AIR fragment function (runtime, no LLVM)
 * src/air2spv/air_spec.h
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * Some Metal fragment functions (the Core Animation uber shader A2Xghfc) read a small constant buffer ("config", 52 bytes at [[buffer(0)]]) and branch on it
 * everywhere; the SPIR-V of the whole function is 286 KB, which some drivers (Adreno 730 / 840) refuse. For ONE draw the config is a constant, so most of those
 * branches have a known direction. lagfx_air_specialize_config() rewrites the entry function's instruction stream accordingly:
 *
 *   1. sparse conditional constant propagation over the integer values that derive from loads of the config buffer (the loaded bytes are the constants; integer
 *      binop / cast / icmp / select / extract / insert / phi and air.any / air.all of such values are evaluated; nothing else is: no float operation is touched);
 *   2. a conditional branch or switch whose condition is such a constant becomes an unconditional branch; blocks that become unreachable are deleted, the phi
 *      entries of the deleted edges are removed, a phi left with one value is replaced by it;
 *   3. instructions without a remaining use are deleted (loads / pure arithmetic / `air.*` math calls only; a call with a side effect is never removed).
 *
 * The result replaces the function body in the module (lagfx_air_module_set_body_override), so the unchanged translator then emits only what remains. No value is
 * replaced by a constant: loads of the config buffer that survive still read the buffer at run time. The produced module is therefore valid for EVERY config that
 * agrees with the given one on info->mask (the config bytes some removed branch depended on); the bytes outside the mask may differ and are still read by the shader.
 *
 * Anything this pass does not understand (an instruction it cannot decode, a forward reference, an unknown record) makes it return an error WITHOUT touching the module.
 */
#ifndef LIBAPPLEGFX_AIR2SPV_AIR_SPEC_H
#define LIBAPPLEGFX_AIR2SPV_AIR_SPEC_H

#include "air/bitcode_reader.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LAGFX_AIR_SPEC_MAX_CFG 64u

typedef struct {
    uint8_t  mask[LAGFX_AIR_SPEC_MAX_CFG];   /* 0xff for every config byte a removed branch depended on, 0 elsewhere (only the first cfg_len bytes are meaningful) */
    uint32_t insts_in, insts_out;            /* instruction records of the entry function before / after (DECLAREBLOCKS included) */
    uint32_t blocks_in, blocks_out;
    uint32_t br_decided, switch_decided;     /* conditional branches / switches turned into unconditional branches */
    uint32_t phis_replaced;                  /* phis left with one value and replaced by it */
    uint32_t cfg_loads;                      /* loads of the config buffer that the analysis evaluated */
    bool     changed;                        /* false: nothing could be decided, the module was left alone */
    char     why[96];                        /* the reason, on a non-OK return */
} lagfx_air_spec_info_t;

/* Specializes the entry function `fn_idx` of `m` for the config bytes cfg[0..cfg_len) held by the entry argument `cfg_arg` (a [[buffer(n)]] pointer; every load through it is
 * a read of the config). cfg_len <= LAGFX_AIR_SPEC_MAX_CFG. LAGFX_OK with info->changed == true: the override is installed. LAGFX_OK with changed == false: nothing to do.
 * Any other status: not specialized, the module is unchanged (info->why says why). */
lagfx_status_t lagfx_air_specialize_config(lagfx_air_module_t *m, uint32_t fn_idx, uint32_t cfg_arg,
                                           const uint8_t *cfg, uint32_t cfg_len, lagfx_air_spec_info_t *info);

/* Convenience for a fragment module: entry function + the argument bound to Metal [[buffer(metal_index)]]. Returns the same statuses; LAGFX_ERR_INVALID_ARG when the
 * module has no such argument. */
lagfx_status_t lagfx_air_specialize_buffer(lagfx_air_module_t *m, int metal_index, const uint8_t *cfg, uint32_t cfg_len, lagfx_air_spec_info_t *info);

#ifdef __cplusplus
}
#endif
#endif

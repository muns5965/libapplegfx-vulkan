/* SPDX-License-Identifier: MIT */
/*
 * Int64 lowering: RENDER equivalence. spv-lower-int64-exec-equiv-unit.c compares compute modules; this one draws with real vertex + fragment pipelines on lavapipe and compares the
 * read-back colour target.
 *
 * Four hand-written modules (spirv-as):
 *     FS64     fragment shader in the UberShader shape: 64-bit integers built from gl_FragCoord, a flat varying and push constants; 64-bit multiply / add / xor / shifts / signed
 *              compare; OpVectorExtractDynamic with a RUN-TIME 64-bit index and with CONSTANT 64-bit indices (OpConstant and OpConstantNull); OpVectorInsertDynamic with a 64-bit
 *              index; an OpAccessChain into a Function array (whose LENGTH is a 64-bit constant) with a 64-bit index; push-constant STRUCT MEMBERS selected by 64-bit constants;
 *              a 64 -> 32 conversion feeding a colour channel
 *     VS64     vertex shader: gl_VertexIndex / gl_InstanceIndex sign-extended to 64 bits, 64-bit shifts / masks / multiplies choose the cell, the size and the offset of each
 *              instance's quad (one offset through a 64-bit-indexed OpVectorExtractDynamic), and a flat uint varying is the middle 32 bits of a 64-bit hash
 *     VS32 / FS32   plain 32-bit partners (a full-screen strip with a constant flat value; the flat value's four bytes as the colour)
 * Three pipelines: VS32 + FS64, VS64 + FS32, VS64 + FS64. Each is built three times:
 *     ORIG      the modules as written (shaderInt64)
 *     LOWERED   lagfx_spv_lower_int64
 *     UNFOLDED  lagfx_spv_lower_int64 with LAGFX_TEST_NO_CONST_FOLD=1 (the fold tables "could not be allocated")
 * and drawn into an R8G8B8A8_UNORM target (no blending, no MSAA) at several sizes with several push-constant sets. The whole read-back image must be BIT-IDENTICAL in all three.
 * All colours are driven by integers; the float work (identical instructions in all variants) is exact or far from a rounding boundary.
 *
 * So that "identical" cannot mean "identically wrong / empty":
 *     VS32 + FS64   every pixel of ORIG is also compared with a C model of the shader (uint64_t arithmetic)
 *     VS64 + FS32   every pixel is the clear colour or the C-model colour of one of the 64 instances, and every instance is visible
 *     VS64 + FS64   the image must contain many distinct colours
 * Every lowered module, on both paths, must pass spirv-val and must not declare Int64.
 *
 * Exit 77 (skip): no Vulkan device with shaderInt64, or spirv-as / spirv-val not installed.
 */
#include "air2spv/spv_lower_int64.h"
#include <vulkan/vulkan.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ------------------------------------------------------------------ the modules ------------------------------------------------------------------ */
#define KFLAT 0x5AC3A50Fu           /* VS32's constant flat value */
#define C1 0x9E3779B97F4A7C15ull
#define C2 0xBF58476D1CE4E5B9ull

/* push constants (both stages): { ulong sel; ulong add; ulong mul; uint mode; } */
typedef struct { uint64_t sel, add, mul; uint32_t mode, pad; } pc_t;

#define PC_DECO "OpMemberDecorate %PC 0 Offset 0\nOpMemberDecorate %PC 1 Offset 8\nOpMemberDecorate %PC 2 Offset 16\nOpMemberDecorate %PC 3 Offset 24\nOpDecorate %PC Block\n"
#define PC_TYPES "%PC = OpTypeStruct %ulong %ulong %ulong %uint\n%pPC = OpTypePointer PushConstant %PC\n%pc = OpVariable %pPC PushConstant\n%ppc_ul = OpTypePointer PushConstant %ulong\n%ppc_u = OpTypePointer PushConstant %uint\n"
/* the 64-bit constants shared by the two 64-bit modules: member indices L0 (an OpConstantNull) .. L3 are 64-bit on purpose */
#define L_CONSTS "%L0 = OpConstantNull %ulong\n%L1 = OpConstant %ulong 1\n%L2 = OpConstant %ulong 2\n%L3 = OpConstant %ulong 3\n%L7 = OpConstant %ulong 7\n%L8 = OpConstant %ulong 8\n%L255 = OpConstant %ulong 255\n" \
                 "%LC1 = OpConstant %ulong 0x9E3779B97F4A7C15\n%LC2 = OpConstant %ulong 0xBF58476D1CE4E5B9\n"
#define PC_LOAD "%psel = OpAccessChain %ppc_ul %pc %L0\n%sel = OpLoad %ulong %psel\n%padd = OpAccessChain %ppc_ul %pc %L1\n%add = OpLoad %ulong %padd\n" \
                "%pmul = OpInBoundsAccessChain %ppc_ul %pc %L2\n%mul = OpLoad %ulong %pmul\n%pmode = OpAccessChain %ppc_u %pc %L3\n%mode = OpLoad %uint %pmode\n"

static const char FS64[] =
    "OpCapability Shader\nOpCapability Int64\nOpMemoryModel Logical GLSL450\nOpEntryPoint Fragment %main \"main\" %fc %flat %col\nOpExecutionMode %main OriginUpperLeft\n"
    "OpDecorate %fc BuiltIn FragCoord\nOpDecorate %flat Location 0\nOpDecorate %flat Flat\nOpDecorate %col Location 0\n" PC_DECO
    "%void = OpTypeVoid\n%fn = OpTypeFunction %void\n%float = OpTypeFloat 32\n%ulong = OpTypeInt 64 0\n%uint = OpTypeInt 32 0\n%bool = OpTypeBool\n%v4 = OpTypeVector %float 4\n"
    "%u3 = OpConstant %uint 3\n%u29 = OpConstant %uint 29\n%u40 = OpConstant %uint 40\n%u61 = OpConstant %uint 61\n%u255 = OpConstant %uint 255\n" L_CONSTS
    "%f0 = OpConstant %float 0\n%f1 = OpConstant %float 1\n%f02 = OpConstant %float 0.2\n%f04 = OpConstant %float 0.4\n%f06 = OpConstant %float 0.6\n%f08 = OpConstant %float 0.8\n"
    "%f13 = OpConstant %float 0.33333334\n%f23 = OpConstant %float 0.6666667\n%f255 = OpConstant %float 255\n"
    "%pv = OpConstantComposite %v4 %f02 %f04 %f06 %f08\n"
    "%a8 = OpTypeArray %float %L8\n"                                                       /* the array length is a 64-bit constant */
    "%pal = OpConstantComposite %a8 %f0 %f1 %f02 %f08 %f04 %f06 %f13 %f23\n" PC_TYPES
    "%pin_v4 = OpTypePointer Input %v4\n%pin_u = OpTypePointer Input %uint\n%pout_v4 = OpTypePointer Output %v4\n%pf_a8 = OpTypePointer Function %a8\n%pf_f = OpTypePointer Function %float\n"
    "%fc = OpVariable %pin_v4 Input\n%flat = OpVariable %pin_u Input\n%col = OpVariable %pout_v4 Output\n"
    "%main = OpFunction %void None %fn\n%entry = OpLabel\n%arr = OpVariable %pf_a8 Function\nOpStore %arr %pal\n"
    "%fcv = OpLoad %v4 %fc\n%fx = OpCompositeExtract %float %fcv 0\n%fy = OpCompositeExtract %float %fcv 1\n%ux = OpConvertFToU %uint %fx\n%uy = OpConvertFToU %uint %fy\n"
    "%x64 = OpUConvert %ulong %ux\n%y64 = OpUConvert %ulong %uy\n" PC_LOAD
    "%fl = OpLoad %uint %flat\n%fl64 = OpUConvert %ulong %fl\n"
    /* h3 = ((x * mul + y * C1 + add) ^ (.. >> 29)) * C2 + flat */
    "%t1 = OpIMul %ulong %x64 %mul\n%t2 = OpIMul %ulong %y64 %LC1\n%t3 = OpIAdd %ulong %t1 %t2\n%h = OpIAdd %ulong %t3 %add\n%hs = OpShiftRightLogical %ulong %h %u29\n%h2 = OpBitwiseXor %ulong %h %hs\n"
    "%t4 = OpIMul %ulong %h2 %LC2\n%h3 = OpIAdd %ulong %t4 %fl64\n"
    /* R: a constant vector's channel selected by a run-time 64-bit index */
    "%rs = OpShiftRightLogical %ulong %h3 %u61\n%ri = OpBitwiseAnd %ulong %rs %L3\n%r = OpVectorExtractDynamic %float %pv %ri\n"
    /* G: a Function array element selected by a run-time 64-bit index */
    "%gs = OpIAdd %ulong %x64 %sel\n%gi = OpBitwiseAnd %ulong %gs %L7\n%gp = OpAccessChain %pf_f %arr %gi\n%g = OpLoad %float %gp\n"
    /* B: bits 40..47 of the hash */
    "%bs = OpShiftRightLogical %ulong %h3 %u40\n%bm = OpBitwiseAnd %ulong %bs %L255\n%bu = OpUConvert %uint %bm\n%bf = OpConvertUToF %float %bu\n%b = OpFDiv %float %bf %f255\n"
    /* A: CONSTANT 64-bit indices, chosen by a signed 64-bit compare */
    "%neg = OpSLessThan %bool %h3 %L0\n%a_hi = OpVectorExtractDynamic %float %pv %L3\n%a_lo = OpVectorExtractDynamic %float %pv %L1\n%a = OpSelect %float %neg %a_hi %a_lo\n"
    "%c0 = OpCompositeConstruct %v4 %r %g %b %a\n"
    /* one channel, picked by a 64-bit index, is overwritten with the flat value's low byte */
    "%m64 = OpUConvert %ulong %mode\n%ys = OpShiftRightLogical %ulong %y64 %u3\n%is = OpIAdd %ulong %ys %m64\n%ii = OpBitwiseAnd %ulong %is %L3\n"
    "%flb = OpBitwiseAnd %uint %fl %u255\n%flf = OpConvertUToF %float %flb\n%fli = OpFDiv %float %flf %f255\n%c1 = OpVectorInsertDynamic %v4 %c0 %fli %ii\n"
    "OpStore %col %c1\nOpReturn\nOpFunctionEnd\n";

static const char VS64[] =
    "OpCapability Shader\nOpCapability Int64\nOpMemoryModel Logical GLSL450\nOpEntryPoint Vertex %main \"main\" %vi %ii %pos %flat\n"
    "OpDecorate %vi BuiltIn VertexIndex\nOpDecorate %ii BuiltIn InstanceIndex\nOpDecorate %pos BuiltIn Position\nOpDecorate %flat Location 0\nOpDecorate %flat Flat\n" PC_DECO
    "%void = OpTypeVoid\n%fn = OpTypeFunction %void\n%float = OpTypeFloat 32\n%uint = OpTypeInt 32 0\n%int = OpTypeInt 32 1\n%ulong = OpTypeInt 64 0\n%v4 = OpTypeVector %float 4\n"
    "%u1 = OpConstant %uint 1\n%u24 = OpConstant %uint 24\n%u50 = OpConstant %uint 50\n%u56 = OpConstant %uint 56\n%u60 = OpConstant %uint 60\n" L_CONSTS
    "%f0 = OpConstant %float 0\n%f1 = OpConstant %float 1\n%f32 = OpConstant %float 32\n%o1 = OpConstant %float 0.015625\n%o2 = OpConstant %float 0.03125\n%o3 = OpConstant %float 0.046875\n"
    "%otbl = OpConstantComposite %v4 %f0 %o1 %o2 %o3\n" PC_TYPES
    "%pin_i = OpTypePointer Input %int\n%pout_v4 = OpTypePointer Output %v4\n%pout_u = OpTypePointer Output %uint\n"
    "%vi = OpVariable %pin_i Input\n%ii = OpVariable %pin_i Input\n%pos = OpVariable %pout_v4 Output\n%flat = OpVariable %pout_u Output\n"
    "%main = OpFunction %void None %fn\n%entry = OpLabel\n%viv = OpLoad %int %vi\n%iiv = OpLoad %int %ii\n%v64 = OpSConvert %ulong %viv\n%i64 = OpSConvert %ulong %iiv\n" PC_LOAD
    /* corner (cx, cy) of the strip, cell (gx, gy) of the 8 x 8 grid */
    "%cx = OpBitwiseAnd %ulong %v64 %L1\n%vs = OpShiftRightLogical %ulong %v64 %u1\n%cy = OpBitwiseAnd %ulong %vs %L1\n"
    "%gx = OpBitwiseAnd %ulong %i64 %L7\n%is3 = OpShiftRightLogical %ulong %i64 %L3\n%gy = OpBitwiseAnd %ulong %is3 %L7\n"          /* a 64-bit shift amount */
    /* h = inst * mul + add: quad size 3..6 (of 8) per axis, a 0/1 nudge */
    "%hm = OpIMul %ulong %i64 %mul\n%h = OpIAdd %ulong %hm %add\n"
    "%s1 = OpShiftRightLogical %ulong %h %u60\n%s1m = OpBitwiseAnd %ulong %s1 %L3\n%szx = OpIAdd %ulong %s1m %L3\n"
    "%s2 = OpShiftRightLogical %ulong %h %u56\n%s2m = OpBitwiseAnd %ulong %s2 %L3\n%szy = OpIAdd %ulong %s2m %L3\n"
    "%j = OpShiftRightLogical %ulong %h %u50\n%jx = OpBitwiseAnd %ulong %j %L1\n"
    "%px0 = OpIMul %ulong %gx %L8\n%px1 = OpIMul %ulong %cx %szx\n%px2 = OpIAdd %ulong %px0 %px1\n%px = OpIAdd %ulong %px2 %jx\n"
    "%py0 = OpIMul %ulong %gy %L8\n%py1 = OpIMul %ulong %cy %szy\n%py = OpIAdd %ulong %py0 %py1\n"
    "%pxu = OpUConvert %uint %px\n%pxf = OpConvertUToF %float %pxu\n%xn = OpFDiv %float %pxf %f32\n%x = OpFSub %float %xn %f1\n"
    "%pyu = OpUConvert %uint %py\n%pyf = OpConvertUToF %float %pyu\n%yn = OpFDiv %float %pyf %f32\n%y = OpFSub %float %yn %f1\n"
    /* a sub-cell offset from a table, selected by a run-time 64-bit index */
    "%ois = OpIAdd %ulong %i64 %sel\n%oi = OpBitwiseAnd %ulong %ois %L3\n%ox = OpVectorExtractDynamic %float %otbl %oi\n%xo = OpFAdd %float %x %ox\n"
    "%p = OpCompositeConstruct %v4 %xo %y %f0 %f1\nOpStore %pos %p\n"
    "%fs = OpShiftRightLogical %ulong %h %u24\n%fu = OpUConvert %uint %fs\nOpStore %flat %fu\nOpReturn\nOpFunctionEnd\n";

static const char VS32[] =
    "OpCapability Shader\nOpMemoryModel Logical GLSL450\nOpEntryPoint Vertex %main \"main\" %vi %pos %flat\n"
    "OpDecorate %vi BuiltIn VertexIndex\nOpDecorate %pos BuiltIn Position\nOpDecorate %flat Location 0\nOpDecorate %flat Flat\n"
    "%void = OpTypeVoid\n%fn = OpTypeFunction %void\n%float = OpTypeFloat 32\n%uint = OpTypeInt 32 0\n%int = OpTypeInt 32 1\n%v4 = OpTypeVector %float 4\n"
    "%i1 = OpConstant %int 1\n%kflat = OpConstant %uint 0x5AC3A50F\n%f0 = OpConstant %float 0\n%f1 = OpConstant %float 1\n%f2 = OpConstant %float 2\n"
    "%pin_i = OpTypePointer Input %int\n%pout_v4 = OpTypePointer Output %v4\n%pout_u = OpTypePointer Output %uint\n"
    "%vi = OpVariable %pin_i Input\n%pos = OpVariable %pout_v4 Output\n%flat = OpVariable %pout_u Output\n"
    "%main = OpFunction %void None %fn\n%entry = OpLabel\n%viv = OpLoad %int %vi\n%cx = OpBitwiseAnd %int %viv %i1\n%vs = OpShiftRightArithmetic %int %viv %i1\n%cy = OpBitwiseAnd %int %vs %i1\n"
    "%cxf = OpConvertSToF %float %cx\n%cyf = OpConvertSToF %float %cy\n%x2 = OpFMul %float %cxf %f2\n%y2 = OpFMul %float %cyf %f2\n%x = OpFSub %float %x2 %f1\n%y = OpFSub %float %y2 %f1\n"
    "%p = OpCompositeConstruct %v4 %x %y %f0 %f1\nOpStore %pos %p\nOpStore %flat %kflat\nOpReturn\nOpFunctionEnd\n";

static const char FS32[] =
    "OpCapability Shader\nOpMemoryModel Logical GLSL450\nOpEntryPoint Fragment %main \"main\" %flat %col\nOpExecutionMode %main OriginUpperLeft\n"
    "OpDecorate %flat Location 0\nOpDecorate %flat Flat\nOpDecorate %col Location 0\n"
    "%void = OpTypeVoid\n%fn = OpTypeFunction %void\n%float = OpTypeFloat 32\n%uint = OpTypeInt 32 0\n%v4 = OpTypeVector %float 4\n"
    "%u8 = OpConstant %uint 8\n%u16 = OpConstant %uint 16\n%u24 = OpConstant %uint 24\n%u255 = OpConstant %uint 255\n%f255 = OpConstant %float 255\n"
    "%pin_u = OpTypePointer Input %uint\n%pout_v4 = OpTypePointer Output %v4\n%flat = OpVariable %pin_u Input\n%col = OpVariable %pout_v4 Output\n"
    "%main = OpFunction %void None %fn\n%entry = OpLabel\n%fl = OpLoad %uint %flat\n"
    "%b0 = OpBitwiseAnd %uint %fl %u255\n%s1 = OpShiftRightLogical %uint %fl %u8\n%b1 = OpBitwiseAnd %uint %s1 %u255\n%s2 = OpShiftRightLogical %uint %fl %u16\n%b2 = OpBitwiseAnd %uint %s2 %u255\n%b3 = OpShiftRightLogical %uint %fl %u24\n"
    "%c0 = OpConvertUToF %float %b0\n%c1 = OpConvertUToF %float %b1\n%c2 = OpConvertUToF %float %b2\n%c3 = OpConvertUToF %float %b3\n"
    "%d0 = OpFDiv %float %c0 %f255\n%d1 = OpFDiv %float %c1 %f255\n%d2 = OpFDiv %float %c2 %f255\n%d3 = OpFDiv %float %c3 %f255\n"
    "%c = OpCompositeConstruct %v4 %d0 %d1 %d2 %d3\nOpStore %col %c\nOpReturn\nOpFunctionEnd\n";

/* ------------------------------------------------------------------ C models ------------------------------------------------------------------ */
/* FS64 at pixel (x, y) with flat value fl: RGBA bytes */
static void model_fs64(const pc_t *pc, uint32_t x, uint32_t y, uint32_t fl, uint8_t out[4]) {
    static const uint8_t PV[4] = { 51, 102, 153, 204 }, PAL[8] = { 0, 255, 51, 204, 102, 153, 85, 170 };   /* 0.2 0.4 0.6 0.8 / the palette, as UNORM8 */
    const uint64_t h = (uint64_t)x * pc->mul + (uint64_t)y * C1 + pc->add, h2 = h ^ (h >> 29), h3 = h2 * C2 + fl;
    out[0] = PV[(h3 >> 61) & 3u];
    out[1] = PAL[((uint64_t)x + pc->sel) & 7u];
    out[2] = (uint8_t)((h3 >> 40) & 255u);
    out[3] = (int64_t)h3 < 0 ? PV[3] : PV[1];
    out[(((uint64_t)y >> 3) + pc->mode) & 3u] = (uint8_t)(fl & 255u);
}
/* VS64's flat value for an instance */
static uint32_t model_vs64_flat(const pc_t *pc, uint32_t inst) { return (uint32_t)(((uint64_t)inst * pc->mul + pc->add) >> 24); }

/* ------------------------------------------------------------------ assemble / lower / validate ------------------------------------------------------------------ */
static char g_tmp[64];
static uint8_t *assemble(const char *text, size_t *n) {
    char tx[96], bin[96], cmd[320];
    snprintf(tx, sizeof tx, "%s/m.spvasm", g_tmp); snprintf(bin, sizeof bin, "%s/m.spv", g_tmp);
    FILE *f = fopen(tx, "w"); if (!f) return NULL; fputs(text, f); fclose(f);
    snprintf(cmd, sizeof cmd, "spirv-as --target-env vulkan1.1 %s -o %s", tx, bin);
    if (system(cmd) != 0) return NULL;
    f = fopen(bin, "rb"); if (!f) return NULL; fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
    uint8_t *p = malloc((size_t)sz); if (!p || fread(p, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(p); return NULL; }
    fclose(f); *n = (size_t)sz; return p;
}
static bool validate(const uint8_t *spv, size_t n) {
    char bin[96], cmd[320]; snprintf(bin, sizeof bin, "%s/v.spv", g_tmp);
    FILE *f = fopen(bin, "wb"); if (!f) return false; fwrite(spv, 1, n, f); fclose(f);
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.1 %s", bin);
    return system(cmd) == 0;
}
static bool has_cap_int64(const uint8_t *b, size_t n) {
    const uint32_t *w = (const uint32_t *)(const void *)b;
    for (size_t i = 5; i < n / 4u;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu; if (!wc) return false; if (op == 17u && w[i + 1] == 11u) return true; i += wc; }
    return false;
}

enum { V_ORIG, V_LOW, V_UNF, V_COUNT };
static const char *const V_NAME[V_COUNT] = { "ORIG", "LOWERED", "UNFOLDED" };
typedef struct { uint8_t *spv[V_COUNT]; size_t n[V_COUNT]; } mod_t;
static unsigned n_validated;

/* assemble `text`; has64: the pass must lower it on both paths (valid, no Int64); otherwise the pass must leave it alone (rc 0) and the three variants are the same module */
static int make_module(const char *name, const char *text, bool has64, mod_t *m) {
    memset(m, 0, sizeof *m);
    m->spv[V_ORIG] = assemble(text, &m->n[V_ORIG]);
    if (!m->spv[V_ORIG]) { printf("FAIL[%s]: spirv-as rejected the test module (a bug in this test)\n", name); return 1; }
    if (!validate(m->spv[V_ORIG], m->n[V_ORIG])) { printf("FAIL[%s]: spirv-val rejected the ORIGINAL module (a bug in this test)\n", name); return 1; }
    for (int v = V_LOW; v <= V_UNF; v++) {
        char why[200] = "";
        if (v == V_UNF) setenv("LAGFX_TEST_NO_CONST_FOLD", "1", 1); else unsetenv("LAGFX_TEST_NO_CONST_FOLD");
        int rc = lagfx_spv_lower_int64(m->spv[V_ORIG], m->n[V_ORIG], &m->spv[v], &m->n[v], why, sizeof why);
        unsetenv("LAGFX_TEST_NO_CONST_FOLD");
        if (!has64) {
            if (rc != 0 || m->spv[v]) { printf("FAIL[%s]: a module without 64-bit integers was not left alone (rc=%d)\n", name, rc); return 1; }
            m->spv[v] = malloc(m->n[V_ORIG]); if (!m->spv[v]) return 1; memcpy(m->spv[v], m->spv[V_ORIG], m->n[V_ORIG]); m->n[v] = m->n[V_ORIG];
            continue;
        }
        if (rc != 1 || !m->spv[v]) { printf("FAIL[%s]: %s lowering rc=%d (%s)\n", name, V_NAME[v], rc, why); return 1; }
        if (has_cap_int64(m->spv[v], m->n[v])) { printf("FAIL[%s]: the %s module still declares Int64\n", name, V_NAME[v]); return 1; }
        if (!validate(m->spv[v], m->n[v])) { printf("FAIL[%s]: spirv-val rejected the %s module\n", name, V_NAME[v]); return 1; }
        n_validated++;
    }
    if (has64) printf("module %-5s %zu bytes, lowered %zu, unfolded %zu (both spirv-val clean, no Int64)\n", name, m->n[V_ORIG], m->n[V_LOW], m->n[V_UNF]);
    return 0;
}
static void free_module(mod_t *m) { for (int v = 0; v < V_COUNT; v++) free(m->spv[v]); }

/* ------------------------------------------------------------------ Vulkan ------------------------------------------------------------------ */
#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { printf("FAIL %s:%d: %s = %d\n", __FILE__, __LINE__, #call, (int)r_); return 1; } } while (0)
#define MAX_W 256u
#define MAX_H 256u
static VkInstance g_inst; static VkPhysicalDevice g_pd; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf;
static VkRenderPass g_rp; static VkPipelineLayout g_pl; static VkCommandPool g_cp;
static VkBuffer g_rb; static VkDeviceMemory g_rbm; static uint8_t *g_rbp;   /* read-back buffer, MAX_W * MAX_H * 4 */

static int mem_type(uint32_t bits, VkMemoryPropertyFlags want, uint32_t *out) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) { *out = i; return 0; }
    puts("FAIL: no suitable memory type"); return 1;
}
/* 0 = ready, 77 = skip, 1 = failure */
static int vk_setup(void) {
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "spv-lower-int64-render-equiv", .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    if (vkCreateInstance(&ici, NULL, &g_inst) != VK_SUCCESS) { puts("SKIP: no Vulkan instance"); return 77; }
    uint32_t nd = 0; vkEnumeratePhysicalDevices(g_inst, &nd, NULL); if (!nd) { puts("SKIP: no Vulkan device"); vkDestroyInstance(g_inst, NULL); return 77; }
    VkPhysicalDevice *pds = malloc(nd * sizeof *pds); vkEnumeratePhysicalDevices(g_inst, &nd, pds); g_pd = pds[0];
    for (uint32_t i = 0; i < nd; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { g_pd = pds[i]; break; } }
    free(pds);
    VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(g_pd, &props);
    VkPhysicalDeviceFeatures ft; vkGetPhysicalDeviceFeatures(g_pd, &ft);
    if (props.apiVersion < VK_API_VERSION_1_1 || !ft.shaderInt64) { printf("SKIP: %s has no Vulkan 1.1 / shaderInt64: the ORIGINAL modules cannot be drawn\n", props.deviceName); vkDestroyInstance(g_inst, NULL); return 77; }
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, NULL);
    VkQueueFamilyProperties *qp = malloc(nq * sizeof *qp); vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, qp);
    g_qf = ~0u; for (uint32_t i = 0; i < nq; i++) if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { g_qf = i; break; }
    free(qp); if (g_qf == ~0u) { puts("SKIP: no graphics queue"); vkDestroyInstance(g_inst, NULL); return 77; }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkPhysicalDeviceFeatures en = { .shaderInt64 = VK_TRUE };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci, .pEnabledFeatures = &en };
    VK(vkCreateDevice(g_pd, &dci, NULL, &g_dev)); vkGetDeviceQueue(g_dev, g_qf, 0, &g_q);
    printf("device: %s (shaderInt64 on)\n", props.deviceName);

    VkAttachmentDescription att = { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref };
    VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sp };
    VK(vkCreateRenderPass(g_dev, &rpi, NULL, &g_rp));
    VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc_t) };
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    VK(vkCreatePipelineLayout(g_dev, &pli, NULL, &g_pl));
    VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = g_qf };
    VK(vkCreateCommandPool(g_dev, &cpci, NULL, &g_cp));
    VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = MAX_W * MAX_H * 4u, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    VK(vkCreateBuffer(g_dev, &bci, NULL, &g_rb));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, g_rb, &mr); uint32_t ti;
    if (mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &ti)) return 1;
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = ti };
    VK(vkAllocateMemory(g_dev, &ai, NULL, &g_rbm)); VK(vkBindBufferMemory(g_dev, g_rb, g_rbm, 0));
    void *p; VK(vkMapMemory(g_dev, g_rbm, 0, VK_WHOLE_SIZE, 0, &p)); g_rbp = p;
    return 0;
}
static void vk_teardown(void) {
    vkDestroyBuffer(g_dev, g_rb, NULL); vkFreeMemory(g_dev, g_rbm, NULL); vkDestroyCommandPool(g_dev, g_cp, NULL); vkDestroyPipelineLayout(g_dev, g_pl, NULL); vkDestroyRenderPass(g_dev, g_rp, NULL);
    vkDestroyDevice(g_dev, NULL); vkDestroyInstance(g_inst, NULL);
}

typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; VkFramebuffer fb; uint32_t w, h; } target_t;
static int mk_target(target_t *t, uint32_t w, uint32_t h) {
    t->w = w; t->h = h;
    VkImageCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VK(vkCreateImage(g_dev, &ici, NULL, &t->img));
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, t->img, &mr); uint32_t ti;
    if (mem_type(mr.memoryTypeBits, 0, &ti)) return 1;
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = ti };
    VK(vkAllocateMemory(g_dev, &ai, NULL, &t->mem)); VK(vkBindImageMemory(g_dev, t->img, t->mem, 0));
    VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VK(vkCreateImageView(g_dev, &vci, NULL, &t->view));
    VkFramebufferCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = g_rp, .attachmentCount = 1, .pAttachments = &t->view, .width = w, .height = h, .layers = 1 };
    VK(vkCreateFramebuffer(g_dev, &fci, NULL, &t->fb));
    return 0;
}
static void rm_target(target_t *t) { vkDestroyFramebuffer(g_dev, t->fb, NULL); vkDestroyImageView(g_dev, t->view, NULL); vkDestroyImage(g_dev, t->img, NULL); vkFreeMemory(g_dev, t->mem, NULL); }

static int mk_pipeline(const uint8_t *vs, size_t vn, const uint8_t *fs, size_t fn, VkPipeline *out) {
    VkShaderModuleCreateInfo vmi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vn, .pCode = (const uint32_t *)(const void *)vs };
    VkShaderModuleCreateInfo fmi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = fn, .pCode = (const uint32_t *)(const void *)fs };
    VkShaderModule vm, fm; VK(vkCreateShaderModule(g_dev, &vmi, NULL, &vm)); VK(vkCreateShaderModule(g_dev, &fmi, NULL, &fm));
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vm, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fm, .pName = "main" } };
    VkPipelineVertexInputStateCreateInfo vin = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP };
    VkPipelineViewportStateCreateInfo vp = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba = { .blendEnable = VK_FALSE, .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn };
    VkGraphicsPipelineCreateInfo gp = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vin, .pInputAssemblyState = &ia, .pViewportState = &vp,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &ds, .layout = g_pl, .renderPass = g_rp };
    VkResult r = vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &gp, NULL, out);
    vkDestroyShaderModule(g_dev, vm, NULL); vkDestroyShaderModule(g_dev, fm, NULL);
    if (r != VK_SUCCESS) { printf("FAIL: vkCreateGraphicsPipelines = %d\n", (int)r); return 1; }
    return 0;
}

/* draw `instances` 4-vertex strips and read the target back into px (w * h * 4 bytes, tightly packed RGBA) */
static int draw(VkPipeline pipe, const target_t *t, const pc_t *pc, uint32_t instances, uint8_t *px) {
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_cp, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; VK(vkAllocateCommandBuffers(g_dev, &cai, &cb));
    VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VK(vkBeginCommandBuffer(cb, &cbi));
    VkClearValue clear = { .color = { .float32 = { 0.0f, 0.0f, 0.0f, 0.0f } } };
    VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = g_rp, .framebuffer = t->fb, .renderArea = { { 0, 0 }, { t->w, t->h } }, .clearValueCount = 1, .pClearValues = &clear };
    vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkViewport vp = { 0.0f, 0.0f, (float)t->w, (float)t->h, 0.0f, 1.0f }; VkRect2D sc = { { 0, 0 }, { t->w, t->h } };
    vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdPushConstants(cb, g_pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *pc, pc);
    vkCmdDraw(cb, 4, instances, 0, 0);
    vkCmdEndRenderPass(cb);
    VkBufferImageCopy reg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { t->w, t->h, 1 } };
    vkCmdCopyImageToBuffer(cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_rb, 1, &reg);
    VK(vkEndCommandBuffer(cb));
    memset(g_rbp, 0x5A, (size_t)t->w * t->h * 4u);
    VkSubmitInfo sub = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    VK(vkQueueSubmit(g_q, 1, &sub, VK_NULL_HANDLE)); VK(vkQueueWaitIdle(g_q));
    memcpy(px, g_rbp, (size_t)t->w * t->h * 4u);
    vkFreeCommandBuffers(g_dev, g_cp, 1, &cb);
    return 0;
}

/* ------------------------------------------------------------------ the comparison ------------------------------------------------------------------ */
enum { P_VS32_FS64, P_VS64_FS32, P_VS64_FS64, P_COUNT };
static const char *const P_NAME[P_COUNT] = { "VS32 + FS64 (full-screen strip)", "VS64 + FS32 (64 instanced quads)", "VS64 + FS64 (64 instanced quads)" };
#define NINST 64u
static unsigned n_fail, n_images, n_draws; static unsigned long long n_pixels, n_model_pixels;

static void first_diff(const char *an, const uint8_t *a, const char *bn, const uint8_t *b, uint32_t w, uint32_t h) {
    unsigned long long nd = 0; uint32_t fx = 0, fy = 0; bool have = false;
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) if (memcmp(a + ((size_t)y * w + x) * 4u, b + ((size_t)y * w + x) * 4u, 4) != 0) { if (!have) { fx = x; fy = y; have = true; } nd++; }
    const uint8_t *p = a + ((size_t)fy * w + fx) * 4u, *q = b + ((size_t)fy * w + fx) * 4u;
    printf("    %llu of %u pixels differ; first at (%u, %u): %s = %02x %02x %02x %02x   %s = %02x %02x %02x %02x\n", nd, w * h, fx, fy, an, p[0], p[1], p[2], p[3], bn, q[0], q[1], q[2], q[3]);
}
static unsigned distinct_colours(const uint8_t *px, size_t npx) {
    static uint32_t seen[4096]; unsigned n = 0;
    for (size_t k = 0; k < npx && n < 4096u; k++) { uint32_t c; memcpy(&c, px + k * 4u, 4); unsigned j = 0; for (; j < n; j++) if (seen[j] == c) break; if (j == n) seen[n++] = c; }
    return n;
}

static int compare_one(int pk, VkPipeline pipes[V_COUNT], const target_t *t, const pc_t *pc, unsigned pci, uint8_t *img[V_COUNT]) {
    const uint32_t inst = pk == P_VS32_FS64 ? 1u : NINST; const size_t npx = (size_t)t->w * t->h;
    for (int v = 0; v < V_COUNT; v++) { if (draw(pipes[v], t, pc, inst, img[v])) return 1; n_draws++; }
    n_images++; n_pixels += npx;
    bool bad = false;
    for (int v = V_LOW; v <= V_UNF; v++) if (memcmp(img[V_ORIG], img[v], npx * 4u) != 0) {
        printf("MISMATCH[%s, %ux%u, push constants #%u]: ORIG vs %s\n", P_NAME[pk], t->w, t->h, pci, V_NAME[v]); first_diff("orig", img[V_ORIG], V_NAME[v], img[v], t->w, t->h); bad = true;
    }
    /* the reference itself is meaningful */
    if (pk == P_VS32_FS64) {
        unsigned long long wrong = 0;
        for (uint32_t y = 0; y < t->h; y++) for (uint32_t x = 0; x < t->w; x++) {
            uint8_t m[4]; model_fs64(pc, x, y, KFLAT, m); const uint8_t *p = img[V_ORIG] + ((size_t)y * t->w + x) * 4u;
            if (memcmp(m, p, 4) != 0 && wrong++ == 0) printf("MODEL[%s, %ux%u, push constants #%u]: pixel (%u, %u): ORIG = %02x %02x %02x %02x, C model = %02x %02x %02x %02x\n", P_NAME[pk], t->w, t->h, pci, x, y, p[0], p[1], p[2], p[3], m[0], m[1], m[2], m[3]);
        }
        n_model_pixels += npx;
        if (wrong) { printf("    %llu of %zu ORIG pixels differ from the C model\n", wrong, npx); bad = true; }
    } else if (pk == P_VS64_FS32) {
        uint32_t want[NINST]; bool seen[NINST] = { false }; unsigned long long stray = 0, covered = 0;
        for (uint32_t k = 0; k < NINST; k++) want[k] = model_vs64_flat(pc, k);   /* FS32 writes the flat value's bytes as R G B A = the little-endian uint32 */
        for (size_t k = 0; k < npx; k++) {
            uint32_t c; memcpy(&c, img[V_ORIG] + k * 4u, 4); if (c == 0u) continue;
            uint32_t j = 0; for (; j < NINST; j++) if (want[j] == c) { seen[j] = true; break; }
            if (j == NINST) stray++; else covered++;
        }
        unsigned vis = 0; for (uint32_t k = 0; k < NINST; k++) vis += seen[k];
        n_model_pixels += npx;
        if (stray || vis != NINST || covered * 10u < npx) { printf("MODEL[%s, %ux%u, push constants #%u]: %llu pixels are neither clear nor an instance's flat value, %u of %u instances visible, %llu of %zu pixels covered\n", P_NAME[pk], t->w, t->h, pci, stray, vis, NINST, covered, npx); bad = true; }
    } else {
        const unsigned dc = distinct_colours(img[V_ORIG], npx);
        if (dc < 64u) { printf("MODEL[%s, %ux%u, push constants #%u]: only %u distinct colours: the draw is not exercising the shaders\n", P_NAME[pk], t->w, t->h, pci, dc); bad = true; }
    }
    if (bad) n_fail++;
    return 0;
}

int main(void) {
    if (system("command -v spirv-as >/dev/null 2>&1 && command -v spirv-val >/dev/null 2>&1") != 0) {
        if (getenv("LAGFX_REQUIRE_SPIRV_VAL")) { printf("FAIL: spirv-as/spirv-val missing and LAGFX_REQUIRE_SPIRV_VAL set\n"); return 1; }
        printf("note: spirv-as/spirv-val not installed, skipped\n"); return 77;
    }
    int vs = vk_setup(); if (vs) return vs;
    snprintf(g_tmp, sizeof g_tmp, "/tmp/i64render-XXXXXX"); if (!mkdtemp(g_tmp)) { puts("FAIL: mkdtemp"); return 1; }

    mod_t fs64, vs64, vs32, fs32;
    if (make_module("FS64", FS64, true, &fs64) || make_module("VS64", VS64, true, &vs64) || make_module("VS32", VS32, false, &vs32) || make_module("FS32", FS32, false, &fs32)) return 1;
    const mod_t *PV[P_COUNT] = { &vs32, &vs64, &vs64 }, *PF[P_COUNT] = { &fs64, &fs32, &fs64 };
    VkPipeline pipes[P_COUNT][V_COUNT];
    for (int p = 0; p < P_COUNT; p++) for (int v = 0; v < V_COUNT; v++) if (mk_pipeline(PV[p]->spv[v], PV[p]->n[v], PF[p]->spv[v], PF[p]->n[v], &pipes[p][v])) return 1;

    static const uint32_t SIZES[][2] = { { 64, 64 }, { 250, 130 }, { 33, 255 }, { 256, 256 } };
    static const pc_t PCS[] = {
        { 0, 0x0055000000000000ull, 0x01000000ull, 0, 0 },                                        /* the plain one: VS64's flat value is 0x55000000 + instance (never 0 = the clear colour) */
        { 3, 0x123456789ABCDEF0ull, 0x9E3779B97F4A7C15ull, 1, 0 },
        { 0xFFFFFFFFFFFFFFFFull, 0xFFFFFFFF00000001ull, 0xD6E8FEB86659FD93ull, 2, 0 },            /* sel = -1: x + sel wraps through the high word */
        { 0x100000005ull, 0x8000000123000000ull, 0xFFFFFFFFull, 3, 0 },                           /* sel has a high word; mul = 2^32 - 1 */
        { 0x7FFFFFFFFFFFFFFEull, 0x00000000FFFFFFFFull, 0x100000001ull, 0xFFFFFFFFu, 0 },         /* mode = 0xFFFFFFFF (zero-extended, not sign-extended) */
        { 0xC0FFEE0000000002ull, 0xFEDCBA9876543210ull, 0xA24BAED4963EE407ull, 7, 0 },
    };
    uint8_t *img[V_COUNT]; for (int v = 0; v < V_COUNT; v++) { img[v] = malloc(MAX_W * MAX_H * 4u); if (!img[v]) { puts("FAIL: out of memory"); return 1; } }
    for (size_t s = 0; s < sizeof SIZES / sizeof SIZES[0]; s++) {
        target_t t; if (mk_target(&t, SIZES[s][0], SIZES[s][1])) return 1;
        for (int p = 0; p < P_COUNT; p++) {
            const unsigned before = n_fail;
            for (unsigned k = 0; k < sizeof PCS / sizeof PCS[0]; k++) if (compare_one(p, pipes[p], &t, &PCS[k], k, img)) return 1;
            if (n_fail == before) printf("agree  %-34s %3ux%-3u  %zu push-constant sets: ORIG = LOWERED = UNFOLDED, every pixel\n", P_NAME[p], t.w, t.h, sizeof PCS / sizeof PCS[0]);
        }
        rm_target(&t);
    }

    for (int v = 0; v < V_COUNT; v++) free(img[v]);
    for (int p = 0; p < P_COUNT; p++) for (int v = 0; v < V_COUNT; v++) vkDestroyPipeline(g_dev, pipes[p][v], NULL);
    free_module(&fs64); free_module(&vs64); free_module(&vs32); free_module(&fs32);
    char cmd[160]; snprintf(cmd, sizeof cmd, "rm -rf %s", g_tmp); if (system(cmd) != 0) { /* leftover temp dir only */ }
    vk_teardown();
    printf("%u images (%llu pixels each compared ORIG vs LOWERED and ORIG vs UNFOLDED, %u draws); %llu ORIG pixels checked against the C models; %u lowered modules passed spirv-val; %u FAILED\n",
           n_images, n_pixels, n_draws, n_model_pixels, n_validated, n_fail);
    if (n_fail) return 1;
    printf("PASS: vertex + fragment pipelines render bit-identical images before lowering, after lowering, and after lowering with constant folding off\n");
    return 0;
}

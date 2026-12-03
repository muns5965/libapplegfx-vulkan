/* SPDX-License-Identifier: MIT */
/*
 * Int64 lowering: EXECUTION equivalence. The other int64 tests check structure (spirv-val, instruction counts, operand values) or one translated kernel against a C model; this one checks
 * that a module computes the same before and after lagfx_spv_lower_int64.
 *
 * Every case is a small compute module (spirv-as) that reads 16 64-bit words from a storage buffer and writes 64 64-bit + 64 32-bit words to another. Three variants are run with the
 * same inputs on lavapipe (shaderInt64 + robustBufferAccess enabled):
 *     ORIG      the module as written (64-bit integers, executed natively by the driver)
 *     LOWERED   lagfx_spv_lower_int64 (constant 64-bit indices folded at lowering time)
 *     UNFOLDED  lagfx_spv_lower_int64 with LAGFX_TEST_NO_CONST_FOLD=1 (the folding tables "could not be allocated": every 64-bit index goes through the run-time guard)
 * and the whole output buffer must be bit-identical in all three.
 *
 * Out-of-range dynamic indices are undefined behaviour in SPIR-V, so ORIG has no defined result for them. Those inputs (marked "UB") are run on LOWERED and UNFOLDED only, and only
 *   - for OpVectorExtractDynamic / OpVectorInsertDynamic (the driver evaluates them as a select chain: no memory access), and
 *   - for access chains into a STORAGE BUFFER (robustBufferAccess bounds every access).
 * They are NOT run for access chains into Private / Function variables: nothing bounds those, an index of 0xFFFFFFFF is a wild pointer in the driver's JIT code.
 * A LOWERED / UNFOLDED difference on a UB input fails the test, except where a case is marked X_UB_MAY_DIFFER (the driver treats a constant and a computed out-of-range index differently;
 * the one known place is explained in main). Those are reported under their own label, "UNDEFINED IN SOURCE", and counted apart from defects and limitations: the original module has no
 * defined result there, so there is nothing for the lowering to preserve.
 *
 * Every lowered module of every case, on BOTH paths, must pass spirv-val (equiv_case fails otherwise; the summary prints the count). Modules the pass must REFUSE (a struct member index
 * that is not a usable constant, ...) are checked by refuse_case: rc -1 with the expected reason on both paths, no output.
 *
 * Exit 77 (skip): no Vulkan device with shaderInt64, or spirv-as / spirv-val not installed.
 */
#include "air2spv/spv_lower_int64.h"
#include <vulkan/vulkan.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NQ 16u                      /* input: ulong q[16] */
#define NR 64u                      /* output member 0: ulong r[64] */
#define NW 64u                      /* output member 1: uint  w[64] */
#define OUT_BYTES (NR * 8u + NW * 4u)
#define MAX_IN 400u

/* ------------------------------------------------------------------ text builder ------------------------------------------------------------------ */
typedef struct { char *s; size_t n, cap; } sb_t;
static void A(sb_t *b, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int need = vsnprintf(NULL, 0, fmt, ap); va_end(ap);
    if (b->n + (size_t)need + 1u > b->cap) { b->cap = (b->cap + (size_t)need + 1u) * 2u; b->s = realloc(b->s, b->cap); if (!b->s) abort(); }
    va_start(ap, fmt); vsnprintf(b->s + b->n, (size_t)need + 1u, fmt, ap); va_end(ap); b->n += (size_t)need;
}

enum {
    T_ULONG_FIRST = 1u << 0,   /* the 64-bit type is declared before the 32-bit int and bool (the pass hoists them) */
    T_SIGNED      = 1u << 1,   /* the single 64-bit type is the signed one */
    T_UV2_BEFORE  = 1u << 2,   /* the module already has a uvec2 type, declared before the 64-bit type (the 64-bit type id is merged into it) */
    T_UV2_AFTER   = 1u << 3,   /* ... declared after it (hoisted) */
    T_INT16       = 1u << 4,
    T_S32         = 1u << 5,
    T_GLSL        = 1u << 6,   /* %glsl = OpExtInstImport "GLSL.std.450" */
    T_RT          = 1u << 7,   /* %rt: a second view of binding 0 as { uint data[]; } (for OpArrayLength: 16 ulongs = 32 uints) */
};

/* capabilities, interface, types, constants %k0..%k63 (32-bit). `globals`: extra declarations of the case (64-bit constants). */
static void preamble(sb_t *b, uint32_t tf, const char *globals) {
    A(b, "OpCapability Shader\nOpCapability Int64\n%s%s"
         "OpMemoryModel Logical GLSL450\nOpEntryPoint GLCompute %%main \"main\"\nOpExecutionMode %%main LocalSize 1 1 1\n"
         "OpDecorate %%a_q ArrayStride 8\nOpDecorate %%a_r ArrayStride 8\nOpDecorate %%a_w ArrayStride 4\n"
         "OpMemberDecorate %%Sin 0 Offset 0\nOpDecorate %%Sin Block\nOpMemberDecorate %%Sout 0 Offset 0\nOpMemberDecorate %%Sout 1 Offset %u\nOpDecorate %%Sout Block\n"
         "OpDecorate %%in DescriptorSet 0\nOpDecorate %%in Binding 0\nOpDecorate %%out DescriptorSet 0\nOpDecorate %%out Binding 1\n"
         "%s%%void = OpTypeVoid\n%%fn = OpTypeFunction %%void\n", (tf & T_INT16) ? "OpCapability Int16\n" : "", (tf & T_GLSL) ? "%glsl = OpExtInstImport \"GLSL.std.450\"\n" : "", NR * 8u,
         (tf & T_RT) ? "OpDecorate %a_rt ArrayStride 4\nOpMemberDecorate %Srt 0 Offset 0\nOpDecorate %Srt Block\nOpDecorate %rt DescriptorSet 0\nOpDecorate %rt Binding 0\n" : "");
    const char *ul = (tf & T_SIGNED) ? "%ulong = OpTypeInt 64 1\n" : "%ulong = OpTypeInt 64 0\n";
    if (tf & T_ULONG_FIRST) A(b, "%s", ul);
    A(b, "%%uint = OpTypeInt 32 0\n");
    if (tf & T_UV2_BEFORE) A(b, "%%uv2 = OpTypeVector %%uint 2\n");
    if (!(tf & T_ULONG_FIRST)) A(b, "%%bool = OpTypeBool\n%s", ul); else A(b, "%%bool = OpTypeBool\n");
    if (tf & T_UV2_AFTER) A(b, "%%uv2 = OpTypeVector %%uint 2\n");
    if (tf & T_INT16) A(b, "%%ushort = OpTypeInt 16 0\n%%short = OpTypeInt 16 1\n");
    if (tf & T_S32) A(b, "%%int = OpTypeInt 32 1\n");
    for (unsigned k = 0; k < 64u; k++) A(b, "%%k%u = OpConstant %%uint %u\n", k, k);
    A(b, "%%kAB = OpConstant %%uint 0xABCD1234\n"
         "%%a_q = OpTypeArray %%ulong %%k16\n%%k64 = OpConstant %%uint 64\n%%a_r = OpTypeArray %%ulong %%k64\n%%a_w = OpTypeArray %%uint %%k64\n"
         "%%Sin = OpTypeStruct %%a_q\n%%Sout = OpTypeStruct %%a_r %%a_w\n%%pSin = OpTypePointer StorageBuffer %%Sin\n%%pSout = OpTypePointer StorageBuffer %%Sout\n"
         "%%in = OpVariable %%pSin StorageBuffer\n%%out = OpVariable %%pSout StorageBuffer\n%%p_ul = OpTypePointer StorageBuffer %%ulong\n%%p_u = OpTypePointer StorageBuffer %%uint\n"
         "%%uv4 = OpTypeVector %%uint 4\n%%a_u4 = OpTypeArray %%uint %%k4\n%%pp_arr = OpTypePointer Private %%a_u4\n%%arr = OpVariable %%pp_arr Private\n%%pp_u = OpTypePointer Private %%uint\n"
         "%%pf_uv4 = OpTypePointer Function %%uv4\n%%pf_u = OpTypePointer Function %%uint\n%%pf_ul = OpTypePointer Function %%ulong\n"
         "%%T = OpTypeStruct %%ulong %%uint\n%%fn2 = OpTypeFunction %%ulong %%ulong %%ulong\n%s%s",
         (tf & T_RT) ? "%a_rt = OpTypeRuntimeArray %uint\n%Srt = OpTypeStruct %a_rt\n%pSrt = OpTypePointer StorageBuffer %Srt\n%rt = OpVariable %pSrt StorageBuffer\n" : "", globals ? globals : "");
}
static void Q(sb_t *b, unsigned n) { A(b, "%%qp%u = OpAccessChain %%p_ul %%in %%k0 %%k%u\n%%q%u = OpLoad %%ulong %%qp%u\n", n, n, n, n); }                /* %qN = in.q[N] */
static void R(sb_t *b, unsigned n, const char *id) { A(b, "%%rp%u = OpAccessChain %%p_ul %%out %%k0 %%k%u\nOpStore %%rp%u %s\n", n, n, n, id); }          /* out.r[N] = id (64-bit) */
static void W(sb_t *b, unsigned n, const char *id) { A(b, "%%wp%u = OpAccessChain %%p_u %%out %%k1 %%k%u\nOpStore %%wp%u %s\n", n, n, n, id); }           /* out.w[N] = id (32-bit) */
static void main_open(sb_t *b) { A(b, "%%main = OpFunction %%void None %%fn\n%%entry = OpLabel\n%%fv = OpVariable %%pf_uv4 Function\n%%lv = OpVariable %%pf_ul Function\n"); }
static void main_close(sb_t *b) { A(b, "OpReturn\nOpFunctionEnd\n"); }

/* ------------------------------------------------------------------ case: arithmetic ------------------------------------------------------------------ */
/* a = q[0], b = q[1], s = q[2] (shift amount, the inputs keep it in 0..63: a shift by >= the bit width is undefined in SPIR-V). Everything the pass lists as lowered. */
static void build_arith(sb_t *b, uint32_t tf, uint64_t unused) {
    (void)unused;
    preamble(b, tf, "%c64a = OpConstant %ulong 0x123456789ABCDEF0\n%c64b = OpConstant %ulong 0xFFFFFFFF00000001\n%c64n = OpConstantNull %ulong\n%c64_3 = OpConstant %ulong 3\n"
                    "%c64one = OpConstant %ulong 1\n%c64zero = OpConstant %ulong 0\n%und = OpUndef %ulong\n");
    A(b, "%%callee = OpFunction %%ulong None %%fn2\n%%cx = OpFunctionParameter %%ulong\n%%cy = OpFunctionParameter %%ulong\n%%cl = OpLabel\n"
         "%%cs = OpShiftLeftLogical %%ulong %%cy %%k1\n%%cr = OpBitwiseXor %%ulong %%cx %%cs\nOpReturnValue %%cr\nOpFunctionEnd\n");
    main_open(b);
    Q(b, 0); Q(b, 1); Q(b, 2);
    A(b, "%%s32 = OpUConvert %%uint %%q2\n");
    static const char *bin[] = { "OpIAdd", "OpISub", "OpIMul", "OpBitwiseAnd", "OpBitwiseOr", "OpBitwiseXor" };
    unsigned r = 0; char id[32];
    for (unsigned k = 0; k < 6u; k++) { A(b, "%%x%u = %s %%ulong %%q0 %%q1\n", r, bin[k]); snprintf(id, sizeof id, "%%x%u", r); R(b, r, id); r++; }
    A(b, "%%x%u = OpSNegate %%ulong %%q0\n", r); snprintf(id, sizeof id, "%%x%u", r); R(b, r, id); r++;
    A(b, "%%x%u = OpNot %%ulong %%q0\n", r); snprintf(id, sizeof id, "%%x%u", r); R(b, r, id); r++;
    static const char *sh[] = { "OpShiftLeftLogical", "OpShiftRightLogical", "OpShiftRightArithmetic" };
    for (unsigned k = 0; k < 3u; k++) { A(b, "%%x%u = %s %%ulong %%q0 %%q2\n", r, sh[k]); snprintf(id, sizeof id, "%%x%u", r); R(b, r, id); r++; }      /* 64-bit amount */
    for (unsigned k = 0; k < 3u; k++) { A(b, "%%x%u = %s %%ulong %%q0 %%s32\n", r, sh[k]); snprintf(id, sizeof id, "%%x%u", r); R(b, r, id); r++; }     /* 32-bit amount */
    for (unsigned k = 0; k < 3u; k++) { A(b, "%%x%u = %s %%ulong %%q1 %%k33\n", r, sh[k]); snprintf(id, sizeof id, "%%x%u", r); R(b, r, id); r++; }     /* constant amount crossing the word */
    static const char *cmp[] = { "OpIEqual", "OpINotEqual", "OpULessThan", "OpULessThanEqual", "OpUGreaterThan", "OpUGreaterThanEqual", "OpSLessThan", "OpSLessThanEqual", "OpSGreaterThan", "OpSGreaterThanEqual" };
    for (unsigned k = 0; k < 10u; k++) { A(b, "%%c%u = %s %%bool %%q0 %%q1\n%%cw%u = OpSelect %%uint %%c%u %%k1 %%k0\n", k, cmp[k], k, k); snprintf(id, sizeof id, "%%cw%u", k); W(b, k, id); }
    for (unsigned k = 0; k < 10u; k++) { A(b, "%%d%u = %s %%bool %%q0 %%c64b\n%%dw%u = OpSelect %%uint %%d%u %%k1 %%k0\n", k, cmp[k], k, k); snprintf(id, sizeof id, "%%dw%u", k); W(b, 10u + k, id); }   /* against a constant */
    A(b, "%%sel = OpSelect %%ulong %%c2 %%q0 %%q1\n"); R(b, r++, "%sel");
    A(b, "%%tr = OpUConvert %%uint %%q0\n"); W(b, 20, "%tr");                                    /* 64 -> 32 */
    if (!(tf & T_SIGNED)) { A(b, "%%zx = OpUConvert %%ulong %%tr\n"); R(b, r++, "%zx"); }       /* 32 -> 64, zero extension (spirv-val: OpUConvert needs an unsigned result type, so not in the signed variant) */
    A(b, "%%sx = OpSConvert %%ulong %%tr\n"); R(b, r++, "%sx");                                  /* 32 -> 64, sign extension (unsigned-typed source) */
    A(b, "%%ka = OpIAdd %%ulong %%q0 %%c64a\n"); R(b, r++, "%ka");
    A(b, "%%kb = OpIMul %%ulong %%q0 %%c64b\n"); R(b, r++, "%kb");
    A(b, "%%kn = OpISub %%ulong %%c64n %%q1\n"); R(b, r++, "%kn");
    A(b, "%%cp = OpCopyObject %%ulong %%q1\n"); R(b, r++, "%cp");
    A(b, "%%call = OpFunctionCall %%ulong %%callee %%q0 %%q1\n"); R(b, r++, "%call");
    A(b, "OpStore %%lv %%q0\n%%lvv = OpLoad %%ulong %%lv\n%%lvs = OpIAdd %%ulong %%lvv %%c64one\nOpStore %%lv %%lvs\n%%lvw = OpLoad %%ulong %%lv\n"); R(b, r++, "%lvw");
    A(b, "%%tc = OpCompositeConstruct %%T %%q0 %%k7\n%%ti = OpCompositeInsert %%T %%q1 %%tc 0\n%%te0 = OpCompositeExtract %%ulong %%tc 0\n%%te1 = OpCompositeExtract %%ulong %%ti 0\n"); R(b, r++, "%te0"); R(b, r++, "%te1");
    A(b, "%%us = OpSelect %%ulong %%c0 %%und %%q0\n%%us2 = OpSelect %%ulong %%c0 %%q0 %%us\n"); R(b, r++, "%us2");   /* OpUndef flows through a select whose result never depends on it */
    if (tf & (T_UV2_BEFORE | T_UV2_AFTER)) {   /* REAL uvec2 values next to the lowered ones: their arithmetic stays component-wise (no carry into the second component) */
        A(b, "%%tb = OpUConvert %%uint %%q1\n%%va = OpCompositeConstruct %%uv2 %%tr %%tb\n%%vb = OpCompositeConstruct %%uv2 %%tb %%s32\n"
             "%%vadd = OpIAdd %%uv2 %%va %%vb\n%%vsub = OpISub %%uv2 %%va %%vb\n%%vmul = OpIMul %%uv2 %%va %%vb\n%%vneg = OpSNegate %%uv2 %%va\n%%vshl = OpShiftLeftLogical %%uv2 %%va %%vb\n");
        static const char *vn[] = { "vadd", "vsub", "vmul", "vneg", "vshl" };
        for (unsigned k = 0; k < 5u; k++) for (unsigned c = 0; c < 2u; c++) { A(b, "%%%s_%u = OpCompositeExtract %%uint %%%s %u\n", vn[k], c, vn[k], c); snprintf(id, sizeof id, "%%%s_%u", vn[k], c); W(b, 30u + k * 2u + c, id); }
    }
    /* if / else joined by a 64-bit OpPhi */
    A(b, "OpSelectionMerge %%mj None\nOpBranchConditional %%c2 %%bt %%bf\n%%bt = OpLabel\n%%pt = OpIAdd %%ulong %%q0 %%q1\nOpBranch %%mj\n%%bf = OpLabel\n%%pf = OpISub %%ulong %%q0 %%q1\nOpBranch %%mj\n"
         "%%mj = OpLabel\n%%phi = OpPhi %%ulong %%pt %%bt %%pf %%bf\n"); R(b, r++, "%phi");
    /* a 4-iteration loop: acc = acc * 3 + a, 64-bit OpPhi on the back edge */
    A(b, "OpBranch %%lh\n%%lh = OpLabel\n%%acc = OpPhi %%ulong %%q1 %%mj %%acc2 %%lc\n%%i = OpPhi %%uint %%k0 %%mj %%i2 %%lc\n%%lcnd = OpULessThan %%bool %%i %%k4\nOpLoopMerge %%lm %%lc None\nOpBranchConditional %%lcnd %%lb %%lm\n"
         "%%lb = OpLabel\n%%lt = OpIMul %%ulong %%acc %%c64_3\n%%acc2 = OpIAdd %%ulong %%lt %%q0\nOpBranch %%lc\n%%lc = OpLabel\n%%i2 = OpIAdd %%uint %%i %%k1\nOpBranch %%lh\n%%lm = OpLabel\n"); R(b, r++, "%acc");
    main_close(b);
}

/* ------------------------------------------------------------------ case: conversions ------------------------------------------------------------------ */
enum { CV_16 = 1, CV_FROM_S32, CV_TO_S32, CV_OF_EXTRACT, CV_OF_ANY, CV_16_OF_EXTRACT };
static void build_conv(sb_t *b, uint32_t tf, uint64_t which) {
    preamble(b, tf, which == CV_OF_ANY ? "%m3 = OpConstant %ulong 3\n" : which == CV_16_OF_EXTRACT ? "%sv2 = OpTypeVector %ushort 2\n" : NULL); main_open(b); Q(b, 0);
    switch ((int)which) {
    case CV_16:   /* 64 -> 16 (truncation), 16 -> 64 zero and sign extension */
        A(b, "%%t = OpUConvert %%ushort %%q0\n%%z = OpUConvert %%ulong %%t\n%%s = OpSConvert %%ulong %%t\n%%t32 = OpUConvert %%uint %%t\n"); R(b, 0, "%z"); R(b, 1, "%s"); W(b, 0, "%t32");
        break;
    case CV_FROM_S32:   /* a SIGNED 32-bit source, sign- and zero-extended to 64 */
        A(b, "%%t = OpUConvert %%uint %%q0\n%%si = OpBitcast %%int %%t\n%%s = OpSConvert %%ulong %%si\n%%z = OpUConvert %%ulong %%si\n"); R(b, 0, "%s"); R(b, 1, "%z");
        break;
    case CV_TO_S32:     /* 64 -> a SIGNED 32-bit result */
        A(b, "%%si = OpSConvert %%int %%q0\n%%u = OpBitcast %%uint %%si\n"); W(b, 0, "%u");
        break;
    case CV_OF_ANY: {   /* 32-bit sources produced by instructions outside the pass's old fixed list (needs T_GLSL | T_RT): each one zero- AND sign-extended to 64 bits */
        Q(b, 1); Q(b, 2);
        A(b, "%%t = OpUConvert %%uint %%q0\n%%u = OpUConvert %%uint %%q1\n%%s = OpUConvert %%uint %%q2\n%%di = OpBitwiseAnd %%uint %%s %%k3\n"
             "%%v = OpCompositeConstruct %%uv4 %%t %%u %%s %%kAB\n"
             "%%src0 = OpVectorExtractDynamic %%uint %%v %%di\n"                                         /* run-time 32-bit index */
             "%%src1 = OpVectorExtractDynamic %%uint %%v %%k1\n"                                         /* constant index */
             "%%ins = OpVectorInsertDynamic %%uv4 %%v %%k9 %%di\n%%src2 = OpCompositeExtract %%uint %%ins 1\n" /* OpCompositeExtract from a vector (itself an OpVectorInsertDynamic result) */
             "%%shf = OpVectorShuffle %%uv4 %%v %%ins 7 2 1 4\n%%src3 = OpCompositeExtract %%uint %%shf 0\n"
             "%%src4 = OpExtInst %%uint %%glsl UMin %%t %%u\n%%src5 = OpExtInst %%uint %%glsl SMax %%t %%u\n%%src6 = OpExtInst %%uint %%glsl FindUMsb %%t\n"   /* FindUMsb(0) = -1: the sign extension matters */
             "%%src7 = OpBitFieldUExtract %%uint %%t %%k4 %%k9\n%%src8 = OpBitFieldSExtract %%uint %%t %%k4 %%k9\n%%src9 = OpBitCount %%uint %%u\n%%src10 = OpBitReverse %%uint %%t\n"
             "%%src11 = OpArrayLength %%uint %%rt 0\n"
             "%%src12 = OpExtInst %%uint %%glsl UClamp %%t %%k5 %%kAB\n"
             "%%qi = OpBitwiseAnd %%ulong %%q2 %%m3\n%%src13 = OpVectorExtractDynamic %%uint %%v %%qi\n");   /* a 64-bit run-time index (guarded), result converted back up */
        for (unsigned k = 0; k < 14u; k++) { char id[16];
            A(b, "%%z%u = OpUConvert %%ulong %%src%u\n%%x%u = OpSConvert %%ulong %%src%u\n", k, k, k, k);
            snprintf(id, sizeof id, "%%z%u", k); R(b, 2u * k, id); snprintf(id, sizeof id, "%%x%u", k); R(b, 2u * k + 1u, id); }
        /* a 64-bit shift whose 32-bit amount comes from such an instruction (kept in 0..31) */
        A(b, "%%amt = OpBitwiseAnd %%uint %%src0 %%k31\n%%shl = OpShiftLeftLogical %%ulong %%q0 %%amt\n%%shr = OpShiftRightArithmetic %%ulong %%q1 %%amt\n"); R(b, 40, "%shl"); R(b, 41, "%shr");
        break;
    }
    case CV_16_OF_EXTRACT:   /* a 16-bit source produced by OpVectorExtractDynamic (needs T_INT16): the narrower-than-32 branch */
        A(b, "%%t = OpUConvert %%ushort %%q0\n%%v = OpCompositeConstruct %%sv2 %%t %%t\n%%e = OpVectorExtractDynamic %%ushort %%v %%k1\n%%z = OpUConvert %%ulong %%e\n%%x = OpSConvert %%ulong %%e\n"); R(b, 0, "%z"); R(b, 1, "%x");
        break;
    default:            /* the 32-bit source is the result of an OpVectorExtractDynamic (an instruction whose result type the pass did not track: it used to refuse this) */
        A(b, "%%t = OpUConvert %%uint %%q0\n%%v = OpCompositeConstruct %%uv4 %%t %%t %%t %%t\n%%e = OpVectorExtractDynamic %%uint %%v %%k1\n%%z = OpUConvert %%ulong %%e\n"); R(b, 0, "%z");
        break;
    }
    main_close(b);
}

/* ------------------------------------------------------------------ case: 64-bit indices ------------------------------------------------------------------ */
enum { K_EXT, K_INS, K_ACC_PRIV, K_ACC_VEC, K_ACC_SB, K_INB_SB, K_ACC_MEMBER, K_COUNT };
static const char *const K_NAME[K_COUNT] = { "OpVectorExtractDynamic", "OpVectorInsertDynamic", "OpAccessChain(Private array)", "OpAccessChain(Function vector)", "OpAccessChain(storage buffer)", "OpInBoundsAccessChain(storage buffer)", "OpAccessChain(struct member = 64-bit constant)" };
static const uint32_t K_LIMIT[K_COUNT] = { 4, 4, 4, 4, 16, 16, 16 };             /* indices below this are in range */
static const bool K_UB_OK[K_COUNT] = { true, true, false, false, true, true, true };   /* out-of-range inputs may be executed on the lowered variants (see the file comment) */
enum { S_CONST, S_NULL, S_LOADED, S_COMPUTED };
#define IDX_PACK(kind, src) (((uint64_t)(kind) << 8) | (uint64_t)(src))
static uint64_t g_idx_const;   /* S_CONST: the constant */
/* idx = the 64-bit index. v = uvec4(low words of q[4..7]). Each kind reads through the index, writes through it where it can, and dumps what it touched; the index is used again in a second basic block. */
static void build_index(sb_t *b, uint32_t tf, uint64_t packed) {
    const int kind = (int)(packed >> 8), src = (int)(packed & 0xffu);
    char g[160] = ""; const char *idx = "%idx";
    if (src == S_CONST) snprintf(g, sizeof g, "%%idx = OpConstant %%ulong 0x%llx\n", (unsigned long long)g_idx_const);
    else if (src == S_NULL) snprintf(g, sizeof g, "%%idx = OpConstantNull %%ulong\n");
    if (kind == K_ACC_MEMBER) strncat(g, "%m64 = OpConstant %ulong 1\n", sizeof g - strlen(g) - 1u);
    preamble(b, tf, g); main_open(b);
    Q(b, 0); Q(b, 1);
    if (src == S_LOADED) idx = "%q0";
    if (src == S_COMPUTED) { A(b, "%%sum = OpIAdd %%ulong %%q0 %%q1\n"); idx = "%sum"; }   /* a 64-bit arithmetic RESULT as the index (carry into / out of the high word) */
    for (unsigned k = 4; k < 8u; k++) { Q(b, k); A(b, "%%l%u = OpUConvert %%uint %%q%u\n", k, k); }
    A(b, "%%v = OpCompositeConstruct %%uv4 %%l4 %%l5 %%l6 %%l7\n");
    switch (kind) {
    case K_EXT:
        A(b, "%%e0 = OpVectorExtractDynamic %%uint %%v %s\nOpBranch %%l2\n%%l2 = OpLabel\n%%e1 = OpVectorExtractDynamic %%uint %%v %s\n%%e2 = OpVectorExtractDynamic %%uint %%v %s\n", idx, idx, idx);
        W(b, 0, "%e0"); W(b, 1, "%e1"); W(b, 2, "%e2");
        break;
    case K_INS:
        A(b, "%%i0 = OpVectorInsertDynamic %%uv4 %%v %%kAB %s\nOpBranch %%l2\n%%l2 = OpLabel\n%%i1 = OpVectorInsertDynamic %%uv4 %%i0 %%k9 %s\n", idx, idx);
        for (unsigned c = 0; c < 4u; c++) { char id[16]; A(b, "%%i0_%u = OpCompositeExtract %%uint %%i0 %u\n%%i1_%u = OpCompositeExtract %%uint %%i1 %u\n", c, c, c, c);
            snprintf(id, sizeof id, "%%i0_%u", c); W(b, c, id); snprintf(id, sizeof id, "%%i1_%u", c); W(b, 4u + c, id); }
        break;
    case K_ACC_PRIV:
        for (unsigned c = 0; c < 4u; c++) A(b, "%%ap%u = OpAccessChain %%pp_u %%arr %%k%u\nOpStore %%ap%u %%l%u\n", c, c, c, 4u + c);
        A(b, "%%p0 = OpAccessChain %%pp_u %%arr %s\n%%e0 = OpLoad %%uint %%p0\nOpBranch %%l2\n%%l2 = OpLabel\n%%p1 = OpAccessChain %%pp_u %%arr %s\nOpStore %%p1 %%kAB\n", idx, idx);
        W(b, 0, "%e0");
        for (unsigned c = 0; c < 4u; c++) { char id[16]; A(b, "%%ad%u = OpLoad %%uint %%ap%u\n", c, c); snprintf(id, sizeof id, "%%ad%u", c); W(b, 1u + c, id); }
        break;
    case K_ACC_VEC:
        A(b, "OpStore %%fv %%v\n%%p0 = OpAccessChain %%pf_u %%fv %s\n%%e0 = OpLoad %%uint %%p0\nOpBranch %%l2\n%%l2 = OpLabel\n%%p1 = OpAccessChain %%pf_u %%fv %s\nOpStore %%p1 %%kAB\n%%fvv = OpLoad %%uv4 %%fv\n", idx, idx);
        W(b, 0, "%e0");
        for (unsigned c = 0; c < 4u; c++) { char id[16]; A(b, "%%fd%u = OpCompositeExtract %%uint %%fvv %u\n", c, c); snprintf(id, sizeof id, "%%fd%u", c); W(b, 1u + c, id); }
        break;
    case K_ACC_SB: case K_INB_SB: case K_ACC_MEMBER: {
        const char *op = kind == K_INB_SB ? "OpInBoundsAccessChain" : "OpAccessChain";
        /* read in.q[idx] (64-bit element), write out.w[32 .. ] marker, then write out.w[idx] THROUGH the 64-bit index (member 1 selected by a 32-bit, or for K_ACC_MEMBER a 64-bit, constant) */
        A(b, "%%p0 = %s %%p_ul %%in %%k0 %s\n%%e0 = OpLoad %%ulong %%p0\nOpBranch %%l2\n%%l2 = OpLabel\n%%p1 = %s %%p_u %%out %s %s\nOpStore %%p1 %%kAB\n", op, idx, op, kind == K_ACC_MEMBER ? "%m64" : "%k1", idx);
        R(b, 0, "%e0");
        break;
    }
    default: break;
    }
    main_close(b);
}

/* ------------------------------------------------------------------ case: nested aggregates, 64-bit constants where SPIR-V demands a constant ------------------------------------------------------------------ */
/* O = { ulong; N[len4] }, N = { uint; uint[len4] } in a Private variable; len4 is a 64-BIT constant array length; every member index is a 64-bit constant (OpConstant or OpConstantNull),
 * every array index a 64-bit run-time value (q0 & 3, q1 & 3: always in range, the variable is not bounds-checked). which = 1: the 64-bit type is declared first. */
static void build_nested(sb_t *b, uint32_t tf, uint64_t unused) {
    (void)unused;
    preamble(b, tf, "%m1 = OpConstant %ulong 1\n%m0 = OpConstantNull %ulong\n%m0b = OpConstant %ulong 0\n%len4 = OpConstant %ulong 4\n%c3 = OpConstant %ulong 3\n"
                    "%a64 = OpTypeArray %uint %len4\n%N = OpTypeStruct %uint %a64\n%a_N = OpTypeArray %N %len4\n%O = OpTypeStruct %ulong %a_N\n%ppO = OpTypePointer Private %O\n%o = OpVariable %ppO Private\n"
                    "%pp_ul = OpTypePointer Private %ulong\n");
    main_open(b); Q(b, 0); Q(b, 1); Q(b, 2);
    A(b, "%%i = OpBitwiseAnd %%ulong %%q0 %%c3\n%%j = OpBitwiseAnd %%ulong %%q1 %%c3\n");
    for (unsigned a = 0; a < 4u; a++) {
        A(b, "%%fh%u = OpAccessChain %%pp_u %%o %%k1 %%k%u %%k0\nOpStore %%fh%u %%k%u\n", a, a, a, 40u + a);
        for (unsigned c = 0; c < 4u; c++) A(b, "%%fe%u_%u = OpAccessChain %%pp_u %%o %%k1 %%k%u %%k1 %%k%u\nOpStore %%fe%u_%u %%k%u\n", a, c, a, c, a, c, a * 4u + c + 1u);
    }
    A(b, "%%po = OpAccessChain %%pp_ul %%o %%m0\nOpStore %%po %%q2\n"                                          /* member 0 by a 64-bit OpConstantNull */
         "%%p = OpAccessChain %%pp_u %%o %%m1 %%i %%m1 %%j\n%%e0 = OpLoad %%uint %%p\n"                        /* o.1[i].1[j] */
         "%%p2 = OpInBoundsAccessChain %%pp_u %%o %%m1 %%j %%m0b\n%%e1 = OpLoad %%uint %%p2\n"                 /* o.1[j].0 */
         "OpBranch %%l2\n%%l2 = OpLabel\n%%p3 = OpAccessChain %%pp_u %%o %%m1 %%j %%m1 %%i\nOpStore %%p3 %%kAB\n"   /* o.1[j].1[i] = marker, in a second block */
         "%%po2 = OpAccessChain %%pp_ul %%o %%m0b\n%%ov = OpLoad %%ulong %%po2\n");
    W(b, 0, "%e0"); W(b, 1, "%e1"); R(b, 0, "%ov");
    for (unsigned a = 0; a < 4u; a++) for (unsigned c = 0; c < 4u; c++) { char id[24];
        A(b, "%%dp%u_%u = OpAccessChain %%pp_u %%o %%k1 %%k%u %%k1 %%k%u\n%%dv%u_%u = OpLoad %%uint %%dp%u_%u\n", a, c, a, c, a, c, a, c); snprintf(id, sizeof id, "%%dv%u_%u", a, c); W(b, 2u + a * 4u + c, id); }
    main_close(b);
}

/* ------------------------------------------------------------------ case: modules the pass must refuse ------------------------------------------------------------------ */
/* Invalid SPIR-V on purpose (spirv-as does not validate): the pass must return -1 with a reason, on both paths, instead of a "successful" module that spirv-val rejects. */
enum { RF_MEMBER_LOADED, RF_MEMBER_HIGH_WORD, RF_MEMBER_TOO_BIG, RF_ARRAY_LEN_HIGH_WORD, RF_COUNT };
static void build_refuse(sb_t *b, uint32_t tf, uint64_t which) {
    preamble(b, tf, "%big = OpConstant %ulong 0x100000001\n%five = OpConstant %ulong 5\n%biglen = OpConstant %ulong 0x100000004\n");
    if (which == RF_ARRAY_LEN_HIGH_WORD) A(b, "%%a_big = OpTypeArray %%uint %%biglen\n%%pp_big = OpTypePointer Private %%a_big\n%%bigv = OpVariable %%pp_big Private\n");
    main_open(b); Q(b, 0);
    switch ((int)which) {
    case RF_MEMBER_LOADED:    A(b, "%%p = OpAccessChain %%p_u %%out %%q0 %%k0\nOpStore %%p %%kAB\n"); break;      /* a struct member selected by a run-time 64-bit value */
    case RF_MEMBER_HIGH_WORD: A(b, "%%p = OpAccessChain %%p_u %%out %%big %%k0\nOpStore %%p %%kAB\n"); break;     /* ... by a constant whose LOW word (1) would be a valid member */
    case RF_MEMBER_TOO_BIG:   A(b, "%%p = OpAccessChain %%p_u %%out %%five %%k0\nOpStore %%p %%kAB\n"); break;    /* ... by a constant past the last member */
    default:                  A(b, "%%p = OpAccessChain %%pp_u %%bigv %%k0\nOpStore %%p %%kAB\n"); break;         /* an array whose 64-bit length has a high word */
    }
    main_close(b);
}

/* ------------------------------------------------------------------ assemble / lower / validate ------------------------------------------------------------------ */
static char g_tmp[64];
static int sys_quiet(const char *cmd) { int rc = system(cmd); return rc; }
static uint8_t *assemble(const char *text, size_t *n) {
    char tx[96], bin[96], cmd[320];
    snprintf(tx, sizeof tx, "%s/m.spvasm", g_tmp); snprintf(bin, sizeof bin, "%s/m.spv", g_tmp);
    FILE *f = fopen(tx, "w"); if (!f) return NULL; fputs(text, f); fclose(f);
    snprintf(cmd, sizeof cmd, "spirv-as --target-env vulkan1.1 %s -o %s", tx, bin);
    if (sys_quiet(cmd) != 0) return NULL;
    f = fopen(bin, "rb"); if (!f) return NULL; fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
    uint8_t *p = malloc((size_t)sz); if (!p || fread(p, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(p); return NULL; }
    fclose(f); *n = (size_t)sz; return p;
}
static bool validate(const uint8_t *spv, size_t n, bool quiet) {
    char bin[96], cmd[320]; snprintf(bin, sizeof bin, "%s/v.spv", g_tmp);
    FILE *f = fopen(bin, "wb"); if (!f) return false; fwrite(spv, 1, n, f); fclose(f);
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.1 %s%s", bin, quiet ? " >/dev/null 2>&1" : "");
    return sys_quiet(cmd) == 0;
}
static bool has_cap_int64(const uint8_t *b, size_t n) {
    const uint32_t *w = (const uint32_t *)(const void *)b;
    for (size_t i = 5; i < n / 4u;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu; if (!wc) return false; if (op == 17u && w[i + 1] == 11u) return true; i += wc; }
    return false;
}

/* ------------------------------------------------------------------ Vulkan ------------------------------------------------------------------ */
#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { printf("FAIL %s:%d: %s = %d\n", __FILE__, __LINE__, #call, (int)r_); return 1; } } while (0)
static VkInstance g_inst; static VkPhysicalDevice g_pd; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf;
typedef struct { VkBuffer b; VkDeviceMemory m; uint8_t *p; } buf_t;
static buf_t g_in, g_out;
static VkDescriptorSetLayout g_dl; static VkPipelineLayout g_pl; static VkDescriptorPool g_dp; static VkDescriptorSet g_ds; static VkCommandPool g_cp;

static int mkbuf(buf_t *o, VkDeviceSize n) {
    VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT };
    VK(vkCreateBuffer(g_dev, &ci, NULL, &o->b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, o->b, &mr);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT; uint32_t ti = ~0u;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((mr.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) { ti = i; break; }
    if (ti == ~0u) { puts("FAIL: no host-visible memory type"); return 1; }
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = ti };
    VK(vkAllocateMemory(g_dev, &ai, NULL, &o->m)); VK(vkBindBufferMemory(g_dev, o->b, o->m, 0));
    void *p; VK(vkMapMemory(g_dev, o->m, 0, VK_WHOLE_SIZE, 0, &p)); o->p = p;
    return 0;
}
/* 0 = ready, 77 = skip, 1 = failure */
static int vk_setup(bool *has_int16) {
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "spv-lower-int64-exec-equiv", .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    if (vkCreateInstance(&ici, NULL, &g_inst) != VK_SUCCESS) { puts("SKIP: no Vulkan instance"); return 77; }
    uint32_t nd = 0; vkEnumeratePhysicalDevices(g_inst, &nd, NULL); if (!nd) { puts("SKIP: no Vulkan device"); vkDestroyInstance(g_inst, NULL); return 77; }
    VkPhysicalDevice *pds = malloc(nd * sizeof *pds); vkEnumeratePhysicalDevices(g_inst, &nd, pds); g_pd = pds[0];
    for (uint32_t i = 0; i < nd; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { g_pd = pds[i]; break; } }
    free(pds);
    VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(g_pd, &props);
    VkPhysicalDeviceFeatures ft; vkGetPhysicalDeviceFeatures(g_pd, &ft);
    if (props.apiVersion < VK_API_VERSION_1_1 || !ft.shaderInt64 || !ft.robustBufferAccess) { printf("SKIP: %s has no Vulkan 1.1 / shaderInt64 / robustBufferAccess: the ORIGINAL modules cannot be executed\n", props.deviceName); vkDestroyInstance(g_inst, NULL); return 77; }
    *has_int16 = ft.shaderInt16;
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, NULL);
    VkQueueFamilyProperties *qp = malloc(nq * sizeof *qp); vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, qp);
    g_qf = ~0u; for (uint32_t i = 0; i < nq; i++) if (qp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { g_qf = i; break; }
    free(qp); if (g_qf == ~0u) { puts("SKIP: no compute queue"); vkDestroyInstance(g_inst, NULL); return 77; }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkPhysicalDeviceFeatures en = { .shaderInt64 = VK_TRUE, .robustBufferAccess = VK_TRUE, .shaderInt16 = ft.shaderInt16 };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci, .pEnabledFeatures = &en };
    VK(vkCreateDevice(g_pd, &dci, NULL, &g_dev)); vkGetDeviceQueue(g_dev, g_qf, 0, &g_q);
    printf("device: %s (shaderInt64 on, robustBufferAccess on)\n", props.deviceName);
    if (mkbuf(&g_in, NQ * 8u) || mkbuf(&g_out, OUT_BYTES)) return 1;
    VkDescriptorSetLayoutBinding lb[2] = { { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL }, { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = lb };
    VK(vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &g_dl));
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_dl };
    VK(vkCreatePipelineLayout(g_dev, &pli, NULL, &g_pl));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps };
    VK(vkCreateDescriptorPool(g_dev, &dpi, NULL, &g_dp));
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = g_dp, .descriptorSetCount = 1, .pSetLayouts = &g_dl };
    VK(vkAllocateDescriptorSets(g_dev, &dai, &g_ds));
    VkDescriptorBufferInfo bi[2] = { { g_in.b, 0, VK_WHOLE_SIZE }, { g_out.b, 0, VK_WHOLE_SIZE } };
    VkWriteDescriptorSet wr[2] = { { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g_ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[0] },
                                   { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g_ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[1] } };
    vkUpdateDescriptorSets(g_dev, 2, wr, 0, NULL);
    VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = g_qf };
    VK(vkCreateCommandPool(g_dev, &cpci, NULL, &g_cp));
    return 0;
}
static void vk_teardown(void) {
    vkDestroyCommandPool(g_dev, g_cp, NULL); vkDestroyDescriptorPool(g_dev, g_dp, NULL); vkDestroyPipelineLayout(g_dev, g_pl, NULL); vkDestroyDescriptorSetLayout(g_dev, g_dl, NULL);
    vkDestroyBuffer(g_dev, g_in.b, NULL); vkFreeMemory(g_dev, g_in.m, NULL); vkDestroyBuffer(g_dev, g_out.b, NULL); vkFreeMemory(g_dev, g_out.m, NULL);
    vkDestroyDevice(g_dev, NULL); vkDestroyInstance(g_inst, NULL);
}
/* run one module on inputs in[k] for every k with sel[k]; out[k] gets the whole output buffer (pre-filled with 0xEE, so untouched words compare equal too) */
static int run_module(const uint8_t *spv, size_t n, const uint64_t (*in)[NQ], const bool *sel, size_t nin, uint8_t (*out)[OUT_BYTES]) {
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = n, .pCode = (const uint32_t *)(const void *)spv };
    VkShaderModule sm; VK(vkCreateShaderModule(g_dev, &smi, NULL, &sm));
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = g_pl,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" } };
    VkPipeline pipe; VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_cp, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; VK(vkAllocateCommandBuffers(g_dev, &cai, &cb));
    VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VK(vkBeginCommandBuffer(cb, &cbi));
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_pl, 0, 1, &g_ds, 0, NULL);
    vkCmdDispatch(cb, 1, 1, 1);
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VK(vkEndCommandBuffer(cb));
    for (size_t k = 0; k < nin; k++) {
        if (!sel[k]) continue;
        memcpy(g_in.p, in[k], NQ * 8u); memset(g_out.p, 0xEE, OUT_BYTES);
        VkSubmitInfo sub = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
        VK(vkQueueSubmit(g_q, 1, &sub, VK_NULL_HANDLE)); VK(vkQueueWaitIdle(g_q));
        memcpy(out[k], g_out.p, OUT_BYTES);
    }
    vkFreeCommandBuffers(g_dev, g_cp, 1, &cb); vkDestroyPipeline(g_dev, pipe, NULL); vkDestroyShaderModule(g_dev, sm, NULL);
    return 0;
}

/* ------------------------------------------------------------------ the comparison ------------------------------------------------------------------ */
enum {
    X_REFUSED          = 1u << 0,   /* the pass is expected to REFUSE the module (rc -1): a documented limitation, nothing is executed */
    X_UB_MAY_DIFFER    = 1u << 2,   /* undefined inputs: a LOWERED / UNFOLDED difference is reported as "UNDEFINED IN SOURCE", not a failure (OpVectorExtractDynamic with a CONSTANT out-of-range index, see main) */
};
typedef void (*build_fn)(sb_t *, uint32_t, uint64_t);
static uint64_t (*g_inp)[NQ]; static bool *g_def, *g_all;
static uint8_t (*g_o_orig)[OUT_BYTES], (*g_o_low)[OUT_BYTES], (*g_o_unf)[OUT_BYTES];
static unsigned n_cases, n_agree, n_fail, n_inputs_def, n_inputs_ub, n_known, n_undef_src, n_validated, n_refuse_ok;

static void show_diff(const char *what, const uint64_t *in, const uint8_t *x, const char *xn, const uint8_t *y, const char *yn) {
    printf("    %s: input q[0..7] =", what); for (unsigned k = 0; k < 8u; k++) printf(" 0x%llx", (unsigned long long)in[k]); printf("\n");
    unsigned shown = 0;
    for (unsigned k = 0; k < NR && shown < 6u; k++) { uint64_t a, b; memcpy(&a, x + k * 8u, 8); memcpy(&b, y + k * 8u, 8); if (a != b) { printf("      r[%u]: %s = 0x%016llx   %s = 0x%016llx\n", k, xn, (unsigned long long)a, yn, (unsigned long long)b); shown++; } }
    for (unsigned k = 0; k < NW && shown < 6u; k++) { uint32_t a, b; memcpy(&a, x + NR * 8u + k * 4u, 4); memcpy(&b, y + NR * 8u + k * 4u, 4); if (a != b) { printf("      w[%u]: %s = 0x%08x   %s = 0x%08x\n", k, xn, a, yn, b); shown++; } }
}

/* nin inputs are in g_inp; g_def[k]: input k is defined behaviour (ORIG is run and is the reference). ub_ok: undefined inputs are run on the two lowered variants. */
static int equiv_case(const char *name, build_fn build, uint32_t tf, uint64_t param, size_t nin, bool ub_ok, uint32_t expect) {
    n_cases++;
    sb_t t = { 0 }; build(&t, tf, param);
    size_t on = 0, ln = 0, un = 0; uint8_t *orig = assemble(t.s, &on), *low = NULL, *unf = NULL; char why[200] = "", why2[200] = "";
    int rc = 1;
    if (!orig) { printf("FAIL[%s]: spirv-as rejected the test module (a bug in this test)\n%s\n", name, t.s); goto out; }
    if (!validate(orig, on, false)) { printf("FAIL[%s]: spirv-val rejected the ORIGINAL module (a bug in this test)\n", name); goto out; }
    unsetenv("LAGFX_TEST_NO_CONST_FOLD");
    int r1 = lagfx_spv_lower_int64(orig, on, &low, &ln, why, sizeof why);
    setenv("LAGFX_TEST_NO_CONST_FOLD", "1", 1);
    int r2 = lagfx_spv_lower_int64(orig, on, &unf, &un, why2, sizeof why2);
    unsetenv("LAGFX_TEST_NO_CONST_FOLD");
    if (expect & X_REFUSED) {
        if (r1 == -1 && r2 == -1 && !low && !unf) { printf("KNOWN[%s]: refused by the pass, not lowered (\"%s\"): nothing to execute\n", name, why); n_known++; rc = 0; }
        else printf("FAIL[%s]: expected a refusal, got rc=%d / %d: the limitation is gone, turn this case into a real comparison\n", name, r1, r2);
        goto out;
    }
    if (r1 != 1 || r2 != 1) { printf("FAIL[%s]: lowering rc=%d (%s), unfolded rc=%d (%s)\n", name, r1, why, r2, why2); goto out; }
    if (has_cap_int64(low, ln) || has_cap_int64(unf, un)) { printf("FAIL[%s]: a lowered module still declares Int64\n", name); goto out; }
    if (!validate(low, ln, false)) { printf("FAIL[%s]: spirv-val rejected the LOWERED module\n", name); goto out; }
    const bool unf_ok = validate(unf, un, false);
    if (!unf_ok) { printf("FAIL[%s]: spirv-val rejected the UNFOLDED (LAGFX_TEST_NO_CONST_FOLD) module\n", name); goto out; }
    n_validated += 2u;
    for (size_t k = 0; k < nin; k++) g_all[k] = g_def[k] || ub_ok;
    if (run_module(orig, on, (const uint64_t (*)[NQ])g_inp, g_def, nin, g_o_orig)) goto out;
    if (run_module(low, ln, (const uint64_t (*)[NQ])g_inp, g_all, nin, g_o_low)) goto out;
    if (unf_ok && run_module(unf, un, (const uint64_t (*)[NQ])g_inp, g_all, nin, g_o_unf)) goto out;
    unsigned bad_def = 0, bad_ub = 0, nd = 0, nu = 0;
    for (size_t k = 0; k < nin; k++) {
        if (!g_all[k]) continue;
        if (g_def[k]) {
            nd++;
            const bool m1 = memcmp(g_o_orig[k], g_o_low[k], OUT_BYTES) != 0, m2 = unf_ok && memcmp(g_o_orig[k], g_o_unf[k], OUT_BYTES) != 0;
            if ((m1 || m2) && bad_def++ < 3u) { if (m1) show_diff("ORIG vs LOWERED", g_inp[k], g_o_orig[k], "orig", g_o_low[k], "lowered"); if (m2) show_diff("ORIG vs UNFOLDED", g_inp[k], g_o_orig[k], "orig", g_o_unf[k], "unfolded"); }
        } else {
            nu++;
            if (unf_ok && memcmp(g_o_low[k], g_o_unf[k], OUT_BYTES) != 0 && bad_ub++ < 3u) show_diff("LOWERED vs UNFOLDED (input is undefined behaviour in the original)", g_inp[k], g_o_low[k], "lowered", g_o_unf[k], "unfolded");
        }
    }
    n_inputs_def += nd; n_inputs_ub += nu;
    if (!bad_def && bad_ub && (expect & X_UB_MAY_DIFFER)) { printf("UNDEFINED IN SOURCE[%s]: not a defect: the original has no defined result; the driver gives the folded CONSTANT out-of-range index and the same index computed at run time different results (values above)\n", name); n_undef_src++; rc = 0; goto out; }
    if (bad_def || bad_ub) { printf("MISMATCH[%s]: %u of %u defined inputs differ from the original, %u of %u undefined inputs differ between folded and unfolded\n", name, bad_def, nd, bad_ub, nu); goto out; }
    printf("agree  %-78s %3u defined (orig = lowered%s), %2u UB (lowered = unfolded)\n", name, nd, unf_ok ? " = unfolded" : "", nu);
    n_agree++; rc = 0;
out:
    if (rc) n_fail++;
    free(t.s); free(orig); free(low); free(unf);
    return rc;
}

/* the module is invalid input: both paths must refuse it (rc -1, no output) and say why */
static int refuse_case(const char *name, uint64_t which, const char *want) {
    n_cases++;
    sb_t t = { 0 }; build_refuse(&t, 0, which);
    size_t on = 0, ln = 0, un = 0; uint8_t *orig = assemble(t.s, &on), *low = NULL, *unf = NULL; char why[200] = "", why2[200] = "";
    int rc = 1;
    if (!orig) { printf("FAIL[%s]: spirv-as rejected the test module (a bug in this test)\n%s\n", name, t.s); goto out; }
    unsetenv("LAGFX_TEST_NO_CONST_FOLD");
    int r1 = lagfx_spv_lower_int64(orig, on, &low, &ln, why, sizeof why);
    setenv("LAGFX_TEST_NO_CONST_FOLD", "1", 1);
    int r2 = lagfx_spv_lower_int64(orig, on, &unf, &un, why2, sizeof why2);
    unsetenv("LAGFX_TEST_NO_CONST_FOLD");
    if (r1 != -1 || r2 != -1 || low || unf) { printf("FAIL[%s]: invalid input was not refused: rc=%d (folded), %d (unfolded); a module that cannot be valid must never be returned as lowered\n", name, r1, r2); goto out; }
    if (!strstr(why, want) || !strstr(why2, want)) { printf("FAIL[%s]: refused, but the reason is not the expected one (\"%s\"): folded \"%s\", unfolded \"%s\"\n", name, want, why, why2); goto out; }
    printf("refuse %-78s both paths: \"%s\"\n", name, why);
    n_refuse_ok++; rc = 0;
out:
    if (rc) n_fail++;
    free(t.s); free(orig); free(low); free(unf);
    return rc;
}

static uint64_t rng(uint64_t *s) { *s += 0x9E3779B97F4A7C15ull; uint64_t z = *s; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return z ^ (z >> 31); }

static size_t arith_inputs(void) {
    static const uint64_t E[16] = { 0, 1, 2, 0xFFFFFFFFull, 0x100000000ull, 0x100000001ull, 0x7FFFFFFFFFFFFFFFull, 0x8000000000000000ull, 0xFFFFFFFFFFFFFFFFull, 0xFFFFFFFF00000000ull,
                                    0x1FFFFFFFFull, 0x123456789ABCDEF0ull, 0xFEDCBA9876543210ull, 0x80000000ull, 0x7FFFFFFFull, 0xFFFFFFFF80000000ull };
    static const uint64_t S[8] = { 0, 1, 5, 31, 32, 33, 47, 63 };
    size_t n = 0; uint64_t seed = 42;
    for (unsigned i = 0; i < 16u; i++) for (unsigned j = 0; j < 16u; j++) { memset(g_inp[n], 0, sizeof g_inp[n]); g_inp[n][0] = E[i]; g_inp[n][1] = E[j]; g_inp[n][2] = S[(i + j) & 7u]; g_def[n] = true; n++; }   /* every a meets every shift amount */
    for (unsigned k = 0; k < 96u; k++) { memset(g_inp[n], 0, sizeof g_inp[n]); g_inp[n][0] = rng(&seed); g_inp[n][1] = rng(&seed); g_inp[n][2] = rng(&seed) & 63u; g_def[n] = true; n++; }
    return n;
}
static void index_fill(uint64_t *q, uint64_t idx, uint64_t addend) {
    q[0] = idx - addend; q[1] = addend; q[2] = q[3] = 0;
    for (unsigned k = 4; k < NQ; k++) q[k] = 0x1111111100000000ull * k + 0xC0DE0000u + k;   /* distinct elements, distinct high words */
}
/* the run-time index values: in range, just out of range, every shape of high word */
static const uint64_t IDX_RT[] = { 0, 1, 2, 3, 4, 5, 15, 16, 17, 63, 64, 0x7FFFFFFFull, 0x80000000ull, 0xFFFFFFFFull, 0x100000000ull, 0x100000002ull, 0x200000001ull, 0xFFFFFFFF00000001ull,
                                   0xFFFFFFFF7FFFFFFFull, 0xFFFFFFFF80000000ull, 0xFFFFFFFFFFFFFFFEull, 0xFFFFFFFFFFFFFFFFull, 0x8000000000000000ull, 0x8000000000000002ull, 0x7FFFFFFFFFFFFFFFull };
/* the constant index values (plus OpConstantNull) */
static const uint64_t IDX_K[] = { 0, 1, 2, 3, 15, 0xFFFFFFFFull, 0xFFFFFFFFFFFFFFFFull, 0xFFFFFFFF80000000ull, 0x100000002ull, 0xFFFFFFFF00000001ull, 0x80000000ull, 0x8000000000000001ull };

int main(void) {
    if (system("command -v spirv-as >/dev/null 2>&1 && command -v spirv-val >/dev/null 2>&1") != 0) {
        if (getenv("LAGFX_REQUIRE_SPIRV_VAL")) { printf("FAIL: spirv-as/spirv-val missing and LAGFX_REQUIRE_SPIRV_VAL set\n"); return 1; }
        printf("note: spirv-as/spirv-val not installed, skipped\n"); return 77;
    }
    bool int16 = false; int vs = vk_setup(&int16); if (vs) return vs;
    snprintf(g_tmp, sizeof g_tmp, "/tmp/i64equiv-XXXXXX"); if (!mkdtemp(g_tmp)) { puts("FAIL: mkdtemp"); return 1; }
    g_inp = calloc(MAX_IN, sizeof *g_inp); g_def = calloc(MAX_IN, 1); g_all = calloc(MAX_IN, 1);
    g_o_orig = calloc(MAX_IN, OUT_BYTES); g_o_low = calloc(MAX_IN, OUT_BYTES); g_o_unf = calloc(MAX_IN, OUT_BYTES);
    if (!g_inp || !g_def || !g_all || !g_o_orig || !g_o_low || !g_o_unf) { puts("FAIL: out of memory"); return 1; }

    /* 1. arithmetic / compare / shift / select / convert / phi / call / load-store / composites, under every type-declaration order the pass special-cases */
    size_t na = arith_inputs();
    equiv_case("arith (uint, bool, ulong order)", build_arith, 0, 0, na, false, 0);
    equiv_case("arith (ulong declared first: uint/bool hoisted)", build_arith, T_ULONG_FIRST, 0, na, false, 0);
    equiv_case("arith (signed 64-bit type)", build_arith, T_SIGNED, 0, na, false, 0);
    equiv_case("arith (module has its own uvec2, declared before ulong)", build_arith, T_UV2_BEFORE, 0, na, false, 0);
    equiv_case("arith (module has its own uvec2, declared after ulong)", build_arith, T_UV2_AFTER | T_ULONG_FIRST, 0, na, false, 0);
    /* 2. conversions the arithmetic module does not have */
    if (int16) equiv_case("convert 64 -> 16 -> 64 (UConvert / SConvert)", build_conv, T_INT16, CV_16, na, false, 0); else puts("note: no shaderInt16: 16-bit conversion case not run");
    equiv_case("convert SIGNED 32 -> 64 (SConvert / UConvert)", build_conv, T_S32, CV_FROM_S32, na, false, 0);
    equiv_case("convert 64 -> SIGNED 32 (SConvert)", build_conv, T_S32, CV_TO_S32, na, false, 0);
    /* sources produced by instructions outside the pass's old fixed result-type list (it used to refuse the first one: "unsupported 64-bit conversion source") */
    equiv_case("convert 32 -> 64 of an OpVectorExtractDynamic result", build_conv, 0, CV_OF_EXTRACT, na, false, 0);
    equiv_case("convert 32 -> 64 of ExtractDynamic / InsertDynamic / Shuffle / CompositeExtract / OpExtInst (UMin SMax FindUMsb UClamp) / BitField* / BitCount / OpArrayLength results", build_conv, T_GLSL | T_RT, CV_OF_ANY, na, false, 0);
    equiv_case("the same, 64-bit type declared first", build_conv, T_GLSL | T_RT | T_ULONG_FIRST, CV_OF_ANY, na, false, 0);
    if (int16) equiv_case("convert 16 -> 64 of an OpVectorExtractDynamic result", build_conv, T_INT16, CV_16_OF_EXTRACT, na, false, 0);
    /* 2b. 64-bit constants where SPIR-V requires a constant: struct member indices at two depths (OpConstant and OpConstantNull), a 64-bit array length; run-time 64-bit array indices between them */
    equiv_case("nested struct / array, 64-bit constant member indices + 64-bit array length", build_nested, 0, 0, na, false, 0);
    equiv_case("the same, 64-bit type declared first", build_nested, T_ULONG_FIRST, 0, na, false, 0);
    equiv_case("the same, module has its own uvec2", build_nested, T_UV2_BEFORE, 0, na, false, 0);
    /* 2c. invalid input the pass must refuse rather than return as a "lowered" module that cannot validate */
    refuse_case("struct member index = a LOADED 64-bit value", RF_MEMBER_LOADED, "struct member index is a 64-bit value that is not an OpConstant");
    refuse_case("struct member index = 64-bit constant 0x100000001 (low word alone would be valid)", RF_MEMBER_HIGH_WORD, "64-bit constant struct member index out of range");
    refuse_case("struct member index = 64-bit constant 5 of a 2-member struct", RF_MEMBER_TOO_BIG, "64-bit constant struct member index out of range");
    refuse_case("array length = 64-bit constant 0x100000004", RF_ARRAY_LEN_HIGH_WORD, "64-bit array length does not fit 32 bits");

    /* 3. 64-bit indices */
    for (int kind = 0; kind < K_COUNT; kind++) {
        char name[160]; const uint32_t lim = K_LIMIT[kind];
        const uint32_t expect_unf = 0u;   /* K_ACC_MEMBER used to be a known invalid-module case on the unfolded path: it is an ordinary must-agree case now */
        /* (i) constants: one input set; defined when the constant is in range */
        for (size_t c = 0; c <= sizeof IDX_K / sizeof IDX_K[0]; c++) {
            const bool null = c == sizeof IDX_K / sizeof IDX_K[0]; const uint64_t v = null ? 0u : IDX_K[c];
            if (v >= lim && !K_UB_OK[kind]) continue;   /* Private / Function variable + out-of-range index: not executed, see the file comment */
            g_idx_const = v; index_fill(g_inp[0], 0, 0); g_def[0] = v < lim;
            if (null) snprintf(name, sizeof name, "%s, index OpConstantNull", K_NAME[kind]); else snprintf(name, sizeof name, "%s, index constant 0x%llx%s", K_NAME[kind], (unsigned long long)v, v < lim ? "" : " (UB)");
            /* OpVectorExtractDynamic with a constant index >= 4: LOWERED hands the driver the 32-bit CONSTANT (lavapipe turns the extract into an undefined value and drops the store that uses it),
             * UNFOLDED the same 32-bit value computed by the guard (lavapipe's select chain then picks a component). Same index value, both legal for undefined behaviour: reported, not failed.
             * That the folded constant IS the low word is checked structurally in spv-lower-int64-guard-memo-unit.c. */
            equiv_case(name, build_index, 0, IDX_PACK(kind, null ? S_NULL : S_CONST), 1, K_UB_OK[kind], expect_unf | (kind == K_EXT && v >= lim ? X_UB_MAY_DIFFER : 0u));
        }
        /* (ii) loaded at run time, and (iii) the result of a 64-bit addition (three addends: no carry, carry out of the low word, wrap around 2^64) */
        size_t n = 0;
        for (size_t k = 0; k < sizeof IDX_RT / sizeof IDX_RT[0]; k++) { index_fill(g_inp[n], IDX_RT[k], 0); g_def[n] = IDX_RT[k] < lim; n++; }
        snprintf(name, sizeof name, "%s, index loaded from the buffer", K_NAME[kind]);
        equiv_case(name, build_index, 0, IDX_PACK(kind, S_LOADED), n, K_UB_OK[kind], expect_unf);
        n = 0;
        static const uint64_t ADD[3] = { 0, 0xFFFFFFFFull, 0xFFFFFFFF00000001ull };
        for (size_t k = 0; k < sizeof IDX_RT / sizeof IDX_RT[0]; k++) for (unsigned a = 0; a < 3u; a++) { index_fill(g_inp[n], IDX_RT[k], ADD[a]); g_def[n] = IDX_RT[k] < lim; n++; }
        snprintf(name, sizeof name, "%s, index = 64-bit sum", K_NAME[kind]);
        equiv_case(name, build_index, 0, IDX_PACK(kind, S_COMPUTED), n, K_UB_OK[kind], expect_unf);
    }

    char cmd[160]; snprintf(cmd, sizeof cmd, "rm -rf %s", g_tmp); if (system(cmd) != 0) { /* leftover temp dir only */ }
    free(g_inp); free(g_def); free(g_all); free(g_o_orig); free(g_o_low); free(g_o_unf);
    vk_teardown();
    printf("%u cases: %u agree, %u refused as required, %u UNDEFINED IN SOURCE (folded / unfolded differ on input the original leaves undefined; not defects), %u known limitation notes, %u FAILED\n"
           "%u lowered modules passed spirv-val (every executed case, folded and unfolded path); %u defined input sets compared against the original, %u undefined ones compared folded vs unfolded\n",
           n_cases, n_agree, n_refuse_ok, n_undef_src, n_known, n_fail, n_validated, n_inputs_def, n_inputs_ub);
    if (n_fail) return 1;
    printf("PASS: every executed module computes the same before lowering, after lowering, and after lowering with constant folding off\n");
    return 0;
}

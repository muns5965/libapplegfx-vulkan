/* UChar4 attribute read by a FLOAT vertex input on a device without R8G8B8A8_USCALED vertex fetch (lavapipe, real Vulkan output).
 *
 * The same draw runs
 *   (native)   vtx_fmt mask with USCALED: attribute format R8G8B8A8_USCALED (only when this lavapipe can fetch it),
 *   (fallback) vtx_fmt mask without USCALED: attribute stays R8G8B8A8_UINT, the VERTEX SPIR-V is rewritten (float input -> uint input + OpConvertUToF),
 * and the rendered R32G32B32A32_SFLOAT pixels must be byte-identical between the two and equal the CPU reference (the UChar bytes converted to float VALUES, not normalized).
 * Also: the rewrite on its own (types reused not duplicated, id bound, spirv-val when installed, vec1..vec4 inputs, several loads), and the explicit refusals (an access-chain use
 * of the input; no vertex SPIR-V in the descriptor): the pipeline is NOT built and nothing is converted behind the caller's back.
 * Lavapipe proves the semantics of the rewrite and the plumbing; it says NOTHING about how an Adreno (or any other GPU driver) treats the rewritten module or the UINT attribute. */
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include "vulkan/pipeline_bundle.h"
#include "vulkan/spv_variants.h"
#include "vulkan/vtx_caps.h"
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* SPIR-V assembled with spirv-as (vulkan1.1), validated with spirv-val; sources are in the commit notes of this test: vs_a = float4 @0, float2 @1, full-screen triangle from gl_VertexIndex, flat outputs;
 * fs = out = (v0.x, v0.w, v1.x, v1.y); vs_ac = in0 read through OpAccessChain; vs_reuse = vs_a with uint32 / uvec4 / Input ptr-to-uvec4 already declared; vs_b = float3 @2 (loaded twice), float @5. */
static const uint32_t k_vs_a[215] = {
    0x07230203, 0x00010300, 0x00070000, 0x00000026, 0x00000000, 0x00020011, 0x00000001, 0x0003000e,
    0x00000000, 0x00000001, 0x000b000f, 0x00000000, 0x00000001, 0x6e69616d, 0x00000000, 0x00000002,
    0x00000003, 0x00000004, 0x00000005, 0x00000006, 0x00000007, 0x00040047, 0x00000002, 0x0000001e,
    0x00000000, 0x00040047, 0x00000003, 0x0000001e, 0x00000001, 0x00040047, 0x00000004, 0x0000001e,
    0x00000000, 0x00030047, 0x00000004, 0x0000000e, 0x00040047, 0x00000005, 0x0000001e, 0x00000001,
    0x00030047, 0x00000005, 0x0000000e, 0x00040047, 0x00000006, 0x0000000b, 0x00000000, 0x00040047,
    0x00000007, 0x0000000b, 0x0000002a, 0x00020013, 0x00000008, 0x00030021, 0x00000009, 0x00000008,
    0x00030016, 0x0000000a, 0x00000020, 0x00040015, 0x0000000b, 0x00000020, 0x00000001, 0x00040017,
    0x0000000c, 0x0000000a, 0x00000002, 0x00040017, 0x0000000d, 0x0000000a, 0x00000004, 0x00040020,
    0x0000000e, 0x00000001, 0x0000000d, 0x00040020, 0x0000000f, 0x00000001, 0x0000000c, 0x00040020,
    0x00000010, 0x00000003, 0x0000000d, 0x00040020, 0x00000011, 0x00000003, 0x0000000c, 0x00040020,
    0x00000012, 0x00000001, 0x0000000b, 0x0004003b, 0x0000000e, 0x00000002, 0x00000001, 0x0004003b,
    0x0000000f, 0x00000003, 0x00000001, 0x0004003b, 0x00000010, 0x00000004, 0x00000003, 0x0004003b,
    0x00000011, 0x00000005, 0x00000003, 0x0004003b, 0x00000010, 0x00000006, 0x00000003, 0x0004003b,
    0x00000012, 0x00000007, 0x00000001, 0x0004002b, 0x0000000b, 0x00000013, 0x00000001, 0x0004002b,
    0x0000000b, 0x00000014, 0x00000002, 0x0004002b, 0x0000000a, 0x00000015, 0x40000000, 0x0004002b,
    0x0000000a, 0x00000016, 0x3f800000, 0x0004002b, 0x0000000a, 0x00000017, 0x00000000, 0x00050036,
    0x00000008, 0x00000001, 0x00000000, 0x00000009, 0x000200f8, 0x00000018, 0x0004003d, 0x0000000b,
    0x00000019, 0x00000007, 0x000500c4, 0x0000000b, 0x0000001a, 0x00000019, 0x00000013, 0x000500c7,
    0x0000000b, 0x0000001b, 0x0000001a, 0x00000014, 0x000500c7, 0x0000000b, 0x0000001c, 0x00000019,
    0x00000014, 0x0004006f, 0x0000000a, 0x0000001d, 0x0000001b, 0x0004006f, 0x0000000a, 0x0000001e,
    0x0000001c, 0x00050085, 0x0000000a, 0x0000001f, 0x0000001d, 0x00000015, 0x00050085, 0x0000000a,
    0x00000020, 0x0000001e, 0x00000015, 0x00050083, 0x0000000a, 0x00000021, 0x0000001f, 0x00000016,
    0x00050083, 0x0000000a, 0x00000022, 0x00000020, 0x00000016, 0x00070050, 0x0000000d, 0x00000023,
    0x00000021, 0x00000022, 0x00000017, 0x00000016, 0x0003003e, 0x00000006, 0x00000023, 0x0004003d,
    0x0000000d, 0x00000024, 0x00000002, 0x0004003d, 0x0000000c, 0x00000025, 0x00000003, 0x0003003e,
    0x00000004, 0x00000024, 0x0003003e, 0x00000005, 0x00000025, 0x000100fd, 0x00010038 };

static const uint32_t k_fs[126] = {
    0x07230203, 0x00010300, 0x00070000, 0x00000015, 0x00000000, 0x00020011, 0x00000001, 0x0003000e,
    0x00000000, 0x00000001, 0x0008000f, 0x00000004, 0x00000001, 0x6e69616d, 0x00000000, 0x00000002,
    0x00000003, 0x00000004, 0x00030010, 0x00000001, 0x00000007, 0x00040047, 0x00000002, 0x0000001e,
    0x00000000, 0x00030047, 0x00000002, 0x0000000e, 0x00040047, 0x00000003, 0x0000001e, 0x00000001,
    0x00030047, 0x00000003, 0x0000000e, 0x00040047, 0x00000004, 0x0000001e, 0x00000000, 0x00020013,
    0x00000005, 0x00030021, 0x00000006, 0x00000005, 0x00030016, 0x00000007, 0x00000020, 0x00040017,
    0x00000008, 0x00000007, 0x00000002, 0x00040017, 0x00000009, 0x00000007, 0x00000004, 0x00040020,
    0x0000000a, 0x00000001, 0x00000009, 0x00040020, 0x0000000b, 0x00000001, 0x00000008, 0x00040020,
    0x0000000c, 0x00000003, 0x00000009, 0x0004003b, 0x0000000a, 0x00000002, 0x00000001, 0x0004003b,
    0x0000000b, 0x00000003, 0x00000001, 0x0004003b, 0x0000000c, 0x00000004, 0x00000003, 0x00050036,
    0x00000005, 0x00000001, 0x00000000, 0x00000006, 0x000200f8, 0x0000000d, 0x0004003d, 0x00000009,
    0x0000000e, 0x00000002, 0x0004003d, 0x00000008, 0x0000000f, 0x00000003, 0x00050051, 0x00000007,
    0x00000010, 0x0000000e, 0x00000000, 0x00050051, 0x00000007, 0x00000011, 0x0000000e, 0x00000003,
    0x00050051, 0x00000007, 0x00000012, 0x0000000f, 0x00000000, 0x00050051, 0x00000007, 0x00000013,
    0x0000000f, 0x00000001, 0x00070050, 0x00000009, 0x00000014, 0x00000010, 0x00000011, 0x00000012,
    0x00000013, 0x0003003e, 0x00000004, 0x00000014, 0x000100fd, 0x00010038 };

static const uint32_t k_vs_ac[239] = {
    0x07230203, 0x00010300, 0x00070000, 0x0000002b, 0x00000000, 0x00020011, 0x00000001, 0x0003000e,
    0x00000000, 0x00000001, 0x000b000f, 0x00000000, 0x00000001, 0x6e69616d, 0x00000000, 0x00000002,
    0x00000003, 0x00000004, 0x00000005, 0x00000006, 0x00000007, 0x00040047, 0x00000002, 0x0000001e,
    0x00000000, 0x00040047, 0x00000003, 0x0000001e, 0x00000001, 0x00040047, 0x00000004, 0x0000001e,
    0x00000000, 0x00030047, 0x00000004, 0x0000000e, 0x00040047, 0x00000005, 0x0000001e, 0x00000001,
    0x00030047, 0x00000005, 0x0000000e, 0x00040047, 0x00000006, 0x0000000b, 0x00000000, 0x00040047,
    0x00000007, 0x0000000b, 0x0000002a, 0x00020013, 0x00000008, 0x00030021, 0x00000009, 0x00000008,
    0x00030016, 0x0000000a, 0x00000020, 0x00040015, 0x0000000b, 0x00000020, 0x00000001, 0x00040017,
    0x0000000c, 0x0000000a, 0x00000002, 0x00040017, 0x0000000d, 0x0000000a, 0x00000004, 0x00040020,
    0x0000000e, 0x00000001, 0x0000000d, 0x00040020, 0x0000000f, 0x00000001, 0x0000000c, 0x00040020,
    0x00000010, 0x00000003, 0x0000000d, 0x00040020, 0x00000011, 0x00000003, 0x0000000c, 0x00040020,
    0x00000012, 0x00000001, 0x0000000b, 0x00040020, 0x00000013, 0x00000001, 0x0000000a, 0x00040015,
    0x00000014, 0x00000020, 0x00000000, 0x0004002b, 0x00000014, 0x00000015, 0x00000000, 0x0004003b,
    0x0000000e, 0x00000002, 0x00000001, 0x0004003b, 0x0000000f, 0x00000003, 0x00000001, 0x0004003b,
    0x00000010, 0x00000004, 0x00000003, 0x0004003b, 0x00000011, 0x00000005, 0x00000003, 0x0004003b,
    0x00000010, 0x00000006, 0x00000003, 0x0004003b, 0x00000012, 0x00000007, 0x00000001, 0x0004002b,
    0x0000000b, 0x00000016, 0x00000001, 0x0004002b, 0x0000000b, 0x00000017, 0x00000002, 0x0004002b,
    0x0000000a, 0x00000018, 0x40000000, 0x0004002b, 0x0000000a, 0x00000019, 0x3f800000, 0x0004002b,
    0x0000000a, 0x0000001a, 0x00000000, 0x00050036, 0x00000008, 0x00000001, 0x00000000, 0x00000009,
    0x000200f8, 0x0000001b, 0x0004003d, 0x0000000b, 0x0000001c, 0x00000007, 0x000500c4, 0x0000000b,
    0x0000001d, 0x0000001c, 0x00000016, 0x000500c7, 0x0000000b, 0x0000001e, 0x0000001d, 0x00000017,
    0x000500c7, 0x0000000b, 0x0000001f, 0x0000001c, 0x00000017, 0x0004006f, 0x0000000a, 0x00000020,
    0x0000001e, 0x0004006f, 0x0000000a, 0x00000021, 0x0000001f, 0x00050085, 0x0000000a, 0x00000022,
    0x00000020, 0x00000018, 0x00050085, 0x0000000a, 0x00000023, 0x00000021, 0x00000018, 0x00050083,
    0x0000000a, 0x00000024, 0x00000022, 0x00000019, 0x00050083, 0x0000000a, 0x00000025, 0x00000023,
    0x00000019, 0x00070050, 0x0000000d, 0x00000026, 0x00000024, 0x00000025, 0x0000001a, 0x00000019,
    0x0003003e, 0x00000006, 0x00000026, 0x00050041, 0x00000013, 0x00000027, 0x00000002, 0x00000015,
    0x0004003d, 0x0000000a, 0x00000028, 0x00000027, 0x00070050, 0x0000000d, 0x00000029, 0x00000028,
    0x00000028, 0x00000028, 0x00000028, 0x0004003d, 0x0000000c, 0x0000002a, 0x00000003, 0x0003003e,
    0x00000004, 0x00000029, 0x0003003e, 0x00000005, 0x0000002a, 0x000100fd, 0x00010038 };

static const uint32_t k_vs_reuse[227] = {
    0x07230203, 0x00010300, 0x00070000, 0x00000029, 0x00000000, 0x00020011, 0x00000001, 0x0003000e,
    0x00000000, 0x00000001, 0x000b000f, 0x00000000, 0x00000001, 0x6e69616d, 0x00000000, 0x00000002,
    0x00000003, 0x00000004, 0x00000005, 0x00000006, 0x00000007, 0x00040047, 0x00000002, 0x0000001e,
    0x00000000, 0x00040047, 0x00000003, 0x0000001e, 0x00000001, 0x00040047, 0x00000004, 0x0000001e,
    0x00000000, 0x00030047, 0x00000004, 0x0000000e, 0x00040047, 0x00000005, 0x0000001e, 0x00000001,
    0x00030047, 0x00000005, 0x0000000e, 0x00040047, 0x00000006, 0x0000000b, 0x00000000, 0x00040047,
    0x00000007, 0x0000000b, 0x0000002a, 0x00020013, 0x00000008, 0x00030021, 0x00000009, 0x00000008,
    0x00030016, 0x0000000a, 0x00000020, 0x00040015, 0x0000000b, 0x00000020, 0x00000001, 0x00040017,
    0x0000000c, 0x0000000a, 0x00000002, 0x00040017, 0x0000000d, 0x0000000a, 0x00000004, 0x00040020,
    0x0000000e, 0x00000001, 0x0000000d, 0x00040020, 0x0000000f, 0x00000001, 0x0000000c, 0x00040020,
    0x00000010, 0x00000003, 0x0000000d, 0x00040020, 0x00000011, 0x00000003, 0x0000000c, 0x00040020,
    0x00000012, 0x00000001, 0x0000000b, 0x00040015, 0x00000013, 0x00000020, 0x00000000, 0x00040017,
    0x00000014, 0x00000013, 0x00000004, 0x00040020, 0x00000015, 0x00000001, 0x00000014, 0x0004003b,
    0x0000000e, 0x00000002, 0x00000001, 0x0004003b, 0x0000000f, 0x00000003, 0x00000001, 0x0004003b,
    0x00000010, 0x00000004, 0x00000003, 0x0004003b, 0x00000011, 0x00000005, 0x00000003, 0x0004003b,
    0x00000010, 0x00000006, 0x00000003, 0x0004003b, 0x00000012, 0x00000007, 0x00000001, 0x0004002b,
    0x0000000b, 0x00000016, 0x00000001, 0x0004002b, 0x0000000b, 0x00000017, 0x00000002, 0x0004002b,
    0x0000000a, 0x00000018, 0x40000000, 0x0004002b, 0x0000000a, 0x00000019, 0x3f800000, 0x0004002b,
    0x0000000a, 0x0000001a, 0x00000000, 0x00050036, 0x00000008, 0x00000001, 0x00000000, 0x00000009,
    0x000200f8, 0x0000001b, 0x0004003d, 0x0000000b, 0x0000001c, 0x00000007, 0x000500c4, 0x0000000b,
    0x0000001d, 0x0000001c, 0x00000016, 0x000500c7, 0x0000000b, 0x0000001e, 0x0000001d, 0x00000017,
    0x000500c7, 0x0000000b, 0x0000001f, 0x0000001c, 0x00000017, 0x0004006f, 0x0000000a, 0x00000020,
    0x0000001e, 0x0004006f, 0x0000000a, 0x00000021, 0x0000001f, 0x00050085, 0x0000000a, 0x00000022,
    0x00000020, 0x00000018, 0x00050085, 0x0000000a, 0x00000023, 0x00000021, 0x00000018, 0x00050083,
    0x0000000a, 0x00000024, 0x00000022, 0x00000019, 0x00050083, 0x0000000a, 0x00000025, 0x00000023,
    0x00000019, 0x00070050, 0x0000000d, 0x00000026, 0x00000024, 0x00000025, 0x0000001a, 0x00000019,
    0x0003003e, 0x00000006, 0x00000026, 0x0004003d, 0x0000000d, 0x00000027, 0x00000002, 0x0004003d,
    0x0000000c, 0x00000028, 0x00000003, 0x0003003e, 0x00000004, 0x00000027, 0x0003003e, 0x00000005,
    0x00000028, 0x000100fd, 0x00010038 };

static const uint32_t k_vs_b[136] = {
    0x07230203, 0x00010300, 0x00070000, 0x00000017, 0x00000000, 0x00020011, 0x00000001, 0x0003000e,
    0x00000000, 0x00000001, 0x0009000f, 0x00000000, 0x00000001, 0x6e69616d, 0x00000000, 0x00000002,
    0x00000003, 0x00000004, 0x00000005, 0x00040047, 0x00000002, 0x0000001e, 0x00000002, 0x00040047,
    0x00000003, 0x0000001e, 0x00000005, 0x00040047, 0x00000004, 0x0000001e, 0x00000000, 0x00030047,
    0x00000004, 0x0000000e, 0x00040047, 0x00000005, 0x0000000b, 0x00000000, 0x00020013, 0x00000006,
    0x00030021, 0x00000007, 0x00000006, 0x00030016, 0x00000008, 0x00000020, 0x00040017, 0x00000009,
    0x00000008, 0x00000003, 0x00040017, 0x0000000a, 0x00000008, 0x00000004, 0x00040020, 0x0000000b,
    0x00000001, 0x00000009, 0x00040020, 0x0000000c, 0x00000001, 0x00000008, 0x00040020, 0x0000000d,
    0x00000003, 0x0000000a, 0x0004003b, 0x0000000b, 0x00000002, 0x00000001, 0x0004003b, 0x0000000c,
    0x00000003, 0x00000001, 0x0004003b, 0x0000000d, 0x00000004, 0x00000003, 0x0004003b, 0x0000000d,
    0x00000005, 0x00000003, 0x0004002b, 0x00000008, 0x0000000e, 0x00000000, 0x0004002b, 0x00000008,
    0x0000000f, 0x3f800000, 0x00050036, 0x00000006, 0x00000001, 0x00000000, 0x00000007, 0x000200f8,
    0x00000010, 0x0004003d, 0x00000009, 0x00000011, 0x00000002, 0x0004003d, 0x00000008, 0x00000012,
    0x00000003, 0x0004003d, 0x00000009, 0x00000013, 0x00000002, 0x00050081, 0x00000009, 0x00000014,
    0x00000011, 0x00000013, 0x00070050, 0x0000000a, 0x00000015, 0x00000012, 0x00000012, 0x00000012,
    0x00000012, 0x0003003e, 0x00000004, 0x00000015, 0x00070050, 0x0000000a, 0x00000016, 0x0000000e,
    0x0000000e, 0x0000000e, 0x0000000f, 0x0003003e, 0x00000005, 0x00000016, 0x000100fd, 0x00010038 };

static uint8_t g_mem[4096];
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > sizeof g_mem) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > sizeof g_mem) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static struct lagfx_vk_state *g_vk;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_vk->phys_device, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    assert(!"no memory type"); return 0;
}
static void mkbuf(VkDeviceSize n, VkBufferUsageFlags u, VkBuffer *b, VkDeviceMemory *m, void **map) {
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u };
    assert(vkCreateBuffer(g_vk->device, &bi, NULL, b) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_vk->device, *b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    assert(vkAllocateMemory(g_vk->device, &ai, NULL, m) == VK_SUCCESS);
    assert(vkBindBufferMemory(g_vk->device, *b, *m, 0) == VK_SUCCESS);
    assert(vkMapMemory(g_vk->device, *m, 0, VK_WHOLE_SIZE, 0, map) == VK_SUCCESS);
}

#define RW 8
#define RH 8
static VkRenderPass g_rp;
static VkShaderModule mkmod(const uint32_t *w, size_t n) {
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = n * 4u, .pCode = w };
    VkShaderModule m = VK_NULL_HANDLE; assert(vkCreateShaderModule(g_vk->device, &ci, NULL, &m) == VK_SUCCESS); return m;
}
static lagfx_pipeline_desc_t mkdesc(const uint32_t *vs, size_t vsn, VkShaderModule vm, VkShaderModule fm, uint64_t mask, bool with_spv) {
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    d.vertex_shader = vm, d.fragment_shader = fm, d.layout = g_vk->empty_layout, d.color_format = VK_FORMAT_R32G32B32A32_SFLOAT, d.caps_enabled = g_vk->caps_enabled;
    if (with_spv) d.vertex_spv = vs, d.vertex_spv_bytes = vsn * 4u;
    lagfx_pdesc_set_vtxmask(&d, mask), d.vtx_fmt_valid = 1;
    d.n_vtx_inputs = 2, d.vtx_in_loc[0] = 0, d.vtx_in_loc[1] = 1, d.vtx_in_comp[0] = 4, d.vtx_in_comp[1] = 2, d.vtx_in_class[0] = d.vtx_in_class[1] = 1;   /* both declared float */
    d.n_pso_attrs = 2, d.pso_attr_fmt[0] = d.pso_attr_fmt[1] = 3 /* MTLVertexFormatUChar4 */, d.pso_attr_off[0] = 0, d.pso_attr_off[1] = 4, d.pso_attrs_serialized = 1, d.vtx_stride = 8;
    d.vertex_entry_point = d.fragment_entry_point = "main";
    d.n_color = 1, d.color_formats[0] = VK_FORMAT_R32G32B32A32_SFLOAT, d.color_write_mask = 0xf, d.color_write_masks[0] = 0xf, d.masks_valid = 1, d.blend_set = 1, d.blend_enable = 0;
    d.render_pass = (uint64_t)(uintptr_t)g_rp, d.subpass = 0;
    return d;
}
/* draws the full-screen triangle with the 8 bytes `vb8` as every vertex; px = RW*RH*4 floats */
static void draw(VkPipeline p, const uint8_t vb8[8], float *px) {
    VkDevice dev = g_vk->device;
    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .extent = { RW, RH, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VkImage img; VkDeviceMemory im; assert(vkCreateImage(dev, &ii, NULL, &img) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    assert(vkAllocateMemory(dev, &ai, NULL, &im) == VK_SUCCESS && vkBindImageMemory(dev, img, im, 0) == VK_SUCCESS);
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkImageView view; assert(vkCreateImageView(dev, &vi, NULL, &view) == VK_SUCCESS);
    VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = g_rp, .attachmentCount = 1, .pAttachments = &view, .width = RW, .height = RH, .layers = 1 };
    VkFramebuffer fb; assert(vkCreateFramebuffer(dev, &fi, NULL, &fb) == VK_SUCCESS);
    VkBuffer vb, rb; VkDeviceMemory vm, rm; void *vmap, *rmap;
    mkbuf(64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb, &vm, &vmap); for (int v = 0; v < 3; v++) memcpy((uint8_t *)vmap + v * 8, vb8, 8);
    mkbuf(RW * RH * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb, &rm, &rmap); memset(rmap, 0xCD, RW * RH * 16);
    VkCommandBufferAllocateInfo ca = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_vk->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; assert(vkAllocateCommandBuffers(dev, &ca, &cb) == VK_SUCCESS);
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; assert(vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS);
    VkClearValue cv = { .color = { .float32 = { -1.f, -1.f, -1.f, -1.f } } };
    VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = g_rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { RW, RH } }, .clearValueCount = 1, .pClearValues = &cv };
    vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    VkViewport vp = { 0, 0, RW, RH, 0, 1 }; VkRect2D sc = { { 0, 0 }, { RW, RH } }; vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cb, 0, 1, &vb, &off); vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRenderPass(cb);
    VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { RW, RH, 1 } };
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &cp);
    assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    assert(vkQueueSubmit(g_vk->graphics_queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(g_vk->graphics_queue) == VK_SUCCESS);
    memcpy(px, rmap, RW * RH * 16);
    vkFreeCommandBuffers(dev, g_vk->cmd_pool, 1, &cb); vkDestroyBuffer(dev, vb, NULL); vkFreeMemory(dev, vm, NULL); vkDestroyBuffer(dev, rb, NULL); vkFreeMemory(dev, rm, NULL);
    vkDestroyFramebuffer(dev, fb, NULL); vkDestroyImageView(dev, view, NULL); vkDestroyImage(dev, img, NULL); vkFreeMemory(dev, im, NULL);
}

static size_t count_op(const uint32_t *m, size_t n, uint32_t op, uint32_t a2, uint32_t a3, uint32_t a4, int nargs) {   /* instructions with that opcode whose words 2.. match (nargs of them) */
    size_t c = 0;
    for (size_t w = 5; w < n; w += m[w] >> 16) if ((m[w] & 0xffffu) == op && ((nargs < 1 || m[w + 2] == a2) && (nargs < 2 || m[w + 3] == a3) && (nargs < 3 || m[w + 4] == a4))) c++;
    return c;
}
static int spirv_val_ok(const uint32_t *m, size_t n, bool *ran) {
    *ran = false;
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) return 1;
    char path[] = "/tmp/lagfx-vtxfb-XXXXXX"; int fd = mkstemp(path); if (fd < 0) return 1;
    FILE *f = fdopen(fd, "wb"); fwrite(m, 4, n, f); fclose(f);
    char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.1 %s >/dev/null 2>&1", path);
    int rc = system(cmd); unlink(path); *ran = true; return rc == 0;
}

int main(void) {
    setenv("LAGFX_VK_VALIDATION", "1", 1);   /* the Vulkan validation layer checks the rewritten module and the UINT attribute when it is installed */
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.opaque = (void *)0xfeedu; dd.shell.create_task = cb_create_task; dd.shell.destroy_task = cb_destroy_task; dd.shell.map_memory = cb_map; dd.shell.unmap_memory = cb_unmap;
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 1;
    char *err = NULL; lagfx_device_t *dv = lagfx_device_new(&dd, &err);
    if (!dv || !dv->vk || !dv->vk->initialized) { printf("SKIP: no Vulkan device\n"); return 77; }
    g_vk = dv->vk;
    printf("INFO: device '%s', vertex format mask 0x%llx valid=%d, validation messenger %s\n", g_vk->phys_props.deviceName, (unsigned long long)g_vk->vtx_fmt_mask, (int)g_vk->vtx_fmt_valid, g_vk->debug_messenger ? "ACTIVE" : "inactive");
    CHECK(g_vk->vtx_fmt_valid, "the device probe result is stored in lagfx_vk_state");
    const uint64_t all = (1ull << LAGFX_VTXCAP_NFMT) - 1ull; uint64_t no_us = all, dev_mask = g_vk->vtx_fmt_mask; bool dev_has_us = false;
    for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT; i++) if (lagfx_vtxcap_format(i) == VK_FORMAT_R8G8B8A8_USCALED) { no_us &= ~(1ull << i); dev_has_us = (dev_mask >> i) & 1u; }
    printf("INFO: this lavapipe %s R8G8B8A8_USCALED vertex fetch\n", dev_has_us ? "SUPPORTS" : "does NOT support");
    CHECK(lagfx_vtxcap_ok(dev_mask, true, VK_FORMAT_R8G8B8A8_UINT), "UINT is fetchable (mandatory in Vulkan)");

    {   VkAttachmentDescription ad = { .format = VK_FORMAT_R32G32B32A32_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
        VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ar };
        VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ad, .subpassCount = 1, .pSubpasses = &sp };
        assert(vkCreateRenderPass(g_vk->device, &rpi, NULL, &g_rp) == VK_SUCCESS); }
    VkShaderModule vm_a = mkmod(k_vs_a, sizeof k_vs_a / 4), vm_ac = mkmod(k_vs_ac, sizeof k_vs_ac / 4), fm = mkmod(k_fs, sizeof k_fs / 4);

    /* ---- replay: a captured descriptor carries the CAPTURING device's mask; replay adopts this device's unless LAGFX_REPLAY_VTXFMT=original ---- */
    {
        lagfx_pipeline_desc_t rd; memset(&rd, 0, sizeof rd);
        lagfx_pdesc_set_vtxmask(&rd, no_us), rd.vtx_fmt_valid = 1;
        unsetenv("LAGFX_REPLAY_VTXFMT");
        int ch = lagfx_vk_adopt_vtxcaps(g_vk, &rd);
        CHECK(lagfx_pdesc_vtxmask(&rd) == dev_mask && rd.vtx_fmt_valid == 1 && (ch == 1 || dev_mask == no_us), "replay adopts the replaying device's probed mask");
        lagfx_pdesc_set_vtxmask(&rd, no_us); setenv("LAGFX_REPLAY_VTXFMT", "original", 1);
        CHECK(lagfx_vk_adopt_vtxcaps(g_vk, &rd) == 0 && lagfx_pdesc_vtxmask(&rd) == no_us, "LAGFX_REPLAY_VTXFMT=original keeps the captured mask");
        unsetenv("LAGFX_REPLAY_VTXFMT");
    }
    /* ---- rewrite on its own ---- */
    {
        uint32_t *o = NULL; size_t on = 0; char info[200]; bool ran = false;
        int r = lagfx_spv_variant_float_inputs_as_uint(k_vs_a, sizeof k_vs_a / 4, 0x3u, &o, &on, info, sizeof info);
        CHECK(r == 2 && o, "vs_a: two inputs rewritten (%d) %s", r, info);
        if (o) {
            printf("INFO: vs_a: %s\n", info);
            CHECK(o[3] == k_vs_a[3] + 2u /* loads */ + 5u /* u32, uvec4, uvec2, 2 pointers */, "id bound %u -> %u", k_vs_a[3], o[3]);
            CHECK(count_op(o, on, 21, 32, 0, 0, 2) == 1, "exactly one OpTypeInt 32 0");
            CHECK(count_op(o, on, 112, 0, 0, 0, 0) == 2 && count_op(o, on, 61, 0, 0, 0, 0) == 3, "two OpConvertUToF, three OpLoad (vertex index + 2 inputs)");
            CHECK(spirv_val_ok(o, on, &ran), "vs_a rewritten passes spirv-val");
            printf("INFO: spirv-val %s\n", ran ? "ran" : "NOT installed (skipped)");
            free(o);
        }
        /* signed / unsigned mix: location 0 unsigned (vec4), location 1 signed (vec2) -> OpConvertUToF + OpConvertSToF, one OpTypeInt 32 0 and one OpTypeInt 32 1 */
        o = NULL; r = lagfx_spv_variant_float_inputs_as_int(k_vs_a, sizeof k_vs_a / 4, 0x1u, 0x2u, &o, &on, info, sizeof info);
        CHECK(r == 2 && o, "vs_a mixed unsigned/signed: %d %s", r, info);
        if (o) {
            CHECK(count_op(o, on, 112, 0, 0, 0, 0) == 1 && count_op(o, on, 111, 0, 0, 0, 0) == count_op(k_vs_a, sizeof k_vs_a / 4, 111, 0, 0, 0, 0) + 1, "one new OpConvertUToF + one new OpConvertSToF");
            CHECK(count_op(o, on, 21, 32, 0, 0, 2) == 1 && count_op(o, on, 21, 32, 1, 0, 2) >= 1, "OpTypeInt 32 0 and 32 1 each declared once (signed already existed in the module: reused)");
            CHECK(spirv_val_ok(o, on, &ran), "mixed signed/unsigned rewrite passes spirv-val");
            free(o);
        }
        o = (uint32_t *)1; r = lagfx_spv_variant_float_inputs_as_int(k_vs_a, sizeof k_vs_a / 4, 0x1u, 0x1u, &o, &on, info, sizeof info);
        CHECK(r == -1 && o == NULL, "a Location requested as both unsigned and signed is refused");
        o = NULL; r = lagfx_spv_variant_float_inputs_as_uint(k_vs_reuse, sizeof k_vs_reuse / 4, 0x1u, &o, &on, info, sizeof info);
        CHECK(r == 1 && o, "vs_reuse: %d %s", r, info);
        if (o) {
            CHECK(o[3] == k_vs_reuse[3] + 1u, "existing uint32 / uvec4 / Input pointer reused: only the load's temp id is new (bound %u -> %u)", k_vs_reuse[3], o[3]);
            CHECK(count_op(o, on, 21, 32, 0, 0, 2) == 1, "no second OpTypeInt 32 0");
            size_t nv = 0; for (size_t w = 5; w < on; w += o[w] >> 16) if ((o[w] & 0xffffu) == 23u && o[w + 3] == 4u) nv++;
            CHECK(nv == 2, "float4 + the already declared uvec4 only (%zu OpTypeVector of 4)", nv);
            CHECK(spirv_val_ok(o, on, &ran), "vs_reuse rewritten passes spirv-val");
            free(o);
        }
        o = NULL; r = lagfx_spv_variant_float_inputs_as_uint(k_vs_b, sizeof k_vs_b / 4, (1u << 2) | (1u << 5), &o, &on, info, sizeof info);
        CHECK(r == 2 && o, "vs_b (vec3 @2 loaded twice, scalar @5): %d %s", r, info);
        if (o) {
            CHECK(count_op(o, on, 112, 0, 0, 0, 0) == 3, "three OpConvertUToF (two loads of the vec3, one scalar)");
            CHECK(spirv_val_ok(o, on, &ran), "vs_b rewritten passes spirv-val");
            free(o);
        }
        o = NULL; r = lagfx_spv_variant_float_inputs_as_uint(k_vs_b, sizeof k_vs_b / 4, 1u << 2, &o, &on, info, sizeof info);
        CHECK(r == 1 && o, "only one of the two requested: the other stays float");
        if (o) { CHECK(spirv_val_ok(o, on, &ran), "partial rewrite passes spirv-val"); free(o); }
        /* bail-outs: nothing is produced */
        o = (uint32_t *)1; r = lagfx_spv_variant_float_inputs_as_uint(k_vs_ac, sizeof k_vs_ac / 4, 0x1u, &o, &on, info, sizeof info);
        CHECK(r == -1 && o == NULL && strstr(info, "other than OpLoad"), "access-chain use: rewrite refused (%d '%s')", r, info);
        o = (uint32_t *)1; r = lagfx_spv_variant_float_inputs_as_uint(k_vs_a, sizeof k_vs_a / 4, 1u << 7, &o, &on, info, sizeof info);
        CHECK(r == -1 && o == NULL && strstr(info, "no Input variable"), "absent Location: refused ('%s')", info);
        r = lagfx_spv_variant_float_inputs_as_uint(k_vs_a, sizeof k_vs_a / 4, 0u, &o, &on, info, sizeof info);
        CHECK(r == 0 && o == NULL, "empty mask: nothing to do");
        r = lagfx_spv_variant_float_inputs_as_uint(k_vs_a, 3, 1u, &o, &on, info, sizeof info);
        CHECK(r == -1, "truncated module refused");
        /* idempotent safety: the result has no float input at that Location any more */
        r = lagfx_spv_variant_float_inputs_as_uint(k_vs_a, sizeof k_vs_a / 4, 0x1u, &o, &on, info, sizeof info);
        if (r == 1) { uint32_t *o2 = NULL; size_t n2; int r2 = lagfx_spv_variant_float_inputs_as_uint(o, on, 0x1u, &o2, &n2, info, sizeof info); CHECK(r2 == -1 && !o2, "already uint: not a float input, refused"); free(o); }
    }

    /* ---- real draw: native vs fallback vs CPU reference ---- */
    static const uint8_t pat[2][8] = { { 10, 20, 30, 255, 7, 9, 0, 0 }, { 0, 255, 128, 1, 255, 0, 3, 4 } };
    for (int pi = 0; pi < 2; pi++) {
        const float ref[4] = { (float)pat[pi][0], (float)pat[pi][3], (float)pat[pi][4], (float)pat[pi][5] };
        float fb_px[RW * RH * 4], nat_px[RW * RH * 4]; bool have_nat = false;
        uint64_t rw0 = atomic_load(&lagfx_vtxcap_uscaled_rewrites), in0 = atomic_load(&lagfx_vtxcap_uscaled_inputs);
        if (dev_has_us) {
            lagfx_pipeline_desc_t d = mkdesc(k_vs_a, sizeof k_vs_a / 4, vm_a, fm, all, true);
            VkVertexInputBindingDescription vb; VkVertexInputAttributeDescription va[8]; uint32_t n = 0, bad = 0; int why = 0;
            CHECK(lagfx_pipeline_vertex_input_ex(&d, &vb, va, &n, &bad, &why) && va[0].format == VK_FORMAT_R8G8B8A8_USCALED && va[1].format == VK_FORMAT_R8G8B8A8_USCALED, "native: USCALED attributes");
            VkPipeline p = VK_NULL_HANDLE; CHECK(lagfx_pipeline_build(g_vk->device, &d, &p) == LAGFX_OK && p, "native pipeline builds");
            if (p) { draw(p, pat[pi], nat_px); have_nat = true; vkDestroyPipeline(g_vk->device, p, NULL); }
            CHECK(atomic_load(&lagfx_vtxcap_uscaled_rewrites) == rw0, "native: no rewrite counted");
        }
        {
            lagfx_pipeline_desc_t d = mkdesc(k_vs_a, sizeof k_vs_a / 4, vm_a, fm, no_us, true);
            VkVertexInputBindingDescription vb; VkVertexInputAttributeDescription va[8]; uint32_t n = 0, bad = 0; int why = 0;
            CHECK(!lagfx_pipeline_vertex_input_ex(&d, &vb, va, &n, &bad, &why) && why == LAGFX_VIN_FMT_UNSUPPORTED, "the plain vertex-input query (no SPIR-V rewrite available) still refuses");
            VkPipeline p = VK_NULL_HANDLE; lagfx_status_t st = lagfx_pipeline_build(g_vk->device, &d, &p);
            CHECK(st == LAGFX_OK && p, "fallback pipeline builds (status %d)", (int)st);
            CHECK(atomic_load(&lagfx_vtxcap_uscaled_rewrites) == rw0 + 1u && atomic_load(&lagfx_vtxcap_uscaled_inputs) == in0 + 2u, "fallback: one rewrite, two inputs counted");
            if (p) { draw(p, pat[pi], fb_px); vkDestroyPipeline(g_vk->device, p, NULL); }
            lagfx_pipeline_desc_t dn = mkdesc(k_vs_a, sizeof k_vs_a / 4, vm_a, fm, all, true);
            CHECK(lagfx_pipeline_desc_hash(&d) != lagfx_pipeline_desc_hash(&dn), "the descriptor hash (quarantine / cache identity) differs between the native and the rewritten variant");
        }
        int bad = 0; for (int i = 0; i < RW * RH; i++) for (int c = 0; c < 4; c++) bad += fb_px[i * 4 + c] != ref[c];
        CHECK(bad == 0, "pattern %d fallback: %d of %d floats differ from the CPU reference (%g %g %g %g), first pixel %g %g %g %g", pi, bad, RW * RH * 4, ref[0], ref[1], ref[2], ref[3], fb_px[0], fb_px[1], fb_px[2], fb_px[3]);
        if (have_nat) CHECK(!memcmp(nat_px, fb_px, sizeof fb_px), "pattern %d: native USCALED and rewritten UINT output are byte-identical", pi);
        else printf("INFO: pattern %d: no native USCALED on this lavapipe: fallback compared with the CPU reference only\n", pi);
        printf("INFO: pattern %d pixel (fallback) = %g %g %g %g, CPU reference = %g %g %g %g\n", pi, fb_px[0], fb_px[1], fb_px[2], fb_px[3], ref[0], ref[1], ref[2], ref[3]);
    }

    /* ---- refusals: nothing is built, nothing is converted ---- */
    {
        uint64_t bo0 = atomic_load(&lagfx_vtxcap_uscaled_bailouts), rw0 = atomic_load(&lagfx_vtxcap_uscaled_rewrites);
        lagfx_pipeline_desc_t d = mkdesc(k_vs_ac, sizeof k_vs_ac / 4, vm_ac, fm, no_us, true);
        VkPipeline p = VK_NULL_HANDLE; lagfx_pipeline_build_quiet(1); lagfx_status_t st = lagfx_pipeline_build(g_vk->device, &d, &p); lagfx_pipeline_build_quiet(0);
        CHECK(st == LAGFX_ERR_PROTOCOL && p == VK_NULL_HANDLE, "access-chain vertex shader on a USCALED-less device: pipeline refused (status %d)", (int)st);
        CHECK(atomic_load(&lagfx_vtxcap_uscaled_bailouts) == bo0 + 1u && atomic_load(&lagfx_vtxcap_uscaled_rewrites) == rw0, "bail-out counted, no rewrite counted");
        if (p) vkDestroyPipeline(g_vk->device, p, NULL);
        if (dev_has_us) { lagfx_pdesc_set_vtxmask(&d, all); p = VK_NULL_HANDLE; CHECK(lagfx_pipeline_build(g_vk->device, &d, &p) == LAGFX_OK && p, "the same shader builds natively where USCALED exists"); if (p) vkDestroyPipeline(g_vk->device, p, NULL); }

        d = mkdesc(k_vs_a, sizeof k_vs_a / 4, vm_a, fm, no_us, false);   /* the descriptor carries no vertex SPIR-V (the x86 draw path): cannot rewrite */
        p = VK_NULL_HANDLE; lagfx_pipeline_build_quiet(1); st = lagfx_pipeline_build(g_vk->device, &d, &p); lagfx_pipeline_build_quiet(0);
        CHECK(st == LAGFX_ERR_PROTOCOL && p == VK_NULL_HANDLE && atomic_load(&lagfx_vtxcap_uscaled_rewrites) == rw0, "no vertex SPIR-V in the descriptor: refused with LAGFX_VIN_FMT_UNSUPPORTED semantics, nothing converted");
    }
    /* a uint input is never touched, a float input of a device that has USCALED is never rewritten */
    {
        lagfx_pipeline_desc_t d = mkdesc(k_vs_a, sizeof k_vs_a / 4, vm_a, fm, no_us, true);
        d.vtx_in_class[0] = 2, d.vtx_in_class[1] = 2;
        VkVertexInputBindingDescription vb; VkVertexInputAttributeDescription va[8]; uint32_t n = 0, bad = 0; int why = 0;
        CHECK(lagfx_pipeline_vertex_input_ex(&d, &vb, va, &n, &bad, &why) && va[0].format == VK_FORMAT_R8G8B8A8_UINT, "uint-class input: UINT, no rewrite involved");
    }
    printf("INFO: totals: rewrites=%llu bailouts=%llu inputs=%llu\n", (unsigned long long)atomic_load(&lagfx_vtxcap_uscaled_rewrites), (unsigned long long)atomic_load(&lagfx_vtxcap_uscaled_bailouts), (unsigned long long)atomic_load(&lagfx_vtxcap_uscaled_inputs));
    vkDestroyShaderModule(g_vk->device, vm_a, NULL); vkDestroyShaderModule(g_vk->device, vm_ac, NULL); vkDestroyShaderModule(g_vk->device, fm, NULL); vkDestroyRenderPass(g_vk->device, g_rp, NULL);
    lagfx_device_free(dv);
    printf(g_fail ? "FAILED: %d check(s)\n" : "OK: vtx-uscaled-fallback\n", g_fail);
    return g_fail ? 1 : 0;
}

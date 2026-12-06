/*
 * libapplegfx-vulkan — complete Metal MTLPixelFormat -> Vulkan format table, per-device support probe and block / aspect helpers.
 * src/vulkan/pixfmt.h
 *
 * Every MTLPixelFormat of the public Metal enum that exists on macOS (and the iOS-only ones, explicitly marked unsupported) has ONE row: Vulkan format, optional
 * fallback format, image aspects, block geometry / bytes, whether it needs a device probe. Same batch style as vtx_caps.h (vertex formats): the table is pure data,
 * lagfx_pixcap_probe() reads vkGetPhysicalDeviceFormatProperties once per device (stored in lagfx_vk_state::pixcap, never in a global), lagfx_pixfmt_resolve() answers
 * "which VkFormat do I create this Metal format as on THIS device, and if none, why" - VK_FORMAT_UNDEFINED is the explicit "unsupported" answer, never a guessed format.
 *
 * Fallbacks (semantic-preserving only): Depth24Unorm_Stencil8 -> D32_SFLOAT_S8_UINT (superset range) and Stencil8 / the X32 / X24 stencil views -> whichever combined depth-stencil format the device has (stencil bits identical); a combined format that lacks its depth precision is never substituted. Nothing else:
 * block-compressed formats are NOT software-decoded (not implemented), 16-bit packed colour formats are not repacked to RGBA8 (not implemented): a device without them
 * reports DEVICE_LACKS.
 */
#ifndef LAGFX_VULKAN_PIXFMT_H
#define LAGFX_VULKAN_PIXFMT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

enum {   /* lagfx_pixfmt_info_t::cls */
    LAGFX_PIXCLS_COLOR = 0,    /* uncompressed colour */
    LAGFX_PIXCLS_PACKED16,     /* 16-bit packed colour (5-6-5, 5-5-5-1, 4-4-4-4) */
    LAGFX_PIXCLS_BC, LAGFX_PIXCLS_ETC2, LAGFX_PIXCLS_ASTC,
    LAGFX_PIXCLS_YUV,          /* packed 4:2:2, needs a sampler Y'CbCr conversion */
    LAGFX_PIXCLS_DEPTH, LAGFX_PIXCLS_STENCIL, LAGFX_PIXCLS_DEPTHSTENCIL,
    LAGFX_PIXCLS_STENCIL_VIEW, /* X32_Stencil8 / X24_Stencil8: the stencil aspect of a combined format */
    LAGFX_PIXCLS_UNSUPPORTED   /* no Vulkan equivalent (vk == VK_FORMAT_UNDEFINED) */
};
enum { LAGFX_PIXF_PROBE = 1u /* needs a per-device probe beyond the Vulkan-mandated minimum */, LAGFX_PIXF_SRGB = 2u, LAGFX_PIXF_HDR = 4u, LAGFX_PIXF_MACOS_ONLY = 8u,
       LAGFX_PIXF_SWIZZLE = 16u /* A8Unorm: stored as R8, view must broadcast R (see lagfx_vk_iosurface_create) */ };

typedef struct {
    uint16_t mtl;                    /* MTLPixelFormat value */
    const char *name;                /* "BC7_RGBAUnorm" (the Metal name without the MTLPixelFormat prefix) */
    VkFormat vk;                     /* VK_FORMAT_UNDEFINED = unsupported */
    VkFormat fallback[2];            /* tried in order when the device lacks `vk`; VK_FORMAT_UNDEFINED = none */
    VkImageAspectFlags aspect;       /* aspects of the Metal format (a stencil view: STENCIL only) */
    uint8_t cls, flags;
    uint8_t block_w, block_h, block_bytes;   /* texel block in the Metal format (1x1xbytes for uncompressed); depth/stencil: bytes of one texel (255: 4, 260: 8, 253/261/262: 1) */
    const char *why;                 /* unsupported rows: the reason */
} lagfx_pixfmt_info_t;

size_t lagfx_pixfmt_count(void);
const lagfx_pixfmt_info_t *lagfx_pixfmt_at(size_t i);
/* NULL when `mtl` is not a MTLPixelFormat value of the table (0 Invalid and the gaps of the enum included) */
const lagfx_pixfmt_info_t *lagfx_pixfmt_find(uint32_t mtl);
/* Row index (stable, < lagfx_pixfmt_count()) or -1 */
int lagfx_pixfmt_index(uint32_t mtl);

/* ---- helpers for texture create / copy paths ---- */
/* bytes of one row of `width` texels (rows of blocks for compressed formats): ceil(width / block_w) * block_bytes; 0 for unknown / unsupported */
uint64_t lagfx_pixfmt_row_bytes(uint32_t mtl, uint32_t width);
/* bytes of a width x height x depth image level, tightly packed (depth stencil: texel bytes); 0 for unknown / unsupported */
uint64_t lagfx_pixfmt_image_bytes(uint32_t mtl, uint32_t width, uint32_t height, uint32_t depth);
/* bytes per texel for an UNCOMPRESSED format (block 1x1); 0 for compressed / unknown / unsupported (callers must not assume 4) */
uint32_t lagfx_pixfmt_bytes_per_texel(uint32_t mtl);
/* aspect mask of the format as Metal sees it (view aspect); 0 for unknown */
VkImageAspectFlags lagfx_pixfmt_aspect(uint32_t mtl);

/* ---- per-device probe (vtxcap pattern) ---- */
#define LAGFX_PIXCAP_MAX 192u
typedef struct {
    bool valid;                              /* false = never probed: resolve() accepts every row's native format (hand-built state, unit tests without a device) */
    uint32_t n;                              /* rows probed (== lagfx_pixfmt_count()) */
    VkFormatFeatureFlags feat[LAGFX_PIXCAP_MAX];      /* optimalTilingFeatures of row.vk (0 when UNDEFINED) */
    VkFormatFeatureFlags feat_fb[LAGFX_PIXCAP_MAX][2];   /* ... of row.fallback[0..1] */
} lagfx_pixcap_t;
typedef void (*lagfx_pixcap_query_fn)(void *ctx, VkFormat f, VkFormatFeatureFlags *optimal_tiling_features);
/* Fills *caps from `query` for every row (and its fallback). Pure of process state; the test injects a device that says "no". */
void lagfx_pixcap_probe_with(lagfx_pixcap_t *caps, lagfx_pixcap_query_fn query, void *ctx);
/* The production probe: vkGetPhysicalDeviceFormatProperties on `phys`. */
void lagfx_pixcap_probe(lagfx_pixcap_t *caps, VkPhysicalDevice phys);
/* "pixfmt[<dev>]: N of M formats native, K via fallback, L unsupported on this device" + the first few missing names. Returns the count of rows with neither native nor fallback. */
unsigned lagfx_pixcap_describe(const lagfx_pixcap_t *caps, const char *dev_name, char *out, size_t n);

enum {   /* lagfx_pixfmt_res_t::status */
    LAGFX_PIXRES_OK = 0,       /* native Vulkan format usable */
    LAGFX_PIXRES_FALLBACK,     /* the row's fallback format is used (res.vk != row.vk) */
    LAGFX_PIXRES_UNKNOWN,      /* not a MTLPixelFormat value of the table */
    LAGFX_PIXRES_UNSUPPORTED,  /* a real MTLPixelFormat with no Vulkan equivalent (row.why says why) */
    LAGFX_PIXRES_DEVICE_LACKS  /* the device offers neither the native nor the fallback format with the required features */
};
typedef struct {
    int status;
    VkFormat vk;                       /* the format to create the image with; VK_FORMAT_UNDEFINED unless status is OK / FALLBACK */
    VkImageAspectFlags image_aspect;   /* aspects of the created image (vk's), for barriers / copies / clears */
    VkImageAspectFlags view_aspect;    /* aspect the Metal view exposes (stencil view: STENCIL only; A8 etc: COLOR) */
    uint32_t block_w, block_h, block_bytes;
    const lagfx_pixfmt_info_t *info;   /* the row (NULL for UNKNOWN) */
} lagfx_pixfmt_res_t;
/* Which VkFormat do I create Metal format `mtl` as, on a device with `caps` (NULL / !valid = unprobed, native accepted), so that the image supports every feature in `need`
 * (VK_FORMAT_FEATURE_* optimal tiling bits; 0 = none required)? Returns true for OK / FALLBACK. Always fills *out. Never substitutes an unrelated format. */
bool lagfx_pixfmt_resolve(const lagfx_pixcap_t *caps, uint32_t mtl, VkFormatFeatureFlags need, lagfx_pixfmt_res_t *out);
const char *lagfx_pixres_name(int status);

/* Metal pixel formats of the table ONLY (no fallback to anything): VK_FORMAT_UNDEFINED for unknown / unsupported, reported once per value through LAGFX_WARN. Device-independent
 * (native mapping; use lagfx_pixfmt_resolve for the device answer). This is what lagfx_metal_pixel_format_to_vk returns. */
VkFormat lagfx_pixfmt_native_vk(uint32_t mtl);

#endif

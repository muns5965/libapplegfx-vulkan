/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — '422f' (kCVPixelFormatType_422YpCbCr8BiPlanarFullRange) guest surfaces as two device images.
 * src/vulkan/planar422.h
 *
 * A bi-planar 4:2:2 surface is TWO planes in one guest allocation: Y (1 byte per pixel, width x height) and CbCr (interleaved Cb, Cr: 2 bytes per chroma sample, ceil(width / 2) samples
 * per row, FULL height: 4:2:2 subsamples horizontally only). Each plane has its own byte offset and row pitch. The guest converts YCbCr <-> RGB in its own shaders and uses the planes
 * as separate textures, so the mirror is two images (R8_UNORM for Y, R8G8_UNORM for CbCr) and NO Vulkan YCbCr conversion: the stored bytes are moved unchanged.
 *
 * This module takes the plane geometry as INPUT (lagfx_p422_layout_t): reading it out of the guest's surface descriptor is a separate step (the descriptor's plane fields are not
 * known yet), and guest memory is reached through a byte-offset read / write callback (surface-relative), so the same code serves an in-memory test buffer and the guest page list.
 * Row padding (pitch beyond the payload bytes of a row) and everything outside the two planes is never read into an image and never written back: write-back touches payload bytes only.
 *
 * Each plane has its own dirty flag: "the GPU wrote it" (lagfx_p422_mark_gpu_written / lagfx_p422_fill) and the download of a plane that is not dirty is skipped. upload() takes
 * the guest's bytes for the requested planes only, clears their dirty flag (the guest's newer bytes replace what the GPU owed) and leaves the other plane alone.
 *
 * Threading: none; the caller serializes. Every operation is synchronous (one-shot command buffer, queue wait).
 */
#ifndef LAGFX_VULKAN_PLANAR422_H
#define LAGFX_VULKAN_PLANAR422_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LAGFX_P422_FOURCC 0x34323266u   /* '422f' */
enum { LAGFX_P422_Y = 0, LAGFX_P422_CBCR = 1 };
#define LAGFX_P422_PLANE_Y    1u
#define LAGFX_P422_PLANE_CBCR 2u
#define LAGFX_P422_PLANES_ALL 3u

typedef struct {
    uint32_t width, height;         /* luma size in pixels (1 .. 8192) */
    uint64_t y_off, y_pitch;        /* surface-relative byte offset of Y row 0, bytes per Y row (>= width) */
    uint64_t c_off, c_pitch;        /* the same for the CbCr plane (pitch >= 2 * ceil(width / 2)) */
    uint64_t alloc;                 /* bytes of the surface the guest gave (both planes must lie inside) */
} lagfx_p422_layout_t;

/* Payload bytes of one row of a plane, and the plane's size in rows. */
static inline uint32_t lagfx_p422_chroma_width(uint32_t w) { return (w + 1u) / 2u; }
static inline uint64_t lagfx_p422_row_bytes(const lagfx_p422_layout_t *l, uint32_t plane) { return plane == LAGFX_P422_Y ? l->width : 2ull * lagfx_p422_chroma_width(l->width); }

/* 0 = usable; otherwise a LAGFX_P422_BAD_* code (and, when why != NULL, a sentence in it). Checks: size 1..8192; pitch >= payload row; both planes inside alloc (offset + pitch * (rows - 1) +
 * payload, overflow-checked); the two planes' byte ranges do not overlap. */
enum { LAGFX_P422_OK = 0, LAGFX_P422_BAD_SIZE, LAGFX_P422_BAD_PITCH, LAGFX_P422_BAD_BOUNDS, LAGFX_P422_BAD_OVERLAP };
int lagfx_p422_layout_check(const lagfx_p422_layout_t *l, char *why, size_t why_cap);

/* Where the CbCr plane starts. The descriptor's plane-offset field is unknown (surface_writeback.h), so this is a HYPOTHESIS selector, default PACKED (= the long-standing behaviour: the
 * plane follows Y directly). LAGFX_422F_CBCR_OFFSET = packed | align4k | align16k | exact (read at every call; anything else = packed). align* rounds the packed offset up to that
 * boundary (an IOSurface-style plane alignment); exact picks, among packed / align4k / align16k, the first whose CbCr plane ENDS exactly at the surface end (first + alloc) and falls back to
 * packed when none does (or all coincide). Whatever is picked still has to pass lagfx_p422_layout_check: a wrong guess changes colours, never memory safety. */
typedef enum { LAGFX_P422_CBCR_PACKED = 0, LAGFX_P422_CBCR_ALIGN4K, LAGFX_P422_CBCR_ALIGN16K, LAGFX_P422_CBCR_EXACT } lagfx_p422_cbcr_mode_t;
lagfx_p422_cbcr_mode_t lagfx_p422_cbcr_mode_from_env(void);
/* candidate i (0 packed, 1 align4k, 2 align16k): CbCr offset for a Y plane at y_off with `pitch` and `height` rows; end_out = byte after the CbCr plane's last payload byte. */
uint64_t lagfx_p422_cbcr_candidate(uint32_t i, uint64_t y_off, uint64_t pitch, uint32_t width, uint32_t height, uint64_t *end_out);
/* The offset the mode selects; *exact_mask (may be NULL) = bit i set when candidate i ends exactly at `surface_end`. */
uint64_t lagfx_p422_cbcr_offset(lagfx_p422_cbcr_mode_t mode, uint64_t y_off, uint64_t pitch, uint32_t width, uint32_t height, uint64_t surface_end, uint32_t *exact_mask);


/* Guest memory, surface-relative: copy `len` bytes at byte offset `off` to / from `buf`. false = the transfer failed (nothing is assumed about the bytes). */
typedef bool (*lagfx_p422_rw_fn)(void *ctx, uint64_t off, uint64_t len, void *buf, bool to_guest);

/* One plane between guest memory and a TIGHT buffer (payload row bytes per row, `height` rows), row by row: padding between rows is neither read nor written. */
bool lagfx_p422_xfer_plane(lagfx_p422_rw_fn rw, void *ctx, const lagfx_p422_layout_t *l, uint32_t plane, uint8_t *tight, bool to_guest);

/* ---- explicit layout mode + YCbCr -> RGB (host-testable, no Vulkan needed) ----
 * LAGFX_422F_LAYOUT = default | consistent (read at every call; anything else = default).
 *   default     = the long-standing behaviour: CbCr offset chosen by LAGFX_422F_CBCR_OFFSET (packed unless set), pitch = the surface row.
 *   consistent  = the layout the only observed 422f surface fits exactly (512x512, row 512, alloc 524288 = Y 262144 + CbCr 262144): Y plane at the first byte with pitch = row, then the
 *                 FULL-height interleaved CbCr plane packed directly behind it (c_off = y_off + row * height), c_pitch = row. It ignores LAGFX_422F_CBCR_OFFSET, and it is strict: the
 *                 row must hold a CbCr row (row >= 2 * ceil(width / 2)) and the CbCr plane must END INSIDE the allocation, else lagfx_p422_layout_build fails (no silent fallback).
 * For the observed size the two modes give the SAME layout (tests/planar422-unit.c proves it: with the env selector unset); they differ only for sizes where an aligned CbCr offset is
 * selected, which no observed surface has. So the mode changes nothing for what has been seen; it only makes the assumption explicit and strict. */
typedef enum { LAGFX_P422_LAYOUT_DEFAULT = 0, LAGFX_P422_LAYOUT_CONSISTENT } lagfx_p422_layout_mode_t;
lagfx_p422_layout_mode_t lagfx_p422_layout_mode_from_env(void);
/* alloc_end = first + allocation bytes (surface-relative end). false (and *l zeroed) when the mode cannot place the planes. The result also passes lagfx_p422_layout_check. */
bool lagfx_p422_layout_build(lagfx_p422_layout_mode_t mode, uint32_t width, uint32_t height, uint64_t first, uint64_t row, uint64_t alloc_end, lagfx_p422_layout_t *l);

/* YCbCr (8 bit, interleaved Cb, Cr) -> RGB. ASSUMPTIONS (nothing in the guest descriptor says): fourcc '422f' = kCVPixelFormatType_422YpCbCr8BiPlanarFullRange, so the default range is FULL
 * (Y, Cb, Cr all 0..255, chroma centred on 128); the matrix is not recorded anywhere, the default is BT.601 (CoreVideo's default for untagged / SD content). Selectable:
 * LAGFX_422F_MATRIX = 601 | 709, LAGFX_422F_RANGE = full | video (video: Y 16..235, Cb / Cr 16..240). Chroma is NEAREST: the pixel x takes the chroma sample x / 2 (co-sited at the even
 * pixel; the half-sample siting / filtering CoreVideo's chroma location tag could ask for is not modelled). Results are rounded and clamped to 0..255. */
typedef enum { LAGFX_P422_BT601 = 0, LAGFX_P422_BT709 = 1 } lagfx_p422_matrix_t;
typedef enum { LAGFX_P422_RANGE_FULL = 0, LAGFX_P422_RANGE_VIDEO = 1 } lagfx_p422_range_t;
typedef struct { lagfx_p422_matrix_t matrix; lagfx_p422_range_t range; } lagfx_p422_csc_t;
lagfx_p422_csc_t lagfx_p422_csc_from_env(void);
void lagfx_p422_yuv_to_rgb8(const lagfx_p422_csc_t *c, uint8_t y, uint8_t cb, uint8_t cr, uint8_t rgb[3]);
/* Tight planes (Y: width * height bytes; CbCr: 2 * ceil(width / 2) bytes per row, height rows) -> `out` (width * height * 4 bytes, alpha 255; bgra: B G R A byte order, else R G B A). */
bool lagfx_p422_convert_rgba8(const lagfx_p422_csc_t *c, uint32_t width, uint32_t height, const uint8_t *y_tight, const uint8_t *cbcr_tight, bool bgra, uint8_t *out);
/* Guest bytes (through rw, surface-relative) -> RGBA8 of the whole surface: reads both planes padding-free with lagfx_p422_xfer_plane, then lagfx_p422_convert_rgba8. This is what a
 * sampler / scan-out of a mapped 422f surface sees. */
bool lagfx_p422_read_rgba8(lagfx_p422_rw_fn rw, void *ctx, const lagfx_p422_layout_t *l, const lagfx_p422_csc_t *c, bool bgra, uint8_t *out, size_t out_bytes);

/* ---- Metal pixel format 541 over a '422f' surface: ONE RGB texture over BOTH planes (opt-in compatibility path, LAGFX_422F_RGB541=1) ----
 * What is known: on a device run the guest asked 160 times for a mapped texture of Metal pixel format 541 on a 512x512 '422f' surface (S26 13:19 log: mappings 1 / 6 / 7 / 8 / 15, row 512, alloc 524288; the 3840x2160 surface of those dispatches is the BGRA DESTINATION, mapping 2). A public reverse-engineered enum list (not an
 * official header) names 541 MTLPixelFormatRGB8_422_2P ("RGB8, 4:2:2, 2 planes"; 540 = ..._420_2P, 542 = ..._444_2P, 502 = YCBCR8_422_2P). What is ASSUMED from that name and NOT
 * verified against a guest capture: a 541 texture covers both planes and a sample of it is RGB (the GPU converts), so the mirror is one 4-channel 8-bit image of the luma size that is
 * filled by converting the two guest planes on the CPU at upload. Every parameter of that conversion is an assumption too (nothing in the 0x64-byte surface descriptor says):
 *   range   FULL (the FourCC's "FullRange"; LAGFX_422F_RANGE=video selects 16..235 / 16..240),
 *   matrix  BT.601, the default of lagfx_p422_csc_from_env (LAGFX_422F_MATRIX=709 selects BT.709); the matrix is not recorded anywhere; BT.709 is NOT assumed here,
 *   chroma  4:2:2: one (Cb, Cr) sample per two pixels of a row, CO-SITED with the LEFT (even) pixel of the pair. LAGFX_422F_CHROMA = nearest | linear (read at every call; anything
 *           else = nearest). nearest (default, the rule lagfx_p422_convert_rgba8 already has): pixel x takes chroma sample x / 2. linear: an even pixel 2k takes sample k unchanged, an
 *           odd pixel 2k + 1 takes the rounded mean of samples k and k + 1 (the last sample is repeated at the right edge): the linear reconstruction for left co-sited chroma,
 *   alpha   255 (opaque).
 * The conversion is integer (16 fractional bits, five 256-entry tables built once per call): within 1 of the real-valued formula per channel and EXACT for grey (Cb = Cr = 128) in full
 * range. It is row-wise and takes row strides, so guest rows with padding can be converted in place. */
typedef enum { LAGFX_P422_CHROMA_NEAREST = 0, LAGFX_P422_CHROMA_LINEAR = 1 } lagfx_p422_chroma_t;
lagfx_p422_chroma_t lagfx_p422_chroma_from_env(void);
bool lagfx_p422_rgb541_enabled(void);   /* mode != 0 */
/* LAGFX_422F_RGB541: unset / 0 / anything else = 0 off; "1" = 1 converted RGB (the old opt-in); "raw" = 2 the guest kernel's own input (Cr, Y, Cb), unconverted. Read at every call. */
int lagfx_p422_rgb541_mode(void);
bool lagfx_p422_raw_rows(lagfx_p422_chroma_t chroma, uint32_t width, uint32_t height, const uint8_t *y, size_t y_stride, const uint8_t *cbcr, size_t c_stride, bool bgra, uint8_t *out, size_t out_stride);   /* getenv("LAGFX_422F_RGB541") == "1", read at every call */
#define LAGFX_P422_MTL_RGB8_422_2P 541u
/* y: `height` rows of `width` bytes, y_stride bytes apart; cbcr: `height` rows of 2 * ceil(width / 2) bytes (Cb, Cr interleaved), c_stride apart; out: 4 bytes per pixel (bgra: B G R A,
 * else R G B A; A = 255), out_stride apart. false on a NULL / zero size / a stride shorter than its row. */
bool lagfx_p422_convert_rows(const lagfx_p422_csc_t *c, lagfx_p422_chroma_t chroma, uint32_t width, uint32_t height, const uint8_t *y, size_t y_stride, const uint8_t *cbcr, size_t c_stride,
                             bool bgra, uint8_t *out, size_t out_stride);

#ifdef LAGFX_HAVE_VULKAN
#include <vulkan/vulkan.h>
typedef struct lagfx_p422 lagfx_p422_t;

/* The two images of `l` on the given device. NULL (and *why filled) when the layout is unusable, R8 / R8G8 UNORM cannot be sampled + transferred on this device, or an allocation fails.
 * The images are left in VK_IMAGE_LAYOUT_GENERAL (what the exec mirror uses everywhere); contents are undefined until uploaded or filled. */
lagfx_p422_t *lagfx_p422_create(VkPhysicalDevice pd, VkDevice dev, VkQueue q, uint32_t queue_family, const lagfx_p422_layout_t *l, char *why, size_t why_cap);
void lagfx_p422_free(lagfx_p422_t *p);                       /* the device must be idle; NULL ok */

VkImage lagfx_p422_image(const lagfx_p422_t *p, uint32_t plane);
VkImageView lagfx_p422_view(const lagfx_p422_t *p, uint32_t plane);
bool lagfx_p422_has_storage(const lagfx_p422_t *p, uint32_t plane);   /* the device offers STORAGE for that plane's format (the image was made with it) */
const lagfx_p422_layout_t *lagfx_p422_layout(const lagfx_p422_t *p);

/* The images' current contents (what the GPU holds) -> RGBA8, width * height * 4 bytes (planes copied to staging, converted on the CPU). Does not touch guest memory or the dirty flags. */
bool lagfx_p422_image_rgba8(lagfx_p422_t *p, const lagfx_p422_csc_t *c, bool bgra, uint8_t *out, size_t out_bytes);

/* guest -> image for the planes in `mask`; their dirty flags are cleared. false = a plane transfer failed (the planes done before it stay uploaded). */
bool lagfx_p422_upload(lagfx_p422_t *p, lagfx_p422_rw_fn rw, void *ctx, uint32_t mask);
/* image -> guest for the planes in `mask` that are DIRTY (`force` = all of `mask`); payload bytes only. Returns the mask of planes written; a failed plane stays dirty. */
uint32_t lagfx_p422_download(lagfx_p422_t *p, lagfx_p422_rw_fn rw, void *ctx, uint32_t mask, bool force);
void lagfx_p422_mark_gpu_written(lagfx_p422_t *p, uint32_t mask);
uint32_t lagfx_p422_dirty(const lagfx_p422_t *p);
/* Fill a plane on the GPU with `v` (Y: v[0]; CbCr: v[0] = Cb, v[1] = Cr; 0..1) and mark it dirty: the stand-in for a guest render into that plane. */
bool lagfx_p422_fill(lagfx_p422_t *p, uint32_t plane, const float v[2]);
/* The guest re-mapped the surface: same size -> only the layout (offsets / pitches / alloc) is replaced, images and dirty flags are kept; another size -> the images are re-made (contents
 * undefined, dirty cleared). false = the layout is unusable or re-making failed (the old state is kept). */
bool lagfx_p422_remap(lagfx_p422_t *p, const lagfx_p422_layout_t *l, char *why, size_t why_cap);
#endif /* LAGFX_HAVE_VULKAN */
#endif /* LAGFX_VULKAN_PLANAR422_H */

/*
 * libapplegfx-vulkan — ARM64 render replay CAPTURE: on-disk format (version 1) + loader for an offline replay tool.
 * src/protocol/arm64_capture.h
 *
 * Extends the LAGFX_ARM64_DUMP capture (arm64_dump.h). OFF by default; needs LAGFX_ARM64_EXEC=1 (the data comes from the executor's Vulkan mirror), LAGFX_ARM64_DUMP=1
 * and an open LAGFX_ARM64_DUMP_DIR, plus
 *   LAGFX_ARM64_DUMP_DATA=1            enable draw-data capture
 *   LAGFX_ARM64_DUMP_DATA_PNG=1        also write a PNG of each colour attachment AFTER the pass (8-bit conversion of the raw data; formats it cannot convert are skipped)
 *   LAGFX_ARM64_DUMP_DATA_MAX_OBJ      bytes saved per buffer / image snapshot   (default 32 MiB: a 1920x1080 RGBA16Float image is 15.8 MiB; more is truncated, see `trunc`)
 *   LAGFX_ARM64_DUMP_DATA_MAX_TOTAL    new blob bytes written over the whole run (default 128 MiB; then no blob is written, records still list the draws with blob=0)
 *   LAGFX_ARM64_DUMP_DATA_MAX_DRAWS    draws captured per process               (default 256)
 *   LAGFX_ARM64_DUMP_DATA_MAX_EXEC     bytes of snapshot memory held by ONE exec before it is written (default 64 MiB; beyond: snapshots skipped, counted)
 * Selection (all optional, ANDed; capture is separate from the normal run: with LAGFX_ARM64_DUMP_DATA unset no extra copy / sync is ever recorded):
 *   LAGFX_ARM64_DUMP_DATA_DRAWS=a-b    only draws whose process-wide draw number n (0-based, counted over every draw the executor reaches, captured or not) is in [a, b]
 *                                      ("a-" = from a on, "a" = just a). A pass whose first draw is already past b gets no pre snapshots.
 *   LAGFX_ARM64_DUMP_DATA_PIPE=r1,r2   only draws with these pipeline object refs
 *   LAGFX_ARM64_DUMP_DATA_FAIL=1       ALSO record draws the executor skipped (cap_draw ... skip=<reason>, nbind=0, no data); without it only executed draws are recorded.
 *                                      FAIL=only records only skipped draws.
 * A pass is written only if one of its draws was selected (its cap_att / pre / post images are then included); skipped-by-filter / by-cap work is counted in
 * diag2.exec.pipe.cap_skipped_filter / cap_skipped_cap / cap_failed. Identical blobs are written once (content hash).
 * Window diagnostics: index.txt `cap_window_cfg` (limits, after cap_header) and `cap_window` (cumulative, last line wins; start/end draw/pass/exec, bytes, stop_reason draw_cap|total_cap|exec_cap|range_end|still_running, dropped_blobs); loaders ignore them (lines_unknown). Same data in LAGFX_LOG g7-capture-window.
 * Everything lands in LAGFX_ARM64_DUMP_DIR next to the existing dump (index.txt is appended to; the existing `draw` / `obj` / `fn` / `pso` lines are untouched).
 * Counters: diag2.exec.pipe.cap_* (draws, passes, snapshots, bytes, truncated, skipped by cap / failed).
 *
 * ASYNC WRITING (LAGFX_CAPTURE_ASYNC=1, default 0 = the writing happens in the exec finish hook under the exec lock, as before):
 *   When an exec's fence signalled, the hook only (1) checks admission against a bounded queue, (2) copies everything the writer needs into memory the capture owns (snapshot bytes,
 *   the used fields of the attachment / texture objects, SPIR-V), drops every pointer to executor objects, dups the dump directory / index file descriptors, and (3) queues the job.
 *   One worker thread then hashes, computes the focus statistics, writes blobs / PNGs and the index lines, strictly in exec order (so cap_* ids are the same as in the synchronous
 *   writer). Guest write-back, stamps and exec retirement do not wait for it.
 *     LAGFX_CAPTURE_ASYNC_MAX_MB     bytes of snapshot data queued or being written (default 64: one default-sized exec; a phone has little RAM). Above it the capture of THAT exec is dropped.
 *     LAGFX_CAPTURE_ASYNC_MAX_JOBS   queued jobs (default 8). Above it the capture of that exec is dropped.
 *   A dropped exec is counted (index.txt cap_window `execs_dropped=`, log g7-capture-window `dropped=`, hold line capq[drop_*]), never blocks the VM and never grows memory.
 *   A file write error only sets stop_reason=file_write_error and the counters, as in the synchronous writer. lagfx_a64_capture_flush() waits for the queue (bounded); it runs at process exit
 *   and from lagfx_a64_capture_reset(). Index lines of a run are in exec order; a drop leaves a gap in the cap_pass ids' exec numbers (cap_window execs_dropped says how many).
 *
 * ===== FORMAT =========================================================================================================================================
 * index.txt is line oriented text. A capture line starts with the token `cap_<kind>` followed by space separated `key=value` tokens (no spaces inside a value;
 * lists use ',' and ':'). Numbers are decimal unless the key says hex (hash, bits). Floats are printed with %.9g and are exact for float32. Unknown keys and
 * unknown `cap_*` kinds MUST be ignored by readers (additive evolution); incompatible changes bump `version`. Lines of other kinds (obj, fn, pso, draw, spv,
 * mapped) are not part of this format.
 * All blobs are raw little-endian bytes in files named in `cap_blob` lines. Identical content shares one file (name = cap_<fnv1a64 hex>.bin); a blob cut by a cap is
 * saved as a prefix (`trunc=1`, `bytes` < `full`). `blob=0` always means "no data" (not captured / cap reached / readback failed).
 *
 *   cap_header version=1 byte_order=le
 *       first capture line of each process run (a dir may hold several runs; ids restart at 1 after each header: a reader keeps only the LAST run or
 *       treats each header as a section).
 *   cap_blob id= file= bytes= full= trunc=0|1 hash=<hex>
 *       id>=1. `bytes` = size of the file, `full` = size the data had before the cap.
 *   cap_pass id= seq= exec= task= w= h= ncolor= depth=0|1 depth_ref= depth_vkfmt= stencil=0|1 depth_load= depth_clear= stencil_load= stencil_clear=
 *       One Render pass (tag 26 .. next tag 26 / end of exec). w,h = render area. Load actions: Metal MTLLoadAction (0 DontCare, 1 Load, 2 Clear). The executor ALWAYS
 *       stores (store action is not honoured). Depth / stencil CONTENTS are not captured (state only).
 *   cap_att pass= slot= ref= gen= vkfmt= mtlfmt= w= h= bpp= load= clear=r,g,b,a pre=<img id|0> post=<img id|0> post_png=<file|->
 *       Colour attachment `slot` (the fragment output location). pre = contents immediately BEFORE the pass (what a Load action / framebuffer fetch / blending sees; for
 *       load=2 (Clear) the pre image is still the old content, the clear value is `clear`), post = contents after the pass (raw, the attachment's own format: for
 *       RGhA surfaces / RGBA16Float this IS FP16 raw). Both are `cap_img` ids with layout=tight.
 *   cap_img id= task= ref= gen= vkfmt= mtlfmt= w= h= d= mips= layers= bpp= layout=tight|mirror row= tex_base= tex_stride= block_h= miptab=<off:row:w:h:d,...> blob= len= pass= use=pre|post|tex
 *       A texture snapshot. vkfmt = VkFormat number, mtlfmt = Metal pixel format number from the guest descriptor (0 unknown), gen = mirror object generation.
 *       row = row pitch in bytes of level 0 (tight: w*bpp). `seq` (cap_pass / cap_draw) = command order within the exec (1,2,3.. across passes and draws, so a replay can
 *       interleave them exactly as executed); n = process-wide draw number.
 *       layout=tight: level 0 / layer 0 only, rows packed (row pitch = w*bpp bytes, h rows; depth d=1). `len` = bytes of the blob.
 *       layout=mirror: ALL levels / layers exactly as stored in the host mirror's guest layout (= what the guest sees: pitch-linear per mip, NOT swizzled; Apple's texture
 *         layout table): the byte of (layer s, mip l, row y, texel x) is at tex_base + tex_stride*s + mip[l].off + y*mip[l].row + x*bpp (3D: + z*row*h). `miptab` lists
 *         mip[l] = off:row:w:h:d for l < mips (mips = number of levels; layers = array length, 1 for 3D). blob length = the mirror object's length (rounded to 16 KiB);
 *         when cut by the cap only a prefix is present (trunc in cap_blob): readers must treat missing bytes as zero. The content is read from the GPU image
 *         (not the stale CPU mirror), for the regions the executor itself would write back.
 *       pass = the pass the snapshot was taken for (an image used by several passes is snapshotted again per pass).
 *   cap_buf id= task= ref= gen= length= off= len= blob= pass=
 *       A buffer snapshot: the object has `length` bytes (rounded to 16 KiB as mirrored); the blob holds bytes [off, off+len) of it (off=0,len=length unless cut by the cap:
 *       then a window that starts at the lowest offset any draw of the pass binds, 16-byte aligned down).
 *   cap_samp id= ref= gen= min=<0 nearest,1 linear> mag= mip=<0 nearest,1 linear|none> mip_enabled=0|1 addr_u=<VkSamplerAddressMode> addr_v= addr_w= lod_min= lod_max= lod_bias=
 *            aniso= compare_enable= compare_op= border=<VkBorderColor> unnorm=0|1
 *       Sampler state as the executor built it (Vulkan values; this is the decoded descriptor; the raw guest descriptor is the `obj` line of the same ref in the dump). lod_min /
 *       lod_max are the effective clamps (including setFragmentSamplerState:lodMinClamp: variants).
 *   cap_draw n= seq= skip=<reason|-> pass= task= tag= prim=<0 point,1 line,2 line strip,3 triangle,4 triangle strip> indexed=0|1 count= instances= first_vertex= base_vertex= base_instance=
 *            index_start= index_type=<0 u16,1 u32> index_off= index_buf=<buf id|0> pipe_ref= pipe_gen= pipe_hash=<hex> vs_spv=<blob id|0> fs_spv=<blob id|0>
 *            vtx_buf_slot= vtx_buf=<buf id|0> vtx_off= vtx_stride= vtx_in=<loc:comp,...> vtx_attrs=<mtlvertexformat:offset,...>
 *            vp=<x,y,w,h,znear,zfar> sc=<x,y,w,h> cull=<0 none,1 front,2 back> winding=<0 cw,1 ccw> bias=<const,slope,clamp>
 *            blend_set= blend=<enable> blend_rgb=<src,dst,op> blend_a=<src,dst,op> write_mask= ncolor_fmts= color_fmts=<vkfmt,...>(by slot, 0 = unused) nbind=
 *            depth_test= depth_write= depth_cmp=<Metal MTLCompareFunction> stencil_test= sref=<front,back>
 *            blend_const=<r,g,b,a> stencil_f=<cmp,fail,depthfail,pass,rmask,wmask> stencil_b=<same>   (ADDED later, additive: absent in older captures -> readers keep them "unknown")
 *            vtx_step=<func>,<rate>   (ADDED later, additive: absent in older captures -> UNKNOWN. Stream 0's MTLVertexStepFunction (0 constant, 1 perVertex, 2 perInstance, 3 perPatch, 4 perPatchControlPoint; the numbering is
 *                INFER, no captured descriptor carries the tags) and step rate as the serialized descriptor holds them; 1,1 = the defaults. A replay of vtx_buf must read it per vertex (func 1), per instance with
 *                element = base_instance + instance / rate (func 2), or refuse.)
 *            vtx_nstream=<n> vtx_stream=<slot:stride:func:rate,...> vtx_attr_slot=<slot,...>   (ADDED later, additive, only for a layout with SEVERAL vertex buffers (n >= 2, at most 4): every stream, stream 0 first, and the Metal
 *                buffer slot of each vtx_attrs entry. Stream 0 is also vtx_buf_slot / vtx_buf / vtx_off / vtx_stride / vtx_step. The buffers of streams 1.. are cap_bind lines with kind=vertex (below). A reader that does not know these
 *                keys sees a single stream: it must not replay such a draw as recorded.)
 *       One executed draw (skipped draws only with LAGFX_ARM64_DUMP_DATA_FAIL, then skip=<reason>). Blend values are VULKAN enums (VkBlendFactor / VkBlendOp / VkColorComponentFlags) as decoded by the
 *       pipeline resolver (colour attachment 0; blend_set=0 means the executor's fixed premultiplied source-over). Depth state is the Metal encoder state (0 = default).
 *       vs_spv / fs_spv: the SPIR-V the executor built the pipeline from (bindings of set 0 as in cap_bind; fragment bindings are already offset by 16).
 *       Vertex data: Vulkan binding 0 = vtx_buf at vtx_off (vtx_stride per vertex, attributes vtx_in / vtx_attrs as in lagfx_pipeline_desc_t), same as the executor binds it.
 *       Index data: index_buf + index_off, `count` indices starting at index_start (after any indirect-argument decoding: the values here are the FINAL draw arguments).
 *       Attachments of the draw's pass: the `cap_att` lines with the same pass id.
 *   cap_bind draw= binding= kind=buffer|image|sampler|input|storage_image|vertex stage=vs|fs idx= writable=0|1 buf=<buf id> off= range= img=<img id> samp=<samp id>
 *       kind=vertex (ADDED later): NOT a descriptor. Vertex stream `binding` (>= 1) of a draw whose cap_draw has vtx_nstream >= 2: idx = the Metal buffer slot, buf / off / range = the bound buffer as for kind=buffer.
 *       One set-0 descriptor of the draw's pipeline (binding = Vulkan binding, idx = Metal table index of that stage, off = bound byte offset, range = descriptor range
 *       actually bound). Exactly one of buf / img / samp is present (input: the attachment index is idx, no data: the contents are cap_att pre + earlier draws of the pass).
 *       An unresolved binding has 0 (the executor skips such draws, so normally all are set).
 *
 *   cap_draw ... fs_run=<hex id>:<bytes>:<orig|rt|tbl:<name>|var> fs_run_spv=<blob id|0>   (ADDED later, additive: absent in older captures; "-" = the draw did not execute)
 *       The fragment module that was EXECUTED (not the original in fs_spv when the original pipeline could not be built): orig = fs_spv itself, rt = runtime-specialized (id = hash of its SPIR-V), tbl:<name> = pre-built table module,
 *       var = unnormalized-sampler / msfetch / swizzle variant (id 0, bytes 0: not retained). fs_run_spv = the executed SPIR-V as a blob, only with LAGFX_ARM64_DUMP_EXEC_SPV=1 or LAGFX_ARM64_DUMP_COMPUTE set, from its own
 *       budget LAGFX_ARM64_DUMP_EXEC_SPV_MAX (default 16 MiB; the render total cap never drops it); `cap_xspv enabled=1 bytes= max= dropped=` (last line wins) reports it.
 *   cap_ccfg / cap_cdisp / cap_cbuf / cap_ctex / cap_csnap / cap_csamp / cap_ccap_sum   (ADDED later, additive, header version stays 1): the compute dispatch capture (LAGFX_ARM64_DUMP_COMPUTE=vtmts|all|<substring>,
 *       needs LAGFX_ARM64_EXEC=1 LAGFX_ARM64_COMPUTE=1 LAGFX_ARM64_DUMP=1 and an open LAGFX_ARM64_DUMP_DIR; it does NOT need LAGFX_ARM64_DUMP_DATA). Own budget LAGFX_ARM64_DUMP_COMPUTE_MAX (default 128 MiB), own blob files
 *   ccap_<fnv1a64 of the stored bytes>.bin. Full description of every key: docs/vtmts-capture-extension.md. A reader that does not know these kinds must ignore them (lines_unknown).
 *
 * ===== SYNC ASSUMPTIONS (read before trusting the data) ================================================================================================
 *  1. One exec = one command buffer. Buffers / images are snapshotted with GPU copies recorded OUTSIDE the render pass: the attachments' `pre` copy right before
 *     vkCmdBeginRendering, the `post` copy after the pass has ended, every sampled / bound buffer or texture right after the pass has ended. The data is read on the host only
 *     after the exec's fence signalled (the capture finishes in the same place that does the guest write-backs; with a PENDING exec the files appear when it completes).
 *  2. A resource bound by a draw is therefore captured in the state it had at the END of its pass. This equals the state at draw time unless a draw of the same pass writes it
 *     (storage buffers / storage images: bind `writable=1`) -- then the replayed draw sees the pass-end value (an UNVERIFIED simplification). Sampling an attachment of the
 *     same pass is rejected by the executor, so textures are exact.
 *  3. Earlier execs' GPU results are included (the copies read the Vulkan objects, never the CPU mirror of a buffer/texture the GPU wrote). Type 11 (mapped) surfaces are read from
 *     their shared device image, not from guest pages.
 *  4. Not captured: depth / stencil contents, tile-shader state, storage-image / input-attachment bind data (kind recorded, no blob), indirect argument buffers (their decoded result is in cap_draw).
 */
#ifndef LAGFX_PROTOCOL_ARM64_CAPTURE_H
#define LAGFX_PROTOCOL_ARM64_CAPTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LAGFX_CAP_VERSION 1

/* ---------------------------------------------------------------- loader (no Vulkan needed: this part is in the library on every build) ---- */

typedef struct { uint32_t id; char file[96]; uint64_t bytes, full, hash; bool trunc; } lagfx_cap_blob_t;

typedef struct {
    uint32_t id, task, ref; uint64_t gen;
    uint32_t vkfmt, mtlfmt, w, h, d, mips, layers, bpp; uint64_t row;
    bool mirror;                                   /* layout=mirror (else tight) */
    uint64_t tex_base, tex_stride; uint32_t block_h;
    struct { uint64_t off, row; uint32_t w, h, d; } mip[16];
    uint32_t nmip_tab;                             /* entries of mip[] present in miptab */
    uint32_t blob; uint64_t len; uint32_t pass; char use[8];
} lagfx_cap_img_t;

typedef struct { uint32_t id, task, ref; uint64_t gen, length, off, len; uint32_t blob, pass; } lagfx_cap_buf_t;

typedef struct {
    uint32_t id, ref; uint64_t gen;
    uint32_t min_filter, mag_filter, mip_filter, mip_enabled, addr_u, addr_v, addr_w, aniso, compare_enable, compare_op, border, unnorm;
    float lod_min, lod_max, lod_bias;
} lagfx_cap_samp_t;

typedef struct {
    uint32_t pass, slot, ref; uint64_t gen;
    uint32_t vkfmt, mtlfmt, w, h, bpp, load; float clear[4];
    uint32_t pre, post; char post_png[96];
} lagfx_cap_att_t;

typedef struct {
    uint32_t id, seq, exec, task, w, h, ncolor;
    bool depth, stencil; uint32_t depth_ref, depth_vkfmt, depth_load, stencil_load; float depth_clear; uint32_t stencil_clear;
} lagfx_cap_pass_t;

typedef struct {
    uint32_t draw, binding; char kind[16]; char stage[4]; uint32_t idx, writable, buf, img, samp; uint64_t off, range;
} lagfx_cap_bind_t;

typedef struct {
    uint32_t n, seq, pass, task, tag, prim, indexed;
    uint64_t count, instances, first_vertex, base_instance; int64_t base_vertex;
    uint32_t index_start, index_type; uint64_t index_off; uint32_t index_buf;
    uint32_t pipe_ref; uint64_t pipe_gen, pipe_hash; uint32_t vs_spv, fs_spv;
    uint32_t vtx_buf_slot, vtx_buf; uint64_t vtx_off; uint32_t vtx_stride;
    uint32_t n_vtx_in, vtx_in_loc[8], vtx_in_comp[8], vtx_in_class[8]; uint64_t vtx_fmt_mask; uint32_t vtx_fmt_valid; uint32_t n_vtx_attr, vtx_attr_fmt[8], vtx_attr_off[8];
    float vp[6]; uint32_t sc[4];
    uint32_t cull, winding; float bias[3];
    uint32_t blend_set, blend, blend_rgb[3], blend_a[3], write_mask, ncolor_fmts, color_fmts[4];
    uint32_t depth_test, depth_write, depth_cmp, stencil_test, sref[2];
    bool has_blend_color; float blend_color[4];    /* blend_const= (absent in captures written before it existed: has_* false, the value is unknown) */
    bool has_stencil_ops; uint32_t stencil_f[6], stencil_b[6];   /* stencil_f= / stencil_b= {compare, fail op, depth-fail op, pass op, read mask, write mask}, Metal enums */
    /* vtx_step= / vtx_nstream= / vtx_stream= / vtx_attr_slot= (ADDED later, additive: absent in older captures -> has_vtx_step false = the step function / rate / stream count are UNKNOWN, not "perVertex"; readers must not assume the default) */
    bool has_vtx_step; uint32_t vtx_step_func, vtx_step_rate;   /* stream 0, MTLVertexStepFunction (0 constant, 1 perVertex, 2 perInstance, 3 perPatch, 4 perPatchControlPoint) / step rate, as the descriptor serialized them */
    uint32_t n_stream;                             /* vertex streams: 1 = the single stream vtx_buf_slot / vtx_buf / vtx_off / vtx_stride (+ vtx_step_*); >= 2 = vtx_stream[] (stream 0 first; streams 1.. have their buffer in a cap_bind kind=vertex line, binding = stream index, idx = slot) */
    struct { uint32_t slot, stride, step_func, step_rate; } stream[4];
    bool has_vtx_attr_slot; uint32_t vtx_attr_slot[8];   /* Metal buffer slot of each vtx_attrs entry (multi-stream captures only) */
    bool has_fs_run; uint64_t fs_run_id, fs_run_bytes; char fs_run_src[48]; uint32_t fs_run_spv;   /* fs_run=<hex id>:<bytes>:<orig|rt|tbl:name|var> fs_run_spv=<blob id|0> (ADDED later: absent in older captures -> has_fs_run false = which module ran is UNKNOWN; "-" = not executed) */
    char skip[24];                                 /* "" = executed */
    uint32_t nbind, first_bind;                    /* binds[first_bind .. first_bind + nbind) of lagfx_cap_t belong to this draw */
} lagfx_cap_draw_t;

/* ---- compute dispatch capture records (ADDED later, additive; a loader without them counts the lines in lines_unknown). Format: docs/vtmts-capture-extension.md ---- */
typedef struct {
    uint32_t id, exec, task, seq, pipe_ref, grid[3], tg[3], threads, nbuf, ntex, nsamp, dispatch_type;
    char status[12], reason[48], kernel[48], fn[64];    /* status ran | skipped; reason "ok" or the skip reason (skip_tex:<why>, skip_kernel_diag, ...) */
    uint64_t spv_hash, blob_hash, lib_hash;
} lagfx_cap_cdisp_t;
typedef struct {
    uint32_t disp, binding, idx, ref, writable; uint64_t gen, off, length, len, hash; char file[96], note[48];   /* len = stored bytes (<= the per-binding cap), hash = of the stored bytes, file "-" = not stored */
} lagfx_cap_cbuf_t;
typedef struct {
    uint32_t disp, binding, idx, ref, mapping, mtlfmt, vkfmt, w, h, bpp, desc_w, desc_h, writable, plane, surf_fourcc, surf_w, surf_h, surf_first, c_first; uint64_t gen, surf_row, surf_alloc, c_row;
    char role[12], note[48];    /* role sampled | stored | mview4 | unresolved */
} lagfx_cap_ctex_t;
typedef struct {
    uint32_t disp, binding, y0, rows, w, h, bpp, x0, cols; char when[8], scope[12], status[12], reason[48], file[96]; uint64_t bytes, full, hash;   /* scope full | rows | cols (margin mode: x0 / cols set, rows = h) | raw_y | raw_c | desc | none; status ok | skipped; hash / bytes of the STORED bytes */
} lagfx_cap_csnap_t;
typedef struct {
    uint32_t disp, binding, idx, table_ref, raw_len, nraw, decoded, min_f, mag_f, mip_f, addr_u, addr_v, addr_w, border, unnorm, aniso; char source[28]; uint8_t raw[32]; float lod_min, lod_max;   /* source table | constexpr | default_unset | default_unreadable | default_cache_full | default_state */
} lagfx_cap_csamp_t;

typedef struct lagfx_cap {
    char dir[512];
    uint32_t version;
    lagfx_cap_blob_t *blobs; size_t nblobs;
    lagfx_cap_pass_t *passes; size_t npasses;
    lagfx_cap_att_t *atts; size_t natts;
    lagfx_cap_img_t *imgs; size_t nimgs;
    lagfx_cap_buf_t *bufs; size_t nbufs;
    lagfx_cap_samp_t *samps; size_t nsamps;
    lagfx_cap_draw_t *draws; size_t ndraws;
    lagfx_cap_bind_t *binds; size_t nbinds;
    lagfx_cap_cdisp_t *cdisps; size_t ncdisps;     /* compute dispatch capture (LAGFX_ARM64_DUMP_COMPUTE); empty in older captures */
    lagfx_cap_cbuf_t *cbufs; size_t ncbufs;
    lagfx_cap_ctex_t *ctexs; size_t nctexs;
    lagfx_cap_csnap_t *csnaps; size_t ncsnaps;
    lagfx_cap_csamp_t *csamps; size_t ncsamps;
    struct { bool present; uint64_t seen, recorded, ran, skipped, snap_full, snap_rows, snap_skipped, bytes, max; char mode[32]; } ccap;   /* cap_ccfg (mode, max) + the last cap_ccap_sum line */
    uint64_t lines_unknown;                        /* cap_* lines of an unknown kind (ignored) */
    bool ended, end_complete; char end_reason[24]; /* cap_end line of the run: ended=false means the run was never closed (killed process / crash): treat the data as possibly incomplete */
} lagfx_cap_t;

/* Parses <dir>/index.txt. The LAST cap_header of the file starts the run that is loaded (earlier runs of the same directory are skipped). NULL + *err (static string)
 * if the directory / index cannot be read or there is no cap_header. Blobs are not read here. */
lagfx_cap_t *lagfx_cap_load(const char *dir, const char **err);
void lagfx_cap_free(lagfx_cap_t *c);
/* Lookups by id (ids are dense from 1 but do not rely on it); NULL when absent / 0. */
const lagfx_cap_blob_t *lagfx_cap_find_blob(const lagfx_cap_t *c, uint32_t id);
const lagfx_cap_img_t *lagfx_cap_find_img(const lagfx_cap_t *c, uint32_t id);
const lagfx_cap_buf_t *lagfx_cap_find_buf(const lagfx_cap_t *c, uint32_t id);
const lagfx_cap_samp_t *lagfx_cap_find_samp(const lagfx_cap_t *c, uint32_t id);
const lagfx_cap_pass_t *lagfx_cap_find_pass(const lagfx_cap_t *c, uint32_t id);
const lagfx_cap_cdisp_t *lagfx_cap_find_cdisp(const lagfx_cap_t *c, uint32_t id);   /* compute dispatch capture record by id */
/* Reads a compute capture blob file (ccap_<hash>.bin, name from a cap_cbuf / cap_csnap line) completely into a malloc'd buffer; *len = its size. NULL if "-" / unreadable / the name has a '/'. */
uint8_t *lagfx_cap_read_file(const lagfx_cap_t *c, const char *file, size_t *len);
/* Reads blob `id` completely into a malloc'd buffer (caller frees); *len = the file size (may be < the blob's `full`). NULL if blob 0 / unknown / unreadable. */
uint8_t *lagfx_cap_read_blob(const lagfx_cap_t *c, uint32_t id, size_t *len);

/* ---------------------------------------------------------------- writer side (used by arm64_exec_run.c) ---- */
#include "state.h"
/* LAGFX_ARM64_DUMP_FINAL=1 (default off): a display swap (op 0x08) named `mapping_id` was seen; writes the newest ring entry of that mapping (see docs/final-composite-buffer-dump-design.md). Vulkan builds only; a no-op
 * returning false when the switch is unset. NOTE: no production caller exists yet (lagfx_a64_display_count in arm64_resources.c would have to call it with the swap's mapping id). */
bool lagfx_a64_cap_final_swap(lagfx_protocol_t *p, uint64_t mapping_id);
bool lagfx_a64_capture_enabled(void);   /* LAGFX_ARM64_DUMP=1 && LAGFX_ARM64_DUMP_DATA=1, read at every call */
/* Always-on census line 'g7-exec-census: ...' (draw/pass totals vs captured, compute/blit/swap/PSO/shader/mapping counters): returns snprintf's length. */
int lagfx_a64_exec_census_line(lagfx_protocol_t *p, char *buf, size_t n);
/* LAGFX_EXEC_TRACE=1|/path: one metadata line per event, bounded at 8 MiB; no-op when unset. */
void lagfx_a64_exec_trace(const char *kind, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
uint64_t lagfx_a64_exec_trace_dropped(void);
void lagfx_a64_capture_reset(void);     /* tests / a new run: flushes the async queue first, then forgets the counters and the header marker */
/* Waits until every queued capture job is written (timeout_ms bounded; 0 = do not wait) and merges the worker's counters into p. true = queue empty. Safe at any time; a no-op when async is off. */
bool lagfx_a64_capture_flush(lagfx_protocol_t *p, uint32_t timeout_ms);   /* p: where the worker's counters are merged (may be NULL) */
void lagfx_a64_capture_test_pause_worker(int on);     /* tests: 1 = the worker waits before starting a job (a queue that cannot drain) */
void lagfx_a64_capture_test_poison_source(int on);    /* tests: 1 = after the hand-off copy the original staging bytes are overwritten with 0xDD */
uint64_t lagfx_a64_capture_collisions(void);        /* blob / PNG content keys that matched another file with DIFFERENT bytes (each got its own cap_<key>_<n> file instead of being merged) */
void lagfx_a64_capture_test_force_hash(uint64_t v);   /* tests: nonzero = every blob key is v (forces collisions); 0 = the real key */
uint32_t lagfx_a64_capture_test_put_blob(const void *data, uint64_t bytes, uint64_t full);   /* tests: the blob writer on its own (needs the dump dir env of a capture run) */
void lagfx_a64_capture_test_fail_writes(int n);   /* tests: the next n blob / png file writes fail with ENOSPC (a failing disk) */
/* End of a VM run (lagfx_device_free): flushes the async queue with a bounded wait (LAGFX_CAPTURE_ASYNC_FLUSH_MS), discards and counts what is left, merges the counters into p, appends
 * `cap_end reason=<stop|device_lost|...> complete=<0|1> ...` to the index (complete=1 only if nothing was dropped, discarded, failed or lost) and arms a fresh run: the next VM in this process
 * gets its own cap_header and ids from 1, and no job of this run can still write. A run whose process dies without calling this has no cap_end line. No-op when no capture ran. */
void lagfx_a64_capture_end_run(lagfx_protocol_t *p, const char *reason);
bool lagfx_a64_capture_async_enabled(void);   /* LAGFX_CAPTURE_ASYNC == "1", read at every call */


/* ---------------------------------------------------------------- bounded single-worker FIFO (no Vulkan; used by the async writer, unit-tested on its own) ---- */
typedef struct lagfx_cq lagfx_cq_t;
/* Runs on the worker thread, once per job, in submission order. discard=true: the queue is being torn down after its timeout; free the job without writing. */
typedef void (*lagfx_cq_fn)(void *job, void *ctx, bool discard);
typedef enum { LAGFX_CQ_OK = 0, LAGFX_CQ_E_BYTES, LAGFX_CQ_E_JOBS, LAGFX_CQ_E_STOPPED, LAGFX_CQ_E_EXEC } lagfx_cq_rc_t;   /* E_EXEC: one reservation larger than the per-job cap */
typedef struct { uint64_t prio_admitted, prio_refused, submitted, done, drop_bytes, drop_jobs, drop_stopped, drop_exec, discarded, bytes_now, jobs_now, bytes_max, jobs_max; } lagfx_cq_stats_t;   /* bytes_now / bytes_max count queued AND running jobs */
/* max_bytes / max_jobs are hard limits (0 admits nothing: usable by tests). NULL if the thread cannot start. */
lagfx_cq_t *lagfx_cq_new(uint64_t max_bytes, uint32_t max_jobs, lagfx_cq_fn run, void *ctx);
void lagfx_cq_set_max_job_bytes(lagfx_cq_t *q, uint64_t max_job_bytes);   /* per-reservation cap (0 = none); a larger reservation is refused with E_EXEC and counted in drop_exec */
/* Admission: reserves `bytes` and one job slot, or returns the reason it cannot (nothing reserved, counted as a drop). Then build the job and push it, or cancel. Never blocks. */
lagfx_cq_rc_t lagfx_cq_reserve(lagfx_cq_t *q, uint64_t bytes);
/* Priority reserve: a SECOND, bounded allowance ABOVE max_bytes / max_jobs that only lagfx_cq_reserve_prio may use (ordinary reservations never reach it). Default 0 = none. Never blocks. */
void lagfx_cq_set_priority_reserve(lagfx_cq_t *q, uint64_t extra_bytes, uint32_t extra_jobs);
lagfx_cq_rc_t lagfx_cq_reserve_prio(lagfx_cq_t *q, uint64_t bytes);   /* ordinary limits + the reserve; counted in prio_admitted / (refused) drop_* + prio_refused */
void lagfx_cq_push(lagfx_cq_t *q, void *job, uint64_t bytes);     /* consumes a reservation of the same `bytes` */
void lagfx_cq_cancel(lagfx_cq_t *q, uint64_t bytes);               /* gives a reservation back (not counted as a drop) */
bool lagfx_cq_flush(lagfx_cq_t *q, uint32_t timeout_ms);           /* true = nothing queued or running */
/* Stops accepting, waits up to timeout_ms for the queue to drain, discards what is left (run(..., discard=true)), joins the worker, frees q. Returns the number discarded. */
uint64_t lagfx_cq_free(lagfx_cq_t *q, uint32_t timeout_ms);
void lagfx_cq_stats(lagfx_cq_t *q, lagfx_cq_stats_t *o);

#endif

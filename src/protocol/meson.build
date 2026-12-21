# src/protocol/meson.build — Protocol state machine sources
#
# Copyright © 2026 Matthew Jackson
# SPDX-License-Identifier: MIT

lagfx_sources += files(
  'state.h',
  'lifecycle.c',    # new/free/reset
  'stamp.c',        # advance_stamp_cell, complete_stamp_slot
  'resource_registry.c',  # resource mapping table (CmdMapMemory2, etc.)
  'ops_misc.c',     # NOP, Debug, GetDeviceInfo handlers
  'gpu_profile.c',  # experimental ARM64 device-info feature profile (LAGFX_ARM64_GPU_PROFILE)
  # ops_display.c removed: uses old protocol state layout (lagfx_display_entry_t renamed to lagfx_display_mode_t)
  # Legacy handlers moved to src/handlers/display/display.c for vchan opcodes (0x01-0x07)
  'arm64_completion.c',  # ARM64 deferred stamp completion queue (LAGFX_ARM64_EXEC=1)
  'wb_audit.c',           # write-back audit: per-resource / per-cause counters (LAGFX_WB_AUDIT)
  'arm64_hold.c',         # time spent inside the library per call site (hold ledger; measurement only)
  'arm64_resources.c',    # ARM64 exec: guest-memory-backed buffer/texture mirror + blit executor
  'arm64_blit_glue.c',    # ARM64 blit commands 300-303/306/319 -> generic recorders (translate/blit_ops.c) + LAGFX_SYNC_PLANNER switch
  'arm64_exec_decode.c',  # ARM64 0x43/0x45 decode (+ optional execution)
  'state_ids.c',          # registry of the gpuResourceID handles of tags 466..468
  'arm64_objects.c',      # ARM64 per-task (task, ref) object table
  'arm64_pipeline.c',     # ARM64 pipeline-state resolver (serialized pipeline -> SPIR-V, layouts)
  'compute_exec.c',       # common Vulkan compute execution base (pipeline, descriptors, dispatch, barriers), independent of the guest record format
  'seg_census.c',         # census of compute / information segments the ARM64 executor does not run (record framing, stop reasons, bounded dumps)
  'arm64_ccap.c',         # compute dispatch capture (LAGFX_ARM64_DUMP_COMPUTE, diagnostic, default off) + the LAGFX_ARM64_COMPUTE_SKIP_KERNEL name match
  'arm64_compute.c',      # ARM64 compute segments (type 1): record decoder (ASSUMED layouts marked), encoder state, dispatch through compute_exec (LAGFX_ARM64_COMPUTE=1)
  'arm64_tile.c',         # ARM64 tile shaders: tag 0x33 tile pipelines, tile binds, compute dispatch between two halves of a render pass
  'arm64_msaa.c',         # ARM64 multisample path: texture gate, attachment resolve, deferred store actions (src/vulkan/msaa.c does the Vulkan part)
  'arm64_depth_stencil.c', # ARM64 depth/stencil state object (tag 4) decoder
  'arm64_capture_load.c', # ARM64 render replay capture: loader (no Vulkan)
  'arm64_nanattr.c',      # LAGFX_ARM64_NAN_ATTR=1: first NaN / Inf attribution per float colour target (default off)
  'arm64_capture.c',      # ARM64 render replay capture: writer (LAGFX_ARM64_DUMP_DATA=1)
  'arm64_dump.c',         # ARM64 bounded capture of real pipeline/library/binding data (LAGFX_ARM64_DUMP=1)
  'arm64_sampler.c',      # ARM64 serialized sampler (tag 3) -> VkSamplerCreateInfo
  'heap_tex_size.c',      # heap texture size / alignment for information tags 451 / 469 (device memory requirements, formula fallback)
  'arm64_draw_decode.c',  # ARM64 render draw record decoder (tags 0-11, 0x10, 0x11)
  'arm64_exec_run.c',     # ARM64 Render segment execution on Vulkan (LAGFX_ARM64_EXEC=1)
  'draw_diag.c',
  'spec_fs.c',        # pre-built AIR-specialized A2Xghfc fragment modules (fallback when the original pipeline cannot be built)
  'spec_fs_data.c',
  'spec_rt.c',        # process-wide bounded LRU cache of runtime-specialized fragment modules
  'cfg_capture.c',    # bounded per-draw diagnostics (G7_DRAW_DIAG)
  'diag.c',         # command diagnostics (logging + counters only)
  'gapwatch.c',     # gap watch (default OFF, LAGFX_GAPWATCH=1): observation-only host-state sampler while the guest is silent + before/after of a task re-definition
  'drop_task_operand.c',  # compute 0x20 operand interpretation switch (LAGFX_DROP_TASK_OPERAND, default slot>>1)
  'redef_obs.c',    # post-REDEFINE observation: bounded full command record + last-64 ring + per-task object census (lines only)
  'gap_diag.c',     # idle-gap diagnostics (default on): gap detector, op 0x0009 line, first swaps / pass / draw after a gap
  'gamma_diag.c',   # gamma descriptor diagnostics (read-only): arm64 16 KiB reads, split counters, address-space probes
  'xlate_guard.c',  # arm64 mode: legacy 4 KiB translator guard + counted rejection of ops without an arm64 executor (g7-gpu-xlate)
  'display_diag.c', # display-path diagnostics: swap format, gamma capture (read-only), cursor/vbl counters
  'test_api.c',     # Test API exports: dispatch_one, mmio_read/write
   'object_resolver.c',  # Phase B object ID resolver for metallib lookup
)

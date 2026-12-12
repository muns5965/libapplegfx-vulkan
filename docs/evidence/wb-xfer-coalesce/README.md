# Write-back page-chunk coalescing: archived experiment (not applied, not built)

Files: `xfer-coalesce.patch` (change to `lagfx_guest_surface_xfer_rows` in `src/vulkan/surface_writeback.c` plus a meson entry) and `wb-xfer-coalesce-unit.c` (equivalence test and `--bench`). Neither is wired into any build or default test.

What it does: `lagfx_guest_surface_xfer_rows` makes one shell `read_memory` / `write_memory` call per 16 KiB page chunk (about 2026 calls for a 1080p RGhA surface). The patch merges chunks that are contiguous in both guest-physical space and the buffer into one call per run; if a merged call fails it replays that run chunk by chunk with the old accounting.

Result (host, CPU only, shell = memcpy into malloc'd "guest RAM", 1080p RGhA, best of 15, shared 2-vCPU machine):

| layout | old | new |
|---|---|---|
| contiguous | 2026 calls, ~1.2 ms | 5 calls, ~1.2 ms |
| shuffled runs | 2026 calls, ~1.2 ms | 394 calls, ~1.2 ms |

Equivalence: 3000 random layouts against a verbatim copy of the old loop (page order, padded rows, first_offset, row ranges, missing pages, a shell that refuses region-crossing spans or bad ranges, both directions): guest RAM, buffer, stats and status identical, 0 mismatches; `surface-4k-unit` passed with the patch.

Why it was not applied: the copy is memory-bandwidth bound here, so fewer calls gave no time gain. On a device the per-call cost of the shell callback (guest-physical translation, locking) is not measured and could differ. Revive only if device data show that per-call cost matters; the patch is safe to apply then (re-run the equivalence test first).

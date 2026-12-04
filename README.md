# libapplegfx-vulkan — Android / ARM64

[English](README.md) · [한국어](README.ko.md) · [Original upstream README](docs/archive/README-upstream.md) · [Upstream repository](https://github.com/MattJackson/libapplegfx-vulkan) · [Previous fork README](docs/archive/README-before-2026-12-04.md)

**Status: 2026-12-04 (experimental development branch).**

Research fork of Matthew Jackson's PVG/Metal-to-Vulkan library, extending ARM64 VMAPPLE and Android execution. AIR translation and the existing Vulkan engine derive from upstream.

## Contents

- [Current status](#current-status)
- [Architecture and source provenance](#architecture-and-source-provenance)
- [GPU status and remaining work](#gpu-status-and-remaining-work)
- [Testing and downloads](#testing-and-downloads)
- [Documentation and licensing](#documentation-and-licensing)

## Current status

| Area | Status | Evidence / limitations |
| --- | --- | --- |
| IPSW restore, iBoot, kernel | Device success reported | Restored clone-004 and clone-005 runs on S26 Ultra |
| Recovery main screen | Device observed | Dec 4 19:41 run and screenshot |
| Normal macOS desktop | Not established | Clone-005 enters BaseSystem after R3 NVRAM changes; test normal boot with a fresh COW |
| ARM64 PVG / Vulkan | Live guest rendering observed | 1920×1080 Recovery; full pixel accuracy and Metal API compatibility unverified |
| COW clones | Device observed | Read-only base 004, separate AUX/overlay for 005 |
| Relative mouse | Works with accuracy defect | Cursor feedback stuck at 0,0; estimated arrival |
| Absolute USB tablet | Implemented; host tests reported | Latest routing and readiness changes not device-tested |
| Audio and networking | Unverified | Disabled in the cited run |

Code presence, host tests, CI success, device execution and visual correctness are distinct evidence levels. Untested does not mean failed or unimplemented.

## Architecture and source provenance

`macOS guest → Henge ARM64/JIT/MMU + VMAPPLE → PVG bridge → libapplegfx-vulkan → Vulkan driver → Android display`

| Component | Origin / relationship | Path |
| --- | --- | --- |
| ARM64 CPU/JIT/MMU, VMAPPLE | Henge upstream-based, shared modifications/extensions | Henge `host/vm.c`, `devices/vmapple.c` |
| Apple Metal path | Henge upstream platform path | Henge `devices/pvg_metal.m` |
| Android runner/UI | Android-specific port and extensions | Henge `android/`, `host/ui_runner_vm_clone.c` |
| Input/USB | Shared device extensions, Android UI integration | Henge `devices/xhci.c`, `host/input_inject.c`, `host/touch_input.c` |
| PVG bridge | Henge integration of external graphics library | Henge `devices/pvg_lagfx.c` |
| AIR→SPIR-V, Vulkan rendering | MattJackson/libapplegfx-vulkan upstream technology, extended | lagfx `src/` |
| ARM64 PVG execution, Info, PFN | lagfx fork extensions | lagfx `src/protocol/`, `src/handlers/compute/` |
| Qualcomm Vulkan | Device system driver | External runtime |
| Mesa Turnip / libadrenotools | Optional driver and loader integration | Henge `host/vk_turnip.c`, `tools/lagfx-clone-build.sh` |

[Henge](https://github.com/muns5965/Henge/tree/1d2262d) · [Graphics library](https://github.com/muns5965/libapplegfx-vulkan/tree/b081343)

SnapMetal, SnapAdreno, air2ir3 and HyperWin are research references, not established code dependencies. This is an initial component-level provenance inventory; a complete file/function-level upstream comparison remains outstanding.

## GPU status and remaining work

Prior log analysis for the Dec 4 19:41 S26 Ultra run (Henge `7ec11ff`, lagfx `b081343`, Qualcomm, `no_tile_imageblock`): 16,354 draws, 16,226 processed, 128 skipped (99.22% draw processing rate); zero GPU submission failures. This measures one run, not total feature coverage or pixel correctness. Matched-condition baseline comparison remains pending.

| Class | Area | Decision |
| --- | --- | --- |
| P0 Required fix | Uber shader b3ff20df/a08c83bf, Vulkan -13 | BGRA8/RGBA16Float pipeline failures and skipped draws; reproduce and fix |
| P1 Correctness | Blend, framebuffer fetch, gamma, 422f, etc. | Establish visual impact before deciding fixes |
| P2 Fallback verification | Tile/Imageblock, blit 314–317 | Verify alternative semantics and synchronization |
| P3 Performance | JIT flush, swap, pipeline cache/async, readback | Optimize without losing correctness |
| P4 Intentional no-op | blit 308–311, 322–323 | Hints or unnecessary in current mirroring model; revisit if conditions change |
| PX Unknown semantics | Partial tags and other unknown commands | Determine meaning and impact before classification |

This is preliminary triage. Partial tags, skipped draws and pipeline errors may represent the same root cause; deduplicate them. Total unique remaining features are not established. Acknowledging a stamp or avoiding an error does not prove implementation.

## Testing and downloads

- Latest checked APK: Henge [1d2262d](https://github.com/muns5965/Henge/commit/1d2262d), lagfx [b081343](https://github.com/muns5965/libapplegfx-vulkan/commit/b081343).
- [CI run](https://github.com/muns5965/Henge/actions/runs/47328799215) · [APK artifact](https://github.com/muns5965/Henge/actions/runs/47328799215/artifacts/15838347318). APK and Turnip jobs succeeded; latest input changes not device-tested. Artifacts may expire.
- S26 Ultra (Android 17 / Adreno 840): Recovery and live GPU rendering observed. Tab S8 and Y700 same-build/same-feature verification remains pending.
- Input test: clone-005, USB mode A, USB tablet ON; check actual pointer and click position.
- Normal boot: fresh COW based on 004; preserve existing 004/005. Compare GPU profiles with matched initial state and settings.

## Documentation and licensing

- [GPU coverage census](https://github.com/muns5965/libapplegfx-vulkan/blob/b081343/docs/g7-gpu-coverage-census.md)
- [Blit and synchronization](https://github.com/muns5965/libapplegfx-vulkan/blob/b081343/docs/blit-coverage.md)
- [Henge development ledger](https://github.com/muns5965/Henge/blob/1d2262d/docs/research/followup-ledger.md)
- [Earlier GPU compatibility matrix](https://github.com/muns5965/libapplegfx-vulkan/blob/b081343/docs/metal-vulkan-compatibility.md) — includes historical evidence, not a current exhaustive audit.
- [Original upstream README](docs/archive/README-upstream.md) · [Previous fork README](docs/archive/README-before-2026-12-04.md)
- [LICENSE](LICENSE). Upstream Matthew Jackson and contributors: MIT. External components retain their respective licenses. Apple macOS and ROM are separately owned by Apple.

Update both language versions and evidence when development status changes; preserve historical documents.

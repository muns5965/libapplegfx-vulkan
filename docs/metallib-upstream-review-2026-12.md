# Upstream metallib.c and Metal-side tags 165/166/205/217/218: review 2026-12

Read: upstream `devices/metallib.c` (574 lines, Henge main 7b557301) and `devices/metallib.h`, the fork's `devices/metallib.c` (101 lines), lagfx `src/air2spirv/metallib_extract.c`, the `bitcode_retarget.c` triple scan, and `devices/pvg_metal.m` (upstream) `render`/`compute` command switches. No code was run; no ARM64 or Metal host is available.

## 1. What upstream's extra ~470 lines are

`metallib.c` is a host-side workaround for Apple's Metal on iPadOS/iOS 17: it relabels a macOS-15 metallib in place as an iOS 17 library, because that Metal refuses "This library format is not supported on this platform". The fork already carries stage 1 (header, VERS tags) and a short stage 2 (target triple text and the per-function SHA-256). Upstream's later part (after the fork's 101 lines) is:

| Block (upstream lines) | What it does | Android / lagfx verdict |
|---|---|---|
| `triple_for`, `relabel_plain_triples` | rewrites any `air64[_vNN]-apple-<os><ver>` of the same length, also for targets other than iOS 17 | not needed: lagfx never hands the library to Apple's compiler |
| LLVM bitstream reader (`Bits`, `Abbrev`, `Record`, `read_record`, `walk`) | reads the module block, type/constant/metadata blocks | not needed: lagfx has its own AIR reader (`src/air2spv`) |
| `retarget_node`, `point_at`, `relabel_bitcode` | rewrites `!air.version` and `!air.language_version` operands in place so the module says AIR 2.6 / Metal 3.1 | not needed: the translator reads these nodes, it does not enforce them (no AIR-version check found in `src/air2spv`) |
| `hv_metallib_relabel_for` (+ `HvMetallibTarget`) | generic-target entry, used by Henge's own tests on newer macOS | not needed |

Verdict: nothing in the extra lines is needed for the Android path. They belong to the Apple-Metal host and should not be ported.

## 2. Header and function-table layout (older macOS)

Upstream's header comment gives the container layout: platform u16 at +4, file version major/minor at +6/+8, function list offset +24, bitcode section +72/+80, per-function tags NAME/TYPE/HASH/MDSZ/OFFT/VERS/ENDT. `lagfx_metallib_extract_functions` reads exactly the fields that are the same in every 2.x file (function table at 0x18, bitcode base at 0x48, `u32` entry size counted from itself, `u16` tag lengths, `OFFT[2]` relative to the base) and does not read or check the platform, version or OS fields. So the platform bit (macOS vs iOS), file version 2.7/2.8 and AIR 2.6/2.7 differences are all accepted. Unknown tags are skipped.

Not verified: the only real corpus is `tests/fixtures/default.metallib` (MTLB v1.2.9, 5 functions) plus module extracts from three device runs and a third-party repository; none is documented as built by the macOS 13 or 14 toolchain. The parser is tolerant by construction, but there is no old-macOS metallib fixture. A fixture from a macOS 13/14 guest (a `LAGFX_AIR_CAPTURE_DIR` dump) is needed to turn "tolerant by construction" into "tested".

Minor inconsistency, no behavioural effect: `metallib_extract.h` still says the stage enum is 1/2/3 ("values match the worthdoingbadly documentation") while the implementation maps TYPE 0/1/2 (vertex/fragment/kernel) as observed in the real file.

## 3. Tags 165/166/205/217/218 in the original Metal-side code

- **165** (`pvg_metal.m` case 165): `{index u32, count u32}` then `count` x `{ref u32, offset u64, stride u64}` (20 bytes packed), count <= 31, then `setVertexBuffers:offsets:attributeStrides:withRange:`. **166**: `{index u32, offset u64 at +4, stride u64 at +12}` then `setVertexBufferOffset:attributeStride:atIndex:`. Meaning is defined in the original, and lagfx's decode (`arm64_exec_run.c` case 165/166) matches it field for field, including the size checks. Metal accepts a per-binding stride only for a pipeline whose vertex-buffer layout is declared dynamic. lagfx's `lagfx_parse_pso_vertex_stride` accepts only token values 8..256 (multiple of 4), so a dynamic-layout marker would yield 0 (unknown) and the draw would use the guessed stride. What the guest writes for a dynamic layout in the descriptor token stream has not been captured, so a change here cannot be tested against real data.
- **205, 217, 218**: no `case` in the original `compute:` switch. They fall into `default:` and are reported as "compute command N skipped" (only 216 imageblock size, 209, 211-215, 219 and the dispatch/state tags have cases; 210 is also absent). The original does not implement them either, so the original gives no semantics to port; lagfx skipping them (with the taint kept) matches the original's behaviour.
- **209** is `setStageInRegion` with a 48-byte `MTLRegion` in the original; lagfx decodes it and skips the dispatch for stage-in kernels, as documented.

## 4. Decision

No code change. No defect with a clear fix and a host test was found. Open items that need data, not code: a macOS 13/14 metallib capture; a guest that actually sends 165/166 (requires lagfx to advertise dynamic attribute stride, which changes guest behaviour) with the PSO descriptor bytes of a dynamic-layout pipeline.

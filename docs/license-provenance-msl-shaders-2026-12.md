# License provenance: AGPL-headed stock shaders in a repo licensed MIT (2026-12-13)

Not legal advice. Fact-finding only; no header, license or product file was changed, and no recommendation to change one is made here.

Labels: [git] = from git history/blame in this clone; [gh api] = GitHub API; [file] = read in a working-tree file; [not established] = could not be determined from available evidence.
Repo state read: `merge-cursor` b3815ea (HEAD when the worktree was cut). Remotes: `origin` = muns5965/libapplegfx-vulkan, `mj` = MattJackson/libapplegfx-vulkan [git remote -v].

## 1. Fork relationship and the parent

- muns5965/libapplegfx-vulkan is a fork; `parent` and `source` are both MattJackson/libapplegfx-vulkan; GitHub detects license MIT; default branch `main`; created 2026-11-22 [gh api repos/muns5965/libapplegfx-vulkan].
- Direct `gh api` calls on the parent (repo, license) returned HTTP 403 "access not enabled for this session" [gh api]. The parent's LICENSE and file headers were therefore read from the local remote-tracking ref `mj/main` (tip 7574eac, 2026-09-06), which is a fetched copy of the parent as of the last fetch, not a live read [git]. Its current default branch was not re-checked [not established].
- `mj/main`:LICENSE is MIT, "Copyright (c) 2026 Matthew Jackson" [git]. `mj/main` shaders `src/shaders/{msl,glsl}/*` carry the same `Copyright (c) 2026 Matthew Jackson` + `SPDX-License-Identifier: AGPL-3.0-or-later` lines as this repo (checked msl/clear.metal, msl/cursor.metal, glsl/clear.vert; `git grep AGPL mj/main` lists the glsl set and the upstream-pr set) [git]. So the mismatch is inherited from the parent, not introduced by the muns5965 fork.
- `mj/main` README says: "The whole tree ... is MIT-licensed ... (Relicensed from AGPL-3.0 to MIT on 2026-07-19 by the sole copyright holder.)" [git mj/main:README.md]. In this repo's README the license line is "Upstream Matthew Jackson and contributors: MIT" [file README.md:82].

## 2. Table: every file whose header license differs from the repo license (MIT)

Method: `grep -rIn SPDX-License-Identifier` over the tree (binary files excluded). Counts of identifiers: MIT 687 lines (plus 8 in docstring/prose forms), AGPL-3.0-or-later 30 files + 1 doc line quoting it (docs/metal-reference-differential-plan-2026-12.md) [file]. No other license identifier occurs. 177 source-type files (.c/.h/.metal/.vert/.frag/.py/.sh/.build/.m/.mm) carry no SPDX line at all [file]. Every `Copyright` line in the tree reads "Matthew Jackson" (2026) except `upstream-pr/LICENSE` (FSF boilerplate of the AGPL text) and one doc table naming libadrenotools (Billy Laws, BSD-2-Clause, dependency note in docs/turnip-pipeline-repro-plan.md) [file].

All 30 AGPL-headed files have the header form:
`Copyright (c) 2026 Matthew Jackson` / `SPDX-License-Identifier: AGPL-3.0-or-later` at lines 5-6 [file].

| Group | Files (count) | Header license | Copyright line |
|---|---|---|---|
| A. stock MSL | src/shaders/msl/{blit,clear,color_fill,composite_over,cursor}.metal (5) | AGPL-3.0-or-later | Copyright (c) 2026 Matthew Jackson |
| B. stock GLSL twins | src/shaders/glsl/{blit,clear,color_fill,composite_over,cursor}.{vert,frag} (10; cursor, composite_over, color_fill, blit, clear each with .vert and .frag) | AGPL-3.0-or-later | same |
| C. upstream-pr staged copy of A | upstream-pr/src/shaders/msl/* (5) | AGPL-3.0-or-later | same |
| D. upstream-pr staged copy of B | upstream-pr/src/shaders/glsl/* (10) | AGPL-3.0-or-later | same |
| E. upstream-pr license docs (not SPDX lines but non-MIT text) | upstream-pr/LICENSE (GNU AGPL v3 text), upstream-pr/README.md ("AGPL-3.0-or-later ... covers the whole tree"), upstream-pr/PR_DESCRIPTION.md ("AGPL-3.0-or-later") | AGPL-3.0 | FSF boilerplate / none |

Notes [file/git]:
- The upstream-pr/ source files outside shaders (e.g. upstream-pr/src/display.c) carry `MIT` SPDX lines after d7a0f9d; only the shader sources and the three upstream-pr documents stayed AGPL.
- No file is headed GPL/LGPL/BSD/Apache or another third-party license; no third-party author or copyright holder appears in any header [file].
- The Henge repo (separate, /home/claude/muns5965/henge) has its own LICENSE: GNU GPL v2 text (README says GPL-2.0-or-later) [file henge/LICENSE, README.md:81]. This is a third license in the overall picture and is relevant to section 6.

## 3. Provenance of group A/B/C/D (per [git])

First-introducing commit (`git log --follow --diff-filter=A`, identical for all 30 files and for the spv blobs) [git]:
- 3ada855, 2026-04-20 15:40:06 -0700, "Phase 3.C scaffold: 5-shader catalog + runtime lookup stub".
- Author = Committer = Matthew Jackson <matthew@pq.io> (the same identity as the repo's MIT-era commits; 986 commits under this name) [git].
- Message: "Five CALayer compositing primitives authored as MSL + GLSL pairs with embedded SPIR-V blobs ... per paravirt-re/shader-catalog-plan.md and paravirt-re/phase-3-metal-vulkan-plan.md". Words "import", "copied", "from <url>", "ported" do not occur; it says "authored" [git]. The two planning documents are cited by name and are not in this tree (`paravirt-re/` absent) [not established what they contain].
- The upstream-pr copies were added in the same commit 3ada855 (not later copied from an external source) [git]; spv-apple blobs came with 23babcc (2026-04-20, same author).
- 7706064, 2026-04-20, Matthew Jackson, "shaders: real MSL + GLSL sources for the 5 stock shaders (Phase 3.C)": replaces placeholder bodies, adds binding-layout comments, makes composite_over a real Porter-Duff OVER [git]. No import wording.
- Later edit: feac1af, 2026-11-28, author/committer "Claude" <noreply@anthropic.com>, "cursor: draw the glyph upright ..." touching only src/shaders/glsl/cursor.vert (8 lines) and its spv, plus a test; trailer `Claude-Session: .../session_01CQP5aGEjP47uHnTZrbaRV6`. The file's header was left as AGPL [git]. No other commit touched the MSL files after 7706064 [git log of src/shaders/msl].
- `git blame` summary: all 5 MSL files and 14 of 15 GLSL files are 100% Matthew Jackson (commits 3ada855/7706064); glsl/cursor.vert has 4 lines by Claude (feac1af) [git]. The Henge-side files differ only by file name (`.metal.txt`).
- Initial repo commit 75c479a (2026-04-19, Matthew Jackson) is "repo skeleton, AGPL-3.0"; so the shaders were written one day later, while the whole repo was AGPL, and their header matched the repo license at that date [git].

Relicense: d7a0f9d, 2026-07-19 08:04 -0700, Matthew Jackson, "Relicense: AGPL-3.0-or-later -> MIT across the tree". Body: "LICENSE replaced with MIT (Copyright (c) 2026 Matthew Jackson, sole copyright holder). SPDX headers swapped in all 256 source files; meson.build + upstream-pr/meson.build license fields, README license section, CONTRIBUTING license note updated. CHANGELOG keeps the historical AGPL note." [git]
- The commit changed 272 files by extension: 169 .c, 87 .h, 6 build files, 4 .py, 2 .sh, 3 .md, 1 LICENSE. It changed zero .metal, .vert or .frag files (and not upstream-pr/LICENSE, README.md, PR_DESCRIPTION.md) [git]. It did change the sibling files in the same directories (src/shaders/catalog.{c,h}, compile_msl.sh, embed_spirv.py, generate_stub_spirv.py, and their upstream-pr twins) from AGPL to MIT [git].
- Of 44 tracked .metal/.vert/.frag/.comp files in the repo, the 30 that remain AGPL are exactly those under src/shaders/{msl,glsl} and upstream-pr/src/shaders/{msl,glsl}. The other .metal/.vert/.frag files (examples/, tests/fixtures/, tools/gpu-compat/) are MIT or have no SPDX line [git ls-files + file grep].

## 4. Do repo documents mention this provenance?

- LICENSE (MIT, Copyright 2026 Matthew Jackson): no mention of shaders or AGPL [file].
- README.md:82 / README.ko.md:82: "Upstream Matthew Jackson and contributors: MIT. External components retain their respective licenses." No AGPL, no shader mention [file].
- CONTRIBUTING.md:105-108: "MIT. See LICENSE. By contributing you agree your contribution is licensed under the same terms." No CLA, no DCO, no NOTICE file exists [file; `ls NOTICE*` empty].
- CONTRIBUTING.md:66-90 "Reverse-engineering conventions": clean-room rules (cite the artifact, not decompiler output). It addresses Apple binaries, not shaders or GPL/AGPL projects [file]. CLAUDE.md:3 calls the project a "Linux clean-room reimplementation" of Apple's ParavirtualizedGraphics.framework [file].
- CHANGELOG.md:93: "1.A.1: repo skeleton, AGPL-3.0 (relicensed MIT 2026-07-19)" [file].
- upstream-pr/README.md: states the stock shaders "are original MSL sources authored for the paravirt display-plane role - not extracted from Apple's metallib", and the AGPL-3.0-or-later license "covers the whole tree" of that staging snapshot; says the air2spirv subdir "may carve out to a permissively licensed standalone library in the future" [file]. This is the only in-repo statement about the shaders' origin; it says original, in-house, AGPL for that snapshot.
- CONTRIBUTING.md:101: upstream-pr/ is "a snapshot, not a divergent fork" kept "in sync with canonical src/" [file]. Since d7a0f9d, the upstream-pr snapshot's license documents (AGPL) and src/ (MIT) disagree except for source headers [file/git].
- docs/metal-reference-differential-plan-2026-12.md (in this repo): "Licence note: the five lagfx MSL files carry AGPL-3.0-or-later headers while the repo README says upstream MIT ... a pre-existing inconsistency, not touched here" [file]. Henge docs/research/followup-ledger.md:3690 records the same side finding: "RefTest copies them. Needs a decision before any release." [file henge]
- No document in the tree (`grep -ril "derived from\|ported from\|based on"` plus manual review of docs/ names) states that the shaders derive from any third-party project; there is no dependency or derived-from statement for them [file]; I did not exhaustively read all docs/*.md [not established beyond keyword search].
- Terms searched in README/CLAUDE/CONTRIBUTING for named GPL-family projects (Reims-vGPU, Hamachi, apple-silicon-anyos, iDroid, Asahi): none present [file]. No repo content of those projects was fetched or read.

## 5. Henge repo (/home/claude/muns5965/henge, branch `cw`)

- The five stock shaders exist as `ios/RefTest/App/Shaders/{blit,clear,color_fill,composite_over,cursor}.metal.txt`; each is byte-identical to the lagfx `src/shaders/msl/*.metal` (`cmp` identical) and therefore carries the same `Copyright (c) 2026 Matthew Jackson` / `AGPL-3.0-or-later` header, still naming the path `src/shaders/msl/<name>.metal` [file].
- Added in 8d28aa31, 2026-11-29, Claude, "iPad Reference Test stage 2: import Android GPU failure bundle ZIP ... Metal run of stock MSL catalog" (the word "import" there refers to the failure ZIP, not the shaders) [git]. Further references in ios/RefTest/App/StockRun.swift and docs/reftest-stage2.md [file].
- Five further shaders `s3_{blend,cover,fbf,fill,sample}.metal.txt` carry `// SPDX-License-Identifier: MIT` (added 7a46c278, 2026-12-13, Claude) [file/git].
- Henge's LICENSE is GPL v2; its README links a licensing note on another branch (`research/g7-unified/docs/licensing.md` of muns5965/Henge) that was not read [file; not established].

## 6. Possible readings, with evidence (no ranking, no recommendation)

R1. Header left in place by mistake during relicense (mechanical miss).
- For: shaders were authored 2026-04-20 when repo was AGPL, headed to match [git]. d7a0f9d describes "SPDX headers swapped in all 256 source files" and the tooling siblings in the same directory were swapped, but no .metal/.vert/.frag file in the whole tree was touched, which fits an extension-filtered substitution [git]. Parent README says "The whole tree ... is MIT-licensed" [git mj/main].
- Against/neutral: the count "256" does not equal the 272 changed files (which include 3 md, 6 build, 1 LICENSE: 169+87+4+2 = 262 source files) so the commit message's own count is not exactly reproducible [git]; the upstream-pr documents, which still say AGPL, were also not touched; intent for these specific files is not stated anywhere [not established].

R2. Content imported from an AGPL source.
- For: none found. 
- Against: first-add commit says "authored" and cites the author's own planning docs; upstream-pr/README.md says "original MSL sources authored for the paravirt display-plane role"; the copyright line names the same single person as the MIT code; same author identity and email as the MIT commits; shaders are small fixed-function-style compositing programs (blit, clear, fill, Porter-Duff over, cursor) [git/file]. The `paravirt-re/` documents named in the commit are not in the repo [not established]. I did not compare against any third-party code.

R3. Intentional dual-license or carve-out for shaders.
- For: upstream-pr/README.md describes a possible future carve-out for air2spirv only (the opposite direction: that part would become permissive) [file]; the AGPL text remains in upstream-pr/LICENSE [file].
- Against: no statement anywhere that shaders are AGPL on purpose or dual-licensed; README/LICENSE/CONTRIBUTING say MIT for upstream; parent README says whole tree MIT [file/git]. Two in-tree notes call it an "inconsistency" / "needs a decision" [file].

R4. Provenance unknown / needs owner statement.
- For: the only direct evidence of the intended license is the copyright holder's own statements, which conflict (MIT in LICENSE/README; AGPL in 30 headers and the upstream-pr documents). Git shows no third-party author, but git cannot show whether the author's planning docs or earlier private repos (e.g. `paravirt-re/`) contained earlier material [not established].

## 7. Facts still missing and who could confirm

1. Intent for the 30 AGPL headers (omission vs deliberate) and whether upstream-pr/ should be read as AGPL: Matthew Jackson (MattJackson), sole copyright holder per d7a0f9d and the parent README [git].
2. Whether any shader text came from outside his own work (e.g. content in `paravirt-re/shader-catalog-plan.md`, which is not in this tree) : Matthew Jackson [not established].
3. Whether the Claude-authored edit feac1af (4 lines of cursor.vert) and the 818 other Claude-authored commits are covered by the same grant: the owner of the muns5965 fork and the parent owner; no CLA/DCO exists in the repo [file].
4. The Henge side: whether Henge's GPL-2.0-or-later licensing note (not read) treats RefTest's byte copies of AGPL-headed files; owner of Henge (muns5965) [not established].
5. A live read of the parent's default branch headers and LICENSE (gh api to MattJackson/... was denied in this session; local `mj/main` is from 2026-09-06) [gh api / git].
6. Whether a license notice exists in other private repos of the owner (mos-qemu, which loads this library per CLAUDE.md) [not established].

## 8. Addendum (2026-12-13): does the Henge Android APK contain output of the AGPL-headed shader files?

Scope: build-file trace only. No CI artifact was downloaded (downloads are blocked in this sandbox; not worked around). Not legal advice; no recommendation.

### 8.1 What the workflow builds [file, henge `.github/workflows/android-g7lagfx.yml`]
- Pin: `LAGFX_SHA: f280fbcbb99f00315fa1a7ee7c75f6fedc6d8b25`, `LAGFX_REPO: https://github.com/muns5965/libapplegfx-vulkan` (lines 61-62); the step checks out and asserts `rev-parse HEAD` equals the pin. Artifact `henge-g7-lagfx-test-apk` (upload step, line 371). Runner `ubuntu-24.04`.
- Meson command (line 114): `meson setup ../build-lagfx --cross-file ../android-arm64.ini -Dtests=false -Dc_args=-DLAGFX_NO_PROCESS`, then `ninja`. The only project option passed is `tests=false`; `meson_options.txt` defines only `tests` and `fuzz`, so there is no shader/catalog option [file]. No `tools/*.sh` in Henge contains a lagfx `meson setup` call [file grep].
- The workflow finds `libapplegfx-vulkan.a` and passes it as `LAGFX_A` to `tools/lagfx-clone-build.sh`, which links it into the runner (`ui_runner_vm_clone`, copied to `libg7cloneboot*.so` in jniLibs) via `EXTRA_LIBS ... $A` [file]. The library is linked statically into the runner, not shipped as its own `.so`.

### 8.2 Is the shader catalog part of that library? [file, lagfx at f280fbc]
- `src/meson.build:22` does `subdir('shaders')` unconditionally; `src/shaders/meson.build` does `lagfx_sources += files('catalog.c')` and `lagfx_sources += [catalog_embedded]`; the top-level `both_libraries('applegfx-vulkan', lagfx_sources, ...)` builds from that list. Nothing excludes the shader subdir and `-Dtests=false` does not affect it.
- `catalog.c` has `#include "catalog_embedded.inc"` and a static `.rodata` table of 10 blobs named `{blit,clear,composite_over,cursor,color_fill}.{vert,frag}`. `lagfx_device_new` calls `lagfx_device_register_shader_catalog` (src/device.c:462-463), so the object is referenced and pulled from the archive at link time; runtime lookups are in `src/vulkan/pipeline.c` (clear ~389, cursor ~1054) and `src/vulkan/composite.c:19`.
- `git diff --stat f280fbc merge-cursor -- src/shaders src/meson.build meson.build` is empty, so the same holds for the current branch tip [git].

### 8.3 Which blobs get embedded [file]
- Embedded: the GLSL-derived `spv/<name>.<vert|frag>.spv` set. Per blob, `src/shaders/meson.build` does either (a) if `glslangValidator` is on PATH, `custom_target` running `glslangValidator -V` on `glsl/<name>.{vert,frag}` (the AGPL-headed GLSL twins) at build time, or (b) `configure_file(copy: true)` of the committed `src/shaders/spv/*.spv`. `embed_spirv.py` (MIT header) turns the chosen set into `catalog_embedded.inc`.
- Not embedded: the 10 `src/shaders/spv-apple/*.spv` (from the MSL via `compile_msl.sh`) are only copied into the build dir for `tests/apple-stock-shaders.c`; neither `catalog.c` nor `embed_spirv.py` references them, and tests are off in this build. The `.metal` files are not compiled in any CI path here (MSL to AIR needs macOS).
- Whether the `ubuntu-24.04` runner had `glslangValidator` on PATH: the workflow installs only `cmake` and `pkg-config`; the preinstalled image contents were not checked and CI logs are unavailable [not established]. So which of (a)/(b) ran is [not established].
- Both branches trace to the AGPL-headed GLSL: (a) compiles those files; (b) uses blobs that commit 7706064 describes as "real SPIR-V output from glslangValidator -V against the updated GLSL twins (regenerated on a Linux host with glslang 15.0.0)" [git]; `cursor.vert.spv` was regenerated in feac1af [git]. That the committed blobs match the current GLSL byte for byte was not re-verified (no glslang here) [not established].

### 8.4 Blobs tracked in git, and who generated them [git]
- `git ls-files`: 10 blobs in `src/shaders/spv`, 10 in `src/shaders/spv-apple`, all tracked; present at the pin.
- `spv/`: 3ada855 (2026-04-20, Matthew Jackson; first as stubs from MIT-headed `generate_stub_spirv.py`), 7706064 (2026-04-20, Matthew Jackson, glslang 15.0.0), feac1af (2026-11-28, Claude, `cursor.vert.spv` only).
- `spv-apple/`: 23babcc (2026-04-20, Matthew Jackson, Apple-AIR pipeline), 8ebf858 (2026-04-23, Matthew Jackson, regenerated). Built from the MSL; not embedded.
- The blobs carry no license text of their own; the adjacent statements are the AGPL headers of their sources (section 2) and the MIT headers of the generator scripts [file].

### 8.5 Conclusion, with limits
- [file/git] By the build files, the static library linked into the Henge runner includes `catalog.c` and an embedded `catalog_embedded.inc` of ten SPIR-V blobs that are compiled forms of, or committed outputs generated from, the AGPL-headed `src/shaders/glsl/*` files. The MSL files themselves are not compiled into the CI library, and the MSL-derived `spv-apple` blobs are not embedded.
- [not established] The final bytes in the APK: which branch (a/b) ran, and that the catalog survives in each `libg7cloneboot*.so` (expected from the reference chain, but no binary was inspected). Whether all runner variants (`-net`, `-tu`, `-net_tu`, built from the same `.a`) contain it is also not established.
- [file] The workflow does not reference Henge's `ios/RefTest/App/Shaders/*.metal.txt` copies (iOS RefTest only).

### 8.6 Command a person can run on the downloaded artifact (not run here)
```
mkdir -p /tmp/apk-x && cd /tmp/apk-x
unzip -q henge-g7-lagfx-test-apk.zip          # artifact zip -> the .apk
unzip -q *.apk 'lib/arm64-v8a/*'
for f in lib/arm64-v8a/libg7cloneboot*.so; do
  echo "== $f"
  llvm-readelf -s "$f" | grep -i catalog | head          # may be empty: hidden/stripped
  LC_ALL=C grep -c -a -P '\x03\x02\x23\x07' "$f"           # SPIR-V magic 0x07230203 (LE), candidate count
  strings -a "$f" | grep -E "shader not in catalog|(blit|clear|composite_over|cursor|color_fill)\.(vert|frag)"
done
```
The blob-name strings and the "shader not in catalog" log text are C string literals in `catalog.c`, so they are the decisive hits. For an exact match, build the ten blobs from the pinned tree with `glslangValidator -V src/shaders/glsl/<n>.<ext>` (or take `src/shaders/spv/*.spv`) and `grep -c -a -F` a distinctive 64-byte slice of each against the `.so`. The not-stripped binaries are in the separate artifact from the workflow step at line 342 if searching stripped files is hard.

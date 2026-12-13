# Android sampling / border-colour probe: design, host verification, runbook (December 2026)

Status: PROPOSAL. The probe was built and run only on the Linux host (lavapipe). It was NOT compiled with a real Android NDK (none is installed on the build host; nothing was downloaded) and NOT run on any
Android device. A CI workflow that builds it with the runner's NDK exists (section 7) but has not been run yet. Do not ask anyone to run it until a first device-side run by the maintainers has confirmed the steps below. No file under `src/` was changed and no Henge APK is needed for the adb route.

Evidence labels: [host] run here on llvmpipe / lavapipe (Mesa 25.2.8, LLVM 20.1.2); [source-says] read in code; [not checked] not verified; [unverified on device] a design statement for Android.

## 1. What it compares

Three sources of the same 650 sample points (5 formats x nearest/linear x 4 address setups x 15 outside points, plus 10 inside cases of 5 points):

| source | what it is | where |
|---|---|---|
| Apple | ONE iPad16,1 (A17 Pro), iPadOS 27.3, class `observed-hardware`, report-only | `tests/fixtures/metal-ref/a17pro-ipados27.3/stage3/t3sample/*.bin` |
| lavapipe | the same Vulkan state on the host software driver | probe run on the host |
| Android GPU | the same Vulkan state on the device driver | probe run on the device |

`docs/metal-sampling-border-vs-vulkan-2026-12.md` section 3 reports 0 differences between Apple and lavapipe; the open question is whether Adreno / Mali / Turnip give the same numbers
(section 3 lists A8 + border and every alpha-less format + border as driver-dependent).

## 2. Files (all under `tests/android-probe/`)

* `sampling_probe.c` - the probe, variant A: one C file, Vulkan loader via `dlopen("libvulkan.so")`, no lagfx code, reuses only the data header `tests/corner-boundary-sample-vk.h` (the assembled compute shader).
  Same texture (4x4, texel `10*(3x+5y+1)`), same 20 points, same sampler setup as `tests/metal-ref-sampling-lavapipe.c`, but the VkSamplerCreateInfo is written directly.
  Variant B (`-DPROBE_LAGFX -DLAGFX_HAVE_VULKAN`, plus `src/protocol/arm64_sampler.c src/vulkan/sampler_map.c src/vulkan/sampler_cache.c tests/android-probe/probe_lagfx_stubs.c`) builds the sampler of the `base`
  variant with `lagfx_a64_sampler_decode_ex` instead. A difference between A and B on one device would be a lagfx mapping bug; on the host they are byte-identical [host].
* `-V` (vkprobe-only mode, added later): dlopen libvulkan, create an instance, print every physical device with driver identity (name, vendor/device id, API version, driverVersion, driverName/driverID/driverInfo, conformance),
  the border-colour extension/feature flags and the complete extension list, then exit 0. No VkDevice, no files written, no output directory. It is the recommended first run on a device (section 4b).
* `compare3.py` - Apple vs N sources, any number of `--src LABEL=DIR`. `unpack_log.py` - rebuilds a result directory from a stdout log (`-t`). `run-host-check.sh` - the host verification below.

### What the probe records

* `driver-info.json`: deviceName, vendorID, deviceID, driverVersion (raw hex and decimal), apiVersion, deviceType; via `vkGetPhysicalDeviceProperties2` + `VkPhysicalDeviceDriverProperties` (core 1.2 or `VK_KHR_driver_properties`):
  driverName, driverID, driverInfo, conformanceVersion; per-format support (sampled, transfer dst, linear filter); the complete device extension list.
* SUPPORTED (listed by the driver): `VK_EXT_border_color_swizzle`, `VK_EXT_custom_border_color`, `VK_KHR_driver_properties`. Feature bits as reported (queried only when the extension is listed):
  `borderColorSwizzle`, `borderColorSwizzleFromImage`, `customBorderColors`, `customBorderColorWithoutFormat`; `maxCustomBorderColorSamplers`.
* ENABLED: per variant, a separate VkDevice is created, so the state is explicit (columns `ext_swizzle_enabled`, `ext_custom_enabled`, `component_mapping_struct` in every `cases.tsv`, and `variant.json`):

| variant | extensions enabled on the device | border colour | A8 view | mapping struct |
|---|---|---|---|---|
| `base` | none (this is exactly what lagfx does today) | `FLOAT_TRANSPARENT_BLACK` / `OPAQUE_BLACK` / `OPAQUE_WHITE` | R8_UNORM + (ZERO,ZERO,ZERO,R) | none |
| `ext` | `VK_EXT_border_color_swizzle` (+ `VK_EXT_custom_border_color`, which it requires), features on | same standard colours | same | `VkSamplerBorderColorComponentMappingCreateInfoEXT` with the view's components, only when `borderColorSwizzleFromImage` is false (`-M` forces it) |
| `custom` | `VK_EXT_custom_border_color` | `FLOAT_CUSTOM_EXT` with the same RGBA as the standard colour | same (undefined by the spec without the swizzle extension; recorded as is) | none |
| `custom+ext` | both | custom | same | as `ext` |

A variant whose extension or feature is missing is written as `<variant>/SKIPPED.txt` with the reason; it is never silently dropped and never counted as agreeing.

* Per case (`cases.tsv`): case id (same ids as the Apple files), format name, ACTUAL Vulkan format, filter, address setup, view swizzle (`identity` or `ZERO,ZERO,ZERO,R`), border kind (the VkBorderColor name or `CUSTOM(...)`),
  custom RGBA, extension flags, mapping struct yes/no, sampler source (`direct` / `lagfx-decoder`), status. A8 is its own format row (`a8unorm`, R8_UNORM + swizzled view) and is never merged with `r8unorm` (R8_UNORM, identity view),
  although both use the same VkFormat.
* Result files: `<out>/<variant>/stage3/t3sample/sample-<format>-<nearest|linear>-addr<0..3>-outside.bin` (15 RGBA float32) and `...-inside.bin` (5 points, written once per format and filter), the layout of the Apple fixture.
  Address index: 0 clampToZero, 1/2/3 clampToBorderColor transparent black / opaque black / opaque white (all `CLAMP_TO_BORDER`; clampToZero = transparent black, as lagfx does).

## 3. Host verification [host]

Everything below was run with `tests/android-probe/run-host-check.sh` (builds A and B, runs, compares, runs mutations):

* Variant A on llvmpipe: all four variants ran (the host driver lists both extensions and all four feature bits), 200 result files, 0 case failures. Against Apple: 0 of 40 outside cases differ (0 of 600 points) in
  `base`, `ext`, `custom`, `custom+ext`; inside cases max difference 6e-8. With `-M` (mapping struct chained on the A8 samplers, 8 cases) also 0 differences.
* Variant B (lagfx decoder): 0 of 40 differ; every `.bin` is byte-identical to variant A.
* Sensitivity: `-m 1` (A8 view without the swizzle) differs from Apple in 8 of 40 cases; `-m 2` (every border set up as clampToZero) in 12 of 40. So the comparison does detect the A8-swizzle and border-colour effects.
* `-t` text mode: the stdout log (143 KB, below the 256 KiB limit of Henge's `runTool` capture) rebuilds a directory whose `.bin` files are byte-identical to the written ones; also works when the output directory cannot be created.
* `-fsanitize=address,undefined` build: no report. `aarch64-linux-gnu-gcc -fsyntax-only`: clean (this is glibc, not bionic, so it shows only 64-bit cleanliness).
* The old `tests/metal-ref-sampling-lavapipe.c` was not modified.

NOT checked on the host: the `SKIPPED` path (the host driver supports everything), the "mapping struct required" path other than through `-M` (the host driver reports `borderColorSwizzleFromImage = true`),
any Android-specific behaviour (bionic, namespaces, SELinux), any real GPU.

## 4. How the probe could be launched on a device (read-only investigation of Henge)

* The shipped runner is `G7GpuCompat.runTool(nativeLibDir, vk, exeOverride, args, ...)` (`android/app/src/g7exec/java/dev/muns/hengeprobe/G7GpuCompat.java:59`). It runs `new File(nativeLibDir, exeOverride)` through the single
  `ProcessBuilder`; the program must therefore exist as `lib<name>.so` inside the APK's native library directory (`extractNativeLibs="true"` in `AndroidManifest.xml`), and `args` are fixed strings from the caller, never user text.
  It captures stdout+stderr only (`MAX_OUT` = 256 KiB) into a text file, and chooses a verdict through `toolVerdict` by exe name. `G7HwDiag.STEPS` lists the three programs run by the diagnostics button.
  Consequence: a probe binary cannot be launched through `runTool` without a new APK: nothing in the current APK lets a user-supplied binary or argument reach it. [source-says]
* Making it ship (NOT done, other repository, would need an APK change): (1) CI link step like the `libg7gpucompat.so` / `libg7extmem.so` ones in `.github/workflows/android-g7lagfx.yml` (~line 224), building
  `sampling_probe.c` as `libg7samplingprobe.so` with `aarch64-linux-android30-clang -std=gnu11 -O2 -pie ... -lm`; (2) add the name to `OPTIONAL` in `tools/check-g7-native-manifest.sh`; (3) one `Step` in `G7HwDiag.STEPS`
  (or a new button) with args `-t`, plus a `toolVerdict` case (for example: the last line `sampling_probe: done, N case/variant failures` is the result, a differing value is not a failure); (4) the launcher-source check
  (`tools/check-g7exec-launcher-source.sh`) must keep passing (it allows one `ProcessBuilder`; `runTool` already is the only one). `-t` makes the stdout log carry all result bytes, so the zip the button already produces is enough;
  `unpack_log.py` turns it back into a directory. Turnip would additionally need the `gpucompat-turnip-build.sh` treatment; not prepared.
* The route that needs NO APK change is `adb push` (precedent: `docs/research/extmem-probe-packaging.md` in the Henge repo, same pattern). [unverified on device] points: a native executable run by the `shell` user from
  `/data/local/tmp` should be able to `dlopen("libvulkan.so")` (an NDK-public library) and reach the system Vulkan driver; the loader then uses the same vendor driver as apps, but some vendors restrict drivers
  to app uids, in which case `vkCreateInstance`/`vkEnumeratePhysicalDevices` returns no device and the probe exits 77 ("SKIP") - that would itself be a result to report, not a probe bug.

### 4b. Can the `shell` user dlopen libvulkan.so and see the vendor driver? (how to find out; [unverified on device])

Nothing below has been run on a device. These are the checks, in order, and what each outcome means. `tests/android-probe/device-first-run.sh <sampling_probe> [serial]` does all of them in one go and writes `<device>-vkprobe.txt`.

1. System side, no probe needed: `adb shell ls -l /system/lib64/libvulkan.so` (exists), `adb shell grep -h vulkan /system/etc/public.libraries.txt /vendor/etc/public.libraries.txt` (libvulkan.so is listed as a public NDK library, so
   the default linker namespace of a plain executable may load it), `adb shell getprop ro.hardware.vulkan` (which vendor ICD name the loader will pick, for example `adreno` / `mali` / `ranchu`), `adb shell getenforce`,
   `adb shell cmd gpu vkjson` (if the shell user is allowed to call the gpu service: prints the Vulkan devices the system sees; may be refused, informational).
2. Push and run only the minimal mode: `adb push sampling_probe /data/local/tmp/ && adb shell "chmod 755 /data/local/tmp/sampling_probe; /data/local/tmp/sampling_probe -V; echo exit=\$?"`. The `echo exit=` is needed because
   old `adb` without the shell v2 protocol does not return the remote exit status.
3. Read the output (`-V` prints one `vkprobe:` line per fact):

| output | meaning | next step |
|---|---|---|
| `vkprobe: dlopen(libvulkan.so) FAILED: <dlerror text>` then `SKIP: no libvulkan`, exit 77 | the linker namespace of the shell executable does not expose libvulkan.so (the dlerror text names the namespace / path) | report the text; the APK route (section 4, `runTool`, app uid) is then the only way |
| `dlopen ok` then `SKIP: vkCreateInstance failed: <VkResult>`, exit 77 | loader loaded, but no usable ICD for this uid / process (INCOMPATIBLE_DRIVER or INITIALIZATION_FAILED) | `adb logcat -d | grep -iE 'avc: denied|vulkan'` for SELinux denials naming the GPU device node of the shell domain |
| `dlopen ok`, `SKIP: no physical device`, exit 77 | instance created but the ICD found no GPU the shell uid may open (driver restricts to app uids / device node permission) | same logcat check; this is itself the result: "shell cannot see the GPU" |
| `physical device 0:` names only `SwiftShader` / `llvmpipe` / a software type (device type 4 = CPU) | only a software ICD is visible; the vendor driver is not reachable | report; Apple-vs-device comparison would not be about the real GPU |
| `vkprobe: device 0: name 'Adreno ...'` (vendor 0x5143) or `Mali-...` (0x13b5), `type 1` (integrated GPU), exit 0 | the vendor driver IS visible to the shell user; the full probe can be run | go on with section 5 |

4. A device that lists the vendor GPU as index 1 (after a software device) needs `-d 1` or `-n Adreno` for the real run; `-V` lists all devices so the index is visible without trial and error.
5. What `-V` proves and does not: it proves loader + ICD + physical-device enumeration + `vkGetPhysicalDeviceProperties2` work for the shell uid. It does not prove `vkCreateDevice` or compute submission work (the full probe reports that per variant); some drivers also fail
   later for reasons only visible then. [not checked on any device]

(Why the check order: the exit code 77 paths already existed in the full probe; `-V` adds only the diagnostic output and does not call `vkCreateDevice`, so a first run cannot leave files behind or hang a GPU queue.)

## 5. Runbook (proposal; to be confirmed by a maintainer first)

Build machine (Linux, with an Android NDK r25 or newer; its Vulkan headers must be 1.3.207 or newer for the border-colour-swizzle structs):

    NDK=/path/to/android-ndk
    CC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang
    $CC -std=gnu11 -O2 -pie -o sampling_probe tests/android-probe/sampling_probe.c -lm
    # optional variant B (lagfx decoder), from the lagfx root:
    $CC -std=gnu11 -O2 -w -pie -DPROBE_LAGFX -DLAGFX_HAVE_VULKAN -Iinclude -Isrc -o sampling_probe_lagfx tests/android-probe/sampling_probe.c \
        src/protocol/arm64_sampler.c src/vulkan/sampler_map.c src/vulkan/sampler_cache.c tests/android-probe/probe_lagfx_stubs.c -lm

Device (Galaxy S23, Galaxy S26, Y700; USB debugging on; the probe uses no root, writes only under `/data/local/tmp`, and runs for a few seconds):

    adb push sampling_probe /data/local/tmp/
    adb shell chmod 755 /data/local/tmp/sampling_probe
    adb shell /data/local/tmp/sampling_probe -V                       # FIRST: minimal run, section 4b (or tests/android-probe/device-first-run.sh)
    adb shell /data/local/tmp/sampling_probe -l                       # lists physical devices; note the index of the GPU
    adb shell "cd /data/local/tmp && ./sampling_probe -d 0 -o /data/local/tmp/sbp-<device-tag> -t" > <device-tag>.log
    adb pull /data/local/tmp/sbp-<device-tag> .                       # the directory; or rebuild from the log:
    python3 -I tests/android-probe/unpack_log.py <device-tag>.log sbp-<device-tag>

Use a different `<device-tag>` per device (for example `s23`, `s26`, `y700`); do not overwrite earlier results. Exit codes: 0 ran, 1 hard error, 77 no Vulkan device. The variants `ext`, `custom`, `custom+ext` appear as
`SKIPPED.txt` where the driver lacks the extension; that is expected and informative. If the GPU is not index 0 (a device may list a second, software device), pass its index or `-n Adreno`.

Host side, once (the lavapipe run is the second column; any Linux host with lavapipe):

    cc -std=gnu11 -O2 -o sampling_probe_host tests/android-probe/sampling_probe.c -ldl -lm
    ./sampling_probe_host -n llvmpipe -o sbp-lavapipe

Compare (three sources, per variant):

    python3 -I tests/android-probe/compare3.py \
        --apple tests/fixtures/metal-ref/a17pro-ipados27.3 \
        --src lavapipe=sbp-lavapipe/base --src s23=sbp-s23/base --markdown cmp-s23-base.md
    # the same with .../ext (extension enabled), .../custom, .../custom+ext where present

How to read the report: one row per (format, filter, address) with the first outside point of Apple and every source, the max |difference| per source against Apple, and the partition of sources that agree
(`Apple=lavapipe | s23` means the device disagrees with both). The A8 rows are separate rows; `cases.tsv` (summarised at the end of the report) says which view swizzle, border kind and extension state each source used.
Compare `base` first: it is what lagfx emits today. Then `ext`: if A8 rows move from "differs" to "agrees" there, the extension is the remedy candidate (candidate 2 in the border-vs-Vulkan doc, section 4);
if `custom` agrees where `base` does not, custom colours are. A device row that differs from both Apple and lavapipe is a finding to be explained (driver choice, not necessarily a bug); the fixture classes are report-only.

## 6. What the result can and cannot say

* One run on one device, one driver build, one OS; differences are results, agreement is not a proof for other formats, sizes or draw paths. Apple values are one device (A17 Pro) and are class `observed-hardware`.
* The probe samples through a compute shader with explicit LOD 0 on a 4x4 single-mip image; it does not exercise fragment-shader sampling, mip chains, sRGB, integer formats or views other than the A8 swizzle.
* Whether the real guest ever pairs these formats with border modes is still unestablished (`docs/guest-sampler-border-usage-2026-12.md`); a device difference would therefore be a correctness note, not by itself a reason for a product change.

## 7. CI build of the Android binary (`.github/workflows/android-sampling-probe.yml`)

* Triggers: `workflow_dispatch` (optional input `ndk_expect`, a prefix of the NDK `Pkg.Revision`, to pin) and `push` on the probe paths (`tests/android-probe/**`, the workflow, `tests/corner-boundary-sample-vk.h`, the three sampler sources of variant B).
* NDK: the one preinstalled on the `ubuntu-24.04` runner (`ANDROID_NDK_LATEST_HOME`, else `ANDROID_NDK_HOME`, else `ANDROID_NDK_ROOT`); nothing is downloaded (Henge's workflows download `android-ndk-<rev>-linux.zip` from dl.google.com instead;
  this workflow does not, so the revision floats with the runner image and is recorded in `manifest.txt`: `ndk_pkg_revision`, `vulkan_header_version`, `runner_image`).
* `tests/android-probe/ci-build-android.sh` (also usable by hand: `NDK=... tests/android-probe/ci-build-android.sh out`) does: (1) Vulkan header gate: the NDK's `vulkan_core.h` must have `VK_HEADER_VERSION >= 207` with `VK_API_VERSION_1_3`
  and declare `VK_EXT_BORDER_COLOR_SWIZZLE_EXTENSION_NAME`, checked by compiling a tiny file with the NDK compiler (`#error` otherwise), failing with the header version in the message; (2) builds variant A
  (`aarch64-linux-android30-clang -std=gnu11 -O2 -fPIE -pie -Wl,--build-id=sha1 ... -lm`, no `-lvulkan`) and variant B (informational: a build failure of B is recorded in the manifest and does not fail the job); (3) verifies each binary:
  `file` says ELF 64-bit LSB / ARM aarch64, `readelf` Machine AArch64, Type DYN (PIE), interpreter `/system/bin/linker64`, a Build ID note, and the `DT_NEEDED` list contains no vulkan and nothing but libc / libm / libdl;
  (4) writes `manifest.txt` (git commit, run URL, runner image, NDK path and revision, header version, target, compiler version, exact build commands, sha256 of both binaries, and a "NOT RUN" line).
* Then, on the runner, with lavapipe from apt (`mesa-vulkan-drivers`): `tests/android-probe/run-host-check.sh` (now also checks that `-V` exits 0, prints a device and writes no file) and a `-V` smoke run of the host build.
* Artifact `android-sampling-probe`: `sampling_probe`, `sampling_probe_lagfx` (if built), `manifest.txt`, `file.txt` (file/readelf output), `build-A.log`, `build-B.log`, `host-check.log`, `host-vkprobe.log`, `compare3.py`, `unpack_log.py`, `device-first-run.sh`,
  `RUNBOOK.md` (this document), `SHA256SUMS.txt`.

What was verified without the NDK, and what was not:

* [host] The YAML parses (python yaml). `ci-build-android.sh` was exercised against a FAKE NDK directory whose `aarch64-linux-android30-clang` is a wrapper around `aarch64-linux-gnu-gcc` with the host Vulkan headers (glibc, not bionic): header gate passes with
  header 275 and fails with a clear message with header 200; AArch64 / PIE / build-id checks pass; the interpreter check fails on the glibc interpreter when the real bionic one is expected; the `DT_NEEDED` allow-list fails on glibc names unless relaxed.
  `run-host-check.sh` passes with the `-V` checks. `device-first-run.sh` ran against a fake `adb` on the host.
* [not checked] Everything that needs the real NDK or runner image: that the `ubuntu-24.04` image has the NDK variables set and which revision; that `llvm-readelf` / `aarch64-linux-android30-clang` paths are as assumed; that variants A and B compile with
  bionic and clang (warnings such as `-Wall` under clang are not fatal, but an error would be); that the interpreter is `/system/bin/linker64` in the readelf output; that the apt packages give a working lavapipe on the runner; the artifact upload.
  Any of these can fail on the first CI run; each failure message names the check. No `libvulkan` link-time check was exercised against a binary that actually has it (the grep is simple, but untested on a positive case).

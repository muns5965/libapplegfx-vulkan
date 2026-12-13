#!/bin/bash
# Builds tests/android-probe/sampling_probe.c (variant A, and variant B if it compiles) for arm64-v8a / API 30 with the NDK found on the runner, checks the result and writes a manifest.
# Used by .github/workflows/android-sampling-probe.yml; runnable by hand: NDK=/path/to/ndk tests/android-probe/ci-build-android.sh OUTDIR   (from the lagfx repository root).
# Exit 0 = variant A built and every check passed (variant B may be reported as FAILED in the manifest: it is informational). Exit 1 = a check failed. Nothing here runs the binary (it is AArch64/bionic).
# Test hooks (only used to exercise this script against a non-Android toolchain): PROBE_CI_EXPECT_INTERP (default /system/bin/linker64), PROBE_CI_API (default 30), PROBE_CI_NEEDED_OK (regex of allowed DT_NEEDED names).
set -u -o pipefail
OUT=${1:?usage: ci-build-android.sh OUTDIR}
NDK=${NDK:-${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}}}
API=${PROBE_CI_API:-30}; INTERP=${PROBE_CI_EXPECT_INTERP:-/system/bin/linker64}
NEEDED_OK=${PROBE_CI_NEEDED_OK:-'libc\.so|libm\.so|libdl\.so'}
MIN_HDR=207          # VK_HEADER_VERSION that introduced VK_EXT_border_color_swizzle (Vulkan 1.3.207)
P=tests/android-probe
fail() { echo "FAIL: $*" >&2; exit 1; }
[ -n "$NDK" ] && [ -d "$NDK" ] || fail "no NDK: set NDK or ANDROID_NDK_LATEST_HOME / ANDROID_NDK_HOME / ANDROID_NDK_ROOT (got '$NDK')"
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64; CC=$TC/bin/aarch64-linux-android${API}-clang; SYSINC=$TC/sysroot/usr/include
[ -x "$CC" ] || fail "compiler not found or not executable: $CC"
RE=$TC/bin/llvm-readelf; [ -x "$RE" ] || RE=$(command -v readelf) || fail "no readelf"
NDK_REV=$(sed -n 's/^Pkg.Revision *= *//p' "$NDK/source.properties" 2>/dev/null | head -1); [ -n "$NDK_REV" ] || NDK_REV=UNKNOWN
mkdir -p "$OUT" || exit 1

# --- 1. Vulkan headers shipped by this NDK must be >= 1.3.207 (VK_EXT_border_color_swizzle). Two independent checks: text grep (recorded) and a compile-time #if with the real compiler (authoritative).
HDR=$SYSINC/vulkan/vulkan_core.h; [ -f "$HDR" ] || fail "NDK has no $HDR"
HDR_VER=$(sed -n 's/^#define VK_HEADER_VERSION \([0-9][0-9]*\).*/\1/p' "$HDR" | head -1)
HDR_COMPLETE=$(grep -m1 '^#define VK_HEADER_VERSION_COMPLETE' "$HDR" | sed 's/^#define VK_HEADER_VERSION_COMPLETE *//')
[ -n "$HDR_VER" ] || fail "cannot read VK_HEADER_VERSION from $HDR"
cat > "$OUT/hdrcheck.c" <<EOT
#include <vulkan/vulkan.h>
#ifndef VK_API_VERSION_1_3
#error "NDK Vulkan headers do not know Vulkan 1.3"
#endif
#if VK_HEADER_VERSION < $MIN_HDR
#error "NDK Vulkan headers are older than 1.3.$MIN_HDR (no VK_EXT_border_color_swizzle)"
#endif
#ifndef VK_EXT_BORDER_COLOR_SWIZZLE_EXTENSION_NAME
#error "VK_EXT_border_color_swizzle is not declared by these headers"
#endif
int main(void) { return 0; }
EOT
"$CC" -fsyntax-only -DVK_NO_PROTOTYPES "$OUT/hdrcheck.c" 2> "$OUT/hdrcheck.err" || { cat "$OUT/hdrcheck.err" >&2; fail "NDK $NDK_REV ships Vulkan headers VK_HEADER_VERSION=$HDR_VER ($HDR_COMPLETE); need >= 1.3.$MIN_HDR"; }
rm -f "$OUT/hdrcheck.c" "$OUT/hdrcheck.err"
echo "NDK $NDK_REV at $NDK; Vulkan headers VK_HEADER_VERSION=$HDR_VER ($HDR_COMPLETE): ok (>= 1.3.$MIN_HDR)"

# --- 2. build. -Wl,--build-id=sha1: identifies the binary in the manifest; -pie: Android requires PIE; no -lvulkan: libvulkan.so is dlopen()ed (bionic's -ldl is part of libc).
CFLAGS="-std=gnu11 -O2 -fPIE -pie -Wl,--build-id=sha1"
CMD_A="$CC $CFLAGS -Wall -o sampling_probe $P/sampling_probe.c -lm"
CMD_B="$CC $CFLAGS -w -DPROBE_LAGFX -DLAGFX_HAVE_VULKAN -Iinclude -Isrc -o sampling_probe_lagfx $P/sampling_probe.c src/protocol/arm64_sampler.c src/vulkan/sampler_map.c src/vulkan/sampler_cache.c $P/probe_lagfx_stubs.c -lm"
$CC $CFLAGS -Wall -o "$OUT/sampling_probe" $P/sampling_probe.c -lm 2> "$OUT/build-A.log" || { cat "$OUT/build-A.log" >&2; fail "variant A did not build"; }
B_STATUS=built
# shellcheck disable=SC2086
$CC $CFLAGS -w -DPROBE_LAGFX -DLAGFX_HAVE_VULKAN -Iinclude -Isrc -o "$OUT/sampling_probe_lagfx" $P/sampling_probe.c src/protocol/arm64_sampler.c src/vulkan/sampler_map.c src/vulkan/sampler_cache.c $P/probe_lagfx_stubs.c -lm 2> "$OUT/build-B.log" \
  || { B_STATUS="FAILED (see build-B.log; informational, variant A is the deliverable)"; rm -f "$OUT/sampling_probe_lagfx"; echo "WARNING: variant B did not build" >&2; tail -20 "$OUT/build-B.log" >&2; }

# --- 3. verify each binary: AArch64 ELF, PIE (ET_DYN), bionic interpreter, build-id present, NO DT_NEEDED libvulkan (and nothing but libm/libdl/libc), exports nothing it should not need.
verify() {  # $1 = file
  local f=$1 hdr dyn ntc
  file "$f" | tee -a "$OUT/file.txt"
  _f=$(file "$f"); case "$_f" in *"ELF 64-bit LSB"*) ;; *) fail "$f: not an ELF64 LSB file";; esac
  case "$_f" in *"ARM aarch64"*) ;; *) fail "$f: not AArch64";; esac
  hdr=$("$RE" -h "$f"); echo "$hdr" | grep -Eq 'Machine: +AArch64' || fail "$f: readelf Machine is not AArch64"
  echo "$hdr" | grep -Eq 'Type: +DYN' || fail "$f: not PIE (ELF type is not DYN)"
  _o=$({ "$RE" -p .interp "$f"; file "$f"; } 2>&1 || true); case "$_o" in *"$INTERP"*) ;; *) fail "$f: program interpreter is not $INTERP";; esac
  _n=$("$RE" -n "$f"); case "$_n" in *"Build ID"*) ;; *) fail "$f: no build-id note";; esac
  dyn=$("$RE" -d "$f"); echo "$dyn" | grep -i 'NEEDED' > "$OUT/needed.tmp" || true; { echo "DT_NEEDED of $f:"; cat "$OUT/needed.tmp"; } >> "$OUT/file.txt"
  if grep -qi 'vulkan' "$OUT/needed.tmp"; then fail "$f: has a link-time dependency on libvulkan ($(tr '\n' ' ' < "$OUT/needed.tmp"))"; fi
  ntc=$(sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p' "$OUT/needed.tmp" | grep -Evx "$NEEDED_OK" || true)
  [ -z "$ntc" ] || fail "$f: unexpected DT_NEEDED: $ntc"
  "$RE" -n "$f" | grep 'Build ID' | head -1; rm -f "$OUT/needed.tmp"
}
: > "$OUT/file.txt"
verify "$OUT/sampling_probe"
[ -f "$OUT/sampling_probe_lagfx" ] && verify "$OUT/sampling_probe_lagfx"

# --- 4. manifest
{
  echo "manifest: lagfx android sampling probe CI build"
  echo "git_commit: ${GITHUB_SHA:-$(git rev-parse HEAD 2>/dev/null || echo unknown)}"
  echo "git_ref: ${GITHUB_REF:-unknown}"
  echo "github_run: ${GITHUB_SERVER_URL:-}/${GITHUB_REPOSITORY:-}/actions/runs/${GITHUB_RUN_ID:-local}"
  echo "runner_image: ${ImageOS:-unknown} ${ImageVersion:-unknown}"
  echo "ndk_path: $NDK"
  echo "ndk_pkg_revision: $NDK_REV"
  echo "vulkan_header_version: $HDR_VER ($HDR_COMPLETE); required >= 1.3.$MIN_HDR: ok"
  echo "target: arm64-v8a, android API $API, aarch64-linux-android${API}-clang, PIE, --build-id=sha1, libvulkan dlopen()ed (no DT_NEEDED)"
  echo "compiler: $("$CC" --version | head -1)"
  echo "variant_A_build_command: $CMD_A"
  echo "variant_B_status: $B_STATUS"
  echo "variant_B_build_command: $CMD_B"
  echo "sha256:"
  (cd "$OUT" && sha256sum sampling_probe $( [ -f sampling_probe_lagfx ] && echo sampling_probe_lagfx ) | sed 's/^/  /')
  echo "NOT RUN: the binaries are AArch64/bionic and were never executed by CI; first run is on a device (docs/android-sampling-probe-2026-12.md section 4b)."
} > "$OUT/manifest.txt"
cat "$OUT/manifest.txt"

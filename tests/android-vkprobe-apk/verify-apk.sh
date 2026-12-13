#!/bin/bash
# Verifies the built APK. usage: ANDROID_HOME=... BT=34.0.0 READELF=llvm-readelf verify-apk.sh APK PROBE_BINARY. Exit 1 on any failed check.
set -u -o pipefail
APK=${1:?}; PROBE=${2:?}; SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}; B=$SDK/build-tools/${BT:-34.0.0}; RE=${READELF:-readelf}
fail=0; chk() { if [ "$2" = ok ]; then echo "ok   $1"; else echo "FAIL $1: $2"; fail=1; fi; }
BADGE=$("$B/aapt2" dump badging "$APK" 2>&1); echo "$BADGE" | grep -E "^(package|sdkVersion|targetSdkVersion|native-code|application-label|launchable)" 
echo "$BADGE" | grep -q "^package: name='dev.muns.vkprobe'" && chk package ok || chk package "not dev.muns.vkprobe"
echo "$BADGE" | grep -q "^sdkVersion:'30'" && chk minSdk30 ok || chk minSdk30 "sdkVersion is not 30"
echo "$BADGE" | grep -q "^native-code: 'arm64-v8a'$" && chk native-code-arm64-only ok || chk native-code-arm64-only "native-code is not exactly arm64-v8a"
echo "$BADGE" | grep -q "launchable-activity: name='dev.muns.vkprobe.MainActivity'" && chk launcher ok || chk launcher "no launcher activity"
PERMS=$("$B/aapt2" dump permissions "$APK" 2>&1 | grep -E "^uses-permission" || true); [ -z "$PERMS" ] && chk no-permissions ok || chk no-permissions "$PERMS"
"$B/aapt2" dump xmltree --file AndroidManifest.xml "$APK" | grep -E "extractNativeLibs" | grep -q "=(type 0x12)0xffffffff" && chk extractNativeLibs-true ok || chk extractNativeLibs-true "not true in the manifest"
unzip -l "$APK" | tee /dev/stderr | grep -q "lib/arm64-v8a/libsamplingprobe.so" && chk lib-present ok || chk lib-present "missing"
unzip -l "$APK" | grep -q "classes.dex" && chk classes.dex ok || chk classes.dex "missing"
n=$(unzip -Z1 "$APK" | grep -c '^lib/' || true); [ "$n" = 1 ] && chk only-one-lib ok || chk only-one-lib "$n lib entries"
T=$(mktemp -d); unzip -q -o "$APK" lib/arm64-v8a/libsamplingprobe.so -d "$T"
[ "$(sha256sum < "$T/lib/arm64-v8a/libsamplingprobe.so")" = "$(sha256sum < "$PROBE")" ] && chk lib-equals-probe-binary ok || chk lib-equals-probe-binary "sha256 differs"
"$RE" -h "$T/lib/arm64-v8a/libsamplingprobe.so" | grep -Eq 'Machine: +AArch64' && chk lib-aarch64 ok || chk lib-aarch64 "not AArch64"
"$RE" -d "$T/lib/arm64-v8a/libsamplingprobe.so" | grep -i NEEDED | grep -qi vulkan && chk no-vulkan-needed "has DT_NEEDED libvulkan" || chk no-vulkan-needed ok
if SIGOUT=$("$B/apksigner" verify --verbose --print-certs "$APK" 2>&1); then echo "$SIGOUT" | head -8; chk apksigner ok; else echo "$SIGOUT"; chk apksigner "verify failed"; fi
rm -rf "$T"; exit $fail

#!/bin/sh
# First, minimal device run of the Android sampling probe over adb (host side, needs `adb` and one authorised device). Pushes the binary to /data/local/tmp, runs ONLY `-V` (vkprobe-only:
# dlopen libvulkan.so, create an instance, list devices + driver identity + extensions; no VkDevice, no result files), and prints the system-side facts that explain a failure.
# Usage: device-first-run.sh path/to/sampling_probe [adb serial]       Writes <tag>-vkprobe.txt in the current directory. Root is not used. Exit 0 = a device was listed.
# Nothing here is verified on a device yet (see docs/android-sampling-probe-2026-12.md section 4b).
set -u
BIN=${1:?usage: device-first-run.sh path/to/sampling_probe [adb-serial]}; S=${2:+-s $2}
# shellcheck disable=SC2086
A="adb $S"; T=/data/local/tmp/sampling_probe; TAG=$($A shell getprop ro.product.device | tr -d '\r'); [ -n "$TAG" ] || TAG=device; OUT=$TAG-vkprobe.txt
{
  echo "== device"; $A shell 'getprop ro.product.model; getprop ro.build.version.release; getprop ro.build.version.sdk; getprop ro.board.platform; getprop ro.hardware.vulkan; getprop ro.hardware.egl; getprop ro.product.cpu.abilist; getenforce; id'
  echo "== system side (without the probe): is libvulkan.so public to native executables, which vendor driver is installed"
  $A shell 'ls -l /system/lib64/libvulkan.so; grep -h vulkan /system/etc/public.libraries.txt /vendor/etc/public.libraries.txt 2>&1; ls /vendor/lib64/hw/ 2>&1 | grep -i vulkan; ls /vendor/lib64/egl 2>&1 | head -20'
  echo "== cmd gpu vkjson (Android 10+, may be refused for the shell user; informational)"; $A shell 'cmd gpu vkjson 2>&1 | head -c 3000'
  echo "== push + run -V"; $A push "$BIN" $T && $A shell "chmod 755 $T; $T -V; echo exit=\$?"
  echo "== denials during the run (shell domain; avc lines naming gpu / kgsl / mali / vulkan are the interesting ones)"; $A logcat -d -b all 2>&1 | grep -iE 'avc: *denied|vulkan|sampling_probe' | tail -30
} 2>&1 | tee "$OUT"
grep -q '^vkprobe: device 0:' "$OUT" && { echo "RESULT: a Vulkan device was listed (see $OUT)"; exit 0; }
echo "RESULT: no device listed; look at the line 'SKIP:' above (dlopen failure = namespace/public-library issue, vkCreateInstance / no physical device = driver not reachable for the shell uid) and the avc lines"; exit 1

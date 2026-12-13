#!/bin/sh
# Host verification of the Android sampling probe on lavapipe (or any host Vulkan driver): build both variants, run, compare against the Apple fixture, run the two mutations that must differ,
# round-trip the stdout text mode. Usage: tests/android-probe/run-host-check.sh [workdir]   (run from the lagfx repository root). Exit 0 = all expectations met.
set -u
W=${1:-$(mktemp -d)}; mkdir -p "$W"; A=tests/fixtures/metal-ref/a17pro-ipados27.3; P=tests/android-probe; rc=0
chk() { if [ "$2" = "$3" ]; then echo "ok   $1 ($2)"; else echo "FAIL $1: got '$2' want '$3'"; rc=1; fi; }
cc -std=gnu11 -O2 -Wall -o "$W/sp_a" $P/sampling_probe.c -ldl -lm || exit 1
cc -std=gnu11 -O2 -w -DPROBE_LAGFX -DLAGFX_HAVE_VULKAN -Iinclude -Isrc -o "$W/sp_b" $P/sampling_probe.c src/protocol/arm64_sampler.c src/vulkan/sampler_map.c src/vulkan/sampler_cache.c $P/probe_lagfx_stubs.c -ldl -lm || exit 1
"$W/sp_a" -o "$W/a" -t > "$W/a.log" 2>&1; chk "variant A runs" $? 0
"$W/sp_b" -o "$W/b" > "$W/b.log" 2>&1; chk "variant B (lagfx decoder) runs" $? 0
diffs() { python3 -I $P/compare3.py --apple $A "$@" | sed -n 's/.*differs from Apple in \([0-9]*\) \/ 40.*/\1/p' | tr '\n' ' '; }
chk "A base vs Apple" "$(diffs --src s=$W/a/base)" "0 "
chk "A ext vs Apple" "$(diffs --src s=$W/a/ext)" "0 "
chk "A custom vs Apple" "$(diffs --src s=$W/a/custom)" "0 "
chk "A custom+ext vs Apple" "$(diffs --src s=$W/a/custom+ext)" "0 "
chk "B lagfx decoder vs Apple" "$(diffs --src s=$W/b/base)" "0 "
cmp -s "$W/a/base/stage3/t3sample/sample-a8unorm-linear-addr3-outside.bin" "$W/b/base/stage3/t3sample/sample-a8unorm-linear-addr3-outside.bin"; chk "A and B bytes equal (sample file)" $? 0
"$W/sp_a" -o "$W/m1" -m 1 >/dev/null 2>&1; chk "mutation 1 (A8 view without swizzle) differs from Apple in 8 cases" "$(diffs --src s=$W/m1/base)" "8 "
"$W/sp_a" -o "$W/m2" -m 2 >/dev/null 2>&1; chk "mutation 2 (all borders as clampToZero) differs in 12 cases" "$(diffs --src s=$W/m2/base)" "12 "
python3 -I $P/unpack_log.py "$W/a.log" "$W/u" >/dev/null; chk "text mode round trip" "$(diff -r "$W/u/base/stage3" "$W/a/base/stage3" >/dev/null 2>&1; echo $?)" 0
(cd "$W" && mkdir -p vk && cd vk && "$W/sp_a" -V > ../vk.log 2>&1; echo $? > ../vk.rc; ls | wc -l > ../vk.nfiles)
chk "vkprobe-only (-V) exit code" "$(cat "$W/vk.rc")" 0
chk "vkprobe-only prints 'vkprobe: done' and a device line" "$(grep -c '^vkprobe: done$\|^vkprobe: device 0: name' "$W/vk.log")" 2
chk "vkprobe-only writes no file" "$(cat "$W/vk.nfiles")" 0
echo "workdir $W"; exit $rc

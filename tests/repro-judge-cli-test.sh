#!/bin/bash
# pipeline-repro --expect: the CLI's automatic PASS/FAIL verdict and exit codes on a real bundle (lavapipe). usage: repro-judge-cli-test.sh <pipeline-repro> <repro-judge-unit>
set -u
CLI=${1:?pipeline-repro}; MK=${2:?repro-judge-unit}
W=$(mktemp -d /tmp/repro-judge-cli-XXXXXX); trap 'rm -rf "$W"' EXIT
B=$("$MK" --make-bundle "$W" 2>/dev/null | tail -1); rc=$?
[ -n "$B" ] && [ -d "$B" ] || { echo "SKIP: no bundle (rc=$rc, no Vulkan device?)"; exit 77; }
fail=0
run() {   # name expected_exit expected_text expectation-file-content [extra args]
  local name=$1 want=$2 text=$3 content=$4; shift 4
  printf '%s' "$content" > "$W/exp.txt"
  out=$("$CLI" "$B" --expect "$W/exp.txt" "$@" 2>/dev/null); got=$?
  v=$(echo "$out" | grep '^REPRO-VERDICT:' | head -1)
  if [ "$got" = "$want" ] && echo "$v" | grep -q -- "$text"; then echo "ok   $name: exit $got, $v"; else echo "FAIL $name: exit $got (want $want), verdict line: '$v' (want text '$text')"; fail=1; fi
}
# golden: save attachment 0 of the draw as PPM, then compare against it
"$CLI" "$B" --save-image 0 "$W/g.ppm" >/dev/null 2>&1 || { echo "FAIL --save-image"; fail=1; }
[ -s "$W/g.ppm" ] && head -c 2 "$W/g.ppm" | grep -q P6 || { echo "FAIL golden ppm not written"; fail=1; }
run pass-all 0 "PASS" $'reproduced=1\nbuild_result=0\ndraw=completed\noutput_changed=0\nimage0='"$W"$'/g.ppm\nimage0_tol=0\n'
run fail-wrong-build 1 "FAIL: build_result 0 expected -13" $'build_result=-13\n'
run fail-output-none 1 "FAIL: output changed mask 0x1, expected none" $'draw=completed\noutput_changed=none\n'
# a deliberately wrong golden (one pixel changed)
cp "$W/g.ppm" "$W/bad.ppm"; sz=$(stat -c %s "$W/g.ppm"); printf '\000\377\000' | dd of="$W/bad.ppm" bs=1 seek=$((sz-39)) conv=notrunc 2>/dev/null   # one pixel red -> green
run fail-bad-golden 1 "FAIL: image0: 1 of 4096 pixels differ" $'image0='"$W"$'/bad.ppm\nimage0_tol=0\n'
run error-empty 2 "ERROR" $'# nothing\n'
run error-unknown-key 2 "ERROR: unknown expectation key" $'frobnicate=1\n'
"$CLI" "$B" --expect "$W/nonexistent" >/dev/null 2>&1; [ $? = 2 ] && echo "ok   missing expectation file: exit 2" || { echo "FAIL missing expectation file"; fail=1; }
[ $fail = 0 ] && echo "REPRO-JUDGE-CLI OK" || echo "REPRO-JUDGE-CLI FAILED"
exit $fail

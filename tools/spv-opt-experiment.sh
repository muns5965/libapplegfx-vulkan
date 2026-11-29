#!/bin/bash
# Offline size experiment on one SPIR-V module (no device, no rendering): validates the input, runs a few spirv-opt pipelines and prints
# size / validity / function count for each. Result only says how big the module becomes and whether it stays valid; it does NOT prove the
# optimized module renders the same (use tests/spv-ssa-lavapipe with LAGFX_SSA_TEST_BIG=1 for the SSA promoter's bit-exact comparison).
# usage: tools/spv-opt-experiment.sh module.spv
set -u
in=${1:?usage: $0 module.spv}
command -v spirv-opt >/dev/null && command -v spirv-val >/dev/null || { echo "spirv-opt / spirv-val not found"; exit 2; }
T=--target-env=vulkan1.2
out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
row() { printf '%-34s %10s B  valid=%-3s functions=%s\n' "$1" "$2" "$3" "$4"; }
fn() { spirv-dis "$1" 2>/dev/null | grep -c 'OpFunction '; }
val() { spirv-val --target-env vulkan1.2 "$1" >/dev/null 2>&1 && echo yes || echo no; }
row "original" "$(stat -c%s "$in")" "$(val "$in")" "$(fn "$in")"
run() { local name=$1; shift; if spirv-opt "$T" "$in" "$@" -o "$out/o.spv" 2>"$out/err"; then row "$name" "$(stat -c%s "$out/o.spv")" "$(val "$out/o.spv")" "$(fn "$out/o.spv")"; else row "$name" "-" "-" "spirv-opt failed: $(head -1 "$out/err")"; fi; }
run "spirv-opt -O (inlines everything)" -O
run "spirv-opt -Os" -Os
run "local SSA rewrite + DCE only" --eliminate-local-single-block --eliminate-local-single-store --eliminate-local-multi-store --ssa-rewrite --simplify-instructions --eliminate-dead-code-aggressive --eliminate-dead-branches --merge-blocks
run "DCE + dead branches only" --eliminate-dead-code-aggressive --eliminate-dead-branches --eliminate-dead-functions --eliminate-dead-variables

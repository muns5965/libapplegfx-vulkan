#!/bin/sh
# SPDX-License-Identifier: MIT
# Offline cross-check of the in-process shader-body variants against Khronos SPIRV-Tools (spirv-opt) on a real failing module.
# usage: tools/spv-compare.sh <module.spv> [build dir]   — needs spirv-val, spirv-opt, spirv-dis.
# Prints: words / instructions / capabilities / FConvert / OpQuantizeToF16 / structs / Input+Output+StorageBuffer variables and spirv-val verdict for
#   orig, spirv-opt(simplify + aggressive DCE + dead const/variables/members), spirv-opt -O.
# The in-process chain (M17..M22) is exercised by tests/spv-body-variants-unit.c; this script only supplies the independent SPIRV-Tools reference numbers.
set -eu
in=${1:?module.spv}
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
spirv-opt --simplify-instructions --eliminate-dead-code-aggressive --eliminate-dead-const --eliminate-dead-variables --eliminate-dead-members "$in" -o "$t/khr.spv"
spirv-opt -O "$in" -o "$t/O.spv"
for v in "$in" "$t/khr.spv" "$t/O.spv"; do
  if spirv-val --target-env vulkan1.1spv1.4 "$v" >/dev/null 2>&1; then ok=valid; else ok=INVALID; fi
  d=$(spirv-dis "$v")
  printf '%-10s %s words=%s caps=%s FConvert=%s Quant=%s structs=%s vars=%s\n' "$(basename "$v" .spv | cut -c1-10)" "$ok" "$(( $(wc -c < "$v") / 4 ))" \
    "$(echo "$d" | grep -c OpCapability)" "$(echo "$d" | grep -c OpFConvert)" "$(echo "$d" | grep -c OpQuantizeToF16)" "$(echo "$d" | grep -c OpTypeStruct)" "$(echo "$d" | grep -c ' = OpVariable ')"
done

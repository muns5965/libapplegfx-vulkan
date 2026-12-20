#!/bin/sh
# Host reproduction of the UberCompositeFragment comparison (lagfx SPIR-V vs metal2vulkan SPIR-V vs CPU model, on lavapipe).
# usage: run_uber_compare.sh <dump_dir> <draw_n> <work_dir> <metal2vulkan_cli> <profile.json>     e.g. dump of run 20261220-150709-824, draw 22
set -eu
D=${1:?dump dir}; N=${2:?draw n}; W=${3:?work dir}; CLI=${4:?metal2vulkan cli}; PROF=${5:?profile json}
H=$(dirname "$0"); mkdir -p "$W"
# reproducibility record: converter CLI version and binary hash
echo "metal2vulkan: $("$CLI" --version 2>&1 | head -1) sha256=$(sha256sum "$CLI" | cut -d" " -f1)"
python3 -I "$H/m2v_uber_case.py" "$D" "$N" "$W/case" --m2v-cli "$CLI" --profile "$PROF"
gcc -O1 -ffp-contract=off -Wall -o "$W/m2v_uber_compare" "$H/m2v_uber_compare.c" -lvulkan -lm
VK_ICD_FILENAMES=${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json} "$W/m2v_uber_compare" "$W/case"

#!/bin/sh
# Generates the Adreno -13 test variants of ONE pipefail bundle and writes manifest.tsv.
# Every variant dir is a complete bundle (state + vs.bc/fs.bc copies + vs.spv + fs.spv) that
# examples/pipeline-repro / G7PipeRepro can import unchanged. Variants are de-duplicated by
# SHA-256 of fs.spv (a variant that equals an earlier one is listed with dup_of=, not emitted).
# Value-preserving variants only; inline-including ones are class "inline" and kept apart.
# Host validation (spirv-val --target-env vulkan1.2) says NOTHING about the Adreno driver.
# usage: tools/make-pipefail-variants.sh <build dir> <bundle dir> <out dir>
# SPDX-License-Identifier: MIT
set -u
B=${1:?build dir}; SRC=${2:?bundle dir}; OUT=${3:?out dir}
for t in spirv-opt spirv-val spirv-dis sha256sum; do command -v $t >/dev/null || { echo "missing $t"; exit 2; }; done
for f in "$SRC/fs.spv" "$SRC/vs.spv" "$SRC/state"; do [ -f "$f" ] || { echo "missing $f"; exit 2; }; done
SSA="$B/examples/spv-ssa"; ROWS="$B/examples/reduce-rows"
[ -x "$SSA" ] && [ -x "$ROWS" ] || { echo "missing spv-ssa / reduce-rows in $B/examples"; exit 2; }
TE="--target-env vulkan1.2"
mkdir -p "$OUT"; W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
M="$OUT/manifest.tsv"
printf 'id\tclass\tsha256_16\tbytes\tinstr\tid_bound\tspirv_val\tdup_of\tpasses\tspv_version\n' > "$M"
: > "$W/seen"

emit() { # id class file passes
    id=$1; cls=$2; f=$3; passes=$4
    [ -s "$f" ] || { printf '%s\t%s\t-\t0\t0\t0\tNA\t-\t%s (no output)\t-\n' "$id" "$cls" "$passes" >> "$M"; return; }
    sha=$(sha256sum "$f" | cut -c1-16); bytes=$(wc -c < "$f")
    dis=$(spirv-dis "$f" 2>/dev/null)
    ins=$(printf '%s\n' "$dis" | grep -c ' = Op\|^ *Op')
    bound=$(printf '%s\n' "$dis" | sed -n 's/^; Bound: //p')
    v=""
    for te in vulkan1.2 vulkan1.1spv1.4 vulkan1.1; do
        if spirv-val --target-env $te "$f" >/dev/null 2>"$W/val.err"; then v="$v$te=OK "; else v="$v$te=NO "; fi
    done
    ver=$(od -An -tx4 -j4 -N4 "$f" | tr -d ' ')
    dup=$(awk -v s="$sha" '$1==s{print $2; exit}' "$W/seen")
    if [ -n "$dup" ]; then dup=$dup; else
        echo "$sha $id" >> "$W/seen"; dup=-
        mkdir -p "$OUT/$id"; cp "$SRC/state" "$OUT/$id/state"
        for x in vs.bc fs.bc vs.spv; do [ -f "$SRC/$x" ] && cp "$SRC/$x" "$OUT/$id/$x"; done
        cp "$f" "$OUT/$id/fs.spv"
    fi
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$id" "$cls" "$sha" "$bytes" "$ins" "${bound:-?}" "$v" "$dup" "$passes" "$ver" >> "$M"
}

O=$SRC/fs.spv
emit V00_original orig "$O" "none"
for m in 1 2 4; do "$SSA" "$O" "$W/ssa$m.spv" "$m" >/dev/null 2>&1; n=$(case $m in 1) echo 1;; 2) echo 2;; 4) echo 3;; esac); emit V0${n}_ssa$m ssa "$W/ssa$m.spv" "spv-ssa mode $m"; done
# DYN-C: constant-index dynamic vector access -> CompositeExtract/Insert (reduce-rows row, value-preserving)
mkdir -p "$W/rows"; "$ROWS" "$O" "$W/rows" "" "$SRC/vs.spv" >/dev/null 2>&1
h=$(awk -F'\t' '$2=="R0"{print $1; exit}' "$W/rows/manifest.tsv")
[ -n "$h" ] && emit V04_dynconst dyn "$W/rows/$h.DYN-C.fs.spv" "reduce row DYN-C"
# SSA + DYN-C: DYN-C of the SSA output
if [ -s "$W/ssa1.spv" ]; then
    mkdir -p "$W/rows2"; "$ROWS" "$W/ssa1.spv" "$W/rows2" "" "$SRC/vs.spv" >/dev/null 2>&1
    h2=$(awk -F'\t' '$2=="R0"{print $1; exit}' "$W/rows2/manifest.tsv")
    [ -n "$h2" ] && emit V05_ssa_dynconst ssa+dyn "$W/rows2/$h2.DYN-C.fs.spv" "spv-ssa 1 then DYN-C"
fi
opt() { in=$1; o=$2; shift 2; spirv-opt --target-env=vulkan1.2 "$@" "$in" -o "$o" 2>"$W/opt.err"; }
opt "$O" "$W/compact.spv" --compact-ids;                                      emit V06_compactids opt "$W/compact.spv" "compact-ids"
opt "$O" "$W/dce.spv" --eliminate-dead-code-aggressive;                       emit V07_dce opt "$W/dce.spv" "eliminate-dead-code-aggressive"
opt "$O" "$W/A.spv" --eliminate-local-single-block --eliminate-local-single-store --eliminate-local-multi-store --eliminate-dead-code-aggressive --cfg-cleanup --compact-ids
emit V08_A_ssa_dce_cfg_compact opt "$W/A.spv" "local-single-block,local-single-store,local-multi-store(SSA),dce-aggressive,cfg-cleanup,compact-ids"
opt "$O" "$W/C.spv" --eliminate-local-single-block --eliminate-local-single-store --eliminate-local-multi-store --eliminate-dead-code-aggressive --cfg-cleanup --eliminate-dead-inserts --eliminate-insert-extract --ccp --redundancy-elimination --remove-duplicates --compact-ids
emit V09_C_extended opt "$W/C.spv" "A + dead-inserts,insert-extract,ccp,redundancy-elimination,remove-duplicates"
opt "$O" "$W/Os.spv" -Os;                                                     emit V10_Os inline "$W/Os.spv" "spirv-opt -Os (includes inlining)"
opt "$O" "$W/O.spv" -O;                                                       emit V11_O inline "$W/O.spv" "spirv-opt -O (includes inlining)"
# SPIR-V 1.3 downgrade (existing lagfx_spv_variant_downgrade13, not a header edit); only where applicable
VAR="$B/examples/spv-variant"
dg() { id=$1; in=$2; [ -s "$in" ] || return; if "$VAR" "$in" v "$W/$id.spv" >"$W/dg.out" 2>&1; then emit "$id" dg13 "$W/$id.spv" "downgrade13 of $(basename "$in" .spv)"; if [ -d "$OUT/$id" ] && "$VAR" "$SRC/vs.spv" v "$W/$id.vs.spv" >/dev/null 2>&1; then cp "$W/$id.vs.spv" "$OUT/$id/vs.spv"; fi; else printf '%s\tdg13\t-\t0\t0\t0\tNA\t-\tdowngrade13 not applicable: %s\t-\n' "$id" "$(tr '\n' ' ' < "$W/dg.out" | cut -c1-80)" >> "$M"; fi; }
dg V12_dg13_orig "$O"; dg V13_dg13_ssa1 "$W/ssa1.spv"; dg V14_dg13_dynconst "$W/rows/$h.DYN-C.fs.spv"
# inline + CompactIds (separates ID bound from instruction growth)
opt "$W/Os.spv" "$W/Os_c.spv" --compact-ids; emit V15_Os_compact inline "$W/Os_c.spv" "-Os then compact-ids"
opt "$W/O.spv" "$W/O_c.spv" --compact-ids;   emit V16_O_compact inline "$W/O_c.spv" "-O then compact-ids"
echo "variants: $(awk -F'\t' 'NR>1 && $8=="-"' "$M" | wc -l) unique of $(($(wc -l < "$M") - 1)) rows -> $M"

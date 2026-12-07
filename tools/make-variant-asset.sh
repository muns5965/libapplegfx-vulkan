#!/bin/sh
# Packs variant sets (tools/make-pipefail-variants.sh output dirs) into the APK asset pipefail_variants.zip.
# Each set gets a prefix (device tag) so the same shader variant keeps SEPARATE rows per bundle/pipeline state.
# asset-manifest.tsv is computed from the files actually packed: id, fs/vs/state sha256_16, spirv version, source bundle, class.
# usage: tools/make-variant-asset.sh <out.zip> <prefix>=<variants dir>[:<source bundle name>] ...   (inline -O/-Os originals skipped: compact-ids variants carry them)
# SPDX-License-Identifier: MIT
set -eu
OUT=${1:?out.zip}; shift
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; mkdir -p "$W/a"
H() { sha256sum "$1" | cut -c1-16; }
printf 'id\tfs_sha16\tvs_sha16\tstate_sha16\tspv_version\tsource\tclass\n' > "$W/a/asset-manifest.tsv"
for arg in "$@"; do
    pre=${arg%%=*}; rest=${arg#*=}; dir=${rest%%:*}; src=${rest#*:}; [ "$src" = "$rest" ] && src=-
    for d in "$dir"/V*/; do
        d=${d%/}; v=$(basename "$d")
        case $v in V10_Os|V11_O) continue;; esac
        id=${pre}_$v; mkdir -p "$W/a/$id"; cp "$d/state" "$d/vs.spv" "$d/fs.spv" "$W/a/$id/"
        cls=$(awk -F'\t' -v i="$v" '$1==i{print $2}' "$dir/manifest.tsv")
        ver=$(od -An -tx4 -j4 -N4 "$d/fs.spv" | tr -d ' ')
        printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$id" "$(H "$d/fs.spv")" "$(H "$d/vs.spv")" "$(H "$d/state")" "$ver" "$src" "$cls" >> "$W/a/asset-manifest.tsv"
    done
done
rm -f "$OUT"; (cd "$W/a" && zip -qr "$OUT" .); echo "$(($(wc -l < "$W/a/asset-manifest.tsv") - 1)) variants -> $OUT"

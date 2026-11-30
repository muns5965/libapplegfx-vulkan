#!/bin/sh
# usage: run_layout_diff.sh <layout-old> <layout-new>: the sizeof/offsetof/enum dumps of the original and the current header must be identical.
set -e
"$1" > "${MESON_BUILD_ROOT:-.}/abi-layout-old.txt"
"$2" > "${MESON_BUILD_ROOT:-.}/abi-layout-new.txt"
diff -u "${MESON_BUILD_ROOT:-.}/abi-layout-old.txt" "${MESON_BUILD_ROOT:-.}/abi-layout-new.txt"
echo "layout identical: $(wc -l < "${MESON_BUILD_ROOT:-.}/abi-layout-old.txt") lines"

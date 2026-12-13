#!/bin/sh
# Regenerates *.air.bc from the HAND-WRITTEN *.ll in this directory, NOT Apple output. They are AIR-level analogues of the Henge Reference Test stage-3 shaders
# (s3_fill, s3_fbf), used by tests/metal-ref-airpath-lavapipe.c as tier H ("hand-written AIR through the REAL translator"); tier R (Apple-compiled AIR of the real s3_*.metal)
# needs a macOS CI artifact, see docs/air-translation-path-comparison-plan-2026-12.md.
# Usage: tests/fixtures/metalref-air/gen-metalref-air.sh   (needs llvm-as; the .ll and .air.bc files are committed)
set -eu
cd "$(dirname "$0")"
for f in *.ll; do llvm-as "$f" -o "${f%.ll}.air.bc"; done

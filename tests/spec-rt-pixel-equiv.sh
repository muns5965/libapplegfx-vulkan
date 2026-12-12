#!/bin/sh
# Pixel equivalence of RUNTIME-specialized A2Xghfc fragment modules against the original uber module, on lavapipe (spv-pixel-equiv: 2 colour attachments, 3 seeds x 3 profiles of
# synthetic inputs, framebuffer-fetch inputs, the draw's Buffer0 config = the config under test).
#   usage: spec-rt-pixel-equiv.sh <air-pair-translate> <spv-pixel-equiv> <fixtures dir> <spv-match-ia-bindings.py>
# Configs: one the pre-built table covers (Y700 capture), K-C and K-A (Y700 keys the table has no module for), K-C with only unmasked bytes changed (the cached module of the first
# serves it), and K-B (the rejected s03 key). Pass = every comparison bit-identical, EXCEPT K-B: its known deviation (2^-11 on fmt97, i.e. one half-float step) is accepted, nothing
# larger (lavapipe turns a direct f32 -> f16 -> f32 OpFConvert chain into a truncation, the original reaches the same value through its dispatch loop).
# Exit 77 = tools / Vulkan device missing.
PT=$1; EQ=$2; FX=$3; PY=$4
[ -x "$PT" ] && [ -x "$EQ" ] && [ -f "$FX/uber_a2xghfc_231501.air.bc" ] || { echo "SKIP: tools missing"; exit 77; }
command -v python3 >/dev/null || { echo "SKIP: python3 missing"; exit 77; }
W=$(mktemp -d) || exit 77
trap 'rm -rf "$W"' EXIT
B="$FX/a2xghfc-spec-rt"
cp "$B/vs.bc" "$B/state" "$W/"; cp "$FX/uber_a2xghfc_231501.air.bc" "$W/fs.bc"
export LAGFX_NARROW_INT64=1
"$PT" "$W/vs.bc" "$W/fs.bc" "$W/orig" >"$W/orig.log" 2>&1 || { echo "FAIL: original pair did not translate"; tail -5 "$W/orig.log"; exit 1; }
cp "$W/orig.vs.spv" "$W/vs.spv"; cp "$W/orig.fs.spv" "$W/fs.spv"   # the bundle dir spv-pixel-equiv wants (pipeline state + the original pair)
OSZ=$(stat -c %s "$W/orig.fs.spv")
bad=0
run() {   # name hex tolerance(0 = bit-identical)
    N=$1; HEX=$2; TOL=$3
    "$PT" "$W/vs.bc" "$W/fs.bc" "$W/$N" --spec "$HEX" >"$W/$N.tr.log" 2>&1 || { echo "FAIL $N: specialized pair did not translate: $(grep '^spec' "$W/$N.tr.log")"; bad=1; return; }
    python3 -I "$PY" "$W/orig.fs.spv" "$W/$N.fs.spv" "$W/$N.fs.m.spv" >/dev/null || { echo "FAIL $N: binding match"; bad=1; return; }
    if command -v spirv-val >/dev/null && ! spirv-val --target-env vulkan1.2 "$W/$N.fs.m.spv" >/dev/null 2>&1; then echo "FAIL $N: spirv-val rejects the specialized module"; bad=1; return; fi
    SZ=$(stat -c %s "$W/$N.fs.m.spv")
    "$EQ" "$W" "$W/orig.vs.spv" "$W/orig.fs.spv" "$W/$N.vs.spv" "$W/$N.fs.m.spv" --cfg0 "$HEX" --allow-subset >"$W/$N.eq.log" 2>&1
    RC=$?
    SUM=$(grep '^SUMMARY' "$W/$N.eq.log" | sed 's/SUMMARY: //')
    MAXD=$(echo "$SUM" | sed -n 's/.*worst max-abs-diff \([0-9.e+-]*\),.*/\1/p')
    NT=$(grep '^NON-TRIVIAL' "$W/$N.eq.log" | sed 's/.*: //')
    echo "INFO $N: module $SZ bytes (original $OSZ), $SUM; non-trivial: $NT"
    if echo "$SUM" | grep -q 'draw failures [1-9]' || [ "$RC" -ge 2 ]; then echo "FAIL $N: draw failure / harness error (rc $RC)"; bad=1; return; fi
    if [ "$TOL" = 0 ]; then [ "$RC" = 0 ] || { echo "FAIL $N: not pixel-identical to the original"; bad=1; }
    else awk -v d="$MAXD" -v t="$TOL" 'BEGIN{exit !(d+0 <= t+0)}' || { echo "FAIL $N: deviation $MAXD above the accepted $TOL"; bad=1; }; fi
    [ "$SZ" -lt 16384 ] || { echo "FAIL $N: specialized module $SZ bytes"; bad=1; }
}
TABLE=0000000000000000000000000000ff000000000000000000000000000000ff000000030000000100010000000000000000000000
KC=1500000000000000000000000101ff000000000000000000000000000000ff000001030001010100000000010000000000000000
KC2=1500000000000000000000000101ff000000000000000000000000000000ff00000103000101010000000001000000000000803f
KA=0100000000000000000000000101ff000000000000000000000000000000ff0000013b0001000000000000010000000000000000
KB=0000000000000000000000000000ff000000000000000000000000000000ff0000003b0000010000010000010000000000bf4100
run table  $TABLE 0
run kc     $KC    0
run kc_unm $KC2   0
run ka     $KA    0
run kb     $KB    0.000488282
[ "$bad" = 0 ] && echo "PASS spec-rt-pixel-equiv" || echo "FAIL spec-rt-pixel-equiv"
exit $bad

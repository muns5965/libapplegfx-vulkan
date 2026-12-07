#!/bin/sh
# AIR-level specialization of the A2Xghfc uber-shader for one captured 52-byte Buffer0 config.
# usage: air-specialize.sh <vs.bc> <fs.bc> <52B-hex> <out-prefix>   -> <prefix>.air.bc, <prefix>.fs.spv (product binding ranges, original resource contract), <prefix>.vs.spv
# HOST EXPERIMENT ONLY (LLVM 18 opt/as). Folds: Buffer0 loads -> constants; air.any(all-false constant) -> false
# Needs <dir of fs.bc>/fs.spv = the original product-translated module (for the input-attachment numbering).
# (exact rule: any() of an all-zero vector is false; nothing else is folded). Not wired into the product.
# SPDX-License-Identifier: MIT
set -eu
VS=${1:?vs.bc}; FS=${2:?fs.bc}; HEX=${3:?hex}; PRE=${4:?out-prefix}; OUTBC=$PRE.air.bc
TR=${AIR_PAIR_TRANSLATE:-$(dirname "$0")/../../builddir/examples/air-pair-translate}
D=$(dirname "$0"); W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
llvm-dis-18 "$FS" -o "$W/a.ll"
python3 -I "$D/air-fold-config.py" "$W/a.ll" "$W/b.ll" "$HEX" "$PRE.mask.hex"
sed -i 's/^target triple = "air64[^"]*"/target triple = "x86_64-unknown-linux-gnu"/' "$W/b.ll"   # opt-18 rejects air64
P='function(instcombine,sccp,simplifycfg,dce)'
cp "$W/b.ll" "$W/c.ll"
for i in 1 2 3; do opt-18 -S -passes="$P" "$W/c.ll" -o "$W/c2.ll"; mv "$W/c2.ll" "$W/c.ll"; done
python3 -I - "$W/c.ll" <<'PY'
import re,sys
p=sys.argv[1]; s=open(p).read()
# only constant all-false operands; replaces the call result by a constant-false compare
s,n=re.subn(r'(%\d+) = (?:tail )?call i1 @air\.any\.v\dN?i1\(<\d x i1> zeroinitializer\)[^\n]*'.replace('v\\dN?','v\\d'),
            r'\1 = icmp ne i1 0, 0',s)
open(p,'w').write(s); print('air.any folded',n)
PY
for i in 1 2 3; do opt-18 -S -passes="$P" "$W/c.ll" -o "$W/c2.ll"; mv "$W/c2.ll" "$W/c.ll"; done
opt-18 -S -passes=globaldce "$W/c.ll" -o "$W/d.ll"
T=$(llvm-dis-18 "$FS" -o - | sed -n 's/^target triple = //p')
sed -i "s|^target triple = .*|target triple = $T|" "$W/d.ll"
llvm-as-18 "$W/d.ll" -o "$OUTBC"
LAGFX_KEEP_UNUSED_BUFFER_ARGS=1 "$TR" "$VS" "$OUTBC" "$PRE" > "$W/translate.log" || { cat "$W/translate.log"; echo "air-pair-translate failed (collision or contract map failure)"; exit 1; }
grep -E "^contract|collisions|^==.*contract" "$W/translate.log" > "$PRE.contract.txt"
# input attachments: same binding numbers (by role) as the original so one pipeline layout serves both modules (harness only; the host identifies them by role)
python3 -I "$D/spv-match-ia-bindings.py" "$(dirname "$FS")/fs.spv" "$PRE.fs.spv" "$PRE.fs.spv" >/dev/null
spirv-val --target-env vulkan1.2 "$PRE.fs.spv" && echo "spirv-val ok"

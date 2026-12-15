#!/bin/sh
# regenerate p1half_spv.h: fragment words = output of the REAL lagfx translator for tests/fixtures/p1_half_run.air.bc (via the test's P1_SPV_OUT hook),
# vertex words = VERT_SPV of tests/air2spv-run-vert.h.   usage: gen-p1.sh <meson build dir with tests/p1-r32uint-half-lavapipe built>
set -e
cd "$(dirname "$0")"
T=$(mktemp); P1_SPV_OUT=$T "${1:?build dir}/tests/p1-r32uint-half-lavapipe" >/dev/null 2>&1 || true
test -s "$T" || { echo "no SPIR-V written (is the test built?)"; exit 1; }
python3 -I - "$T" <<'PY'
import re,struct,sys
vw=re.search(r'static const uint32_t VERT_SPV\[\] = \{(.*?)\};',open('../../tests/air2spv-run-vert.h').read(),re.S).group(1).strip()
spv=open(sys.argv[1],'rb').read(); assert len(spv)%4==0
fw=struct.unpack('<%dI'%(len(spv)//4),spv)
f=lambda ws:'\n'.join('    '+', '.join('0x%08x'%w for w in ws[i:i+8])+',' for i in range(0,len(ws),8))
open('p1half_spv.h','w').write('''/* P1 same-input probe data (SPDX-License-Identifier: MIT). Do not edit: regenerate with tools/gpu-compat/gen-p1.sh.
 * p1_vert: the shared full-screen-triangle vertex shader of tests/air2spv-run-vert.h (Location 0 = fragment position of an 8 x 8 target).
 * p1_frag: the output of the REAL lagfx AIR->SPIR-V translator for tests/fixtures/p1_half_run.air.bc (hand-written AIR, not Apple output): the texture is declared texture2d<half, sample>. */
static const uint32_t p1_vert[] = {
    %s
};
static const uint32_t p1_frag[] = {
%s
};
''' % (vw.replace('\n','\n    '), f(fw)))
PY
rm -f "$T"

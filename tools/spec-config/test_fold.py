import re
import subprocess,sys,re,os,tempfile
d=os.path.dirname(os.path.abspath(__file__))
def run(body):
    with tempfile.TemporaryDirectory() as t:
        i=os.path.join(t,'i.spvasm'); o=os.path.join(t,'o.spvasm')
        open(i,'w').write(body); subprocess.check_call([sys.executable,os.path.join(d,'fold-u8-ops.py'),i,o],stdout=subprocess.DEVNULL); return open(o).read()
HDR="""%b = OpTypeBool
%u8 = OpTypeInt 8 0
%u32 = OpTypeInt 32 0
""".replace('%b','%1').replace('%u8','%2').replace('%u32','%3')
def case(v,expect):
    body=HDR+"%10 = OpConstant %3 VAL\n%11 = OpFunction %1 None %1\n%12 = OpLabel\n%13 = OpUConvert %2 %10\nOpReturn\nOpFunctionEnd\n".replace("VAL",str(v))
    out=run(body)
    consts=re.findall(r'%\d+ = OpConstant %2 (\d+)',out)
    assert str(expect) in consts,(v,expect,consts)
for v,e in [(59,59),(255,255),(256,0),(300,44),(65536+7,7)]: case(v,e)
# logical + select + null
body=HDR+"%10 = OpConstant %2 3\n%11 = OpConstant %2 3\n%12 = OpConstantNull %2\n%20 = OpFunction %1 None %1\n%21 = OpLabel\n%22 = OpIEqual %1 %10 %11\n%23 = OpIEqual %1 %12 %10\n%24 = OpLogicalNot %1 %23\n%25 = OpLogicalAnd %1 %22 %24\n%26 = OpSelect %2 %25 %10 %12\nOpBranchConditional %25 %30 %31\nOpFunctionEnd\n"
out=run(body); assert 'OpConstantTrue' in out
cb=[l for l in out.split('\n') if 'OpBranchConditional' in l]
assert cb and all(re.search(r'OpBranchConditional %\d+ ',l) for l in cb)
tid=re.search(r'(%\d+) = OpConstantTrue',out).group(1)
assert cb[0].split()[1]==tid, (cb[0],tid)   # branch condition must be the folded constant true
assert '%22' not in cb[0] and '%25' not in cb[0]
print('fold-u8-ops tests ok')

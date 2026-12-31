from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j25-cooperative-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J25_COOPERATIVE_2026_12_12.json'


if not __debug__:
    raise RuntimeError('Enable validation assertions')
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
previous=Path(spec['prior']['path'])
assert ref(previous)==spec['prior'] and read(previous)['head']==spec['head']
assert read(previous)['status']=='PASS_COMMITTED_J25_INGRESS'
proof=previous.parent/'verification.json'
assert ref(proof)==read(previous)['verification']
artifacts=[ref(b/'registration.json')]
for name,cmd in zip(spec['steps'],spec['commands']):
    args=cmd.split()
    if name!='build':
        args[0]=str(b/args[0])
        args[-1]=str(b/(name+'.json'))
        artifacts.extend([ref(Path(args[0])),ref(Path(args[-1]))])
    outcome=b/(name+'.outcome.json')
    result=read(outcome)
    assert result['command']==args and result['exit_code']==0
    assert 0<result['seconds']<=(1800 if name=='build' else 300)
    artifacts.extend([ref(outcome),ref(b/(name+'.log'))])

def baseline(name):
    old=previous.parent/name
    assert ref(old) in read(proof)['artifacts']
    return read(old)

assert read(b/'storage.json')==baseline('storage.json')
owner=read(b/'owner.json')
case=owner.pop('cooperative')
assert owner==baseline('owner.json')
assert case['frames']==128 and case['outside_rejected'] and case['revision_rejected']
# Enumerate each origin and each offset independently of the rectangle
# projection. Overlap affects callbacks but cannot create extra keys.
requests=[(x+dx,y,z+dz) for x in range(-1,2) for z in range(-1,1)
          for dx in (-1,0,1) for dz in (-1,0,1) for y in range(-17//16,31//16+1)]
assert case['requests']==2+case['frames']*len(requests)
assert case['patch']==len(set(requests))==80
keys=set(requests)|{(-20,0,-20),(20,1,20),(42,4,43)}
assert case['coordinates']==len(keys)==83
assert 0<case['retained']<=case['bound']
ops=(r/'src/World/Core/WorldCooperativeOps.cpp').read_text()
assert ops.count('CooperativeDirtyPatch(Gen.GenPatchMinX, Gen.GenPatchMaxX, Gen.GenPatchMinZ,')==2
assert ops.count('.Apply(*world.MeshService);')>=2
status='PASS_J25_COOPERATIVE_PASS_ONLY'
v=dict(status=status,source=reg['source']['sha256'],contract=ref(contract),
       cooperative=case,J25_complete=False,artifacts=artifacts)
out=b/'verification.json'
if out.exists():
    assert read(out)==v
else:
    save(out,v)
print(status)

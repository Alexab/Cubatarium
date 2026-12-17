from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j25-ingress-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J25_INGRESS_2026_12_12.json'


if not __debug__:
    raise RuntimeError('Enable validation assertions')
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
previous=Path(spec['prior']['path'])
assert ref(previous)==spec['prior'] and read(previous)['head']==spec['head']
assert read(previous)['status']=='PASS_COMMITTED_J25_RESERVE'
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

storage=read(b/'storage.json')
assert storage.pop('ingress')==[2,1,1,1,1]
assert storage==baseline('storage.json')
owner=read(b/'owner.json')
rows=owner.pop('terrain')
assert owner.pop('terrain_overflow_rejected') and owner==baseline('owner.json')
assert len(rows)==5
known=set()
for row,(x,z,mode_expected) in zip(rows,[(-4,7,0),(-4,7,1),(-4,7,1),(4,-7,2),(4,-7,0)]):
    low,high,neighbors,mode,start,calls,total,post,limit,observed=row
    assert mode==mode_expected and start==len(known)
    extent=range(-1,2) if neighbors else [0]
    keys={(x+dx,y,z+dz) for dx in extent for dz in extent
          for y in range(low//16,high//16+1) if low<=high}
    assert calls==len(keys) and total==start+len(keys)
    known.update(keys)
    assert post==len(known) and 0<observed<=limit
assert [x[5] for x in rows]==[4,36,36,18,0] and len(known)==54
status='PASS_J25_SIGNED_INGRESS_ONLY'
v=dict(status=status,source=reg['source']['sha256'],contract=ref(contract),
       terrain=rows,J25_complete=False,artifacts=artifacts)
out=b/'verification.json'
if out.exists():
    assert read(out)==v
else:
    save(out,v)
print(status)

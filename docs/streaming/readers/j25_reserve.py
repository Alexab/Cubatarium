from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j25-reserve-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J25_RESERVE_2026_12_12.json'


if not __debug__:
    raise RuntimeError('Enable validation assertions')
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
previous=Path(spec['prior']['path'])
assert ref(previous)==spec['prior'] and read(previous)['head']==spec['head']
assert read(previous)['status']=='PASS_COMMITTED_J25_INTERVAL'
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
# Require the entire previously checked D01-D08 and six-interval report.
assert ref(b/'storage.json')['sha256']==next(item['sha256'] for item in
    read(proof)['artifacts'] if Path(item['path']).name=='storage.json')
q=read(b/'owner.json')
assert q['status']=='PASS_SCOPED_ACTUAL_CACHE_DIRTY_BRIDGE' and q['failures']==0
assert q['present']==4095 and q['cells']==12 and q['metadata_requests']==0
assert q['after']==q['before']-q['replaced_old_buffers']+q['ordinary_new_buffers']
assert q['retired'] and q['no_demand'] and not q['global_cardinality_qualified']
assert q['signed_retirement_reentry'] and q['retained_capacity']==2000
assert len(q['profiles'])==12
assert [x[5] for x in q['profiles']]==[1,240,800,320,1200,280,480,2000,1200,100,0,0]
last=None
for base,lower,trigger,pressure,pending,requested,busy,pre,post,coords,actual,limit in q['profiles']:
    assert busy==(pressure>=1 or (trigger>0 and pending>=trigger))
    assert requested==max(0,min(base,lower) if busy and lower>0 else base)
    assert (last is None or pre==last) and post==max(pre,requested)
    assert coords==2 and 0<actual<=limit
    last=post
status='PASS_J25_RESERVE_CACHE_ONLY'
v=dict(status=status,source=reg['source']['sha256'],contract=ref(contract),
       profiles=q['profiles'],J25_complete=False,artifacts=artifacts)
out=b/'verification.json'
if out.exists():
    assert read(out)==v
else:
    save(out,v)
print(status)

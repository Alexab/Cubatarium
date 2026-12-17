from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j25-relight-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J25_RELIGHT_R2_2026_12_12.json'


if not __debug__:
    raise RuntimeError('Enable validation assertions')
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
previous=Path(spec['prior']['path'])
assert ref(previous)==spec['prior'] and read(previous)['head']==spec['head']
assert read(previous)['status']=='PASS_COMMITTED_J25_COOPERATIVE'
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
assert read(b/'owner.json')==baseline('owner.json')
for fail in spec['failure']:
    assert ref(Path(fail['path']))==fail
assert read(b.parent/'j25-relight-r1/light.json')['exception']=='unsupported Dirty light inputs'
light=read(b/'light.json')
assert light['dirty_ground_endpoint']==2**31-1
flow=read(b/'flow.json')
for q,prefix,count in [(light,'Q',4),(flow,'K',8)]:
    assert q['status'].startswith('PASS') and 'exception' not in q
    assert [(c['id'],c['passed']) for c in q['cases']]==[(prefix+'%02d'%i,True) for i in range(1,count+1)]
def band(profile):
    lo,hi,sea=profile
    assert lo<=hi
    start=max(lo,sea-16)
    stop=min(hi,sea+32)
    return 0 if start>stop else stop//16-start//16+1

drains=light['dirty_drains']
assert len(drains)==2 and [x['examined'] for x in light['entry_passes']]==[1,0]
assert light['install_domain']['allocations']==0
for row in drains:
    n=row['targets']
    g=row['positions']
    assert row['outputs']<=n and row['grounds']<=g
    assert row['coordinates']==sum(row['pre'])+35*n+g*(1+band(row['profile']))
    assert row['requests']<=row['coordinates'] and 0<row['actual']<=row['bound']
assert drains[0]['grounds']==1 and drains[1]['outputs']==drains[1]['grounds']==0
direct=flow['dirty_light']
assert direct['empty']==3*(band(flow['boundary_complete']['profile'])+1)
assert direct['batch']==32+direct['empty']
assert direct['plan']==1+flow['boundary_plan']['sections']
assert 0<direct['actual']<=direct['bound']
assert sum(direct['calls'])+sum(x['requests'] for x in drains)>0
status='PASS_J25_RELIGHT_PASS_ONLY'
v=dict(status=status,source=reg['source']['sha256'],contract=ref(contract),
       drains=drains,direct=direct,J25_complete=False,artifacts=artifacts)
out=b/'verification.json'
if out.exists():
    assert read(out)==v
else:
    save(out,v)
print(status)

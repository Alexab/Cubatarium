from pathlib import Path
import json,sys,hashlib,subprocess
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/j25-storage-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_J25_STORAGE_2026_12_12.json'


if not __debug__:
    raise RuntimeError("Enable validation assertions")
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot

spec=read(contract)
reg=read(b/'registration.json')
assert reg['contract']==ref(contract) and reg['source']==source_snapshot(r)
for key in ('prior','P1','parent'):
    assert ref(Path(spec[key]['path']))['sha256']==spec[key]['sha256']
prior=read(Path(spec['prior']['path']))
assert prior['head']==spec['head'] and prior['status']=='PASS_COMMITTED_R24_P3'
exe=b/'chunk_dirty_storage_source_test.exe'
for name,cmd,timeout in [('build',spec['commands'][0].split(),1800),
                         ('storage',[str(exe),str(b/'storage.json')],300)]:
    result=read(b/(name+'.outcome.json'))
    assert result['command']==cmd and result['exit_code']==0 and 0<result['seconds']<=timeout

q=read(b/'storage.json')
assert q['status']=='PASS_SCOPED_DIRTY_BACKING_REQUIRES_OWNER_BRIDGE'
assert q['failures']==0 and q['global_cardinality_qualified'] is False
assert q['boundary_checks']==[True]*3 and q['boundary']['ordinary']==q['boundary']['requested']
assert [(x['id'],x['passed']) for x in q['cases']]==[('D%02d'%i,True) for i in range(1,9)]
faults=q['cases'][5]['detail']
assert faults['prefixes']==len(faults['refusals'])==8
for i,f in enumerate(faults['refusals']):
    assert f['offset']==i and f['retired'] and 0<f['partial']<=f['retry']

def row(i,n,capacity):
    raw=capacity*(12 if i<3 else 16)
    buf=raw+39*(raw>=4096)
    return [n,capacity,buf,buf+(0 if i<3 else (n+1)*(40 if i==11 else 32))]

assert [x['reserve'] for x in q['intervals']]==[0,256,320,341,342,4096]
results=[]
for x in q['intervals']:
    pre=x['before']['cells']
    assert x['additional']==257 and x['coordinates']==259
    assert [pre[i]['elements'] for i in (0,1,8,9)]==[0,0,1,1]
    assert x['first']['cells'][0]['elements']==x['remesh']['cells'][1]['elements']==257
    if x['reserve']==256:
        assert x['first']['cells'][3]['capacity']==2048
    # 259 keys allow the 256 -> 2048 transition, even if a given
    # history actually skipped the intermediate bucket count.
    limits=[]
    for i in range(12):
        reserve=x['reserve'] if i in (0,1,2,3,5,7,8,9) else 0
        capacity=max(reserve,388 if i<2 else 259) if i<3 else max(2048,reserve)
        limits.append(row(i,259,capacity))
    assert limits==x['limits']
    assert sum(c[3] for c in limits)==x['retained']
    assert x['retained']+max(c[2] for c in limits)==x['transient']>=x['peak']
    for state in ('before','first','remesh','cleared'):
        snap=x[state]
        assert snap['complete'] and snap['present']==4095 and len(snap['cells'])==12
        assert sum(c['requested'] for c in snap['cells'])==snap['requested']<=x['peak']
        for i,c in enumerate(snap['cells']):
            actual=row(i,c['elements'],c['capacity'])
            assert actual[2:]==[c['buffer_requested'],c['requested']]
            assert all(a<=bound for a,bound in zip(actual,limits[i]))
            if state=='cleared':
                assert not c['elements'] and c['capacity']==x['remesh']['cells'][i]['capacity']
    results.append({k:x[k] for k in ('reserve','coordinates','retained','transient','peak')})
status='PASS_J25_INTERVAL_STORAGE_ONLY'
v=dict(status=status,source=reg['source']['sha256'],contract=ref(contract),
       intervals=results,refusals=8,J25_complete=False,artifacts=[ref(b/name) for name in
       ('registration.json','build.outcome.json','storage.outcome.json','build.log',
        'storage.log',exe.name,'storage.json')])
out=b/'verification.json'
if out.exists():
    assert read(out)==v
else:
    save(out,v)
print(status)

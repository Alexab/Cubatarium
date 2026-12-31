from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a03-workers-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A03_WORKERS_R2_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
paths=["src/WorldGen/Core/CatalogWorkerSources.h","src/Test/CatalogWorkerSourcesFixture.h","src/Test/CooperativeTerrainLifecycleSourceFixture.h","src/Test/WorldOwnedStorageTest.cpp"]
def fixtures():return [ref(r/k) for k in paths]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
if not __debug__:raise RuntimeError('requires assertions')
assert reg==read(b/'registration.json')
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A08_MAPPING'
refs=[ref(b/'registration.json')]
reports={}
assert list(spec['commands'])==['build','workers','profile','repeat']
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build':
  flag='--terrain-queue-profile' if name=='profile' else '--catalog-worker-sources'
  assert cmd==['build/desktop-msvc/Release/world_owned_storage_test.exe',flag,str(b/(name+'.json'))]
  refs.append(ref(Path(cmd[-1])))
  reports[name]=read(Path(cmd[-1]))
for item in [spec['previous']['contract'],*spec['previous']['artifacts']]:assert ref(Path(item['path']))==item
s=reports['workers']
assert s==reports['repeat'] and s['status']=='PASS'
p=s['counts']
assert p['worlds']==2 and p['shared_roots']==32 and not p['whole_domain']
assert p['workers']>=p['pools']>=6 and p['retired_pools']>=2
assert p['workers']>p['cancelled_workers']==p['reset_workers']+p['cooperative']
assert 1<=p['cooperative']<=4 and p['coop_roots']==4*(3*p['cooperative']+1)
assert p['mesh']>=11 and p['relight']>=3 and p['returned_relight']==1
assert p['completed_roots']==2*p['mesh']+p['relight']
previous=Path(read(prior)['receipt']['path'])
assert ref(previous)==read(prior)['receipt']
assert reports['profile']['status']=='PASS' and reports['profile']['profile']==read(previous)['result']['profile']
refs.extend([ref(previous),ref(r/'build/desktop-msvc/Release/world_owned_storage_test.exe')])
v=dict(status='PASS_A03_WORKERS',result=dict(counts=p,repeat_identical=True,member_inputs=['T01','T04','RQ01','RQ02','RQ03'],whole_owner_domain=False),refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])

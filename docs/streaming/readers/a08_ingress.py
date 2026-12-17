from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a08-ingress-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A08_INGRESS_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
paths=["src/World/Streaming/TerrainQueueIngress.h","src/Test/TerrainQueueIngressFixture.h","src/Test/CooperativeTerrainLifecycleSourceFixture.h","src/Test/WorldOwnedStorageTest.cpp"]
def fixtures():return [ref(r/k) for k in paths]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
if not __debug__:raise RuntimeError('requires assertions')
assert reg==read(b/'registration.json')
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A08_STORAGE'
refs=[ref(b/'registration.json')]
reports={}
assert list(spec['commands'])==['build','ingress','storage','repeat']
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build':
  flag='--terrain-queue-storage' if name=='storage' else '--terrain-queue-ingress'
  assert cmd==['build/desktop-msvc/Release/world_owned_storage_test.exe',flag,str(b/(name+'.json'))]
  refs.append(ref(Path(cmd[-1])))
  reports[name]=read(Path(cmd[-1]))
s=reports['ingress']
assert s==reports['repeat'] and s['status']=='PASS'
assert s['faces']==3 and s['signed_seed_limit']==606
row=s['disk']
assert row['seed_limit']==row['primary']+9 and row['primary']>=1
assert row['seed_before']==0 and row['seed_after']==row['shore_after']==1
doc=Path(read(prior)['receipt']['path'])
assert ref(doc)==read(prior)['receipt']
assert reports['storage']['status']=='PASS' and reports['storage']['rows']==read(doc)['result']['rows']
refs.append(ref(doc))
v=dict(status='PASS_A08_INGRESS',result=dict(ingress=s,repeat_identical=True,storage_profiles=len(reports['storage']['rows'])),refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])

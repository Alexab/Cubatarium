from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a08-profile-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A08_PROFILE_R2_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
paths=["src/World/Streaming/TerrainQueueProfile.h","src/Test/TerrainQueueProfileFixture.h","src/Test/CooperativeTerrainLifecycleSourceFixture.h","src/Test/WorldOwnedStorageTest.cpp"]
def fixtures():return [ref(r/k) for k in paths]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
if not __debug__:raise RuntimeError('requires assertions')
assert reg==read(b/'registration.json')
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A08_INGRESS'
refs=[ref(b/'registration.json')]
reports={}
assert list(spec['commands'])==['build','profile','ingress','storage','repeat']
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build':
  flag='--terrain-queue-'+('profile' if name=='repeat' else name)
  assert cmd==['build/desktop-msvc/Release/world_owned_storage_test.exe',flag,str(b/(name+'.json'))]
  refs.append(ref(Path(cmd[-1])))
  reports[name]=read(Path(cmd[-1]))
for item in [spec['previous']['contract'],*spec['previous']['artifacts']]:assert ref(Path(item['path']))==item
s=reports['profile']
assert s==reports['repeat'] and s['status']=='PASS'
p=s['profile']
assert p['small']==p['retired']==8 and p['face_limit']>p['accepted']==41 and p['refused_then_resumed']==33
assert p['transient']>p['retained']>0
doc=Path(read(prior)['receipt']['path'])
assert ref(doc)==read(prior)['receipt'] and reports['ingress']==read(doc)['result']['ingress']
old=Path(read(doc)['prior']['path'])
assert ref(old)==read(doc)['prior']
storage=Path(read(old)['receipt']['path'])
assert ref(storage)==read(old)['receipt'] and reports['storage']['rows']==read(storage)['result']['rows']
assert reports['ingress']['status']==reports['storage']['status']=='PASS'
refs.extend([ref(doc),ref(storage),ref(r/'build/desktop-msvc/Release/world_owned_storage_test.exe')])
v=dict(status='PASS_A08_PROFILE',result=dict(profile=p,repeat_identical=True,ingress=reports['ingress'],storage_profiles=len(reports['storage']['rows'])),refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])

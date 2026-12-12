from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a08-storage-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A08_STORAGE_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
paths=["src/World/Streaming/WorldStreaming.h","src/World/Streaming/ChunkEmergeCoordinator.h","src/World/Streaming/TerrainQueueStorage.h","src/Test/CooperativeTerrainLifecycleSourceFixture.h","src/Test/BoundaryRepairEnvelopeFixture.h","src/Test/TerrainQueueStorageFixture.h","src/Test/WorldOwnedStorageTest.cpp"]
def fixtures():return [ref(r/k) for k in paths]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
if not __debug__:raise RuntimeError('requires assertions')
assert reg==read(b/'registration.json')
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A08_JOINT'
refs=[ref(b/'registration.json')]
reports={}
assert list(spec['commands'])==['build','storage','seal','face','repeat']
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build':
  flag={'face':'--face-queue-storage','seal':'--terrain-seed-seal-storage'}.get(name,'--terrain-queue-storage')
  assert cmd==['build/desktop-msvc/Release/world_owned_storage_test.exe',flag,str(b/(name+'.json'))]
  refs.append(ref(Path(cmd[-1])))
  reports[name]=read(Path(cmd[-1]))
s=reports['storage']
assert s==reports['repeat'] and s['status']=='PASS'
rows=s['rows']
assert [x['columns'] for x in rows]==[0,1,7,8,9,63,64,65,255,256,257,511,512,513,1025]
for x in rows:
 n=x['columns']
 assert 0<=x['after']<=x['live']<=x['retained']<x['transient']
 assert x['live']<=x['peak']<=x['transient']
 assert x['after']<=x['carried']<=x['retained']
 assert x['face_slots']==(16 if n<=8 else 128 if n<=64 else 1024 if n<=512 else 2048 if n<=1024 else 4096)
 if n:assert x['live']>0 and x['after']>0
assert all(x['retained']<=y['retained'] for x,y in zip(rows,rows[1:]))
for key,tag in [('seal','Q11_SEAL'),('face','Q12_FACE')]:
 doc=d/('S4_02_A08_'+tag+'_ACCEPTANCE_2026_12_13.json')
 assert read(doc)['result'][key]==reports[key] and reports[key]['status']=='PASS'
 refs.append(ref(doc))
v=dict(status='PASS_A08_STORAGE',result=dict(rows=rows,repeat_identical=True,unchanged_controls=['Q11_SEAL','Q12_FACE']),refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])

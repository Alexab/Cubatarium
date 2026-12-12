from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a08-q12-face-r2'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A08_Q12_FACE_R2_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
paths=["src/Test/WorldOwnedStorageTest.cpp","src/Test/BoundaryRepairEnvelopeFixture.h","src/Test/FaceQueueStorageFixture.h"]
def fixtures():return [ref(r/k) for k in paths]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
if not __debug__:raise RuntimeError('requires assertions')
assert reg==read(b/'registration.json')
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A08_Q11_SEAL'
refs=[ref(b/'registration.json')]
reports={}
assert list(spec['commands'])==['build','face','spatial','repeat']
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build':
  flag='--boundary-spatial-domain' if name=='spatial' else '--face-queue-storage'
  assert cmd==['build/desktop-msvc/Release/world_owned_storage_test.exe',flag,str(b/(name+'.json'))]
  refs.append(ref(Path(cmd[-1])))
  reports[name]=read(Path(cmd[-1]))
for field in ('m05','m05_witness'):
 assert ref(Path(spec[field]['path']))==spec[field]
m=read(Path(spec['m05']['path']))
mw=read(Path(spec['m05_witness']['path']))
assert m['M05_complete'] and m['status']=='PASS_COMMITTED_ORIGINAL_M05_C01_C08'
assert mw['receipt']==spec['m05'] and mw['status']==m['status']+'_WITNESS'
s=reports['face']
assert s==reports['repeat'] and s['status']=='PASS'
assert [i['prior'] for i in s['prefixes']]==[0,8,256]
assert all(0<i['refused']<=16 for i in s['prefixes'])
t=s['storage']
assert (t['count'],t['batch'],t['rounds'])==(257,127,8)
assert t['after_destruction']==t['duplicate_allocations']==0
assert 0<=t['after_epoch']<t['live_growth']<=t['index_upper']+t['deque_upper']
assert t['peak_growth']>=t['live_growth'] and t['deque_upper']==10240+39
assert t['constructor_sentinel']==32 and len(t['round_bytes'])==8
assert max(t['round_bytes'])==t['live_growth']==t['index_upper']+t['deque_upper']
for record in [spec['previous']['contract'],*spec['previous']['artifacts']]:
 assert ref(Path(record['path']))==record
u=reports['spatial']
assert u['status']=='PASS_SPATIAL_INPUTS_ONLY' and u['paused']==[2,0,2]
assert u['front'][:3]==[1,1,2] and u['drain'][:3]==[2,2,3]
v=dict(status='PASS_A08_Q12_FACE',result=dict(face=s,refusals=sum(i['refused'] for i in s['prefixes']),repeat_identical=True,spatial={k:u[k] for k in ['front','paused','drain']},m05=spec['m05'],m05_witness=spec['m05_witness']),refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])

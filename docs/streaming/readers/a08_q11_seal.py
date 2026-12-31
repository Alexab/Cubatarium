from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a08-q11-seal-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A08_Q11_SEAL_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
paths=["src/World/Streaming/WorldStreaming.h","src/World/Streaming/WorldStreaming.cpp","src/Test/CooperativeTerrainLifecycleSourceFixture.h","src/Test/TerrainSeedSealStorageFixture.h","src/Test/WorldOwnedStorageTest.cpp"]
def fixtures():return [ref(r/k) for k in paths]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
if not __debug__:raise RuntimeError('requires assertions')
assert reg==read(b/'registration.json')
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A08_Q09_GENERATION'
refs=[ref(b/'registration.json')]
reports={}
assert list(spec['commands'])==['build','seal','union','repeat']
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build':
  flag='--column-metadata-producer-bound' if name=='union' else '--terrain-seed-seal-storage'
  assert cmd==['build/desktop-msvc/Release/world_owned_storage_test.exe',flag,str(b/(name+'.json'))]
  refs.append(ref(Path(cmd[-1])))
  reports[name]=read(Path(cmd[-1]))
s=reports['seal']
assert s==reports['repeat'] and s['status']=='PASS'
assert [(i['kind'],i['prior']) for i in s['prefixes']]==[(k,n) for k in range(4) for n in (0,8)]
assert all(0<i['refused']<=16 for i in s['prefixes'])
t=s['storage']
assert t['seed_count']==512 and t['shore_count']==t['intra_count']==128
assert t['after_destruction']==t['duplicate_allocations']==0
assert 0<=t['after_clear']<t['live_growth']<=t['upper'] and t['peak_growth']>=t['live_growth']
assert t['upper']==sum(t[k] for k in ['seed_list','seed_index','shore_index','intra_index','deque_upper'])
assert t['deque_upper']==5120
u=reports['union']
assert u['status']=='PASS_K03_METADATA6_MARKER4_CURRENT_OWNER_PHASE_UNION'
assert len(u['cases'])==6 and all(c['passed'] for c in u['cases'])
assert u['revision']['dirty_after_old'] and not u['revision']['dirty_after_current']
assert u['storage_overlap']==dict(upper=24431,lanes=[1,1,1,1,96,1])
src=(r/paths[1]).read_text(encoding='utf-8-sig')
assert src.count('DeferredShoreSealQueue.push_back(')==1 and src.count('QueueTerrainShoreSeal(')==4
for args in ['ground, !fluid_sealed','nb_ground, false','ground, false']:
 assert 'QueueTerrainShoreSeal('+args+');' in src
v=dict(status='PASS_A08_Q11_SEAL',result=dict(seal=s,refusals=sum(i['refused'] for i in s['prefixes']),repeat_identical=True,metadata=u['status'],overlap=u['storage_overlap']),refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])

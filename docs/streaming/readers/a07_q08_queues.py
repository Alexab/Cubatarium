from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a07-q08-queues-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A07_Q08_QUEUES_2026_12_12.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
reg=read(b/'registration.json')
assert reg==dict(contract=ref(contract),source=source_snapshot(r),fixture=ref(r/'src/Test/ColumnMetadataQueueBoundFixture.h'))
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A06_MAPPING'
refs=[ref(b/'registration.json'),ref(r/'build/desktop-msvc/Release/world_owned_storage_test.exe')]
reports={}
expected=dict(queue='PASS_K03_SHARED_FIFO_VISIBLE_PRODUCER_BOUNDS_ONLY',
 deferred='PASS_K03_DEFERRED_PREWRITE_AND_CONDITIONAL_POST_SWEEP_ONLY',
 marker='PASS_K03_FOUR_KIND_MARKER_PREWRITE_AND_POST_SWEEP_ONLY',
 union='PASS_K03_METADATA6_MARKER4_CURRENT_OWNER_PHASE_UNION',
 relight='PASS_CURRENT_RELIGHT_COARSE_COMPONENT_TERRAIN_AND_K02_JOIN_OPEN')
assert set(spec['commands'])=={'build',*expected}
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name=='build':continue
 report=b/(name+'.json')
 assert str(report)==cmd[-1]
 refs.append(ref(report))
 x=reports[name]=read(report)
 assert x['status']==expected[name],name
 assert len(x['cases'])==dict(queue=4,deferred=4,marker=5,union=6,relight=4)[name] and all(row['passed'] for row in x['cases']),name
s=reports['queue']['storage']
assert set(s)==set('idle full shared promoted cleared merged partial reset'.split())
for k,x in s.items():
 assert (x['deferred_node'],x['marker_node'])==(88,96)
 assert x['keys']==512*16+39+97*24 and x['visible']==64*16+9*32
 assert x['fifo']==3072 and x['allocations']==0
 assert 8<=x['key_buckets']<=512 and 8<=x['visible_buckets']<=64
 assert x['upper']==sum(x[i] for i in ['fifo','keys','visible','deferred','markers'])
 assert x['deferred']==(1+x['d'])*x['deferred_node']
 assert x['markers']==(1+x['m'])*x['marker_node']
 assert x['lanes'][3]<=x['d'] and x['live'][1]<=x['m']
 assert x['live'][2]==(x['live'][1]+1)*x['marker_node']
 assert x['live'][1]<=x['live'][0]<=4*x['live'][1]
for k in ['idle','cleared','reset']:
 assert s[k]['lanes'][3:]==[0,0,0] and s[k]['live'][:2]==[0,0]
 assert s[k]['upper']==s['idle']['upper']>0
assert s['full']['lanes'][4:]==[96,8]
assert s['shared']['live'][0]>s['shared']['live'][1]
assert s['promoted']['lanes'][3:]==[7,96,1]
assert s['merged']['lanes'][3]==12 and s['partial']['lanes'][3]==11
# BeforeInput(size,1) precedes try_emplace even for an existing key.
assert s['partial']['d']==s['merged']['d']==13
assert s['partial']['deferred']==14*88
overlap=reports['union']['storage_overlap']
assert overlap==dict(upper=24431,lanes=[1,1,1,1,96,1])
v=dict(status='PASS_A07_Q08_QUEUES',result=dict(storage=s,overlap=overlap,checks=expected),refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])

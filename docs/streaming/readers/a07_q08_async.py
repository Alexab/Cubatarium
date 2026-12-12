from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a07-q08-async-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A07_Q08_ASYNC_2026_12_13.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
import re
reg=read(b/'registration.json')
assert reg==dict(contract=ref(contract),source=source_snapshot(r),fixture=ref(r/'src/Test/AsyncRelightLifecycleTest.cpp'),pending=ref(r/'src/Test/ColumnMetadataQueueBoundFixture.h'))
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A07_Q08_QUEUES'
refs=[ref(b/'registration.json'),ref(b/'queue.json')]
logs={}
assert len(spec['commands'])==14
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name!='build' and ref(Path(cmd[0])) not in refs:refs.append(ref(Path(cmd[0])))
 logs[name]=(b/(name+'.log')).read_text(errors='replace')
def row(name,marker):
 lines=[line for line in logs[name].splitlines() if line.startswith(marker+' ')]
 assert len(lines)==1,marker
 return {k:int(v) for k,v in re.findall(r'(\w+)=(\d+)',lines[0])}
a=row('pipeline-storage','relight_pipeline_storage')
h=row('pipeline-storage','relight_held')
assert a['exact']==1 and a['observations']==0 and a['captures']==a['work_slots']==2
assert a['completed']==1 and a['retries']==3 and a['cancelled_capture']==0
assert a['retry_join_before']==a['retry_join_after']>0
assert h['pair']==h['returned']+a['completed_bytes']
assert h['blocked']==3 and h['resumed_mask']==7 and not h['terminal_slots']
parts=[a[k] for k in ['capture_bytes','completed_slots','completed_bytes','retry_bytes']]+[h[k] for k in ['vector','returned','world']]
assert min(parts)>0 and sum(parts)==h['total']
report=read(b/'queue.json')
assert report['status']=='PASS_K03_SHARED_FIFO_VISIBLE_PRODUCER_BOUNDS_ONLY'
previous=Path(read(prior)['verification']['path'])
assert ref(previous)==read(prior)['verification']
assert report['storage']==read(previous)['result']['storage']
pending=report['pending']
assert pending['filled']==pending['repeat']
for k,n in [('empty',0),('filled',96),('half',48),('retired',0)]:
 x=pending[k]
 assert x['fifo']==x['columns']==n and x['attempts']==0
 assert x['scan']==(n+1)*24
 assert x['buckets']==(8 if k=='empty' else 512)
 assert x['table']==(n+1)*64+16*x['buckets']+(39 if x['buckets']>=256 else 0)
 assert x['queue_upper']==(24343 if n else 15127)
assert a['completed_slots']==2*h['vector']==1824
assert a['completed_bytes']==h['returned']==15143
assert h['total']==162494
pressure=row('retry-pressure','relight_retry_pressure')
assert pressure['exact']==pressure['refunded']==pressure['original_retained']==pressure['delivered']==1
retirement=row('retry-retirement','relight_retry_retirement')
assert retirement['reset']==retirement['old_revisited']==retirement['splice_and_drain']==1
assert logs['overflow-refusal'].count('retry_retained=1 handoff_attempts=0 exact=1')==3
assert logs['compute-storage'].count('exact=1 current=1 settled=1')==2
assert logs['storage'].count('returned_current=1 final_live=0')==2
assert 'pending_light_coverage_test: OK' in logs['coverage']
resize=row('resize','relight_resize_ceiling')
assert resize['requested']==129 and resize['resized']==128 and resize['slot_bytes']==128*h['vector']+39
active=json.loads(logs['working-storage'].split('exact=1 ',1)[1])
assert active['combined_requested_bytes']==sum(active[z+'_requested_bytes'] for z in ['capture','working_output','ready_backing','ready_slot'])
assert active['own_capture_requested_bytes']*2==a['capture_bytes']
v=dict(status='PASS_A07_Q08_ASYNC',result=dict(pending=pending,pipeline=a,held=h,worker=active,pressure=pressure,retirement=retirement,resize=resize),refs=refs)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'])

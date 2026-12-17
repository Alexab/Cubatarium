from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a06-cpu-join-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A06_CPU_JOIN_2026_12_12.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
import re
if not __debug__:raise RuntimeError('requires assertions')
reg=read(b/'registration.json')
assert reg==dict(contract=ref(contract),source=source_snapshot(r),fixture=ref(r/'src/Test/DecorMeshIntegrationTest.cpp'))
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
assert read(prior)['status']=='PASS_COMMITTED_A06_Q05_POOL'
refs=[ref(b/'registration.json'),ref(r/'build/desktop-msvc/Release/decor_mesh_integration_test.exe')]
logs={}
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 logs[name]=(b/(name+'.log')).read_text(errors='replace')
log=logs['decor']
assert '100% tests passed, 0 tests failed out of 1' in log
def row(marker,name='decor'):
 lines=[line for line in logs[name].splitlines() if marker in line]
 assert len(lines)==1,marker
 return {k:int(v) for k,v in re.findall(r'(\w+)=(\d+)',lines[0])}
j=row('cpu_capture_join ')
assert j['entries']==512 and j['retired']==1 and j['snapshot']==38400
assert j['charged']==512*65536 + 2*j['snapshot'] <=96*1024**2
assert j['store']==513*(38712+39)+512*24+512*16+39
assert j['ring']==11*6064+39 and j['inactive']==9*176
assert j['ready']==2*(j['returned']-6064-39)>0
assert j['results']*4==j['delivered']*3 and 0<j['delivered']<=128*1024**2
for i in range(4):assert f'capture_store_lifetime mode={i} boundary=1 retained=1 current=1' in log
assert 'mesh_retry_capacity limit=1024 retained=1023 current_successor=1 PASS' in log
assert 'mesh_retry_mixed_capacity overflow=512 discarded=511 PASS' in log
assert 'mesh_retry_ack count=1024 replaced=1 receipt=24 capacity=1024' in log
for i in (0,1):
 for marker in (f'mesh_drain_storage stale_first={i}',f'mesh_cancel_storage selective={i}'):
  q=row(marker)
  assert q['refusals']==q['attempts']>0
 assert f'mesh_drain_current_successor stale_first={i} PASS' in log
 task=row(f'mesh_snapshot_tasks replace={i}','mesh-worker-allocation')
 assert task['retired']==0 and task['task_count']==2 and task['single_task']*2==task['cohort']==j['tasks']
 assert row(f'mesh_worker_allocation replace={i}','mesh-worker-allocation')['prefixes']>0
 boundary=row(f'mesh_cpu_boundary evict={i}','mesh-boundary-and-repair')
 assert boundary['refusals']>0 and boundary['publications']==boundary['coverage']==2-i
assert row('mesh_cache_worker_allocation ','mesh-worker-allocation')['prefixes']>0
assert row('mesh_repair_allocation ','mesh-boundary-and-repair')['prefixes']>0
for i in range(3):assert row(f'capture_allocation path={i}','capture-allocation-refusal')['prefixes']>0
assert row('capture_saturated_commit ','capture-allocation-refusal')==dict(size=512,attempts=0,evictions=1)
for k in ('admission','delivery'):assert row('cache_worker_capture_'+k,'capture-worker-handoff')['prefixes']>0
assert 'cache_worker_capture_evict refusals=2 credit_released=1' in logs['capture-worker-handoff']
assert 'cache_worker_capture_stale credit_released=1 dirty=1' in logs['capture-worker-handoff']
growth=row('mesh_drain_retry_growth ')
assert growth['earlier_retries']==512 and growth['staged']==32 and growth['buckets_after']>growth['buckets_before'] and growth['refusals']>0
drain=row('mesh_drain_preparation_join ')
assert drain['retained_bytes']==sum(drain[k] for k in ['ready_backing','inactive_backing','ring_slots','prior_retries','tracked_jobs','task_bytes','task_allocator'])
assert drain['retained_bytes']<drain['joined_observed']<=drain['joined_upper']
resize=row('mesh_resize_storage ')
assert resize['refusals']==resize['attempts']>0 and resize['observed_peak']<=resize['allocation_upper']
stock=[row('mesh_pre_credit scene='+k,'mesh-pre-credit-memory') for k in ('checkerboard','mixed')]
for x in stock:assert x['end_requested']==0 and 0<x['result_credit']<x['peak_requested']<=x['stock_geometry_upper']
assert stock[0]['crosses']==0<stock[1]['crosses']
assert stock[0]['stock_geometry_upper']==stock[1]['stock_geometry_upper']
result=dict(held=j,stock=stock,drain=drain,resize=resize,staging=growth,held_storage_subset=sum(j[k] for k in ('store','tasks','ring','ready','inactive','returned')))
v=dict(status='PASS_A06_CPU_JOIN',contract=ref(contract),references=refs,result=result)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],result['held_storage_subset'])

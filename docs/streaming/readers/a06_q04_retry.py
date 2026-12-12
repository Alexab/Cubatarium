from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a06-q04-retry-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A06_Q04_RETRY_2026_12_12.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
import re
if not __debug__:raise RuntimeError('requires assertions')
reg=read(b/'registration.json')
assert reg==dict(contract=ref(contract),source=source_snapshot(r),fixture=ref(r/'src/Test/DecorMeshIntegrationTest.cpp'))
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head'] and read(prior)['A05_complete']
archive=Path(spec['receipt']['path'])
assert ref(archive)==spec['receipt']
history=read(archive)
assert history['status']=='SCOPED_PASS' and history['union_coordinate_cap']==1024
assert spec['legacy']['receipt']==str(archive.relative_to(r).as_posix())
matched=[]
changed=[]
for path,digest in history['artifacts'].items():
 item=ref(r/path)
 if item['sha256']==digest:matched.append(item)
 else:changed.append(item)
assert len(matched)==4 and {Path(x['path']).name for x in changed}=={'AsyncMeshBuilder.cpp','AsyncMeshBuilder.h','ChunkMeshCache.cpp'}
refs=[ref(b/'registration.json'),ref(r/'build/desktop-msvc/Release/decor_mesh_integration_test.exe')]
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
log=(b/'decor.log').read_text(errors='replace')
assert '100% tests passed, 0 tests failed out of 1' in log
for marker in ['mesh_retry_capacity limit=1024 retained=1023 current_successor=1 PASS',
 'mesh_retry_mixed_capacity overflow=512 discarded=511 PASS',
 'mesh_retry_history_coalescing rounds=8 obligations=1 PASS',
 'mesh_drain_retry_growth earlier_retries=512 staged=32 buckets_before=512 buckets_after=1024 refusals=111 ',
 'pressure_publish completed=257 builds=257 dirty=0 settled=1']:
 assert log.count(marker)==1,marker
for i in [1,2]:assert f'selective_mesh_lease_worker_case workers={i} PASS' in log
for i,n in enumerate([0,0,1,0]):assert f'cancel_mesh_receipt mode={i} retry_count={n} expected={n}' in log
for i in [0,1]:
 for j in [0,1]:assert f'retry_raa main={i} edit={j} coalesced=1 real_debt=1 current=1 builds={j+1}' in log
for i,j,k in [(0,0,0),(0,0,1),(0,1,0),(1,0,0)]:
 assert f'mesh_same_key_supersession push_overflow={i} capacity_reduction={j} running_old={k} PASS' in log
def values(prefix):
 rows=[line for line in log.splitlines() if prefix in line]
 assert len(rows)==1
 return {k:int(v) for k,v in re.findall(r'(\w+)=(\d+)',rows[0])}
job=values('mesh_retry_allocator ')
ack=values('mesh_retry_ack ')
assert ack['count']==ack['capacity']==1024 and ack['replaced']==1 and ack['receipt']==24
for row,width in [(job,64),(ack,40)]:
 assert row['empty']==width+8*16 and row['after']==width+1024*16
 assert row['full']==row['after']+1024*width and row['peak']>=row['full']
mesh=r/'src/Render/Mesh'
header=(mesh/'AsyncMeshBuilder.h').read_text(encoding='utf-8-sig')
builder=(mesh/'AsyncMeshBuilder.cpp').read_text(encoding='utf-8-sig')
cache=(mesh/'ChunkMeshCache.cpp').read_text(encoding='utf-8-sig')
assert 'kMaxOwnedCoordinates = 1024;' in header
assert 'TrackedJobs.size() + DiscardedRetries.size() >=' in builder and 'MeshEnqueueResult::RetryCapacityRejected' in builder
assert cache.count('TryScheduleCpuMesh(')==4 and cache.count('AsyncBuilder->EnqueueDetailed(')==1
for lane in ['Overflow','Discarded']:
 start=cache.index('AsyncBuilder->Snapshot'+lane+'Retries()')
 end=cache.index('AsyncBuilder->Acknowledge'+lane+'Retry(retry)',start)
 assert 'Owns'+lane+'Retry(retry)' in cache[start:end] and 'TryTransferMeshRetryToDirty' in cache[start:end] and 'break;' in cache[start:end]
 assert 'Take'+lane+'Coords(' not in cache
assert 'retries.reserve(OverflowRetryCount)' in builder and 'retries.reserve(DiscardedRetries.size())' in builder
result=dict(coordinates=1024,job_pmr=job,discarded_pmr=ack,snapshot_payload_bytes=ack['capacity']*ack['receipt'],mixed=[512,512],old_sources_changed=len(changed),old_artifacts_retained=len(matched),same_key=4,leases=2,raa=4)
v=dict(status='PASS_A06_Q04_RETRY_CURRENT_RELEASE',contract=ref(contract),references=refs,changed=changed,retained=matched,result=result)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],result)

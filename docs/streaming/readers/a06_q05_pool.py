from pathlib import Path
import json,sys,hashlib,subprocess,os,time,shutil
r=Path.cwd()
d=r/'docs/streaming'
b=r/'build/desktop-msvc/s4-blockmerge-source/a06-q05-pool-r1'
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_A06_Q05_POOL_2026_12_12.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot
spec=read(contract)
import re
if not __debug__:raise RuntimeError('requires assertions')
def fixtures():return [ref(r/'src/Test'/f) for f in ('JobAdmissionLifetimeTest.cpp','TerrainSaveAdmissionSourceFixture.h','WorldOwnedStorageTest.cpp')]
reg=dict(contract=ref(contract),source=source_snapshot(r),fixtures=fixtures())
assert read(b/'registration.json')==reg
prior=Path(spec['prior']['path'])
assert ref(prior)==spec['prior'] and read(prior)['head']==spec['head']
refs=[ref(b/'registration.json')]
for exe in ('job_admission_lifetime_test','world_owned_storage_test'):
 refs.append(ref(r/'build/desktop-msvc/Release'/(exe+'.exe')))
for name,cmd in spec['commands'].items():
 outcome=b/(name+'.outcome.json')
 q=read(outcome)
 assert q['command']==cmd and q['exit_code']==0 and 0<q['seconds']<=spec['timeout_seconds'][name]
 refs.extend([ref(outcome),ref(b/(name+'.log'))])
 if name not in ('build','pool'):refs.append(ref(b/(name+'.json')))
log=(b/'pool.log').read_text(errors='replace')
assert '100% tests passed, 0 tests failed out of 1' in log
assert 'pool_default pending=256 rejected=1 executed=128 snapshot=100663296 result=134217728 gpu=268435456 work=8' in log
io=read(b/'io.json')
assert io==dict(status='PASS',rows=[dict(shared=s,pending=[513,0,1] if s else [256,257,1],full=[256,256,1,1],cancelled=[0,0,1,0],retired=[0]*4) for s in (True,False)])
reads=read(b/'read.json')
writes=read(b/'save.json')
coop=read(b/'coop.json')
assert reads['status']=='PASS_SCOPED_N11_II_I04_READ_ADMISSION' and reads['production_created_cooldowns']==256 and reads['original_data_retained']
assert writes['status']=='PASS_SCOPED_N11_II_I05_SAVE_ADMISSION' and writes['actual_write_failure_and_quiet_retry'] and writes['stale_and_duplicate_ack_controls']
for obj in [reads,writes]:
 assert all(obj['boundary_checks']) and obj['world_retirement_rejected'] and obj['model_guards']
assert coop['status']=='PASS_SCOPED_N12_II_K04_WORKER_OUTPUT_SOURCE' and coop['physical_limit']==8
assert coop['active_jobs']==coop['active_workers'] and coop['active_pending']>0
assert coop['active_jobs']+coop['active_pending']+coop['active_ready']==2*coop['active_workers']<=8
assert coop['flat_ready_columns']==8 and coop['actual_retry_captured_seed']==41
def source(name):
 path=r/'src'/name
 refs.append(ref(path))
 return path.read_text(encoding='utf-8-sig')
pool=source('Core/Jobs/JobThreadPool.cpp')
assert 'Jobs.size() >= MaxPendingJobs' in pool and 'while (Jobs.size() > first)' in pool
assert pool.index('job.run = {};')<pool.index('--ActiveJobs;')
ops=source('World/Core/WorldCooperativeOps.cpp')
assert 'ParallelGen->Pool.GetWorkerCount()*2' in ops and 'ParallelGen->InFlight < max_inflight' in ops
assert ops.count('EnqueueCooperativePopulate(')==1 and '++ParallelGen->InFlight' in ops and 'ParallelGen->Pool.CancelPendingJobs()' in ops
assert 'completed->Push(std::move(result))' in source('WorldGen/Core/CooperativePopulateDispatch.h')
assert 'kMaxWorkersPerPool = 4' in source('Core/Jobs/JobThreadBudget.h')
assert 'std::max<std::size_t>(2, std::min(budget, kMaxWorkersPerPool))' in source('Core/Jobs/JobThreadBudget.cpp')
persistence=source('World/Persistence/WorldPersistence.cpp')
assert 'static_cast<size_t>(save_count) + 1 + (stale_slice_count > 0)' in persistence
assert 'AsyncChunkIo->ReserveFlagSave()' in persistence
jobs=source('World/IO/AsyncChunkIO.cpp')
assert jobs.count('ReserveTerrainWrites(1)')==4 and jobs.count('EnqueueBackgroundIo(')==5
for marker in ['outstanding->fetch_sub(slots','pool.EnqueueBatch(std::move(jobs))','firstCy <= highestCy && highestCy < lastCy','ReserveIoCredits(OutstandingIndexWarmups','ReserveIoCredits(OutstandingLoads','ReserveIoCredits(OutstandingFlagSaves']:
 assert marker in jobs,marker
from collections import Counter
sites=[]
for path in subprocess.check_output(['git','ls-files','--','src/*.cpp','src/*.h','src/*.hpp','src/*.inl','src/*.cc'],text=True).splitlines():
 if path.startswith(('src/Test/','src/ThirdParty/')):continue
 content=Path(path).read_text(encoding='utf-8-sig',errors='replace')
 for match in re.finditer(r'\b(\w*[Pp]ool)\s*(?:\.|->)\s*(EnqueueBatch|Enqueue)\s*\(',content):
  sites.append([path,content.count('\n',0,match.start())+1,match[1],match[2]])
assert Counter(row[0] for row in sites)=={
 'src/App/Platform/AsyncIoStorageFixture.cpp':3,'src/App/Platform/TerrainSaveFailureProbe.h':3,
 'src/WorldGen/Core/CooperativePopulateDispatch.h':1,'src/WorldGen/Core/AllocatorOwnerCensus.h':1,
 'src/World/IO/AsyncChunkIO.cpp':3,'src/World/IO/AsyncChunkIO.h':2},sites
assert sum(row[-1]=='EnqueueBatch' for row in sites)==1
result=dict(pool_pending=256,shared_work=8,limits_MiB=[96,128,256],io=io['rows'],cooperative={k:coop[k] for k in ('active_workers','active_pending','active_jobs','active_ready','physical_limit')},legacy_sites=sites)
v=dict(status='PASS_A06_Q05_POOL_PRODUCERS',contract=ref(contract),references=refs,result=result)
out=b/'verification.json'
if out.exists():assert read(out)==v
else:save(out,v)
print(v['status'],result['cooperative'])

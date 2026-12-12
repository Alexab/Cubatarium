"""Check K04.4 queue accounting on the frozen Release sources."""
from pathlib import Path
import json,sys,hashlib,subprocess
r=Path(__file__).resolve().parents[3]
d=r/'docs/streaming'
b=Path(sys.argv[1]).resolve()
def read(p):return json.loads(p.read_text(encoding='utf-8-sig'))
def save(p,x):
 with p.open('x',encoding='utf-8') as f:json.dump(x,f,indent=2,ensure_ascii=False)
def ref(p):return dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)
contract=d/'S4_02_M06_K04_AGGREGATE_2026_12_12.json'
sys.path.insert(0,str(r/'tools'))
from engine_build_provenance import source_snapshot,validate_record
source=read(b/'registration.json')['source']
assert source_snapshot(r)==source
assert read(b/'unit-build.outcome.json')['exit_code']==0
x=read(b/'execution.json')
assert x['source_sha256']==source['sha256'] and x['source_frozen'] and len(x['unit_routes'])==17
validate_record(read(b/'release-provenance.json'),source,b/'tested-Cubatarium.exe')
refs=[ref(b/name) for name in ['unit-build.outcome.json','unit-build.stdout','execution.json','registration.json','tested-Cubatarium.exe','tested-world_owned_storage_test.exe','release-provenance.json','desktop.outcome.json','execute.py']]
assert refs[5]['sha256']==x['unit_exe_sha256']
for route in x['unit_routes']:
 status=read(b/(route+'.json'))['status']
 assert status.startswith('PASS'),(route,status)
 assert read(b/(route+'.outcome.json'))['exit_code']==0
 refs.extend(ref(b/(route+s)) for s in ['.json','.outcome.json','.stderr','.stdout'])
a=read(b/'admission.json')
assert a['layout']==dict(admission=168,spec=272,snapshot=1152,result=912,world=20072),a['layout']
t=a['transport']
assert t['overflow_targets']==18 and t['completed_targets']==9 and t['reads']<=t['read_bound'] and t['retired']==1 and t['unsupported_preserved'] and t['queries']==8 and not t['allocations']
assert a['returned_transfer_observation']['world_requests']==1
assert read(b/'capture.json')['captures']==30
for name in ['lifecycle','pressure','retirement','domain']:
 assert read(b/(name+'.outcome.json'))['exit_code']==0
 refs.extend(ref(b/(name+suffix)) for suffix in ['.outcome.json','.stderr','.stdout'])
refs.append(ref(b/'async_relight_lifecycle_test.exe'))
line=next(l for l in (b/'lifecycle.stdout').read_text().splitlines() if l.startswith('relight_worker_inputs'))
assert line=='relight_worker_inputs cancelled=3 overlap=6 retired=0 totals_bytes=96 slot_input_bytes=80 PASS',line
assert read(contract)['head']==subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip()
for e in read(contract)['preimages']:
 p=Path(e['path'])
 old=subprocess.check_output(['git','show','HEAD:'+p.relative_to(r).as_posix()])
 assert e['sha256'] in [hashlib.sha256(raw).hexdigest() for raw in [old,old.replace(b'\n',b'\r\n')]]
 refs.append(ref(p))
refs.append(ref(r/'src/World/Lighting/RelightInputTotals.h'))
code=(r/'src/World/Lighting/AsyncRelightBuilder.cpp').read_text()
assert code.index('work_slot->BindInput(planned')<code.index('auto captured = UChunkRelightSnapshot::Capture(world, spec)')
assert code.index('work_slot->BindInput(snapshot')<code.index('work_slot->RetainCapture(')
assert code.index('ReleaseCapture();')<code.index('Owner.WorkerInputs.Release')<code.index('UPipelineAdmission::Get().ReleaseWorkSlot();')

refs.append(ref(r/'src/World/Lighting/RelightQueueInputs.h'))
refs.append(ref(Path(__file__).resolve()))
agg=a['owner_inputs']
assert agg['queue_bytes']==152 and agg['queries']==8 and agg['allocations']==0
expected=[(96,864,0),(96,864,0),(0,0,0),(0,0,0),(1,9,0),(1,9,0),(2,18,0),(2,27,9),(2,27,9),(1,18,0)]
assert [(s['requests'],s['targets'],s['ready']) for s in agg['states']]==expected
queue=(r/'src/World/Lighting/RelightRetryQueue.h').read_text(encoding='utf-8-sig')
world=(r/'src/World/Core/World.cpp').read_text(encoding='utf-8-sig')
def ordered(text,*parts):
 start=0
 for part in parts:
  start=text.index(part,start)+len(part)
ordered(queue,'next.Retain(job.GetAdmission())','Jobs.push_back','Inputs = next')
ordered(queue,'Inputs.TransferFrom(incoming)','Jobs.splice')
ordered(queue,'if (!submit(','Inputs.Release(Jobs.front().GetAdmission())','Jobs.pop_front()')
ordered(queue,'Inputs.Release(job->GetAdmission())','Jobs.erase(job)')
ordered(code,'next.Retain(retry.GetAdmission())','DiscardedJobs.push_back','DiscardedInputs = next')
ordered(code,'next.Retain(spec.GetAdmission())','DiscardedJobs.push_back','DiscardedInputs = next')
ordered(code,'auto next = ActiveInputs','next.Retain(spec.GetAdmission())','RetryObligations.push_back','InFlight.emplace','ActiveInputs = next','catch (...)','RetryObligations.erase(retry)')
ordered(code,'DiscardedInputs.TransferFrom(ActiveInputs)','DiscardedJobs.splice','InFlight.clear','Completed.EraseIf','CompletedInputs.Release')
ordered(code,'CompletedInputs.Retain','Completed.PushRetiringOldest','RecordOverflowLocked(dropped)','RecordOverflowLocked(result)')
ordered(code,'CompletedInputs.Release(dropped','OverflowInputs.Retain','ActiveInputs.Release','OverflowJobs.splice','InFlight.erase')
ordered(code,'Completed.DrainUpTo','CompletedInputs.Release','ActiveInputs.Release','RetryObligations.erase')
ordered(world,'DeferredRelightRetries.Drain(','SubmitWorldDeferredJob(','NextAsyncRelightJobId = job_id;','ReturnedRelightResult.emplace','auto retry = result.retry_spec','EnqueueWorldJob(','NextAsyncRelightJobId = successor','ReturnedRelightResult.reset()')
body=world.split('UWorld::ReadRelightOwnerInputs() const')[1].split('bool UWorld::HasAsyncRelightAdmissionRoom')[0]
for member in ['DeferredRelightRetries.Inputs','ReturnedRelightResult','ActiveInputs','OverflowInputs','DiscardedInputs','CompletedInputs','WorkerInputs']:
 assert member in body
assert 'for (' not in body and 'InspectStorage(' not in body
for e in read(contract)['preimages']:
 p=Path(e['path'])
 if p.parent.name=='Test' and p.name!='RelightRequestAdmissionFixture.h':
  old=subprocess.check_output(['git','show','HEAD:'+p.relative_to(r).as_posix()]).decode('utf-8-sig').replace('\r\n','\n')
  assert p.read_text(encoding='utf-8-sig').replace('+sizeof(RelightQueueInputs)','')==old
save(b/'verification.json',dict(references=refs,source_sha256=source['sha256'],routes=x['unit_routes'],physical=line,layout=a['layout'],aggregate=agg))
print('verified',len(refs),agg)

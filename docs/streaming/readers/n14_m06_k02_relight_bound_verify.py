"""Actual relight producer ceiling,source graph,omission control and Release join."""
import copy,hashlib,json,subprocess,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
refs={}
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p),bytes=len(b),sha256=hashlib.sha256(b).hexdigest());refs[str(p)]=v;return v
def linked(v):assert ref(v['path'])==v;return read(v['path'])
def process(v,expected=0,limit=1200):
    assert v['exit_code']==expected and not v['timeout'] and 0<v['seconds']<=limit
    assert ref(v['stdout']['path'])==v['stdout'] and ref(v['stderr']['path'])==v['stderr']
def bound(v):
    assert v['status']=='PASS_CURRENT_RELIGHT_COARSE_COMPONENT_TERRAIN_AND_K02_JOIN_OPEN' and 'exception' not in v and not v['K02_complete'] and not v['M06_complete']
    assert [x['id'] for x in v['cases']]==['Q01','Q02','Q03','Q04'] and all(x['passed'] for x in v['cases'])
    a,b,c,d=[x['detail'] for x in v['cases']]
    assert [a[k] for k in ('absent_upper','idle_upper','work_limit','completed_envelope','returned_envelope','lowered_work_limit','retained_work_slots','lowered_upper','queries','query_allocations','cancelled_exact_requests')]==[137,137,8,128,1,0,1,130,8,0,2]
    assert a['idle_upper']==a['work_limit']+a['completed_envelope']+a['returned_envelope']
    assert a['lowered_upper']==max(a['lowered_work_limit'],a['retained_work_slots'])+a['completed_envelope']+a['returned_envelope']
    assert all(b[k] for k in ('completed_guard','returned_guard','actual_consumer_released','real_overflow_transferred')) and b['retained_completed']==1 and b['producer_upper']==137
    assert 0<c['world_zero_actual_capacity']<=128 and c['generic_zero_rejected'] and c['accepted_result_preserved'] and c['positive_restore']
    assert [d[k] for k in ('queries','query_allocations','source_bytes','new_per_record_fields','new_owner_fields')]==[8,0,128,0,0]
    assert all(d[k] for k in ('missing_rejected','overflow_rejected','foreign_rejected','cap_frame_ID_epoch_stale_rejected','expired_same_address_rejected'))
def main():
    B=H/'n14-m06-k02-relight-bound-r2';C=H/'n14-m06-k02-relight-bound-control-r1';assert not (B/'verification.json').exists()
    summary=read(B/'summary.json');ref(B/'summary.json');reg=linked(summary['registration']);linked(reg['contract']);assert ref(reg['driver']['path'])==reg['driver']
    assert ref(summary['executable']['path'])==summary['executable'];source=source_snapshot(R);assert reg['source']==source
    process(read(B/'build/outcome.json'));ref(B/'build/outcome.json');rows={}
    for row in summary['rows']:
        process(linked(row['outcome']));rows[row['id']]=linked(row['raw'])
    assert set(rows)=={'producer-bound','id-boundary','handoff','original-retention','original-retry'};bound(rows['producer-bound'])
    for name in set(rows)-{'producer-bound'}:
        v=rows[name];assert v['status'].startswith('PASS') and 'exception' not in v and all(x['passed'] for x in v['cases'])
    assert len(rows['id-boundary']['cases'])==5 and rows['id-boundary']['cases'][2]['detail']['light_samples']==8192
    a=rows['handoff']['cases'][1]['detail'];assert a['measured_prefixes']==92 and not a['ownership_gaps'] and len(a['prefixes'])==92
    assert all(x['logical_owners']==1 and x['refusals']>0 and x['shape_preserved'] and x['credits_refunded'] for x in a['prefixes'])
    # Preserve the wrong-anchor fixture FAIL and its exact preimages.
    F=H/'n14-m06-k02-relight-bound-r1';first=read(F/'registration.json');ref(F/'registration.json')
    assert ref(F/'driver.py')['sha256']==first['driver']['sha256'] and ref(F/'fixture.h')['sha256']==first['source']['files']['src/Test/ColumnRelightProducerBoundFixture.h']
    failed=read(F/'producer-bound/raw.json');ref(F/'producer-bound/raw.json');assert failed['status']=='FAIL' and failed['exception']=='real overflow request transferred with exact original center' and failed['cases'][0]['passed']
    process(read(F/'producer-bound/outcome.json'),1);ref(F/'producer-bound/outcome.json');ref(R/'docs/streaming/S4_02_M06_K02_RELIGHT_BOUND_FIXTURE_ADDENDUM_2026_12_12.json')
    # Actual producer omission: control build must differ in one production assignment.
    control=read(C/'summary.json');ref(C/'summary.json');cr=linked(control['registration']);linked(cr['contract']);assert ref(cr['driver']['path'])==cr['driver'] and cr['source']==source
    original=Path(cr['original']['path']).read_bytes();variant=Path(cr['control']['path']).read_bytes()
    assert ref(cr['original']['path'])==cr['original'] and ref(cr['control']['path'])==cr['control']
    assert original.count(b'out.reserved_predecessor=reservations.work_slots;')==1
    assert original.replace(b'out.reserved_predecessor=reservations.work_slots;',b'out.reserved_predecessor=0;')==variant
    assert (R/'src/World/Streaming/WorldStreaming.cpp').read_bytes()==original
    cs=linked(control['control_source']);assert {p for p in set(source['files'])|set(cs['files']) if source['files'].get(p)!=cs['files'].get(p)}=={'src/World/Streaming/WorldStreaming.cpp'}
    raw=linked(control['control']);assert raw['status']=='FAIL' and raw['exception']=='preexisting work survives configured cap decrease'
    process(linked(control['control_outcome']),1);bound(linked(control['restored']));process(linked(control['restored_outcome']))
    for name in ('control-build','restored-build'):process(read(C/name/'outcome.json'));ref(C/name/'outcome.json')
    for k in ('control_executable','restored_executable','executable'):assert ref(control[k]['path'])==control[k]
    assert read(C/'restoration.json')['exact_source_restored'];ref(C/'restoration.json')
    # Exact production projection: no guard or runtime admission behavior changed.
    prior=reg['prior_source'];changes={p for p in set(prior['files'])|set(source['files']) if prior['files'].get(p)!=source['files'].get(p)}
    cpp='src/World/Streaming/WorldStreaming.cpp';header='src/World/Streaming/WorldStreaming.h';packet='src/World/Streaming/ColumnRelightProducerSource.h';decl='src/Test/CooperativeTerrainLifecycleSourceFixture.h';cli='src/Test/WorldOwnedStorageTest.cpp';fixture='src/Test/ColumnRelightProducerBoundFixture.h'
    assert changes=={cpp,header,packet,decl,cli,fixture}
    def old(p):
        blob=subprocess.check_output(['git','show',reg['head']+':'+p],cwd=R);versions=[v for v in (blob,blob.replace(b'\n',b'\r\n')) if hashlib.sha256(v).hexdigest()==prior['files'][p]];assert versions,p
        out=B/'prior-source'/p;out.parent.mkdir(parents=True,exist_ok=True)
        if out.exists():assert out.read_bytes()==versions[0]
        else:out.write_bytes(versions[0])
        ref(out);return blob.decode('utf-8').replace('\r\n','\n')
    text=(R/cpp).read_text(encoding='utf-8');start=text.index('ColumnRelightProducerSource UWorldStreaming::ReadColumnRelightProducerSource(');end=text.index('ColumnRetentionOwnerSource UWorldStreaming::ReadColumnRetentionOwnerSource(',start)
    factory=text[start:end];assert text[:start]+text[end:]==old(cpp)
    for token in ('out.work_limit=reservations.work_slot_limit','out.reserved_predecessor=reservations.work_slots','out.completed_envelope=UAsyncRelightBuilder::kMaxCompletedSlots','world.AsyncRelight->GetCompletedCapacity()','world.NextAsyncRelightJobId','source.Same(ReadColumnRelightProducerSource(world))'):assert token in factory
    for token in ('GetInFlightCount','GetOutstandingRequestCount','.size()','AsyncRelightColumnsInFlight','peak'):assert token not in factory
    declarations='  ColumnRelightProducerSource ReadColumnRelightProducerSource(const UWorld &world) const noexcept;\n  bool IsColumnRelightProducerSourceCurrent(const UWorld &world,const ColumnRelightProducerSource &source) const noexcept;\n'
    assert (R/header).read_text(encoding='utf-8').replace('#include "World/Streaming/ColumnRelightProducerSource.h"\n','').replace(declarations,'')==old(header)
    assert (R/decl).read_text(encoding='utf-8').replace('  static Json RunRelightProducerBound(const std::filesystem::path &report);\n','')==old(decl)
    text=(R/cli).read_text(encoding='utf-8');start=text.index('    if(argc==3&&std::string(argv[1])=="--column-relight-producer-bound")\n');end=text.index('    if(argc==3&&std::string(argv[1])=="--column-relight-id-boundary")\n',start)
    assert (text[:start]+text[end:]).replace('#include "Test/ColumnRelightProducerBoundFixture.h"\n','')==old(cli)
    for p in changes:ref(R/p)
    # Bind the mathematical union to the actual credit/job/index/ready owners.
    def body(p,start,end):
        text=(R/p).read_text(encoding='utf-8');ref(R/p);a=text.index(start);return text[a:text.index(end,a+len(start))]
    p='src/World/Lighting/AsyncRelightBuilder.cpp'
    slot=body(p,'struct UAsyncRelightBuilder::WorkSlot','UAsyncRelightBuilder::UAsyncRelightBuilder(')
    assert 'admission.TryAcquireWorkSlot()' in slot and '~WorkSlot()' in slot and 'UPipelineAdmission::Get().ReleaseWorkSlot()' in slot
    finish=slot[slot.index('void FinishCapture('):];assert 'ReleaseWorkSlot' not in finish and 'ReleaseCapture();' in finish
    enqueue=body(p,'AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueWithSlot(', 'void UAsyncRelightBuilder::RegisterJob(')
    for token in ('work_slot->RetainCapture','RegisterJob(std::move(spec)','work_slot = std::move(work_slot)','work_slot->FinishCapture(result)','PublishResult(std::move(result))','if (!queued)','ReturnUnsubmittedJob(job_id, submit_epoch)'):assert token in enqueue
    release=body(p,'void UAsyncRelightBuilder::ReturnUnsubmittedJob(', 'std::vector<RelightComputeResult>');assert 'DiscardedJobs.splice' in release and 'InFlight.erase(pending)' in release
    positive=body(p,'UAsyncRelightBuilder::UAsyncRelightBuilder(', 'void UAsyncRelightBuilder::Enqueue(');assert 'slots > 0' in positive and 'WorkerCount * kPipelineSlotsPerWorker' in positive
    publication=body(p,'void UAsyncRelightBuilder::PublishResult(', 'std::vector<glm::ivec3> UAsyncRelightBuilder::TakeOverflowSourcePositions()')
    for token in ('Completed.PushRetiringOldest','RecordOverflowLocked(dropped)','(std::min)(cap, kMaxCompletedSlots)','OverflowJobs.splice','InFlight.erase(found)'):assert token in publication
    world='src/World/Core/World.cpp';assert source['files'][world]==prior['files'][world] and source['files']['src/World/Core/World.h']==prior['files']['src/World/Core/World.h'];ref(R/world);ref(R/'src/World/Core/World.h')
    guard=body(world,'bool UWorld::IsAsyncRelightColumnInFlight(', 'void UWorld::ReleaseInactiveAsyncRelightColumn(')
    for token in ('ReturnedRelightResult','request.column_center_only','request.block_positions.front()','AsyncRelightColumnsInFlight.find(ground_xz)','HasInFlightJob(it->second)'):assert token in guard
    assert 'std::optional<RelightComputeResult> ReturnedRelightResult;' in (R/'src/World/Core/World.h').read_text(encoding='utf-8')
    zero=body(world,'void UWorld::SetRelightCompletedCapacity(', 'bool UWorld::IsAsyncRelightColumnInFlight(');assert 'cap > 0 ? cap' in zero and 'GetMaxPipelineDepth()' in zero
    queue=body('src/Core/Jobs/JobThreadPool.h','  bool PushUnlocked(', '\n  mutable std::mutex');assert 'if (Cap > 0)' in queue and 'Unbounded queues' in queue
    ref(R/'src/Core/Jobs/PipelineAdmission.h');admission=body('src/Core/Jobs/PipelineAdmission.cpp','bool UPipelineAdmission::TryAcquireWorkSlot()', 'UPipelineCreditGuard::UPipelineCreditGuard(');assert 'TryAcquire(WorkSlotsPending, WorkSlotCap, 1)' in admission and 'Release(WorkSlotsPending, 1)' in admission
    workers=(R/'src/Core/Jobs/JobThreadBudget.cpp').read_text(encoding='utf-8');ref(R/'src/Core/Jobs/JobThreadBudget.cpp');assert 'std::max<std::size_t>(1, std::min(overrideCount, pool_cap))' in workers
    prior_id=read(R/'docs/streaming/S4_02_M06_K02_RELIGHT_ID_PROGRESS_2026_12_12.json');ref(R/'docs/streaming/S4_02_M06_K02_RELIGHT_ID_PROGRESS_2026_12_12.json')
    assert prior_id['status']=='PASS_WORLD_RELIGHT_NONWRAPPING_ID_DOMAIN_ONLY' and prior_id['source_sha256']==prior['sha256']
    # Initial positive canonical archived; final restored canonical must match live bin.
    initial=read(B/'canonical-summary.json');ref(B/'canonical-summary.json');process(linked(initial['outcome']),0,2400);assert ref(initial['executable']['path'])==initial['executable'];validate_record(linked(initial['provenance']),source,Path(initial['executable']['path']))
    process(linked(control['canonical_outcome']),0,2400);provenance=linked(control['provenance']);validate_record(provenance,source,Path(control['executable']['path']));validate_record(provenance,source,R/'bin/Cubatarium.exe')
    controls=[]
    for case,key,value in [(0,'lowered_upper',129),(0,'retained_work_slots',0),(0,'query_allocations',1),(1,'real_overflow_transferred',False),(2,'generic_zero_rejected',False),(2,'accepted_result_preserved',False),(3,'missing_rejected',False),(3,'expired_same_address_rejected',False)]:
        bad=copy.deepcopy(rows['producer-bound']);bad['cases'][case]['detail'][key]=value
        try:bound(bad)
        except AssertionError:controls.append(dict(case=case+1,operand=key,expected_rejection=True))
        else:raise AssertionError(key)
    result=dict(status='PASS_ACTUAL_RELIGHT_COARSE_PRODUCER_COMPONENT_ONLY',references=list(refs.values()),negative_reader_controls=controls,
                actual_source_omission_expected_FAIL=True,exact_restoration_PASS=True,configured_work_limit=8,normal_columns_upper=137,lowered_work_limit=0,preexisting_reserved_slots=1,lowered_columns_upper=130,source_bytes=128,
                source_sha256=source['sha256'],numeric_components_complete=4,K02_complete=False,M06_complete=False,N14_complete=False)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(json.dumps({k:result[k] for k in ('status','normal_columns_upper','lowered_columns_upper','numeric_components_complete')}))
if __name__=='__main__':main()

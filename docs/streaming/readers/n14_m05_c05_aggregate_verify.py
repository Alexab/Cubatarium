"""Nine C05 lifecycle classes,actual22 physical cases and exact retry/source reuse."""
import copy,hashlib,runpy,subprocess
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
reset=runpy.run_path(str(Path(__file__).with_name('n14_m05_c05_lifecycle_verify.py')))
survive=runpy.run_path(str(Path(__file__).with_name('n14_m05_c05_surviving_lifecycle_verify.py')))
R=ctx['R'];D=R/'docs/streaming';H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m05-c05-aggregate-r1'
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))

def main():
    cp=D/'S4_02_M05_C05_AGGREGATE_CONTRACT_2026_12_12.json';contract=read(cp);parent=linked(contract['parent'])
    assert [x['id'] for x in parent['classes']]==['W%02d'%i for i in range(1,10)]
    prior8=linked(contract['reset8']);prior12=linked(contract['surviving12']);terminal=linked(contract['terminal_summary']);reg=linked(terminal['registration']);linked(reg['contract']);verify(reg['driver'])
    source=ctx['source_snapshot'](R);assert reg['source']==source;outcome(linked(terminal['build']),1200)
    for proof in (prior8,prior12):
        assert proof['status'].startswith('PASS') and len(proof['negative_controls'])==6
        for value in proof['refs']:verify(value)
    # Exact inverse of the isolated terminal selector preserves the full old
    # surviving fixture. Every other source and all production code unchanged.
    old12=linked(linked(prior12['summary'])['registration']);header='src/Test/BoundaryRepairSurvivingLifecycleFixture.h'
    changed={p for p in set(source['files'])|set(old12['source']['files']) if source['files'].get(p)!=old12['source']['files'].get(p)}
    assert changed=={header}
    old_header=subprocess.check_output(['git','show',old12['head']+':'+header],cwd=R)
    assert any(hashlib.sha256(a).hexdigest()==old12['source']['files'][header] for a in (old_header,old_header.replace(b'\n',b'\r\n')))
    current=(R/header).read_text(encoding='utf-8');ref(R/header)
    inverse=current.replace('||kind=="terminal-cancel"','').replace('    else if(kind=="terminal-cancel")mesh.CancelAsyncMeshWork();\n','')
    assert inverse==old_header.decode('utf-8').replace('\r\n','\n')
    old8=linked(linked(prior8['summary'])['registration']);cli='src/Test/WorldOwnedStorageTest.cpp'
    delta8={p for p in set(source['files'])|set(old8['source']['files']) if source['files'].get(p)!=old8['source']['files'].get(p)}
    assert delta8=={header,cli}
    text=(R/cli).read_text(encoding='utf-8');ref(R/cli)
    start=text.index('    if(argc==5&&std::string(argv[1])=="--boundary-repair-surviving-lifecycle")\n');end=text.index('    if(argc==5&&std::string(argv[1])=="--boundary-repair-lifecycle")\n',start)
    projected=(text[:start]+text[end:]).replace('#include "Test/BoundaryRepairSurvivingLifecycleFixture.h"\n','')
    old_cli=subprocess.check_output(['git','show',old8['head']+':'+cli],cwd=R).decode('utf-8').replace('\r\n','\n');assert projected==old_cli
    qualified={};controls=[]
    for proof,checker in ((prior8,lambda x:reset['gates'](x,True)),(prior12,survive['gates'])):
        for row in proof['qualified']:
            raw=linked(row['raw']);v=linked(row['outcome']);outcome(v,1200);checker(raw);survive['gl_reader']['logs'](v,raw)
            qualified[row['id']]=dict(raw=row['raw'],outcome=row['outcome'],disposition='REUSE_EXACT_UNCHANGED_SELECTED_FIXTURE_AND_PRODUCTION_SOURCE')
    assert len(qualified)==20 and len(terminal['rows'])==2
    terminal_raws=[]
    for row in terminal['rows']:
        raw=linked(row['raw']);v=linked(row['outcome']);outcome(v,1200);verify(row['executable']);survive['gates'](raw)
        assert raw['case']=='terminal-cancel' and v['command']==[row['executable']['path'],'--boundary-repair-surviving-lifecycle','terminal-cancel',raw['profile'],row['raw']['path']]
        survive['gl_reader']['logs'](v,raw);qualified[row['id']]=dict(raw=row['raw'],outcome=row['outcome'],disposition='CURRENT_TERMINAL_CANCEL_EXECUTION');terminal_raws.append(raw)
    assert len(qualified)==22
    canonical=read(H/'n14-m05-c05-terminal-cancel-r1/canonical-summary.json');outcome(linked(canonical['build']),2400)
    ctx['validate_record'](linked(canonical['provenance']),source,verify(canonical['executable']));ctx['validate_record'](linked(canonical['provenance']),source,R/'bin/Cubatarium.exe')
    # The sole production change since C04 is a world-reset retirement,not a
    # producer/consumer mutation. Retry cases use no reset or block-ID reload.
    retry=linked(contract['retry_C04']);assert retry['C04_complete'];retry_proof=linked(retry['verification'])
    assert retry_proof['all_C04_gates_pass'] and retry_proof['original937_positions']==937 and retry_proof['new_ingress_refusal_positions']==282
    witness=read(retry['required_committed_witness']);assert witness['C04_complete'] and witness['receipt']==contract['retry_C04']
    c04reg=read(H/'n14-m05-c04-current-dependency-r1/registration.json')
    cache_path='src/Render/Mesh/ChunkMeshCache.cpp';cache=(R/cache_path).read_text(encoding='utf-8');ref(R/cache_path)
    patch='  // Coordinate-only repair notifications belong to the retired capture epoch.\n  PendingMeshDependencyInvalidations_.clear();\n  PendingStaleLightRemeshes_.clear();\n'
    c04cache=subprocess.check_output(['git','show',c04reg['head']+':'+cache_path],cwd=R).decode('utf-8').replace('\r\n','\n')
    assert cache.count(patch)==1 and cache.replace(patch,'')==c04cache
    for p in ('src/Test/BoundaryRepairPhysicalIngressFixture.h','src/Test/CoordinatorCoverageWriterFixture.h','src/Test/ColumnCoordinatorActualWriterFixture.h','src/Test/CoordinatorPhysicalWriterFixture.h','src/Test/CoordinatorPipelineWriterFixture.h','src/World/Streaming/ChunkEmergeCoordinator.cpp'):
        assert source['files'][p]==c04reg['source']['files'][p];text=(R/p).read_text(encoding='utf-8');ref(R/p)
        for forbidden in ('MarkAllDirty(', 'MarkAllDirtyFromWorld(', 'RebuildAll(', 'RebuildBlockMesh(', 'MarkChunksContainingBlockIds('):assert forbidden not in text
    coordinator=(R/'src/World/Streaming/ChunkEmergeCoordinator.cpp').read_text(encoding='utf-8')
    begin=coordinator.index('void UChunkEmergeCoordinator::ResetFaceDebtEpoch(');end=coordinator.index('\nnamespace\n{',begin);epoch_body=coordinator[begin:end]
    historical=subprocess.check_output(['git','show','ec07cde471888cdef1668b34c46ffbd15686e9d0:src/World/Streaming/ChunkEmergeCoordinator.cpp'],cwd=R).decode('utf-8').replace('\r\n','\n')
    start=historical.index('void UChunkEmergeCoordinator::ResetFaceDebtEpoch(');stop=historical.index('\nnamespace\n{',start);assert epoch_body==historical[start:stop]
    for required in ('if (FaceDebtWorldEpoch_ != mesh_world_epoch)','PendingFaceDebtRepairs_.clear();','PendingFaceDebtRepairSet_.clear();','FaceDebtWorldEpoch_ = mesh_world_epoch;'):assert required in epoch_body
    tick=coordinator[coordinator.index('void UChunkEmergeCoordinator::TickMeshEmerge('):]
    assert tick.index('ResetFaceDebtEpoch(world);')<tick.index('DrainFaceDebtRepairs(')
    drain=coordinator[coordinator.index('void UChunkEmergeCoordinator::DrainFaceDebtRepairs('):coordinator.index('void UChunkEmergeCoordinator::TickMeshEmerge(')]
    for required in ('!record || record->face_debt_mask == 0 || !chunks.HasChunk(coord)','PendingFaceDebtRepairs_.pop_front();','PendingFaceDebtRepairSet_.erase(coord);','peer_chunk->GetIncarnation()','demand.TryBeginBoundaryOverlayRepair('):assert required in drain
    for p,required in [('src/World/Core/World.h','std::unique_ptr<UWorldStreaming> Streaming;'),('src/World/Streaming/WorldStreaming.h','std::unique_ptr<UChunkEmergeCoordinator> EmergeCoordinator;')]:
        assert required in (R/p).read_text(encoding='utf-8');ref(R/p)
    b06=linked(contract['M04_B06']);assert b06['B06_complete']
    # Existing record/Flow validators have not been edited by M05. New reset8
    # explicitly distinguishes their domain from the capture epoch.
    b06source=read(H/'m04-b06-focused-r1/summary.json');b06build=linked(b06source['build'])
    for p in ('src/World/Core/World.cpp','src/World/Streaming/ColumnRecord.h','src/World/Streaming/ColumnRecordBirthSource.h'):
        assert source['files'][p]==b06build['source']['files'][p];ref(R/p)
    classes=[]
    for row in contract['classes']:
        refs=[]
        for name in row['evidence']:
            if name in qualified:refs.append(qualified[name])
            else:assert name.startswith(('C04 ','ResetFaceDebtEpoch '));refs.append(dict(source_rule=name,property_specific_reuse=True))
        classes.append(dict(id=row['id'],verdict='PASS',evidence=refs))
    assert [x['id'] for x in classes]==['W%02d'%i for i in range(1,10)]
    bad=copy.deepcopy(terminal_raws[0]);bad['after']['target']['dependency']=bad['after']['target']['stale_light']=bad['after']['target']['owner']['accepted_work_owned']=False
    try:survive['gates'](bad)
    except AssertionError:controls.append(dict(mutation='terminal-cancel-lost-last-executable-owner',rejected=True))
    else:raise AssertionError('terminal cancel lost owner accepted')
    assert ctx['source_snapshot'](R)==source
    result=dict(status='PASS_M05_C05_NINE_CLASS_PREACCEPTANCE_REQUIRES_COMMITTED_WITNESS',contract=ref(cp),reader=ref(__file__),source_sha256=source['sha256'],classes=classes,physical_cases=22,terminal_current=2,reset8_reused=True,surviving12_reused=True,retry_C04_reused_by_exact_no_reset_dependency=True,coordinator_epoch_missing_target_and_unique_owner_rules_verified=True,negative_controls=controls,canonical=ref(H/'n14-m05-c05-terminal-cancel-r1/canonical-summary.json'),refs=list(ctx['REFS'].values()),all_C05_gates_pass=True,C05_complete=False,M05_complete=False,N14_complete=False,A05_complete=False,full_S0_S6_complete=False)
    B.mkdir(exist_ok=False);(B/'verification.json').write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()

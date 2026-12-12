"""Verify actual world admission lineage and unchanged engine transitions."""
import argparse
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from n14_m06_k02_creator_c08_five_join_verify import function


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--artifacts',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args();b=args.artifacts.resolve();refs={}

    def reference(path):
        path=path.resolve();data=path.read_bytes()
        value=dict(path=str(path),bytes=len(data),sha256=hashlib.sha256(data).hexdigest())
        refs[str(path)]=value;return value

    contract_path=ROOT/'docs/streaming/S4_02_M06_K04_REQUEST_PROVENANCE_CONTRACT_2026_12_12.json'
    contract=read(contract_path);reference(contract_path);old={};current={}
    for entry in contract['preimages']:
        path=Path(entry['path']);actual=reference(path)
        assert actual['bytes']==entry['bytes'] and actual['sha256']==entry['sha256']
        name=path.as_posix().split('/preimages/',1)[1]
        old[name]=path.read_text(encoding='utf-8-sig')
        current[name]=(ROOT/name).read_text(encoding='utf-8-sig');reference(ROOT/name)

    world=current['src/World/Core/World.cpp'];stripped=world
    helper=function(world,'RelightRequestAdmission UWorld::MakeRelightAdmission(')
    for token in ['prior.Matches(this,AsyncRelight.get(),clock,world_epoch,predecessor->job_id)',
                  'job_id<=predecessor->job_id','out=prior;','out.PredecessorId=predecessor->job_id;',
                  'out.RootId=job_id;out.Limit=kAsyncRelightRequestLimit;',
                  'out.JobId=job_id;out.Epoch=AsyncRelight->SubmitEpoch();out.Kind=path;']:
        assert token in helper,token
    stripped=stripped.replace(helper+'\n\n','')
    birth='  spec.Admission = MakeRelightAdmission(spec.job_id, nullptr,\n      RelightRequestAdmission::Path::NewWorld);\n'
    assert stripped.count(birth)==3
    stripped=stripped.replace(birth,'')
    returned='        retry.Admission = MakeRelightAdmission(successor, &result.retry_spec,\n            RelightRequestAdmission::Path::ReturnedSuccessor);\n'
    assert stripped.count(returned)==1;stripped=stripped.replace(returned,'')
    assert stripped.count('AsyncRelight->EnqueueWorldJob(')==4
    stripped=stripped.replace('AsyncRelight->EnqueueWorldJob(','AsyncRelight->EnqueueJob(')
    deferred='AsyncRelight->SubmitWorldDeferredJob(BlockWorld, original, job_id, *BlockRegistry,\n                    MakeRelightAdmission(job_id, &original, RelightRequestAdmission::Path::DeferredSuccessor))'
    assert stripped.count(deferred)==1
    stripped=stripped.replace(deferred,'AsyncRelight->SubmitDeferredJob(BlockWorld, original, job_id, *BlockRegistry)')
    assert stripped==old['src/World/Core/World.cpp'],'all original gates/ID/allocation/owner-release transitions unchanged'
    for name in ['EnqueueAsyncPlayerRelight','EnqueueAsyncTerrainColumnRelight','EnqueueAsyncChunkRelight']:
        body=function(world,'bool UWorld::'+name+'(')
        assert body.index('HasAsyncRelightAdmissionRoom()')<body.index('MakeRelightAdmission(')<body.index('EnqueueWorldJob(')
    original_gate=function(world,'bool UWorld::HasAsyncRelightAdmissionRoom(')
    assert 'queued < kAsyncRelightRequestLimit' in original_gate
    stale=world[world.index('// Keep the original until the builder owns a successor'):world.index('    struct ApplyPreparation',world.index('// Keep the original until the builder owns a successor'))]
    assert stale.index('AsyncRelight->EnqueueWorldJob(')<stale.index('ReturnedRelightResult.reset();')
    name='src/World/Core/World.h'
    added='  RelightRequestAdmission MakeRelightAdmission(uint64_t job_id,\n      const RelightJobSpec *predecessor, RelightRequestAdmission::Path path) const noexcept;\n'
    assert current[name].replace(added,'')==old[name]
    assert current[name].index('private:')<current[name].index(added)

    name='src/World/Lighting/AsyncRelightBuilder.cpp';builder=current[name];stripped=builder
    for signature in ['AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueJob(',
                      'AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueWorldJob(',
                      'bool UAsyncRelightBuilder::SubmitDeferredJob(',
                      'bool UAsyncRelightBuilder::SubmitWorldDeferredJob(']:
        stripped=stripped.replace(function(builder,signature)+'\n\n','')
    stripped=stripped.replace('UAsyncRelightBuilder::EnqueueJobImpl(','UAsyncRelightBuilder::EnqueueJob(')
    stripped=stripped.replace('UAsyncRelightBuilder::SubmitDeferredJobImpl(','UAsyncRelightBuilder::SubmitDeferredJob(')
    stripped=stripped.replace('const UBlockRegistry &registry,\n    RelightRequestAdmission admission)\n{','const UBlockRegistry &registry)\n{')
    stripped=stripped.replace('  spec.Admission = std::move(admission);\n','').replace('  snapshot.Spec.Admission = {};\n','')
    stripped=stripped.replace('destination.AppendOwned(','destination.Append(')
    assert stripped==old[name],'original work-slot,copy,enqueue,cancel,complete and retry transfers unchanged'
    assert 'spec.Admission = {};' in function(builder,'AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueJob(')
    assert 'registry,{});' in function(builder,'bool UAsyncRelightBuilder::SubmitDeferredJob(')
    assert function(builder,'void UAsyncRelightBuilder::Enqueue(').index('snapshot.Spec.Admission = {};')<function(builder,'void UAsyncRelightBuilder::Enqueue(').index('WorkSlot::TryAcquire')
    # Private entry points are capabilities available only to the actual world.
    header=current['src/World/Lighting/AsyncRelightBuilder.h']
    assert header.index('private:')<header.index('EnqueueWorldJob(')<header.index('friend struct AsyncRelightLifecycleTestAccess;')
    assert 'friend class UWorld;' in header
    assert current['src/World/Lighting/ChunkRelightSnapshot.cpp']==old['src/World/Lighting/ChunkRelightSnapshot.cpp']
    source=ROOT/'src/World/Lighting/RelightRequestAdmission.h';reference(source)
    text=source.read_text();assert text.index('private:')<text.index('const void *World')
    assert text.count('friend class')==1 and 'friend class UWorld;' in text
    for token in ['std::weak_ptr<const uint64_t> Clock','!Clock.expired()',
                  'RootId<=JobId','PredecessorId<JobId','WorldEpoch==world_epoch',
                  '!Clock.owner_before(clock)','clock.owner_before(Clock)']:
        assert token in text,token
    queue=current['src/World/Lighting/RelightRetryQueue.h']
    assert 'for (auto &job : jobs) { job.Admission = {}; Jobs.push_back(std::move(job)); }' in queue
    assert 'for (auto &job : jobs) job.Admission = {};\n    AppendOwned(jobs);' in queue
    assert queue.index('private:')<queue.index('void AppendOwned(')
    for name in ['src/Test/RelightRequestAdmissionFixture.h', 'src/World/Lighting/RelightCaptureInputDomain.h']:
        reference(ROOT/name)

    frozen=read(b/'registration.json')['source'];assert source_snapshot(ROOT)==frozen
    assert read(b/'unit-build.outcome.json')['exit_code']==0
    assert read(b/'layout.outcome.json')['exit_code']==0
    baseline=Path(contract['preimages'][0]['path']).parents[4]
    assert baseline.name=='n14-m06-k04-provenance-registration-r1'
    assert read(baseline/'layout.outcome.json')['exit_code']==0
    assert 'cutum::RelightComputeResult\tsize(744)' in (baseline/'layout.stdout').read_text()
    assert 'UChunkRelightSnapshot\tsize(1072)' in (b/'layout.stdout').read_text()
    for path in [baseline/'layout.outcome.json',baseline/'layout.stdout',baseline/'layout.cpp',b/'layout.outcome.json',b/'layout.stdout',b/'layout.cpp',b/'unit-build.outcome.json',b/'unit-build.stdout',b/'registration.json']:
        reference(path)
    execution=read(b/'execution.json');reference(b/'execution.json')
    names=['admission','capture','retry','ids','handoff','relight','five','union','marker','deferred','queue','join','creator','generation','sync','async','protocol']
    assert execution['source_frozen'] and execution['source_sha256']==frozen['sha256'] and execution['unit_routes']==names
    for name in names:
        result=read(b/(name+'.json'));outcome=read(b/(name+'.outcome.json'))
        assert result['status']!='FAIL' and outcome['exit_code']==0 and outcome['seconds']<=1200
        for suffix in ['.json','.outcome.json','.stdout','.stderr']:
            reference(b/(name+suffix))
    admission=read(b/'admission.json');assert admission['status']=='PASS'
    assert admission['query_pairs']==48 and admission['query_attempts']==0
    cases={c['id']:c for c in admission['cases']}
    assert cases['three-world-roots']['roots']==3 and cases['three-world-roots']['context_controls']==5
    assert cases['actual-world96-generic97']['retained_world']==96 and cases['actual-world96-generic97']['retained_generic']==97
    assert cases['generic-entry-controls']['public_append_modes']==2 and cases['generic-entry-controls']['generic_builder_modes']==3
    chain=cases['real-successor-chain']['job_ids'];root=cases['real-successor-chain']['root']
    assert root>0 and chain==[root,root+1,root+2] and cases['real-successor-chain']['same_payload']
    assert admission['layout']==dict(admission=88,spec=192,snapshot=1072,result=832,world=19840)
    capture=read(b/'capture.json');assert capture['captures']==30 and capture['query_pairs']==240 and capture['query_attempts']==0
    unit=reference(b/'tested-world_owned_storage_test.exe');assert unit['sha256']==execution['unit_exe_sha256']
    validate_record(read(b/'release-provenance.json'),frozen,b/'tested-Cubatarium.exe')
    assert read(b/'desktop.outcome.json')['exit_code']==0
    for name in ['release-provenance.json','tested-Cubatarium.exe','desktop.outcome.json','desktop.stdout','desktop.stderr']:
        reference(b/name)
    previous=ROOT/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k04-provenance-r1'
    assert read(previous/'admission.outcome.json')['exit_code']==1
    assert read(previous/'admission.json')['exception']=='three actual root certificates'
    for name in ['admission.json','admission.outcome.json','registration.json','tested-world_owned_storage_test.exe']:
        reference(previous/name)
    previous2=ROOT/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k04-provenance-r2'
    assert read(previous2/'admission.outcome.json')['exit_code']==1
    assert read(previous2/'admission.json')['exception']=='stale returned owner transfers to exact refused successor before original release'
    for name in ['admission.json','admission.outcome.json','registration.json','tested-world_owned_storage_test.exe']:
        reference(previous2/name)
    layout_contract_path=ROOT/'docs/streaming/S4_02_M06_K04_PROVENANCE_LAYOUT_RECONCILIATION_2026_12_12.json'
    layout_contract=read(layout_contract_path);reference(layout_contract_path)
    layout_files=set()
    for entry in layout_contract['preimages']:
        path=Path(entry['path']);actual=reference(path)
        assert actual['bytes']==entry['bytes'] and actual['sha256']==entry['sha256']
        name=path.as_posix().split('/preimages/',1)[1];layout_files.add(name)
        old_fixture=path.read_text(encoding='utf-8-sig');new_fixture=(ROOT/name).read_text(encoding='utf-8-sig')
        reference(ROOT/name)
        if path.name=='TerrainCreatorSourceLayoutFixture.h':
            new_fixture=new_fixture.replace('{"world_bytes_before_request_provenance",19752},\n    {"world_relight_request_provenance_fixed_bytes",sizeof(RelightRequestAdmission)},','')
        else:
            assert new_fixture.count('==(19752+sizeof(RelightRequestAdmission))')==1
            new_fixture=new_fixture.replace('==(19752+sizeof(RelightRequestAdmission))','==19752')
            new_fixture=new_fixture.replace('original core layouts plus priced relight request provenance','all owned layouts unchanged')
            new_fixture=new_fixture.replace('accepted core layouts plus priced relight request provenance',
                'all accepted owned layouts unchanged' if path.name=='ColumnMetadataUnionFixture.h' else 'accepted owned layout unchanged')
        assert new_fixture==old_fixture, name
    assert len(layout_files)==12 and layout_contract['threshold_changes']==0
    for prior in [previous,previous2]:
        prior_files=read(prior/'registration.json')['source']['files']
        assert set(prior_files)==set(frozen['files'])
        changed={name for name in prior_files if prior_files[name]!=frozen['files'][name]}
        assert changed==layout_files|{'src/Test/RelightRequestAdmissionFixture.h'},changed
    previous3=ROOT/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k04-provenance-r3'
    assert read(previous3/'five.outcome.json')['exit_code']==1
    assert read(previous3/'five.json')['exception']=='all owned layouts unchanged'
    assert read(previous3/'admission.json')['status']=='PASS'
    for name in ['admission.json','five.json','five.outcome.json','registration.json','tested-world_owned_storage_test.exe']:
        reference(previous3/name)
    owner_map=ROOT/'docs/streaming/S4_02_M06_K04_PROVENANCE_FIXTURE_OWNER_MAP_2026_12_12.json'
    reference(owner_map)
    diagnostic_path=b/'reader-locale-hash-diagnostic.json';diagnostic=read(diagnostic_path);reference(diagnostic_path)
    assert diagnostic['previous_reader_exit']==1 and not diagnostic['production_source_changed']
    for row in read(owner_map)['source_rows']:
        body=function((ROOT/row['path']).read_text(encoding='utf-8-sig'),row['signature'])
        assert hashlib.sha256(body.encode()).hexdigest()==row['body_sha256']
        if 'legacy_locale_body_sha256' in row:
            legacy=function((ROOT/row['path']).read_text(encoding=diagnostic['locale']),row['signature'])
            assert hashlib.sha256(legacy.encode()).hexdigest()==row['legacy_locale_body_sha256']
    transfer=admission['returned_transfer_observation']
    assert transfer['world_requests']==1 and transfer['builder_requests']==0 and not transfer['returned']
    assert transfer['next_id']==root+2
    reference(Path(__file__))
    result=dict(status='PASS_K04_3_ACTUAL_WORLD_REQUEST_ADMISSION_LINEAGE',source_sha256=frozen['sha256'],
                original_engine_transitions_unchanged=True,world_gate=96,generic97_preserved=True,
                successor_chain=chain,query_pairs=48,query_attempts=0,
                added_per_spec_snapshot_result=88,added_world_fixed=88,
                gates={k:'PASS' for k in contract['cases']},references=list(refs.values()),
                K04_complete=False,whole_queue_qualified=False,whole_N_qualified=False,full_S0_S6_complete=False)
    with args.output.open('x',encoding='utf-8') as out:
        json.dump(result,out,indent=2);out.write('\n')
    print(result['status'],len(refs),'references')


if __name__=='__main__':
    main()

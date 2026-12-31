"""Exact unchanged predecessor producer/store/control dependencies for C07.

Historical omissions remain historical executions; this is source-path reuse.
Shared rendering/physical consumers require the separate native57 batch.
"""
import hashlib
import json
from pathlib import Path
import subprocess

R=Path(__file__).resolve().parents[3]
B=R/'build/desktop-msvc/s4-blockmerge-source'
D=R/'docs/streaming'
BASE='4b24b99dfbfb949583f84364cdb30ae4265bbd3d'


def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def ref(p):
    p=Path(p);x=p.read_bytes()
    return dict(path=str(p),sha256=hashlib.sha256(x).hexdigest(),bytes=len(x))
def old(p):return subprocess.check_output(['git','show',BASE+':'+p],cwd=R).decode('utf-8').replace('\r\n','\n')
def verify(x):
    assert ref(x['path'])==x,x['path']
    return Path(x['path'])
def function(text,signature):
    start=text.index(signature)
    end=text.index('\n}\n',start)+3
    return text[start:end]


def main():
    out=B/'b05-c07-predecessor-control-dependencies-r1';assert not out.exists()
    refs=[]
    # Full-file equality of the accepted Flow producer paths and their actual
    # source/context/omission fixture. No renderer path is inferred unchanged.
    for name in ['src/World/Streaming/ColumnFlowExecutor.cpp','src/World/Streaming/ColumnFlowExecutor.h',
                 'src/World/Streaming/ColumnFlowScheduler.h','src/World/Core/MarkRelitInstall.cpp',
                 'src/Test/ColumnFlowSourceContextFixture.h','src/Test/ColumnFlowActualWriterFixture.h',
                 'src/Test/ColumnRecordWriterProvenanceFixture.h','src/Test/ColumnRecordWorldWritersFixture.h']:
        assert (R/name).read_text(encoding='utf-8')==old(name),name
        refs.append(ref(R/name))
    # Entire World.cpp differs only in the registered physical warmup guard.
    # The source/control boundaries use data/store-only producer operations.
    path=R/'src/World/Core/World.cpp';current=path.read_text(encoding='utf-8')
    newer='''         (!ChunkDemandAuthorityEnabled() ||
          (demand->desired_light_rev <= demand->published_light_rev &&
           demand->desired_geom_rev <= demand->published_geom_rev &&
           demand->desired_coverage_gen <= demand->published_coverage_gen)) &&'''
    older='''         demand->desired_light_rev <= demand->published_light_rev &&
         demand->desired_geom_rev <= demand->published_geom_rev &&
         demand->desired_coverage_gen <= demand->published_coverage_gen &&'''
    assert current.count(newer)==1
    assert current.replace(newer,older)==old('src/World/Core/World.cpp')
    refs.append(ref(path))
    signature='ColumnRecordBirthProducer UWorld::MakeColumnRecordBirthProducer('
    control=read(B/'a05-n14-m04-b03-final-aggregate-r1/source-control-qualification.json')
    original=next(x for x in control['refs'] if x['path'].endswith('positive.cpp'))
    originaltext=verify(original).read_text(encoding='utf-8')
    assert function(current,signature)==function(originaltext,signature)
    assert control['actual_expected_failure_exit']==1
    assert control['omission_boundary']==[True,True,False] and control['restored_boundary']==[True]*3
    for key in ('control','control_build','restoration','restored_positive'):verify(control[key])
    refs.append(ref(B/'a05-n14-m04-b03-final-aggregate-r1/source-control-qualification.json'))
    # Exact source reconstruction keeps all old store operations/IDs/layout
    # and query semantics; current D5 prices the existing fixed state.
    path=R/'src/World/Streaming/ColumnRecord.h';store=path.read_text(encoding='utf-8')
    assert store.count('  friend class UChunkEmergeCoordinator;\n')==1
    assert store.replace('  friend class UChunkEmergeCoordinator;\n','')==old('src/World/Streaming/ColumnRecord.h')
    refs.append(ref(path))
    path=R/'src/World/Streaming/ColumnRecordBirthSource.h';producer=path.read_text(encoding='utf-8')
    extended='''  FlowStage,FlowRetirement,FlowTruth,FlowWorldIntent,FlowTransfer,FlowEnqueue,FlowWork,FlowFocus,
  CoordinatorSoftHeld,CoordinatorLitCommitted,CoordinatorCommittedClear,CoordinatorFaceDebt,
  CoordinatorFaceMask,CoordinatorPublishProgress,CoordinatorPublishFollowup,CoordinatorFirstCoverage,CoordinatorNeighborDebt,Count'''
    assert producer.count(extended)==1
    producer=producer.replace(extended,'  FlowStage,FlowRetirement,FlowTruth,FlowWorldIntent,FlowTransfer,FlowEnqueue,FlowWork,FlowFocus,Count')
    assert producer.replace('  friend class UChunkEmergeCoordinator;\n','')==old('src/World/Streaming/ColumnRecordBirthSource.h')
    refs.append(ref(path))
    common=read(B/'b05-c07-predecessor-release-r1/common/raw.json')
    assert all(x['passed'] for x in common['cases'])
    assert [common['layout_before_gate'][k] for k in ('node','sentinel','fixed_source','world_expected','world_coallocated_expected')]==[304,304,344,19744,19760]
    current_join=read(B/'b05-c07-predecessor-release-r1/independent-verification.json')
    assert current_join['current_flow19_arrays_identical'] and current_join['current_isolation8_raw_identical']
    refs.append(ref(B/'b05-c07-predecessor-release-r1/independent-verification.json'))
    result=dict(status='PASS_EXACT_PREDECESSOR_CONTROL_SOURCE_DEPENDENCIES_PHYSICAL_NATIVE_OPEN',
                reader=ref(__file__),refs=refs,historical_B03_omission_execution=control['control'],
                B03_actual_producer_factory_exact=True,all_old_store_operations_and_producer_ids_preserved=True,
                Flow_producer_and_context_fixtures_exact=True,current_source_node_and_fixed_layout=[304,344,19744,19760],
                new_omission_executions=0,
                limitation='Source-only reuse of accepted predecessor control paths. Current real physical publication, lifecycle/render recovery and startup dependencies remain bound to the exact affected native57 batch, not qualified by this inverse.',
                C07_complete=False,B05_complete=False,C08_complete=False,full_S0_S6_complete=False)
    out.mkdir();(out/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(result['status'])


if __name__=='__main__':main()

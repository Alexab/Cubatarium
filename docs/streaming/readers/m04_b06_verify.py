"""Independent bounded B06 source/lifecycle/ABI join. No build/native launch."""
import copy
import hashlib
import json
from pathlib import Path
import subprocess
import sys

R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'m04-b06-focused-r1';D=R/'docs/streaming'
REFS={}


def ref(p):
    p=Path(p);x=p.read_bytes();v=dict(path=str(p),sha256=hashlib.sha256(x).hexdigest(),bytes=len(x));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def old(commit,path):return subprocess.check_output(['git','show',commit+':'+path],cwd=R).decode('utf-8').replace('\r\n','\n')


def lifecycle(v):
    assert v['status']=='PASS_SCOPED_B06_FLOW_CURRENTNESS_AND_LAYOUT_REQUIRES_FULL_B06'
    assert v['baseline'] is False
    f=v['flow'];assert f['clear_old_source_current'] is False and f['retire_old_source_current'] is False
    assert f['revision_after_clear']>f['revision_before'] and f['generation_after_clear']>f['generation_before'] and f['physical_record_and_data_retained']
    c={x['id']:x['detail'] for x in v['cases']};assert set(c)=={f'L{i:02}' for i in range(1,10)} and all(x['passed'] for x in v['cases'])
    assert c['L01']['actual_erase_recreate'] and c['L01']['declared_after']==c['L01']['declared_before']+1
    assert all(c['L02'][k] for k in ('actual_clear','sentinel_retained','voxel_data_retained'))
    assert c['L04']['actual_world_replacement_retirement'] and c['L04']['old_source_rejected']
    assert c['L05']['last_owner_destroyed'] and c['L05']['same_address_replacement_rejected'] and c['L05']['expired_query_requests']==0
    assert c['L06']['forged_contexts_rejected']==10 and c['L06']['actual_frame_input_invalidation']
    states=c['L07']['actual_query_states'];assert len(states)==8 and len({x['state'] for x in states})==8
    assert all(x['iterations']==8 and x['ordinary_requests']==0 and x['strong_count_preserved'] for x in states)
    assert c['L07']['expired_queries']==8 and c['L07']['expired_requests']==0
    assert c['L08']['actual_node_operand']==304 and c['L08']['wrong_actual_shapes_rejected']==2 and c['L08']['profile_policy_negative_variants']==5 and c['L08']['checked_arithmetic']
    assert [c['L09'][k] for k in ('node','sentinel','fixed_source','world','coallocated_world','record_payload')]==[304,304,344,19744,19760,240]
    assert c['L09']['new_per_record_fields']==c['L09']['new_fixed_store_fields']==0


def main():
    summary=read(B/'summary.json');assert summary['status']=='PASS_B06_FOCUSED_AND_AFFECTED5_REQUIRES_INDEPENDENT_JOIN'
    build=linked(summary['build']);verify(build['log']);verify(build['executable']);assert build['exit_code']==0
    assert source_snapshot(R)==build['source']
    assert build['command']==['cmake','--build','build/desktop-msvc','--config','Release','--target','world_owned_storage_test','--parallel','8']
    raws={}
    for row in summary['rows']:
        o=linked(row['outcome']);assert row['status']==o['status']=='PASS' and o['exit_code']==0 and o['seconds']<1200
        for key in ('stdout','stderr','executable'):verify(o[key])
        assert o['executable']==build['executable']
        value=linked(o['raw']);assert value['status'].startswith('PASS') and 'exception' not in value
        raws[row['case']]=value
    assert set(raws)=={'lifecycle','common','flow-context','coordinator-context','flow19'}
    lifecycle(raws['lifecycle'])
    assert [x['id'] for x in raws['common']['cases']]==['D1','D2','D3','D4','D5'] and all(x['passed'] for x in raws['common']['cases'])
    assert len(raws['flow-context']['cases'])==8 and all(x['passed'] for x in raws['flow-context']['cases'])
    assert len(raws['coordinator-context']['cases'])==6 and all(x['passed'] for x in raws['coordinator-context']['cases'])
    previous=read(H/'a05-n14-m04-b04-c07-final-r1/routes/full19/raw.json')['cases']
    assert len(raws['flow19']['cases'])==19
    for now,before in zip(raws['flow19']['cases'],previous):
        assert now['request_sizes']==before['request_sizes'] and now['passed'] and now['same_input_retry_complete'] and now['semantic_source_before_node']
    baseline=linked(read(H/'m04-b06-baseline-r1/outcome.json')['raw'])
    assert baseline['flow']['clear_old_source_current'] is True and baseline['flow']['retire_old_source_current'] is True
    assert baseline['flow']['revision_before']==baseline['flow']['revision_after_clear']
    assert baseline['layout']['source_has_node_layout_operand'] is False
    # Exact inverse proves no production store/record/data/intent mutation was
    # added: only an actual layout operand and existing source revision advance.
    name='src/World/Streaming/ColumnRecord.h';current=(R/name).read_text(encoding='utf-8');ref(R/name)
    projected=current.replace('    out.node_request_bytes=ColumnRecordNodeRequestBytes<decltype(Records)>();\n','').replace('void InvalidateFlowIntents() { ++FlowIntentGeneration; Birth.Advance(Birth.revision); }','void InvalidateFlowIntents() { ++FlowIntentGeneration; }')
    assert projected==old('54d7e8f5c2e57078d2cfc1d2cf7c7e585c974bd8',name)
    name='src/World/Streaming/ColumnRecordBirthSource.h';text=(R/name).read_text(encoding='utf-8');ref(R/name)
    text=text.replace('#include "World/Streaming/ColumnRecordNodeLayout.h"\n','').replace('  size_t node_request_bytes{}; // Actual admitted native map representation; snapshot only.\n','')
    text=text.replace('    if(!ColumnRecordNativeNodeProfileSupported()||node_request_bytes!=304||\n       !n||*n>=SIZE_MAX/node_request_bytes)return std::nullopt;\n    return (static_cast<size_t>(*n)+1)*node_request_bytes;','    if(!n||*n>=SIZE_MAX/304)return std::nullopt;\n    return (static_cast<size_t>(*n)+1)*304;')
    text=text.replace('&&node_request_bytes==s.node_request_bytes','')
    assert text==old('54d7e8f5c2e57078d2cfc1d2cf7c7e585c974bd8',name)
    descriptor=(R/'src/World/Streaming/ColumnRecordNodeLayout.h').read_text(encoding='utf-8');ref(R/'src/World/Streaming/ColumnRecordNodeLayout.h')
    assert 'std::_Tree_node<Value,Pointer>' in descriptor and 'std::pmr::polymorphic_allocator<Value>' in descriptor and 'sizeof(Node)==304' in descriptor
    assert 'return 0;' in descriptor and '202604L' in descriptor and '202609L' in descriptor
    # Historical actual pinned 202604 proof, not another host/profile claimed
    # executed today. Its payload/map representation is unchanged at B06.
    oldbase=H/'a05-n14-m04-b04-c07-final-r1';registration=read(oldbase/'registration.json')
    oldout=read(oldbase/'routes/common/outcome.json');assert oldout['exit_code']==0 and not oldout['hang_killed']
    assert oldout['source_sha256']==registration['source']['sha256']
    for key in ('stdout','stderr','exe_archive','registration'):verify(oldout[key])
    historical=linked(oldout['raw']);d5=next(x for x in historical['cases'] if x['id']=='D5');assert d5['passed']
    assert [d5['detail'][k] for k in ('record_node_bytes','record_sentinel_bytes','fixed_store_source_bytes','world_bytes','world_coallocated_bytes')]==[304,304,344,19744,19760]
    legacy_profile=old(registration['head'],'src/Core/Memory/RootStorageSource.h')
    legacy_fixture=old(registration['head'],'src/Test/ColumnRecordBirthSourceFixture.h')
    assert '_MSVC_STL_VERSION == 145' in legacy_profile and '_MSVC_STL_UPDATE == 202604L' in legacy_profile and '202609' not in legacy_profile and '_ITERATOR_DEBUG_LEVEL == 0' in legacy_profile
    assert 'root.supported' in legacy_fixture and 'base==304&&node==304&&root.supported' in legacy_fixture
    legacy_store=old(registration['head'],'src/World/Streaming/ColumnRecord.h')
    start='struct ColumnRecord\n';end='class UColumnRecordStore\n'
    assert legacy_store[legacy_store.index(start):legacy_store.index(end)]==current[current.index(start):current.index(end)]
    marker='  struct StoredRecord : ColumnRecord\n'
    for value in (legacy_store,current):assert marker in value
    assert legacy_store[legacy_store.index(marker):legacy_store.index('  // Resource outlives',legacy_store.index(marker))]==current[current.index(marker):current.index('  // Resource outlives',current.index(marker))]
    negative=[]
    for name in ('flow-current','node-layout','passive-allocation','fixed-pricing'):
        value=copy.deepcopy(raws['lifecycle'])
        if name=='flow-current':value['flow']['clear_old_source_current']=True
        else:
            target=next(x for x in value['cases'] if x['id']=={'node-layout':'L08','passive-allocation':'L07','fixed-pricing':'L09'}[name])['detail']
            if name=='node-layout':target['actual_node_operand']=305
            if name=='passive-allocation':target['actual_query_states'][0]['ordinary_requests']=1
            if name=='fixed-pricing':target['fixed_source']=352
        try:lifecycle(value)
        except AssertionError:negative.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected B06 reader mutation '+name)
    assert source_snapshot(R)==build['source']
    output=dict(status='PASS_ORIGINAL_B06_L01_L11_PRECOMMIT_REQUIRES_WITNESS',contract=ref(D/'S4_02_M04_B06_FINITE_CONTRACT_2026_12_11.json'),reader=ref(__file__),source_sha256=build['source']['sha256'],lifecycle_cases=9,affected_release_routes=5,passive_states=9,queries_per_state=8,current_supported_profile='Win64/MSVC-STL145/202609/iterator0',historical_supported_profile='Win64/MSVC-STL145/202604/iterator0 actual prior immutable request proof + exact unchanged payload/node model',unknown_profiles='NOT_SUPPORTED_UNKNOWN_BYTES',negative_reader_controls=negative,refs=list(REFS.values()),B06_complete=False,M04_complete=False,N14_complete=False,full_S0_S6_complete=False)
    destination=B/'independent-verification.json';assert not destination.exists();destination.write_text(json.dumps(output,indent=2)+'\n',encoding='utf-8');print(output['status'])


if __name__=='__main__':main()

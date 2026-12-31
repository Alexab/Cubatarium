"""Finite J05/J06/J07 reconciliation on the current frozen production source."""
import copy
import hashlib
import json
import sys
from pathlib import Path
R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
D=R/'docs/streaming';BASE=R/'build/desktop-msvc/s4-blockmerge-source'
B=BASE/'n14-m06-k02-creator-c06-finish-r1';P=BASE/'n14-m06-k02-creator-c06-j04-context-r1'
refs={}

def ref(path):
    path=Path(path);data=path.read_bytes();value=dict(path=str(path),bytes=len(data),sha256=hashlib.sha256(data).hexdigest());refs[str(path)]=value;return value
def exact(value):assert ref(value['path'])==value,value['path']
def read(path):ref(path);return json.loads(Path(path).read_text(encoding='utf-8-sig'))

def checks(handoff,lifecycle,core,input_raw):
    assert all(handoff['cases'].values()) and len(handoff['cases'])==6
    assert handoff['boundary_checks']==[True]*3 and handoff['boundary_data_preserved']
    assert handoff['cooperative_escaped_families']==8 and handoff['entry_threshold']==50 and handoff['entry_actual_columns']==51
    assert handoff['query_count']==8 and handoff['query_requests']==handoff['fixed_state_requests']==0
    assert handoff['forged_stale_expired_controls']
    assert all(lifecycle['cases'].values()) and len(lifecycle['cases'])==6 and lifecycle['boundary_checks']==[True]*3
    assert lifecycle['operation_reset_kinds']==3 and lifecycle['same_bank_across_operations'] and lifecycle['operation_refusal_preserved_bank']
    assert lifecycle['foreign_root_recovery'] and lifecycle['registry_replacement_rejected'] and lifecycle['expired_world_escaped_families']==8
    assert lifecycle['all_frame_entry_pause_flags'] and lifecycle['saturating_exhaustion_controls']
    assert lifecycle['budgeted_quiesce_ticks']<32 and lifecycle['dedicated_flags_pool_observed']
    for kind in ['active','inactive','unknown']:
        assert lifecycle[kind+'_query_count']==8 and lifecycle[kind+'_query_requests']==0
    assert lifecycle['session_inline_bytes']==1280
    assert [r['id'] for r in core['cases']]==['A01','A02','A03','A04','A05'] and all(r['passed'] for r in core['cases'])
    c={r['id']:r['detail'] for r in core['cases']}
    assert all(c['A01'][k] for k in ['nested_exception_parent_restored','clear_old_scope_retired','revision_exhaustion_rejected','epoch_exhaustion_rejected','pending_unsupported_ancestor_preserved'])
    assert c['A02']['passive_queries']==8 and c['A02']['query_allocations']==0
    assert c['A03']['raw_future_context_rejected'] and c['A03']['actual_clear_retires_interval']
    assert c['A04']['raw_air_context_rejected'] and c['A05']['no_streamer_actual_write_preserved']
    assert all(input_raw['cases'].values()) and input_raw['source_query_count']==8 and input_raw['source_query_requests']==0
    assert input_raw['legacy_prefix_upper']==4 and input_raw['spatial_prefix_upper']==26 and input_raw['actual_saved_edits_preserved']
    assert input_raw['unknown_scan_batches']==3 and input_raw['candidate_paths_retired']
    assert input_raw['factory_bytes']==input_raw['factory_model']==1504

def span(text,start,end):return text[text.index(start):text.index(end,text.index(start))]

def main():
    assert not (B/'verification.json').exists();source=source_snapshot(R)
    assert read(B/'registration.json')['source']==read(P/'registration.json')['source']==source
    summary=read(B/'summary.json');exact(summary['executable']);exact(summary['registration']);exact(summary['reused_current_release_provenance'])
    assert summary['new_builds']==summary['new_native_runs']==0
    assert [r['id'] for r in summary['rows']]==['bounds','direct','worker','handoff','lifecycle','core-context']
    for row in summary['rows']:
        exact(row['raw']);exact(row['outcome']);out=read(Path(row['outcome']['path']))
        assert out['exit_code']==0 and not out['timeout'];exact(out['stdout']);exact(out['stderr'])
        assert read(Path(row['raw']['path']))['status'].startswith('PASS')
    input_raw=read(P/'original-input/raw.json')
    handoff=read(B/'handoff/raw.json');lifecycle=read(B/'lifecycle/raw.json');core=read(B/'core-context/raw.json')
    checks(handoff,lifecycle,core,input_raw)
    for label in ['bounds','direct','worker']:
        value=read(B/label/'raw.json');assert value['source_query_count']==8 and value['source_query_requests']==0
        if label!='bounds':assert all(value['cases'].values()) and value['factory_bytes']==value['factory_model']
    worker=read(B/'worker/raw.json');assert worker['physical_limit']==8 and worker['all_six_copy_writers'] and worker['allocator_protocol_kinds']==12
    assert worker['active_source_query_count']==8 and worker['active_source_query_requests']==0 and worker['empty_buffer_move_copy_late_write_last_owner']
    assert worker['buffer_inline_bytes']==32 and worker['result_inline_bytes']==96
    receipts={}
    for i in range(1,5):
        receipt=read(D/f'S4_02_M06_K02_CREATOR_C06_J{i:02}_ACCEPTANCE_2026_12_12.json');exact(receipt['verification']);read(Path(receipt['verification']['path']));receipts[f'J{i:02}']=receipt
    assert receipts['J02']['actual_cases'][-2]['id']=='D06'
    direct_history=next(r['detail'] for r in receipts['J02']['actual_cases'] if r['id']=='D06');assert direct_history['earlier_unknown_history_preserved']
    # Current production branches equal the accepted source versions, rather
    # than rerunning earlier source-coupled readers against a different hash.
    file='src/World/Core/WorldCooperativeOps.cpp';ref(R/file);current=(R/file).read_text()
    direct_before=(BASE/'n14-m06-k02-creator-c06-j02-fixed-r1/preimages'/file).read_text();ref(BASE/'n14-m06-k02-creator-c06-j02-fixed-r1/preimages'/file)
    assert span(current,'bool UWorldCooperativeSession::AdvanceGeneration(','void UWorldCooperativeSession::PublishDirectWriteSource')==span(direct_before,'bool UWorldCooperativeSession::AdvanceGeneration(','void UWorldCooperativeSession::PublishDirectWriteSource')
    worker_before=(BASE/'n14-m06-k02-creator-c06-j03-r2/preimages'/file).read_text();ref(BASE/'n14-m06-k02-creator-c06-j03-r2/preimages'/file)
    assert span(current,'bool UWorldCooperativeSession::AdvanceParallelGeneration(','void UWorldCooperativeSession::RecordWorkerInstallSource')==span(worker_before,'bool UWorldCooperativeSession::AdvanceParallelGeneration(','void UWorldCooperativeSession::RecordWorkerInstallSource')
    assert span(current,'void UWorldCooperativeSession::BeginInputSource(','CooperativeTerrainBounds UWorldCooperativeSession::GetTerrainColumnBounds')==span(worker_before,'void UWorldCooperativeSession::BeginInputSource(','CooperativeTerrainBounds UWorldCooperativeSession::GetTerrainColumnBounds')
    worker_registration=read(BASE/'n14-m06-k02-creator-c06-j03-r2/registration.json')['source']
    for name in ['src/World/Chunks/ChunkBuffer.h','src/World/Chunks/ChunkBuffer.cpp','src/World/Chunks/GenerationColumnSourcePublication.h','src/World/Chunks/TerrainCreationSource.h','src/World/Core/CooperativeTerrainInputSource.h','src/World/Core/CooperativeTerrainDirectSource.h','src/World/Core/CooperativeTerrainWorkerSource.h']:
        assert source['files'][name]==worker_registration['files'][name],name;ref(R/name)
    current_summary=read(P/'summary.json')
    for row in current_summary['rows']:
        exact(row['raw']);exact(row['outcome']);assert read(Path(row['raw']['path']))['status'].startswith('PASS')
    layout=core['layout']
    for key,value in dict(state_bytes=40,source_bytes=72,manager_bytes=1056,world_bytes=19744,record_payload_bytes=240,streamer_bytes=1632).items():assert layout[key]==value
    pricing={k:receipts[k]['borrowed_value_extents_bytes'] for k in ['J02','J03','J04']};assert pricing==dict(J02=344,J03=448,J04=568)
    assert receipts['J03']['measured_layout']['observer_bytes']==48 and receipts['J03']['measured_layout']['buffer_storage_bytes']==4680
    assert receipts['J03']['measured_layout']['lease_bytes']==152
    io=read(D/'S4_02_M06_K02_CREATOR_C05_I07_ACCEPTANCE_2026_12_12.json');exact(io['verification'])
    assert io['prices']['read_ring_extra_bytes']==26624 and io['prices']['common_credit_extra_bytes']==4112 and io['prices']['queued_load_capture_extra_bytes']==4096 and io['prices']['per_actual_buffer_storage_extra_bytes']==8
    validate_record(read(P/'release-provenance.json'),source,R/'bin/Cubatarium.exe')
    assert ref(P/'tested-Cubatarium.exe')['sha256']==ref(R/'bin/Cubatarium.exe')['sha256']
    ref(D/'S4_02_M06_K02_CREATOR_C06_FINISH_RECONCILIATION_CONTRACT_2026_12_12.json');ref(__file__)
    mutations=0
    for group,key,value in [(0,'cooperative_escaped_families',7),(0,'query_requests',1),(1,'same_bank_across_operations',False),(1,'operation_reset_kinds',2),(1,'registry_replacement_rejected',False),(1,'unknown_query_requests',1),(3,'actual_saved_edits_preserved',False)]:
        values=copy.deepcopy([handoff,lifecycle,core,input_raw]);values[group][key]=value
        try:checks(*values)
        except AssertionError:mutations+=1
        else:raise AssertionError(('reader accepted mutation',group,key))
    result=dict(status='PASS_C06_J05_J06_J07_RECONCILIATION_ONLY',source_sha256=source['sha256'],references=list(refs.values()),reader_mutations_rejected=mutations,
                scoped_verdicts=dict(J05='PASS_PREDECESSOR_TRANSITIONS_AND_PASSIVE_HISTORY',J06='PASS_CURRENT_COOPERATIVE_CONTROLS_AND_NESTING',J07='PASS_CURRENT_COOPERATIVE_PRICING_AND_AFFECTED_RELEASE'),
                runtime_cases=dict(handoff=handoff,lifecycle=lifecycle,core=core),borrowed_value_extents=pricing,io_added_backing=io['prices'],current_layout=layout,
                new_builds=0,new_native_runs=0,compile_inputs_unchanged=True,source_projection_matches_accepted=True,compiler_stack_frame_or_process_bound_claimed=False,
                C06_cases_complete_after_three_committed_receipts=7,C06_cases_total=8,C06_complete=False,K02_complete=False,M06_complete=False,full_S0_S6_complete=False)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(result['status'],'references',len(refs),'reader controls',mutations)

if __name__=='__main__':main()

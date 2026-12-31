"""Independent original B05 C01-C08 raw/source/physical/control aggregate.

No engine launch, build, source mutation or parent S0-S6 acceptance.
"""
import copy
import argparse
import hashlib
import json
from pathlib import Path
import runpy
import subprocess
import sys

R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
from b05_current_refusal_check import assess as physical_refusal
from b05_c06_control_reader import intent_ok
D=R/'docs/streaming';H=R/'build/desktop-msvc/s4-blockmerge-source'
B=H/'b05-c08-final-aggregate-r1'
REFS={}


def reference(p):
    p=Path(p);x=p.read_bytes()
    return dict(path=str(p),sha256=hashlib.sha256(x).hexdigest(),bytes=len(x))
def pin(p):
    value=reference(p);REFS[value['path']]=value
    return value
def verify(value):
    assert pin(value['path'])==value,value['path']
    return Path(value['path'])
def read(p):
    pin(p)
    return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def linked(value):return read(verify(value))
def process(row):
    outcome=linked(row['outcome']);raw=linked(row['raw'])
    for k in ('stdout','stderr'):verify(outcome[k])
    assert outcome['exit_code']==0
    if row.get('outcome_schema')=='fixed-focus-manual-v1':
        assert outcome['status']=='PASS_FIXED_O01_0_REFUSAL_RETRY_AND_CURRENT_PHYSICAL_CONTINUATION'
        assert 0<outcome['seconds']<30 and all(outcome['gates'].values())
    else:assert outcome['timeout'] is False
    assert row['raw']['path'] in outcome['command']
    return raw,outcome


def main():
    global B
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--artifacts',type=Path,default=B)
    args=parser.parse_args();B=args.artifacts.resolve()
    assert (H/'b05-c07-current-native57-r2/gpu32-verifier-adapter.json').is_file(), 'GPU32 independent completion required before aggregate execution'
    assert not B.exists()
    B.mkdir()
    (B/'executed-reader.py').write_bytes(Path(__file__).read_bytes())
    original=read(D/'S4_02_A05_N14_M04_II_B05_COORDINATOR_WRITERS_CONTRACT_2026_12_11.json')
    baseline=read(H/'a05-n14-m04-b05-coordinator-baseline-r1/baseline-run/raw.json')
    baseline_outcome=read(H/'a05-n14-m04-b05-coordinator-baseline-r1/baseline-run/outcome.json')
    assert baseline==linked(baseline_outcome['raw'])
    assert baseline_outcome['exit_code']==1 and not baseline_outcome['hang_killed']
    for key in ('stdout','stderr'):verify(baseline_outcome[key])
    assert baseline['status']=='FAIL' and baseline['all_data_and_common_source_passed'] is True and baseline['all_semantic_sources_passed'] is False
    assert [x['profile'] for x in baseline['cases']]==['full','flat']
    for x in baseline['cases']:
        assert x['actual_stored_callback'] and x['actual_node_requests']==1
        assert x['request_sizes']==[32,32,304] and x['common_source_before_node']
        assert x['semantic_source_before_node'] is False and x['data_hold_and_exact_intent_preserved']
        assert x['inactive_world_not_retargeted'] and x['same_key_repeat_declares_zero']
    operations=read(D/'S4_02_A05_N14_M04_II_B05_ACTUAL_OPERATIONS_2026_12_11.json')['cases']
    assert len(operations)==51 and {x['id'] for x in operations}=={f'O{i:02}' for i in range(1,52)}
    snapshot=source_snapshot(R)
    record=read(H/'b05-test-only-dependency-join-r1/release-provenance.json')
    validate_record(record,snapshot,R/'bin/Cubatarium.exe')
    join=read(H/'b05-test-only-dependency-join-r1/verification.json')
    assert join['current_source']==snapshot and join['source_delta']==['src/Test/ColumnCoordinatorActualWriterFixture.h']
    assert join['changed_test_header_excluded_from_canonical_compile']
    assert str(R/'src/Test/ColumnCoordinatorActualWriterFixture.h') not in join['canonical_local_include_closure']
    for item in join['canonical_projects']+join['unchanged_selected_physical_and_context_sources']:verify(item)
    verify(join['new_provenance']);verify(join['new_executable'])

    # Actual callback31 positives, including physical post-operation consumers.
    c=runpy.run_path(str(Path(__file__).with_name('b05_callback120_resume.py')))
    pin(Path(__file__).with_name('b05_callback120_resume.py'))
    pin(Path(__file__).with_name('b05_callback120_run_r2.py'))
    pin(Path(__file__).with_name('b05_callback120_run.py'))
    membership=read(D/'S4_02_B05_C08_CALLBACK120_CONTRACT_2026_12_11.json')['rows']
    specs={x['index']:x for x in membership}
    callback=read(H/'b05-current-callback120-r2/positive-summary.json')
    assert len(callback['rows'])==31
    covered={};regimes=set()
    for row in callback['rows']:
        raw,outcome=process(row);index=row['index']
        assert index not in covered
        c['positive'](specs[index],raw,outcome)
        assert raw['actual_gl']['major']>=3 and raw['actual_gl']['query_error']==0
        if index in (0,1,3,4):assert raw['continuation_prerequisites']['terrain_complete'] and raw['publication_after']['target_demand']['delivery_owners']['held'] is False
        if index in (0,1):assert intent_ok(raw) and raw['request_sizes']==[32,32,304]
        if index in (10,11):assert raw['peer_edits_preserved']
        if 12<=index<=35:
            expected_regime=(index-12)//8
            expected_mask=[0,1,2,4,8,16,32,63][(index-12)%8]
            assert raw['regime']==expected_regime and raw['mask']==expected_mask
            regimes.add((expected_regime,expected_mask))
        covered[index]=row['raw']
    assert len(regimes)==24
    callback120=read(H/'b05-current-callback120-r3/summary.json')
    assert callback120['frozen'] and len(callback120['rows'])==120
    expected_original={(s['index'],p) for s in membership for p in s['original_cutoffs']}
    expected_additional={(s['index'],p) for s in membership for p in s['additional_cutoffs']}
    assert len(expected_original)==108 and len(expected_additional)==12
    cutoff_seen=set();reader_negatives=[]
    for row in callback120['rows']:
        key=row['index'],row['prefix'];assert key not in cutoff_seen
        assert key in expected_original|expected_additional
        assert row['original']==(key in expected_original)
        raw,outcome=process(row)
        if row.get('outcome_schema')=='fixed-focus-manual-v1':outcome=dict(outcome,timeout=False)
        c['assess'](specs[key[0]],key[1],raw,outcome)
        if key==(0,0):
            bad=copy.deepcopy(raw);bad['semantic_source_before_node']=False
            try:c['assess'](specs[key[0]],key[1],bad,outcome)
            except AssertionError:reader_negatives.append(dict(case='O01/0',mutation='semantic_source_before_node',rejected=True))
            else:raise AssertionError('aggregate accepted missing actual callback source')
        cutoff_seen.add(key)
    assert cutoff_seen==expected_original|expected_additional
    callback_verification=read(H/'b05-current-callback120-r3/independent-verification.json')
    assert len(callback_verification['negative_controls'])==6

    # Physical20 has a separate exact original817 request/prefix universe.
    physical=read(H/'b05-current-physical20-positive-r1/summary.json')
    refusal=read(H/'b05-current817-r3/summary.json')
    physical_members=linked(physical['membership'])['cases']
    byid={x['id']:x for x in physical_members}
    assert len(physical['rows'])==20
    for row in physical['rows']:
        raw,outcome=process(row);index=row['index']
        assert index not in covered and raw['selected_case']==index and raw['selected_prefix']==-1
        assert raw['status'].startswith('PASS') and 'exception' not in raw
        assert raw['request_sizes']==byid[row['id']]['request_sizes']
        assert raw['consumer']['complete'] is True
        if index<36:assert raw['source_before_node'] is True
        if index in (38,39,40):assert raw['regime']==index-38
        if index==40:assert raw['before']['other_y_mask']==63 and raw['consumer']['independent_other_y_preserved']
        if index in (41,42,43,44,49,50):
            assert [raw['target'][k]-raw['publisher'][k] for k in range(3)]==operations[index]['direction']
        if index in (47,48):assert raw['frame_between'] is (index==48)
        if index in (45,46):assert raw['consumer']['expected_unresolved_gate'] and raw['consumer']['actual_recovery_complete'] is False
        covered[index]=row['raw']
    assert set(covered)==set(range(51))
    expected={(x['index'],p) for x in physical_members for p in x['cutoffs']}
    assert len(expected)==817 and not expected&cutoff_seen
    observed=set()
    for row in refusal['rows']:
        spec=byid[row['id']];key=spec['index'],row['prefix']
        assert key in expected and key not in observed
        raw,outcome=process(row)
        assert all(physical_refusal(spec,row['prefix'],raw,outcome['exit_code'],outcome['timeout']).values())
        if row['id']=='O03' and row['prefix']==0:
            bad=copy.deepcopy(raw);bad['ordinary_refusals']=0
            assert not all(physical_refusal(spec,0,bad,0,False).values())
            reader_negatives.append(dict(case='O03/0',mutation='ordinary_refusals',rejected=True))
        observed.add(key)
    assert observed==expected and len(observed|cutoff_seen)==937

    # Current source navigation stays independent from actual producer proof.
    mapping=read(H/'b05-c08-requirement-map-r1/map.json')
    assert (mapping['physical_count'],mapping['runtime_count'],mapping['gated_count'])==(42,30,12)
    for value in mapping['source_files']:verify(value)
    assert [x['id'] for x in mapping['coordinator_rows']]==[f'E{i:02}' for i in range(1,10)]
    assert [x['id'] for x in mapping['gated_rows']]==[f'G{i:02}' for i in range(1,13)]
    assert all(x['supported_normal_cold_producer'] is False for x in mapping['gated_rows'])
    assert all(x['cases'] for x in mapping['coordinator_rows'])
    for row,required in zip(mapping['coordinator_rows'],original['mapped_callsites']):
        assert row['id']==required['id'] and row['source']['api']==required['api']
        assert row['cases']==[x['id'] for x in operations if required['id'] in x['rows']]
    for row,required in zip(mapping['gated_rows'],original['gated_diagnostic_rows']):
        assert row['id']==required['id'] and row['source']['api']==required['api']
        assert row['classification']==required['classification']
    source_controls=read(H/'b05-c07-predecessor-control-dependencies-r1/verification.json')
    for value in source_controls['refs']:verify(value)
    assert source_controls['B03_actual_producer_factory_exact'] and source_controls['all_old_store_operations_and_producer_ids_preserved']
    predecessor=read(H/'b05-c07-predecessor-release-r1/summary.json')
    assert len(predecessor['rows'])==54
    for row in predecessor['rows']:
        out=linked(row['outcome']);assert out['exit_code']==0 and not out['timeout']
        for key in ('stdout','stderr'):verify(out[key])
        if row['raw']:linked(row['raw'])

    # Re-run only the pure C06 reader; it evaluates exact genuine omission,
    # restoration, actual context/passive queries and current supported layout.
    command=[sys.executable,'-B','tools/b05_c06_control_reader.py','--controls',str(H/'b05-c06-e01-control-r2'),'--output',str(B/'current-c06-read.json')]
    result=subprocess.run(command,cwd=R,capture_output=True,timeout=1200)
    (B/'c06-stdout.log').write_bytes(result.stdout);(B/'c06-stderr.log').write_bytes(result.stderr)
    assert result.returncode==0
    c06=read(B/'current-c06-read.json');assert c06['C06_complete'] is True

    # All original57 physical IDs remain: source-qualified actual25 plus actual
    # refreshed GPU32. Each native row is independently re-evaluated, and old
    # provenance is never relabeled as the current executable.
    native=runpy.run_path(str(Path(__file__).with_name('b05_native57_verify.py')))
    pin(Path(__file__).with_name('b05_native57_verify.py'))
    all_ids=set()
    for directory,batch,count in [('b05-c07-current-native57-r1','physical25',25),('b05-c07-current-native57-r2','gpu32',32)]:
        base=H/directory;summary=read(base/(batch+'-summary.json'));registration=read(base/'registration.json')
        assert summary['status']=='PASS_CURRENT_AFFECTED_NATIVE_BATCH' and len(summary['rows'])==count
        specs57={x['id']:x for x in linked(registration['membership'])['rows']}
        proof=linked(registration['provenance']);verify(registration['executable'])
        if batch=='gpu32':assert registration['source']==snapshot
        else:assert sorted(p for p in snapshot['files'] if snapshot['files'][p]!=registration['source']['files'].get(p))==join['source_delta']
        native['evaluate'].__globals__['B']=base
        for row in summary['rows']:
            assert row['id'] not in all_ids
            native['evaluate'](row,specs57[row['id']],proof)
            if batch=='gpu32' and len(all_ids)==25:
                bad=copy.deepcopy(row);bad['profile']='invalid'
                try:native['evaluate'](bad,specs57[row['id']],proof)
                except AssertionError:reader_negatives.append(dict(case=row['id'],mutation='native_profile',rejected=True))
                else:raise AssertionError('aggregate accepted wrong native profile')
            for value in row['artifacts']+[row['process'],row['restoration']]:verify(value)
            all_ids.add(row['id'])
    assert len(all_ids)==57
    gpu=read(H/'b05-c07-current-native57-r2/gpu32-verifier-adapter.json')
    verify(gpu['verification']);verify(gpu['adapter']);verify(gpu['source_join'])
    if 'continuation_registration' in gpu:
        continuation=linked(gpu['continuation_registration'])
        assert continuation['source']==snapshot
        verify(continuation['driver']);verify(continuation['executable']);verify(continuation['provenance'])
        recovery=linked(gpu['interruption_recovery'])
        assert len(recovery['completed'])==11 and recovery['interrupted_case_full_verdict']=='INCOMPLETE_NO_NORMAL_SHUTDOWN_OR_PROCESS_EXIT_EVIDENCE'
    coordinator=read(H/'b05-current-native15-r2/summary.json')
    assert [x['case'] for x in coordinator['rows']]==[f'coordinator-O{i}' for i in range(37,52)]
    selected=runpy.run_path(str(Path(__file__).with_name('b05_native15_verify.py')))
    old_record=linked(coordinator['provenance']);verify(coordinator['executable'])
    for row in coordinator['rows']:selected['assess'](row,old_record)
    assert reference(R/'bin/config.json')['sha256']=='b6cfe0701bcf00c2433cc0aaad85951fbe588abd24949fe59761d0369962fd93'
    assert world_fingerprint(R/'bin/worlds/EngineSmoke_N12Qualification_20261204_r1')=='122b3d40771a0042dfb84ac038a699f483acf79b5daed9456bcbe82b63d2570e'
    assert not (R/'bin/.engine-smoke.lock').exists()
    assert source_snapshot(R)==snapshot
    gates=[dict(id=x['id'],status='PASS',requirement=x['gate']) for x in original['finite_cases']]
    output=dict(status='PASS_ORIGINAL_B05_C01_C08_PRECOMMIT_REQUIRES_COMMITTED_WITNESS',
                original_contract=pin(D/'S4_02_A05_N14_M04_II_B05_COORDINATOR_WRITERS_CONTRACT_2026_12_11.json'),
                aggregate_contract=pin(D/'S4_02_B05_C08_FINAL_AGGREGATE_CONTRACT_2026_12_11.json'),reader=pin(__file__),
                current_source_sha256=snapshot['sha256'],operations=51,callback_refusals_original=108,
                callback_refusals_additional=12,physical_refusals=817,total_refusal_positions=937,
                predecessor_release_processes=54,predecessor_native_ids=57,coordinator_native_cases=15,
                physical_inventory=42,coordinator_rows=9,gated_rows=12,gates=gates,reader_negative_controls=reader_negatives,refs=list(REFS.values()),
                B05_complete=False,C08_complete=False,M04_complete=False,N14_complete=False,
                full_S0_S6_complete=False,next_action='Receipt/index/ledger/plan/commit and committed witness; only then B05 accepted and M04 5/8. All B06-B08/M05-M08/A-V/S0-S6 remain.')
    (B/'verification.json').write_text(json.dumps(output,indent=2)+'\n',encoding='utf-8')
    print(output['status'])


if __name__=='__main__':main()

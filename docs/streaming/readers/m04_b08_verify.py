"""Original M04 aggregate: retain accepted proofs and qualify their dependencies."""
import copy
import hashlib
import json
from pathlib import Path
import runpy
import subprocess
import sys

R=Path(__file__).resolve().parents[3];D=R/'docs/streaming';H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'m04-b08-aggregate-r1'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
REFS={};CACHE={};HISTORICAL={}


def reference(p):
    p=Path(p);p=p if p.is_absolute() else R/p
    b=p.read_bytes();return dict(path=str(p),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b))
def pin(p):
    v=reference(p);REFS[v['path']]=v;return v
def read(p):pin(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def matches(v,actual):return v['sha256']==actual['sha256'] and v.get('bytes',v.get('size_bytes'))==actual['bytes']
def verify(v,head=None,label=None):
    p=Path(v['path']);p=p if p.is_absolute() else R/p
    if str(p) not in CACHE:CACHE[str(p)]=reference(p)
    if matches(v,CACHE[str(p)]):REFS[str(p)]=CACHE[str(p)];return p
    # Only a changed tracked compile input can be a historical live-source ref.
    # Immutable raw/executable/log/receipt mismatch always fails.
    assert head and label,str(p)
    relative=p.relative_to(R).as_posix();assert relative.startswith(('src/','tools/','shaders/','cmake/')),relative
    raw=subprocess.check_output(['git','show',head+':'+relative],cwd=R)
    variants=[('Git',raw),('CRLF',raw.replace(b'\r\n',b'\n').replace(b'\n',b'\r\n'))]
    admitted=[(style,b) for style,b in variants if matches(v,dict(sha256=hashlib.sha256(b).hexdigest(),bytes=len(b)))]
    assert admitted,'Historical bytes do not match original committed proof: '+relative
    style,b=admitted[0];archive=B/'historical-source'/label/relative
    if not archive.exists():archive.parent.mkdir(parents=True,exist_ok=True);archive.write_bytes(b)
    archived=pin(archive);assert matches(v,archived)
    HISTORICAL[(label,relative)]=dict(proof=label,original_reference=v,original_commit=head,representation=style,archive=archived,disposition='HISTORICAL_SOURCE_ONLY_REQUALIFIED_BY_LATER_B04_B05_B06_B07')
    return archive
def linked(v):return read(verify(v))
def claims(v):
    assert set(v)=={'B01_B02','B03','B04','B05','B06','B07','common_raw','omission','restoration','lifecycle'}
    a,b,c,d,e,f=(v[k] for k in ('B01_B02','B03','B04','B05','B06','B07'))
    assert a['store_api_rows']==11 and a['node_refusal_prefixes']==11 and a['genuine_omission_controls']==1
    assert a['omission_boundary']==[True,True,False] and a['exact_source_restoration'] and a['ordinary_query_requests']==0
    common={x['id']:x for x in v['common_raw']['cases']};assert set(common)=={'D1','D2','D3','D4','D5'} and all(x['passed'] for x in common.values())
    assert common['D1']['detail']['actual_source_before_node']
    apis=common['D2']['detail']['actual_api_rows'];assert len(apis)==11 and all(x['before_declaration'] and x['before_input'] and x['cold_requests']==1 and x['hot_requests']==0 for x in apis)
    refused=common['D3']['detail']['actual_api_refusals'];assert len(refused)==11 and all(x['before_allocation'] and x['old_data_retained'] and x['prefixes']==1 for x in refused)
    omission=v['omission'];assert omission['status']=='FAIL' and omission['boundary_checks']==[True,True,False] and omission['boundary_data_preserved']
    assert v['restoration']['status']=='PASS_EXACT_SOURCE_RESTORATION' and v['restoration']['source_unchanged']
    assert b['B03_complete'] and b['logical_producers']==11 and b['original_physical_rows_retained']==40 and b['current_physical_rows']==41
    assert b['source_qualified_unit_cases']==74 and b['unit_original_logical_positions']==1290 and b['original_native53_and_trusted4']==57
    assert b['original_notification_finalization_positions']==371 and b['original_lifecycle_cases']==['L1','L2','L3','L4','L5','L6'] and b['G01_Full_native_separately_retained']
    assert b['genuine_omission_controls_retained']==1 and b['reader_controls']==1963
    assert c['B04_complete'] and c['logical_writer_ids']==[f'F{i:02}' for i in range(1,9)]
    assert c['original_positive_cases']==19 and c['original_refusal_positions_pass']==c['original_refusal_positions']==40
    assert c['default_scheduler_capacity']==1024 and c['all_four_intent_kinds_and_partial_replay_qualified'] and c['exact_actual_queue_owner_epoch_generation_lifecycle_qualified']
    assert c['genuine_F04_omission_cases']==4 and c['context_cases_pass']==8 and c['forged_contexts_rejected']==23 and c['passive_ordinary_requests']==0 and c['exact_source_restoration']
    assert d['physical_inventory']==42 and d['coordinator_rows']==9 and d['gated_rows']==12 and d['operations']==51
    assert [d[k] for k in ('callback_refusals_original','callback_refusals_additional','physical_refusals','total_refusal_positions')]==[108,12,817,937]
    assert d['predecessor_native_ids']==57 and d['coordinator_native_cases']==15 and len(d['reader_negative_controls'])==3
    assert e['source_sha256']==f['source_sha256'] and e['lifecycle_cases']==9 and e['affected_release_routes']==5 and e['passive_states']==9 and e['queries_per_state']==8
    runpy.run_path(str(Path(__file__).with_name('m04_b06_verify.py')))['lifecycle'](v['lifecycle'])
    assert f['reused_logical_cases']==70 and f['revalidated_current_native_cases']==f['current_native_launches']==2
    assert len(f['dependency_mapping'])==72 and len({x['id'] for x in f['dependency_mapping']})==72
    assert sum(x['disposition']=='REUSE_UNCHANGED_LOGICAL_BRANCH' for x in f['dependency_mapping'])==70
    for aggregate,n in [(b,6),(c,8),(d,8)]:
        assert len(aggregate['gates'])==n and all(x.get('verdict',x.get('status'))=='PASS' for x in aggregate['gates'])


def main():
    assert not (B/'verification.json').exists()
    contract=read(D/'S4_02_M04_B08_FINITE_CONTRACT_2026_12_11.json');parent=read(D/'S4_02_A05_N14_II_M04_RECORD_BIRTH_CONTRACT_2026_12_04.json')
    assert [c['id'] for c in parent['cases']]==[f'B{i:02}' for i in range(1,9)] and len(contract['gates'])==8
    current=source_snapshot(R);assert current['sha256']==contract['source_sha256']
    specs=[('B01_B02','S4_02_A05_N14_II_M04_I_COMMON_BIRTH_SOURCE_2026_12_04.json','a05-n14-ii-m04-record-birth-execution-r1/independent-verification.json','a05-n14-ii-m04-record-birth-execution-r1/checkpoint-r1/n14-m04-i-acceptance.json','b6e11a9dbdba14c7a8fce0b94ce69fd7809e597b'),('B03','S4_02_A05_N14_M04_II_B03_WORLD_WRITERS_ACCEPTANCE_2026_12_10.json','a05-n14-m04-b03-final-aggregate-r1/independent-verification.json','a05-n14-m04-b03-final-aggregate-r1/checkpoint-b03-r1/b03-acceptance.json','c9127a48e2ea4de1814dc8023f9672be26760185'),('B04','S4_02_A05_N14_M04_II_B04_FLOW_WRITERS_ACCEPTANCE_2026_12_11.json','a05-n14-m04-b04-final-aggregate-r2/independent-verification.json','a05-n14-m04-b04-final-aggregate-r2/checkpoint-b04-r1/b04-acceptance.json','4b24b99dfbfb949583f84364cdb30ae4265bbd3d'),('B05','S4_02_A05_N14_M04_II_B05_COMMITTED_ACCEPTANCE_2026_12_11.json','b05-c08-final-aggregate-r1/verification.json','b05-c08-final-aggregate-r1/committed-preacceptance-witness.json','54d7e8f5c2e57078d2cfc1d2cf7c7e585c974bd8'),('B06','S4_02_M04_B06_COMMITTED_ACCEPTANCE_2026_12_11.json','m04-b06-focused-r1/independent-verification.json','m04-b06-focused-r1/committed-preacceptance-witness.json','cf10db1072ce00436f122b99b83fdde10a384829'),('B07','S4_02_M04_B07_COMMITTED_ACCEPTANCE_2026_12_11.json','m04-b07-final14-r1/independent-verification.json','m04-b07-final14-r1/committed-preacceptance-witness.json','d53b4f0bf16fd7294728820219fdecd3917b018f')]
    values={};proofs=[];reference_checks=0
    for label,receipt_name,proof_name,witness_name,head in specs:
        receipt=read(D/receipt_name);proof=read(H/proof_name);witness=read(H/witness_name)
        subprocess.run(['git','merge-base','--is-ancestor',head,'HEAD'],cwd=R,check=True)
        assert receipt['B01_complete'] and receipt['B02_complete'] if label=='B01_B02' else receipt[label+'_complete']
        assert witness['status'].startswith('PASS_COMMITTED')
        receipt_proof=receipt.get('verification',receipt.get('independent_verification'));assert verify(receipt_proof)==H/proof_name
        proof_source=proof.get('source_sha256',proof.get('current_source_sha256'))
        assert proof_source==receipt.get('source_sha256',receipt.get('accepted_source_sha256'))
        if label in ('B03','B04'):assert receipt['tested_head']==head and witness['source_sha256']==proof_source
        for item in proof['refs']:verify(item,head,label);reference_checks+=1
        values[label]=proof
        proofs.append(dict(cases=['B01','B02'] if label=='B01_B02' else [label],receipt=pin(D/receipt_name),verification=pin(H/proof_name),witness=pin(H/witness_name),source_sha256=proof_source,historical_commit=head,reference_checks=len(proof['refs']),dependency_disposition='REVALIDATED_BY_CURRENT_B06_B07_AND_PREDECESSOR_B04_B05_JOINS'))
    c=H/'a05-n14-ii-m04-record-birth-execution-r1'
    values['common_raw']=read(c/'restored-focused-r1/raw.json')
    outcome=read(c/'control-r1/run/outcome.json');assert outcome['exit_code']==1 and not outcome['hang_killed']
    values['omission']=linked(outcome['raw']);values['restoration']=read(c/'control-r1/restoration.json')
    focus=read(H/'m04-b06-focused-r1/summary.json');life=linked(next(x for x in focus['rows'] if x['case']=='lifecycle')['outcome']);values['lifecycle']=linked(life['raw'])
    claims(values)
    # Reuse the current14 raw reader without re-executing any accepted process.
    b07=runpy.run_path(str(Path(__file__).with_name('m04_b07_verify.py')));b07['units'](read(H/'m04-b07-final14-r1/summary.json'),current)
    verify(read(D/'S4_02_M04_B07_COMMITTED_ACCEPTANCE_2026_12_11.json')['committed_witness'])
    final=read(H/'m04-b07-final14-r1/committed-final-declaration.json');assert final['status']=='PASS_COMMITTED_B07_FINAL_DECLARATION' and final['clean_tree']
    validate_record(read(R/'build/desktop-msvc/release-provenance.json'),current,R/'bin/Cubatarium.exe')
    assert reference(R/'bin/config.json')['sha256']=='b6cfe0701bcf00c2433cc0aaad85951fbe588abd24949fe59761d0369962fd93'
    assert world_fingerprint(R/'bin/worlds/EngineSmoke_N12Qualification_20261204_r1')=='122b3d40771a0042dfb84ac038a699f483acf79b5daed9456bcbe82b63d2570e'
    assert not (R/'bin/.engine-smoke.lock').exists() and source_snapshot(R)==current
    negative=[]
    for mutation in ('missing-case','before-insert','allocator','queue-intents','refusal','genuine-omission','restoration'):
        bad=copy.deepcopy(values)
        if mutation=='missing-case':del bad['B03']
        elif mutation=='before-insert':bad['common_raw']['cases'][0]['detail']['actual_source_before_node']=False
        elif mutation=='allocator':next(x for x in bad['lifecycle']['cases'] if x['id']=='L09')['detail']['node']=305
        elif mutation=='queue-intents':bad['B04']['all_four_intent_kinds_and_partial_replay_qualified']=False
        elif mutation=='refusal':bad['B05']['total_refusal_positions']=936
        elif mutation=='genuine-omission':bad['omission']['boundary_checks']=[True,True,True]
        else:bad['restoration']['source_unchanged']=False
        try:claims(bad)
        except (AssertionError,KeyError,ValueError):negative.append(dict(mutation=mutation,rejected=True))
        else:raise AssertionError('unrejected aggregate mutation '+mutation)
    for name,value,head,label in [('immutable-artifact',copy.deepcopy(proofs[1]['verification']),None,None),('historical-source',copy.deepcopy(next(iter(HISTORICAL.values()))['original_reference']),specs[1][4],'B03')]:
        value['sha256']='0'*64
        try:verify(value,head,label)
        except AssertionError:negative.append(dict(mutation=name,rejected=True))
        else:raise AssertionError('unrejected reference mutation '+name)
    assert reference_checks==7485 and len(HISTORICAL)==21
    gates=[dict(id=f'G{i:02}',case=parent['cases'][i-1]['id'],original_gate=parent['cases'][i-1]['gate'],status='PASS_READER_PRECOMMIT',proof=proofs[0 if i<=2 else i-2] if i<=7 else pin(__file__)) for i in range(1,9)]
    result=dict(status='PASS_ORIGINAL_M04_B01_B08_AGGREGATE_REQUIRES_COMMITTED_WITNESS',contract=pin(D/'S4_02_M04_B08_FINITE_CONTRACT_2026_12_11.json'),parent_contract=pin(D/'S4_02_A05_N14_II_M04_RECORD_BIRTH_CONTRACT_2026_12_04.json'),reader=pin(__file__),source_sha256=current['sha256'],gates=gates,accepted_proofs=proofs,reference_checks=reference_checks,historical_source_reconstructions=list(HISTORICAL.values()),current_fixed_prices=dict(node=304,sentinel=304,source=344,world=19744,coallocated_world=19760,record_payload=240),superseded_historical_fixed_prices='B01/B02 state200/world19600/coallocated19616 superseded by actual current B06 L09 prices; no per-record growth',negative_reader_controls=negative,refs=list(REFS.values()),B08_complete=False,M04_complete=False,N14_complete=False,A05_complete=False,full_S0_S6_complete=False,next_action='Commit preacceptance/index/ledger/plan, verify committed witness, then M04 8/8 and N14 4/8 declaration. M05-M08 and all remaining original scope stay OPEN.')
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'],reference_checks,'references',len(negative),'negative controls')


if __name__=='__main__':main()

"""Final original C06 requirement-to-evidence join; no parent numeric acceptance."""
import copy
import hashlib
import json
import subprocess
import sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];D=R/'docs/streaming'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from n14_m06_k02_creator_c06_recovery_verify import checks as recovery_checks
from n14_m06_k02_creator_c06_j02_verify import cases as direct_checks
from n14_m06_k02_creator_c06_j03_verify import cases as worker_checks
from n14_m06_k02_creator_c06_j04_context_verify import cases as disk_checks
from n14_m06_k02_creator_c06_j04_legacy_verify import checks as legacy_checks
from n14_m06_k02_creator_c06_finish_verify import checks as transition_checks
BASE=R/'build/desktop-msvc/s4-blockmerge-source'
P=BASE/'n14-m06-k02-creator-c06-j04-context-r1';F=BASE/'n14-m06-k02-creator-c06-finish-r1'
B=BASE/'n14-m06-k02-creator-c06-join-r1';refs={}

def ref(path):
    path=Path(path);data=path.read_bytes();value=dict(path=str(path),bytes=len(data),sha256=hashlib.sha256(data).hexdigest());refs[str(path)]=value;return value
def exact(value):assert ref(value['path'])==value,value['path']
def read(path):ref(path);return json.loads(Path(path).read_text(encoding='utf-8-sig'))

def mapping_checks(rows):
    assert [r['id'] for r in rows]==[f'J{i:02}' for i in range(1,9)]
    assert all(r['status'].startswith('PASS') for r in rows)

def main():
    B.mkdir(exist_ok=False);source=source_snapshot(R)
    assert read(P/'registration.json')['source']==read(F/'registration.json')['source']==source
    contract=read(D/'S4_02_M06_K02_CREATOR_C06_J08_JOIN_CONTRACT_2026_12_12.json');exact(contract['original_contract'])
    original=read(Path(contract['original_contract']['path']));assert [r['id'] for r in original['cases']]==[f'J{i:02}' for i in range(1,9)]
    assert [r['id'] for r in contract['cases']]==[r['id'] for r in original['cases']]
    rows=[];receipts={}
    for row in contract['cases'][:-1]:
        exact(row['receipt']);exact(row['verification']);receipt=read(Path(row['receipt']['path']));v=read(Path(row['verification']['path']))
        assert receipt['verification']==row['verification'] and receipt['status'].startswith('PASS') and v['status'].startswith('PASS')
        assert not receipt['C06_complete'] and receipt['C06_cases_total']==8
        receipts[row['id']]=receipt
        for key in ['contract','reader']:
            if key in receipt:exact(receipt[key])
        rows.append(dict(id=row['id'],status=receipt['status'],receipt=row['receipt'],verification=row['verification'],original_gate=next(r['gate'] for r in original['cases'] if r['id']==row['id'])))
    # Actual pre-fix result loss remains immutable, alongside the accepted repair.
    old=read(BASE/'n14-m06-k02-creator-c06-baseline-r1/recovery/raw.json');recovery_checks(old,False)
    recovered=read(BASE/'n14-m06-k02-creator-c06-recovery-r1/recovery/raw.json');recovery_checks(recovered,True)
    direct=read(BASE/'n14-m06-k02-creator-c06-j02-fixed-r1/direct/raw.json');direct_checks(direct)
    worker=read(BASE/'n14-m06-k02-creator-c06-j03-r2/worker/raw.json');worker_checks(worker)
    disk=read(P/'contexts/raw.json');disk_checks(disk);legacy_checks(read(P/'legacy/raw.json'))
    transition_checks(read(F/'handoff/raw.json'),read(F/'lifecycle/raw.json'),read(F/'core-context/raw.json'),read(P/'original-input/raw.json'))
    final=read(F/'verification.json');assert final['source_sha256']==source['sha256'] and final['source_projection_matches_accepted']
    for r in final['references']:exact(r)
    for j in ['J05','J06','J07']:
        w=read(F/(j.lower()+'-committed-acceptance-witness.json'));assert w['status']=='PASS_COMMITTED_C06_'+j+'_ONLY'
        assert w['source_sha256']==source['sha256'];subprocess.check_call(['git','cat-file','-e',w['head']+'^{commit}'])
    for directory in [P,F]:
        summary=read(directory/'summary.json');exact(summary['executable']);exact(summary['registration'])
        for row in summary['rows']:
            exact(row['raw']);exact(row['outcome']);out=read(Path(row['outcome']['path']))
            assert out['exit_code']==0 and not out['timeout'];exact(out['stdout']);exact(out['stderr'])
    # Qualitative contexts supply no future cardinality ceiling. The fifth
    # numeric terrain source and both remaining creator phases stay OPEN.
    assert final['borrowed_value_extents']==dict(J02=344,J03=448,J04=568)
    assert receipts['J03']['added_buffer_storage_bytes']==0 and receipts['J03']['new_nonowning_boolean_fields']==1
    assert receipts['J04']['J04_complete'] and receipts['J04']['J04_cases_complete']==8
    validate_record(read(P/'release-provenance.json'),source,R/'bin/Cubatarium.exe')
    assert ref(P/'tested-Cubatarium.exe')['sha256']==ref(R/'bin/Cubatarium.exe')['sha256']
    rows.append(dict(id='J08',status='PASS_ORIGINAL_C06_JOIN_PENDING_COMMIT_WITNESS',original_gate=original['cases'][-1]['gate']))
    mapping_checks(rows);mutations=0
    for i in range(8):
        changed=copy.deepcopy(rows);changed.pop(i)
        try:mapping_checks(changed)
        except AssertionError:mutations+=1
        else:raise AssertionError(('reader accepted omitted case',i))
    for name in ['n14_m06_k02_creator_c06_recovery_verify.py','n14_m06_k02_creator_c06_j02_verify.py','n14_m06_k02_creator_c06_j03_verify.py','n14_m06_k02_creator_c06_j04_context_verify.py','n14_m06_k02_creator_c06_j04_legacy_verify.py','n14_m06_k02_creator_c06_finish_verify.py']:ref(D/'readers'/name)
    ref(__file__);assert source_snapshot(R)==source
    result=dict(status='PASS_C06_ALL_EIGHT_ORIGINAL_COOPERATIVE_CONTEXT_GATES',source_sha256=source['sha256'],references=list(refs.values()),original_cases=original['cases'],mapping=rows,
                reader_mutations_rejected=mutations,compile_inputs_unchanged=True,current_canonical_Release_provenance=True,new_builds=0,new_native_runs=0,
                C06_cases_complete=8,C06_cases_total=8,C06_complete=True,context_phases_complete=6,context_phases_total=8,
                K02_numeric_components_complete=4,K02_numeric_components_total=5,K02_complete=False,M06_complete=False,N14_complete=False,A05_complete=False,full_S0_S6_complete=False,
                acceptance_requires_commit_and_postcommit_witness=True)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n');print(result['status'],'references',len(refs),'reader controls',mutations)

if __name__=='__main__':main()

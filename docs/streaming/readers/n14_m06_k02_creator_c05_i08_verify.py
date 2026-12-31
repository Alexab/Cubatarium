"""Complete finite C05 join without reopening accepted parent requirements."""
import copy
import hashlib
import json
import subprocess
import sys
from pathlib import Path

R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
from n14_m06_k02_creator_c05_i05_verify import controls
from n14_m06_k02_creator_c05_i06_verify import gates as lifecycle_checks
from n14_m06_k02_creator_c05_i07_verify import layout_checks

D = R / 'docs/streaming'
BASE = R / 'build/desktop-msvc/s4-blockmerge-source'
P = BASE / 'n14-m06-k02-creator-c05-i04-r3'
I5 = BASE / 'n14-m06-k02-creator-c05-i05-r1'
I7 = BASE / 'n14-m06-k02-creator-c05-i07-r1'
B = BASE / 'n14-m06-k02-creator-c05-i08-join-r1'
refs = {}

def ref(path):
    path = Path(path); data = path.read_bytes()
    value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    refs[str(path)] = value
    return value

def exact(value):
    assert ref(value['path']) == value, value['path']

def read(path):
    ref(path)
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))

def cases_check(receipts, recovery, prefixes, sync, asynchronous):
    assert [r['id'] for r in receipts] == [f'I{i:02}' for i in range(1, 8)]
    assert recovery['status'] == 'PASS_IO_RESULT_RECOVERY_ONLY_CONTEXT_OPEN'
    assert recovery['same_results_preserved'] and recovery['actual_same_results_retry']
    assert recovery['ordinary_recovery_allocations'] == recovery['consumed_slices_after'] == 0
    assert recovery['physical_after'] == recovery['ready_after'] == recovery['remaining_results_after'] == 2
    assert recovery['physical_after_retry'] == 0
    assert prefixes['failed_prefixes'] == 0
    assert [len(r['rows']) for r in prefixes['families']] == [7, 7, 9, 7]
    for family in prefixes['families']:
        assert family['failed_prefixes'] == 0
        for row in family['rows']:
            assert all(row[k] for k in ['passed', 'air_receipt_consistent', 'atomic_or_complete',
                                        'cancellation_exact', 'newer_edit_preserved',
                                        'resident_counter_consistent', 'retry_completed'])
    assert all(prefixes['pending_decoded_metadata_control'].values())
    for raw, prefix in [(sync, 'S'), (asynchronous, 'A')]:
        assert raw['status'].startswith('PASS')
        assert [r['id'] for r in raw['cases']] == [f'{prefix}{i:02}' for i in range(1, 9)]
        assert all(r['passed'] for r in raw['cases'])

def main():
    B.mkdir(exist_ok=False)
    source = source_snapshot(R)
    assert read(I7 / 'registration.json')['source'] == source
    contract = read(D / 'S4_02_M06_K02_CREATOR_C05_I08_JOIN_CONTRACT_2026_12_12.json')
    exact(contract['original_contract'])
    original = read(Path(contract['original_contract']['path']))
    assert [r['id'] for r in original['cases']] == [f'I{i:02}' for i in range(1, 9)]
    assert [r['id'] for r in contract['cases']] == [r['id'] for r in original['cases']]
    receipt_rows = contract['cases'][:-1]
    for row in receipt_rows:
        exact(row['receipt']); exact(row['verification'])
        receipt = read(Path(row['receipt']['path']))
        verification = read(Path(row['verification']['path']))
        assert receipt['status'].startswith('PASS') and verification['status'].startswith('PASS')
        assert receipt['verification'] == row['verification']
        assert not receipt['C05_complete']
        for value in [receipt.get('contract'), receipt.get('reader')]:
            if value:
                exact(value)
    accepted = {v['path']: v for v in read(P / 'verification.json')['references']}
    summary = read(P / 'summary.json'); exact(summary['executable'])
    for row in summary['rows']:
        exact(row['raw']); exact(row['outcome'])
        out = read(Path(row['outcome']['path']))
        assert out['exit_code'] == 0 and not out['timeout']
        exact(out['stdout']); exact(out['stderr'])
        exact(accepted[row['raw']['path']])
    raw = {name: read(P / name / 'raw.json') for name in
           ['recovery', 'prefixes', 'sync', 'async', 'postinstall', 'original-io', 'original-join']}
    cases_check(receipt_rows, raw['recovery'], raw['prefixes'], raw['sync'], raw['async'])
    lifecycle_checks(raw['original-io'], raw['postinstall'], raw['original-join'])
    controls(read(I5 / 'controls/raw.json'))
    v5 = read(I5 / 'verification.json')
    assert v5['reader_mutations_rejected'] == 20 and len(v5['reused_cases']) == 3
    v6 = read(BASE / 'n14-m06-k02-creator-c05-i06-reconcile-r1/verification.json')
    assert v6['original_fixture_semantics_unchanged'] and len(v6['cases']) == 6
    layout_checks(read(I7 / 'layout/raw.json'))
    v7 = read(I7 / 'verification.json')
    assert v7['source_sha256'] == source['sha256']
    assert v7['prices'] == dict(read_ring_extra_bytes=26624, common_credit_extra_bytes=4112,
                              queued_load_capture_extra_bytes=4096, per_actual_buffer_storage_extra_bytes=8,
                              synchronous_borrowed_value_extents_bytes=400,
                              asynchronous_borrowed_value_extents_bytes=456,
                              install_four_node_handle_value_extents_bytes=96)
    for directory, count in [(I5, 5), (BASE / 'n14-m06-k02-creator-c05-i06-reconcile-r1', 6), (I7, 7)]:
        witness = read(directory / 'committed-acceptance-witness.json')
        assert witness['status'].startswith('PASS_COMMITTED') and witness['C05_cases_complete'] == count
        subprocess.check_call(['git', 'cat-file', '-e', witness['head']+'^{commit}'])
    old_source = read(P / 'registration.json')['source']
    for name in set(old_source['files']) | set(source['files']):
        if not name.startswith('src/Test/'):
            assert old_source['files'].get(name) == source['files'].get(name), name
    validate_record(read(P / 'release-provenance.json'), old_source, P / 'tested-Cubatarium.exe')
    validate_record(read(I7 / 'release-provenance.json'), source, R / 'bin/Cubatarium.exe')
    assert ref(I7 / 'tested-Cubatarium.exe')['sha256'] == ref(R / 'bin/Cubatarium.exe')['sha256']
    # Reader counterexamples alter only in-memory evidence; compiled sources stay frozen.
    mutations = 0
    for kind in range(5):
        inputs = copy.deepcopy([receipt_rows, raw['recovery'], raw['prefixes'], raw['sync'], raw['async']])
        if kind == 0:
            inputs[0].pop()
        elif kind == 1:
            inputs[1]['ordinary_recovery_allocations'] = 1
        elif kind == 2:
            inputs[2]['families'][0]['rows'][0]['newer_edit_preserved'] = False
        elif kind == 3:
            inputs[3]['cases'][0]['passed'] = False
        else:
            inputs[4]['cases'].pop()
        try:
            cases_check(*inputs)
        except AssertionError:
            mutations += 1
        else:
            raise AssertionError(('reader accepted omitted gate', kind))
    assert source_snapshot(R) == source
    for name in ['n14_m06_k02_creator_c05_i05_verify.py', 'n14_m06_k02_creator_c05_i06_verify.py', 'n14_m06_k02_creator_c05_i07_verify.py']:
        ref(D / 'readers' / name)
    ref(__file__)
    result = dict(status='PASS_C05_ALL_EIGHT_ORIGINAL_GATES', source_sha256=source['sha256'],
                  references=list(refs.values()), original_cases=original['cases'], mapping=contract['cases'],
                  reader_mutations_rejected=mutations, production_compile_inputs_unchanged_since_I04=True,
                  current_canonical_Release_provenance=True, source_restored=True,
                  C05_cases_complete=8, C05_cases_total=8, C05_complete=True,
                  context_phases_complete=5, context_phases_total=8,
                  K02_numeric_components_complete=4, K02_numeric_components_total=5,
                  K02_complete=False, M06_complete=False, N14_complete=False,
                  A05_complete=False, full_S0_S6_complete=False,
                  acceptance_requires_aggregate_commit_and_postcommit_witness=True)
    (B / 'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(result['status'], 'references', len(refs), 'reader controls', mutations)

if __name__ == '__main__':
    main()

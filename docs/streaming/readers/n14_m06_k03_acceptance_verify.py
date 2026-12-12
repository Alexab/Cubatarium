"""Original M06 K03/all8 gates,with exact frozen final source and reuse."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
DOCS = ROOT / 'docs/streaming'
sys.path.insert(0, str(ROOT / 'tools'))
from engine_build_provenance import source_snapshot, validate_record


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    refs = {}

    def reference(path):
        path = path.resolve()
        data = path.read_bytes()
        value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        refs[str(path)] = value
        return value

    def checked(entry):
        value = reference(Path(entry['path']))
        assert value['bytes'] == entry['bytes'] and value['sha256'] == entry['sha256']
        return Path(entry['path'])

    records, commits = {}, {}
    for key in ['QUEUE_BOUND', 'IO_QUEUE_JOIN', 'DEFERRED_BOUND', 'MARKER_BOUND', 'FULL_UNION']:
        path = DOCS / ('S4_02_M06_K03_' + key + '_ACCEPTANCE_2026_12_12.json')
        reference(path)
        records[key] = read(path)
        assert records[key]['status'].startswith('PASS')
        commit = subprocess.check_output(['git', 'log', '--diff-filter=A', '--format=%H', '--', path.relative_to(ROOT).as_posix()], cwd=ROOT, text=True).splitlines()[-1]
        subprocess.run(['git', 'merge-base', '--is-ancestor', commit, 'HEAD'], cwd=ROOT, check=True)
        commits[key] = commit
        for field in ['contract', 'verification', 'runtime_result', 'unit_build', 'canonical_release']:
            checked(records[key][field])
    original_path = DOCS / 'S4_02_N14_M06_FINITE_DOMAIN_CONTRACT_2026_12_12.json'
    original = next(row for row in read(original_path)['cases'] if row['id'] == 'K03')
    reference(original_path)
    execution_contract = DOCS / 'S4_02_M06_K03_EXECUTION_CONTRACT_2026_12_12.json'
    assert [row['id'] for row in read(execution_contract)['cases']] == ['K03.' + str(i) for i in range(1, 9)]
    reference(execution_contract)
    assert len(records['QUEUE_BOUND']['source_map']['actual_writer_sites']) == 30
    assert records['QUEUE_BOUND']['layout']['source_bytes'] == 216
    assert records['IO_QUEUE_JOIN']['indexed_components'] == [32, 256, 256, 96, 8]
    assert records['DEFERRED_BOUND']['layout']['new_persistent_bytes'] == records['MARKER_BOUND']['layout']['new_persistent_bytes'] == 16
    assert records['MARKER_BOUND']['node_pricing']['marker_node_bytes'] == records['MARKER_BOUND']['node_pricing']['marker_sentinel_bytes'] == 96
    union = records['FULL_UNION']
    base = Path(union['verification']['path']).parent
    verification = read(checked(union['verification']))
    for entry in verification['refs']:
        checked(entry)
    snapshot = source_snapshot(ROOT)
    assert snapshot['sha256'] == union['source_sha256'] == verification['source_sha256']
    assert read(base / 'registration.json')['source'] == snapshot
    execution = read(base / 'execution.json')
    assert execution['source_frozen'] and execution['source_sha256'] == snapshot['sha256'] and len(execution['unit_routes']) == 13
    for name in execution['unit_routes']:
        data = read(base / (name + '.json'))
        assert data['status'].startswith('PASS')
        if 'cases' in data:
            assert all(row['passed'] for row in data['cases'])
        assert read(base / (name + '.outcome.json'))['exit_code'] == 0
    assert read(base / 'desktop.outcome.json')['exit_code'] == 0
    validate_record(read(base / 'release-provenance.json'), snapshot, base / 'tested-Cubatarium.exe')
    cases = {row['id']: row['detail'] for row in read(base / 'union.json')['cases']}
    assert cases['U02']['actual_metadata_guard_mask'] == 63 and cases['U02']['actual_marker_mask'] == 15 and cases['U02']['query_allocations'] == 0
    assert cases['U03']['packet_rejections'] == 12 and cases['U03']['missing_ingress_unknown'] and cases['U03']['sum_product_overflow_rejected']
    assert all(cases['U05'].values())
    phase = cases['U04']
    assert not phase['zero_published'] and not phase['partial_published'] and phase['cached_revisions_advanced'] and phase['future_input_after_tightening'] and phase['throw_retained_per_store'] == 80
    for key in ['deferred', 'marker']:
        raw = read(base / (key + '.json'))
        rows = {row['id']: row['detail'] for row in raw['cases']}
        prefix = 'D' if key == 'deferred' else 'M'
        assert rows[prefix + '02']['refused_allocations'] == 8 and rows[prefix + '03' if key == 'deferred' else 'M05']['query_allocations'] == 0
        assert not rows[prefix + '04']['zero_completed'] and not rows[prefix + '04']['partial_completed'] and rows[prefix + '04']['throw_retained_columns'] == 80
    layout = cases['U06']
    assert layout['source_bytes'] == 3344 and layout['persistence_bytes'] == 1136 and layout['retirement_result_bytes'] == 144 and layout['new_owned_fields'] == layout['new_heap_owners'] == 0
    assert read(base / 'marker.json')['cases'][-1]['detail']['marker_owner_after'] == 112
    gates = {
        'K03.1': 'PASS actual metadata6 guards and marker4 writers;30 writer sites mapped,original M02 classification/short-circuit behavior preserved.',
        'K03.2': 'PASS actual shared FIFO96 across priority/pin/dequeue/requeue/visible paths plus bounded side lane8;full/refusal/coalescing/promotion/expiry transfer,8 alloc0 queries and currentness controls.',
        'K03.3': 'PASS actual N11 read/save/veto caps joined with queue using same submitting-world/storage/folder/manager context. Physical credits support caps,not counted again. Genuine returned ACK and unknown mixed provenance retain real work.',
        'K03.4': 'PASS actual qualified retained predecessor+admitted one-key source before DeferredFar allocation;8 refusals do not accumulate bound. Actual successful history ceiling is published into owner with new revision;zero/partial/throw retain admission proof.',
        'K03.5': 'PASS all4 real marker kinds share one map node;existing key admits0 extra columns,new key1. Checked4*M logical entries;individual last-bit and FIFO/visible/deferred protection,preallocation/refusal/currentness/overflow cases and actual marker sweep.',
        'K03.6': 'PASS complete checked metadata6 and marker4 source with actual coarse retention invocation. Exact nested IO snapshot reused once;same world/service/clock/frame/folder/input/storage and caller context. Cached actual D/M phase publications,not posthoc census or detached scalar.',
        'K03.7': 'PASS final frozen13 Windows Release routes and canonical provenance;positive,expected rejection,real lifecycle and allocation/control cases. Exact accepted dependencies reused;no unsupported native/performance claim.',
        'K03.8': 'PASS independent original-gate/all8 mapping,receipt ancestry,selected immutable references,current source/layout;closure requires authority commit and postcommit witness.',
    }
    reference(DOCS / 'S4_02_M06_K03_FINAL_ACCEPTANCE_CONTRACT_2026_12_12.json')
    reference(Path(__file__))
    result = dict(status='PASS_ORIGINAL_K03_METADATA6_MARKER4_PRODUCER_BOUNDS', source_sha256=snapshot['sha256'], original_gate=original, gates=gates, selected_receipt_commits=commits, refs=list(refs.values()), final_release_routes=execution['unit_routes'], layout=layout, K03_complete=True, M06_complete=False, N14_complete=False, A05_complete=False, whole_N_qualified=False, full_S0_S6_complete=False, remaining='K04-K08,M07-M08,N15-N16,P3-P4,A03-A11,V01-V14 and all S0-S6 exits;fixed persistence cumulative+32 remains A09/E12 accounting input.')
    with args.output.open('x', encoding='utf-8') as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), original_cases=len(gates), final_release_routes=len(execution['unit_routes']))))


if __name__ == '__main__':
    main()

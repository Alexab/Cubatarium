"""Original C08 T01-T08 acceptance; selected exact dependencies, no new run."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
DOCS = ROOT / 'docs/streaming'
sys.path.insert(0, str(ROOT / 'tools'))
from engine_build_provenance import source_snapshot, validate_record


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT, text=True, encoding='utf-8')


def calls(text):
    result = []
    for match in re.finditer(r'\.BeginTerrainProducerInput\s*\(', text):
        start, depth = match.end(), 1
        end = start
        while depth:
            depth += (text[end] == '(') - (text[end] == ')')
            end += 1
        result.append(re.sub(r'\s+', '', text[start:end - 1]))
    return result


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
        actual = reference(Path(entry['path']))
        assert actual['bytes'] == entry['bytes'] and actual['sha256'] == entry['sha256'], entry['path']
        return Path(entry['path'])

    def receipt(suffix):
        path = DOCS / ('S4_02_M06_K02_CREATOR_C08_' + suffix + '_2026_12_12.json')
        reference(path)
        data = read(path)
        assert data['status'].startswith('PASS'), path
        commit = git('log', '--diff-filter=A', '--format=%H', '--', path.relative_to(ROOT).as_posix()).splitlines()[-1]
        subprocess.run(['git', 'merge-base', '--is-ancestor', commit, 'HEAD'], cwd=ROOT, check=True)
        for field in ['contract', 'verification', 'runtime_result', 'protocol_result', 'unit_build', 'canonical_release']:
            if isinstance(data.get(field), dict) and 'sha256' in data[field]:
                checked(data[field])
        return data, commit

    original_path = DOCS / 'S4_02_M06_K02_CREATOR_C08_EXECUTION_CONTRACT_2026_12_12.json'
    original = read(original_path)
    reference(original_path)
    assert [c['id'] for c in original['cases']] == ['T01', 'T02', 'T03', 'T04', 'T05', 'T06', 'T07', 'T08']
    source_map = read(checked(original['source_gap_evidence']))
    assert source_map['status'].startswith('PASS') or 'VERIFIED' in source_map['status']
    selected = ['T02A_ACCEPTANCE', 'T02B_ACCEPTANCE', 'TWELVE_INPUT_BINDINGS_ACCEPTANCE', 'QUEUED_CONFIG_ACCEPTANCE', 'QUEUED_WRITE_INPUT_ACCEPTANCE', 'QUEUE_PUBLICATION_ACCEPTANCE', 'TEXT_KEYS_ACCEPTANCE', 'GRID_INPUT_BINDING_ACCEPTANCE', 'TERRAIN_UNION_CANDIDATE', 'TERRAIN_UNION_BINDING_ACCEPTANCE', 'FIVE_SOURCE_JOIN_ACCEPTANCE']
    receipts, commits = {}, {}
    for suffix in selected:
        receipts[suffix], commits[suffix] = receipt(suffix)
    bindings = receipts['TWELVE_INPUT_BINDINGS_ACCEPTANCE']
    assert bindings['production_input_entries_complete'] == bindings['production_input_entries_total'] == 12
    entries = {}
    for filename in ['src/World/Core/World.cpp', 'src/World/Core/WorldCooperativeOps.cpp', 'src/World/Streaming/WorldStreaming.cpp', 'src/World/Chunks/ChunkLoadScheduler.cpp', 'src/World/Persistence/WorldPersistence.cpp']:
        current = calls((ROOT / filename).read_text(encoding='utf-8-sig'))
        accepted = calls(git('show', commits['TWELVE_INPUT_BINDINGS_ACCEPTANCE'] + ':' + filename))
        assert current == accepted, filename
        entries[filename] = len(current)
        reference(ROOT / filename)
    assert sum(entries.values()) == 12
    publication = receipts['QUEUE_PUBLICATION_ACCEPTANCE']
    assert publication['physical_queue_publication_complete']
    assert receipts['TEXT_KEYS_ACCEPTANCE']['text_keys_complete']
    grid = receipts['GRID_INPUT_BINDING_ACCEPTANCE']
    assert grid['unscheduled_grid_complete'] and grid['configuration_fields_checked'] == 18 and grid['stage_bits_checked'] == 32
    assert grid['query_allocations'] == grid['passive_provider_calls'] == 0
    terrain = receipts['TERRAIN_UNION_BINDING_ACCEPTANCE']
    assert all(terrain[key + '_complete'] for key in ['T02', 'T03', 'T04', 'T05', 'T06'])
    five = receipts['FIVE_SOURCE_JOIN_ACCEPTANCE']
    assert five['T07_complete'] and five['five_source_join_complete']
    verification = read(checked(five['verification']))
    for entry in verification['refs']:
        checked(entry)
    snapshot = source_snapshot(ROOT)
    assert snapshot['sha256'] == five['source_sha256'] == verification['source_sha256']
    base = Path(five['verification']['path']).parent
    assert read(base / 'registration.json')['source'] == snapshot
    execution = read(base / 'execution.json')
    assert execution['source_frozen'] and execution['source_sha256'] == snapshot['sha256']
    assert len(execution['unit_routes']) == 24
    for name in execution['unit_routes']:
        assert read(base / (name + '.json'))['status'].startswith('PASS')
        assert read(base / (name + '.outcome.json'))['exit_code'] == 0
    validate_record(read(base / 'release-provenance.json'), snapshot, base / 'tested-Cubatarium.exe')
    assert read(base / 'desktop.outcome.json')['exit_code'] == 0
    # Final runtime repeats all six original Terrain allocation cases and all
    # protocol lifecycle cases on this exact source, in addition to the join.
    union = read(base / 'union.json')
    assert len(union['cases']) == 6 and all(c['passed'] for c in union['cases'])
    protocol = read(base / 'protocol.json')
    assert {c['id'] for c in protocol['cases'] if c['passed']} == {'P01', 'P02', 'P03', 'P04_SYNC', 'P04_SAVE', 'P04', 'P05'}
    layout = protocol['layout']
    assert layout['session_bytes'] == 1960 and layout['union_source_bytes'] == 2696
    assert verification['layout']['source_bytes'] == 2944
    assert layout['new_owned_fields'] == layout['new_heap_owners'] == 0
    gates = {
        'T01': ['Original source-map and registered preimages: twelve real entry sites and missing numeric future-source gap.'],
        'T02': ['T02a/T02b and twelve actual inputs;shared real config/write extent;physical queued plans;exact text/config grid;independent candidate before production R+H+E+G+Qs+Qc.'],
        'T03': ['All twelve current argument expressions equal accepted binding commit;actual prewrite numeric scopes,queue publication before dispatch,retained predecessors and priced fixed fields.'],
        'T04': ['Final union six multi-call allocation cases plus protocol sync generator,worker install,save repair and automatic retry;all24 affected final Release routes.'],
        'T05': ['Final protocol actual frame/manager mutation/clear/operation/retarget/pool replacement/refusal/cancel/last-owner release;old physical outputs remain without live populator.'],
        'T06': ['Final protocol/candidate/config/text/core controls:missing/unsupported/preparing/stale/foreign/expired/overflow;restored positives;passive alloc0;raw writes remain unqualified.'],
        'T07': ['Final five-source F01-F06:6 checked sums,all5 actual guards,real retirement,capacity/lossless rejection preserving accepted work,12 packet controls,8 composite queries alloc0.'],
        'T08': ['Final-source 24 Release routes and canonical provenance;selected receipt ancestry and immutable artifacts;this original8 gate mapping,priced layouts,authority/commit/postcommit closure.'],
    }
    reference(DOCS / 'S4_02_M06_K02_CREATOR_C08_FINAL_ACCEPTANCE_CONTRACT_2026_12_12.json')
    reference(Path(__file__))
    result = dict(status='PASS_C08_ORIGINAL_T01_T08_ACCEPTANCE', source_sha256=snapshot['sha256'], refs=list(refs.values()), gates={key: dict(verdict='PASS', evidence=value) for key, value in gates.items()}, selected_receipt_commits=commits, exact_current_input_entries=entries, final_release_routes=execution['unit_routes'], layout=layout, five_source_bytes=2944, C08_complete=True, K02_complete=False, M06_complete=False, N14_complete=False, A05_complete=False, full_S0_S6_complete=False)
    with args.output.open('x', encoding='utf-8') as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), original_gates=len(gates), actual_input_entries=sum(entries.values()))))


if __name__ == '__main__':
    main()

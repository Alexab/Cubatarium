"""K03 source map and bounded FIFO/visible lanes; full K03 remains open."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
from n14_m06_k02_creator_c08_five_join_verify import function


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('base', type=Path)
    args = parser.parse_args()
    base = args.base.resolve()
    refs = {}

    def reference(path):
        path = path.resolve()
        data = path.read_bytes()
        result = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        refs[str(path)] = result
        return result

    snapshot = source_snapshot(ROOT)
    assert read(base / 'registration.json')['source'] == snapshot
    execution = read(base / 'execution.json')
    assert execution['source_frozen'] and execution['source_sha256'] == snapshot['sha256']
    contract_path = ROOT / 'docs/streaming/S4_02_M06_K03_EXECUTION_CONTRACT_2026_12_12.json'
    contract = read(contract_path)
    old, current = {}, {}
    for entry in contract['preimages']:
        path = Path(entry['path'])
        value = reference(path)
        assert value['bytes'] == entry['bytes'] and value['sha256'] == entry['sha256']
        name = path.as_posix().split('/preimages/', 1)[1]
        old[name] = path.read_text(encoding='utf-8-sig')
        current[name] = (ROOT / name).read_text(encoding='utf-8-sig')
        reference(ROOT / name)
    name = 'src/World/Persistence/WorldPersistence.cpp'
    text = current[name]
    getter = function(text, 'ColumnMetadataQueueBound UWorldPersistence::ReadColumnMetadataQueueBound(')
    validator = function(text, 'bool UWorldPersistence::IsColumnMetadataQueueBoundCurrent(')
    for body in [getter, validator]:
        text = text.replace(body + '\n\n', '')
    assert text == old[name], 'all existing writers,admission,transfer,retirement unchanged'
    assert 'out.shared_fifo_limit=kTerrainRelightFifoCapacity;' in getter and 'out.visible_limit=kVisibleDrawGateRelightTargetLimit;' in getter
    assert 'IsColumnMetadataOwnerSourceCurrent(world,ground,source.metadata)' in validator
    name = 'src/World/Persistence/WorldPersistence.h'
    text = current[name]
    for chunk in ['#include "World/Persistence/ColumnMetadataQueueBound.h"\n', '  ColumnMetadataQueueBound ReadColumnMetadataQueueBound(const UWorld &world,glm::ivec3 ground) const noexcept;\n', '  bool IsColumnMetadataQueueBoundCurrent(const UWorld &world,glm::ivec3 ground,\n      const ColumnMetadataQueueBound &source) const noexcept;\n']:
        assert chunk in text
        text = text.replace(chunk, '')
    assert text == old[name], 'no new persistence owner fields'
    for name in ['src/World/Persistence/ColumnMetadataOwnerSource.h', 'src/World/Persistence/TerrainRelightMarkers.h', 'src/World/Streaming/WorldStreaming.cpp']:
        assert current[name] == old[name]
    text = current['src/World/Persistence/WorldPersistence.cpp']
    definitions = list(re.finditer(r'^[^;\n{}]*UWorldPersistence::(\w+)\(', text, re.M))
    writes = []
    pattern = r'(?:PendingTerrainColumnRelightKeys\.insert|PendingTerrainColumnRelights(?:Priority)?\.(?:insert|push_back|push_front)|DeferredVisibleDrawGateRelightYBands\.emplace|DeferredFarRelightColumns\.try_emplace|RelightMarkers\.(?:MarkBoundary|EnsureBand|MergeBand|SetBand))\('
    for match in re.finditer(pattern, text):
        owner = next(d.group(1) for d in reversed(definitions) if d.start() < match.start())
        writes.append(dict(method=owner, expression=match.group(0)[:-1], line=text.count('\n', 0, match.start()) + 1))
    assert {row['method'] for row in writes if row['expression'] == 'PendingTerrainColumnRelightKeys.insert'} == {'EnqueueTerrainColumnRelightImpl', 'DrainTerrainColumnRelights'}
    assert {row['method'] for row in writes if row['expression'] == 'DeferredFarRelightColumns.try_emplace'} == {'DeferFarRelightColumn'}
    assert {row['method'] for row in writes if row['expression'] == 'DeferredVisibleDrawGateRelightYBands.emplace'} == {'EnqueueVisibleRelight'}
    assert 'constexpr int kTerrainRelightFifoCapacity = 96;' in text and 'constexpr int kVisibleDrawGateRelightTargetLimit = 8;' in text
    header = ROOT / 'src/World/Persistence/ColumnMetadataQueueBound.h'
    source = header.read_text(encoding='utf-8-sig')
    for token in ['shared_fifo_limit<SIZE_MAX-visible_limit', 'metadata.lanes[4]<=shared_fifo_limit', 'metadata.fifo_entries<=shared_fifo_limit', 'metadata.lanes[5]<=visible_limit']:
        assert token in source
    for token in ['std::vector', 'std::string', 'std::shared_ptr', 'lanes[3]', 'markers[']:
        assert token not in source
    queue = read(base / 'queue.json')
    assert queue['status'] == 'PASS_K03_SHARED_FIFO_VISIBLE_PRODUCER_BOUNDS_ONLY'
    cases = {c['id']: c['detail'] for c in queue['cases'] if c['passed']}
    assert set(cases) == {'L01', 'L02', 'L03', 'L04'}
    first = cases['L01']
    assert [first[k] for k in ['idle_upper', 'actual_shared_keys', 'actual_deque_entries', 'actual_visible_reservations', 'producer_upper']] == [104, 96, 96, 8, 104]
    second = cases['L02']
    assert second['farther_ninth_refused'] and second['merged_band'] == [-80, -33] and second['priority_transfers'] == 3 and second['actual_overlap_owner_bits'] == 48
    assert second['visible_after_promotion'] == 1 and second['expired_neighbors_preserved_deferred'] == 7
    assert second['queries'] == 8 and second['query_allocations'] == 0 and second['owners_preserved']
    assert cases['L03']['packet_rejections'] == 11 and cases['L03']['actual_frame_cancel_foreign_expired'] and cases['L03']['restored_positive']
    layout = cases['L04']
    assert layout['new_owned_fields'] == layout['new_heap_owners'] == 0 and layout['actual_clear'] and not layout['deferred_marker_total_qualified']
    routes = execution['unit_routes']
    assert routes == ['queue', 'metadata', 'retention', 'five', 'indexed', 'relight']
    for name in routes:
        data = read(base / (name + '.json'))
        assert data['status'].startswith('PASS') and all(c['passed'] for c in data['cases'])
        reference(base / (name + '.json'))
    for name in routes + ['desktop']:
        assert read(base / (name + '.outcome.json'))['exit_code'] == 0
        for suffix in ['.outcome.json', '.stdout', '.stderr']:
            reference(base / (name + suffix))
    assert read(base / 'unit-build.outcome.json')['exit_code'] == 0
    validate_record(read(base / 'release-provenance.json'), snapshot, base / 'tested-Cubatarium.exe')
    assert hashlib.sha256((base / 'tested-world_owned_storage_test.exe').read_bytes()).hexdigest() == execution['unit_exe_sha256']
    for path in [contract_path, header, ROOT / 'src/Test/ColumnMetadataQueueBoundFixture.h', Path(__file__)] + [base / name for name in ['registration.json', 'execution.json', 'execute.py', 'unit-build.log', 'unit-build.outcome.json', 'release-provenance.json', 'tested-world_owned_storage_test.exe', 'tested-Cubatarium.exe']]:
        reference(path)
    result = dict(status='PASS_K03_SOURCE_MAP_AND_SHARED_QUEUE_BOUNDS_ONLY', source_sha256=snapshot['sha256'], source_map=dict(metadata_guards=contract['known_source_findings']['guards'], marker_kinds=contract['known_source_findings']['markers'], actual_writer_sites=writes, deferred_numeric_source='OPEN before/post sweep and actual admitted input', marker_total_numeric_source='OPEN'), layout=layout, refs=list(refs.values()), cases_complete=['K03.1', 'K03.2'], cases_remaining=['K03.3', 'K03.4', 'K03.5', 'K03.6', 'K03.7', 'K03.8'], K03_complete=False, M06_complete=False, full_S0_S6_complete=False)
    with (base / 'verification.json').open('x', encoding='utf-8') as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), actual_writer_sites=len(writes), source_bytes=layout['source_bytes'])))


if __name__ == '__main__':
    main()

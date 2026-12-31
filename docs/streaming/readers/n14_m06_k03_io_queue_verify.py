"""K03.3 actual read/save/veto and shared queue source association."""
import argparse
import hashlib
import json
from pathlib import Path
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
        value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        refs[str(path)] = value
        return value

    snapshot = source_snapshot(ROOT)
    assert read(base / 'registration.json')['source'] == snapshot
    execution = read(base / 'execution.json')
    assert execution['source_frozen'] and execution['source_sha256'] == snapshot['sha256']
    contract_path = ROOT / 'docs/streaming/S4_02_M06_K03_IO_QUEUE_JOIN_CONTRACT_2026_12_12.json'
    contract = read(contract_path)
    old, current = {}, {}
    for entry in contract['preimages']:
        path = Path(entry['path'])
        actual = reference(path)
        assert actual['bytes'] == entry['bytes'] and actual['sha256'] == entry['sha256']
        name = path.as_posix().split('/preimages/', 1)[1]
        old[name] = path.read_text(encoding='utf-8-sig')
        current[name] = (ROOT / name).read_text(encoding='utf-8-sig')
        reference(ROOT / name)
    name = 'src/World/Persistence/WorldPersistence.cpp'
    text = current[name]
    getter = function(text, 'ColumnMetadataIoQueueBound UWorldPersistence::ReadColumnMetadataIoQueueBound(')
    validator = function(text, 'bool UWorldPersistence::IsColumnMetadataIoQueueBoundCurrent(')
    for body in [getter, validator]:
        text = text.replace(body + '\n\n', '')
    assert text == old[name], 'all existing producer/consumer/ACK/cancel/queue behavior unchanged'
    assert 'ReadColumnMetadataQueueBound(world,ground)' in getter and 'ReadTerrainIoInstallSource(world)' in getter
    assert 'source.IndexedColumnsUpper()' in validator and 'IsColumnMetadataQueueBoundCurrent(world,ground,source.queue)' in validator and 'IsTerrainIoInstallSourceCurrent(world,source.io)' in validator
    name = 'src/World/Persistence/WorldPersistence.h'
    text = current[name]
    for chunk in ['#include "World/Persistence/ColumnMetadataIoQueueBound.h"\n', '  ColumnMetadataIoQueueBound ReadColumnMetadataIoQueueBound(const UWorld &world,glm::ivec3 ground) const noexcept;\n', '  bool IsColumnMetadataIoQueueBoundCurrent(const UWorld &world,glm::ivec3 ground,\n      const ColumnMetadataIoQueueBound &source) const noexcept;\n']:
        assert chunk in text
        text = text.replace(chunk, '')
    assert text == old[name], 'no new persistence state or owned fields'
    for name in ['src/World/Persistence/ColumnMetadataQueueBound.h', 'src/World/Persistence/TerrainIoInstallSource.h']:
        assert current[name] == old[name]
    header = ROOT / 'src/World/Persistence/ColumnMetadataIoQueueBound.h'
    text = header.read_text(encoding='utf-8-sig')
    for token in ['!queue.Known()', '!io.Complete()', 'm.world!=io.reads.world', 'm.persistence!=io.reads.persistence', 'm.storage_identity!=io.reads.storage_identity', 'm.storage_revision!=io.saves.storage_revision', 'm.folder_revision!=io.reads.folder_revision', 'same(m.clock,io.resident.clock)', 'm.input_revision!=io.resident.revision', 'io.CoarseGuardColumnsUpper()', 'if(io.reads.io_enabled)', 'n>=SIZE_MAX-sum']:
        assert token in text, token
    for token in ['std::vector', 'std::string', 'std::shared_ptr', 'lanes[3]', 'counts[', 'markers[']:
        assert token not in text
    raw = read(base / 'join.json')
    assert raw['status'] == 'PASS_K03_FIVE_INDEXED_IO_QUEUE_PRODUCER_BOUNDS_ONLY'
    cases = {c['id']: c['detail'] for c in raw['cases'] if c['passed']}
    assert set(cases) == {'J01', 'J02', 'J03', 'J04'}
    first = cases['J01']
    assert first['disabled_parts'] == [0, 0, 0, 96, 8] and first['enabled_parts'] == [32, 256, 256, 96, 8]
    assert sum(first['enabled_parts']) == first['indexed_upper'] == 648
    second = cases['J02']
    assert second['actual_lanes'][:3] == [1, 1, 1] and second['actual_lanes'][4] == 1 and second['actual_owner_bits'] == [1, 6, 16]
    assert second['queries'] == 8 and second['query_allocations'] == 0 and second['strong_credit_owners_preserved']
    assert cases['J03']['packet_rejections'] == 10 and cases['J03']['actual_unauthenticated_veto_unknown_retained'] and cases['J03']['mixed_provenance_unknown_until_actual_ack']
    layout = cases['J04']
    assert layout['actual_returned_ack_guard'] == 6 and layout['actual_ack_cancel_consumed'] and layout['resident_edit_and_stamp_preserved'] and layout['actual_expired_manager']
    assert layout['exact_positive_restore_after_actual_ack']
    assert layout['new_owned_fields'] == layout['new_heap_owners'] == 0 and not layout['deferred_marker_total_qualified']
    routes = execution['unit_routes']
    assert routes == ['join', 'queue', 'metadata', 'retention', 'five', 'indexed', 'relight', 'io', 'read', 'save']
    for name in routes:
        data = read(base / (name + '.json'))
        assert data['status'].startswith('PASS')
        if 'cases' in data:
            assert all(c['passed'] for c in data['cases'])
        reference(base / (name + '.json'))
    for name in routes + ['desktop']:
        assert read(base / (name + '.outcome.json'))['exit_code'] == 0
        for suffix in ['.outcome.json', '.stdout', '.stderr']:
            reference(base / (name + suffix))
    assert read(base / 'unit-build.outcome.json')['exit_code'] == 0
    validate_record(read(base / 'release-provenance.json'), snapshot, base / 'tested-Cubatarium.exe')
    assert hashlib.sha256((base / 'tested-world_owned_storage_test.exe').read_bytes()).hexdigest() == execution['unit_exe_sha256']
    for path in [contract_path, header, ROOT / 'src/Test/ColumnMetadataIoQueueBoundFixture.h', Path(__file__)] + [base / name for name in ['registration.json', 'execution.json', 'execute.py', 'unit-build.log', 'unit-build.outcome.json', 'release-provenance.json', 'tested-world_owned_storage_test.exe', 'tested-Cubatarium.exe']]:
        reference(path)
    result = dict(status='PASS_K03_3_SAME_WORLD_FIVE_INDEXED_IO_QUEUE_BOUND', source_sha256=snapshot['sha256'], indexed_components=first['enabled_parts'], layout=layout, refs=list(refs.values()), K03_cases_complete=3, K03_cases_total=8, K03_complete=False, M06_complete=False, full_S0_S6_complete=False)
    with (base / 'verification.json').open('x', encoding='utf-8') as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), indexed_upper=sum(result['indexed_components']), source_bytes=layout['source_bytes'])))


if __name__ == '__main__':
    main()

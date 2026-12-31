"""K03.6 complete metadata6/marker4 sources and actual cached sweep proof."""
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
    base = parser.parse_args().base.resolve()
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
    contract_path = ROOT / 'docs/streaming/S4_02_M06_K03_FULL_UNION_CONTRACT_2026_12_12.json'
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
    name = 'src/World/Persistence/ColumnCountAdmissionState.h'
    tighten = function(current[name], '  void TightenAfterSweep(')
    assert current[name].replace(tighten + '\n', '') == old[name]
    assert 'if(!ColumnsUpper()||ceiling==UINT64_MAX)return;' in tighten and 'Advance();if(ceiling<Upper)Upper=ceiling;' in tighten
    name = 'src/World/Persistence/TerrainRelightMarkers.h'
    certify = function(current[name], '  void CertifyHistoryCeiling(')
    assert current[name].replace(certify + '\n', '') == old[name]
    assert 'if(Entries.size()<=ceiling)Admissions.TightenAfterSweep(ceiling)' in certify
    name = 'src/World/Persistence/WorldPersistence.cpp'
    text = current[name]
    signatures = ['void UWorldPersistence::PublishDeferredHistoryCeiling(', 'void UWorldPersistence::PublishMarkerHistoryCeiling(', 'ColumnMetadataProducerBound UWorldPersistence::ReadColumnMetadataProducerBound(', 'bool UWorldPersistence::IsColumnMetadataProducerBoundCurrent(']
    bodies = [function(text, signature) for signature in signatures]
    for body in bodies:
        text = text.replace(body + '\n\n', '')
    assert text == old[name], 'all existing admission,ACK,cancel,transfer,data paths unchanged'
    assert 'DeferredFarRelightColumns.size()<=ceiling' in bodies[0] and 'TightenAfterSweep(ceiling)' in bodies[0]
    assert 'RelightMarkers.CertifyHistoryCeiling(ceiling)' in bodies[1]
    for token in ['ReadColumnCoarseProducerBound(world,{ground.x,ground.z},focus,radius)', 'ReadColumnMetadataQueueBound(world,ground)', 'ReadDeferredColumnAdmissionSource(world)', 'ReadMarkerColumnAdmissionSource(world)']:
        assert token in bodies[2]
    assert 'ReadTerrainIoInstallSource' not in bodies[2] and '.size()' not in bodies[2] and 'History' not in bodies[2]
    for token in ['source.BookkeepingColumnsUpper()', 'IsColumnCoarseProducerBoundCurrent(', 'IsColumnMetadataQueueBoundCurrent(', 'IsDeferredColumnAdmissionSourceCurrent(', 'IsMarkerColumnAdmissionSourceCurrent(']:
        assert token in bodies[3]
    name = 'src/World/Persistence/WorldPersistence.h'
    text = current[name]
    for chunk in ['#include "World/Persistence/ColumnMetadataProducerBound.h"\n', '  ColumnMetadataProducerBound ReadColumnMetadataProducerBound(const UWorld &world,glm::ivec3 ground,glm::ivec3 focus,int radius) const noexcept;\n', '  bool IsColumnMetadataProducerBoundCurrent(const UWorld &world,glm::ivec3 ground,glm::ivec3 focus,int radius,\n      const ColumnMetadataProducerBound &source) const noexcept;\n', '  friend class UWorldStreaming;\n', '  void PublishDeferredHistoryCeiling(uint64_t ceiling) noexcept;\n', '  void PublishMarkerHistoryCeiling(uint64_t ceiling) noexcept;\n']:
        assert chunk in text
        text = text.replace(chunk, '')
    assert text == old[name], 'no new persistent fields'
    name = 'src/World/Streaming/WorldStreaming.cpp'
    text = current[name]
    for prefix, owner, limit in [('deferred', 'Deferred', 'deferred_limit'), ('marker', 'Marker', 'related_limit')]:
        newer = f'      persistence.Publish{owner}HistoryCeiling(result.{limit});\n      result.{prefix}_post_sweep_upper=persistence.Read{owner}ColumnAdmissionSource(world).ColumnsUpper();\n      result.{prefix}_history_completed=result.{prefix}_post_sweep_upper.has_value();\n'
        previous = f'      result.{prefix}_history_completed=true;\n      result.{prefix}_post_sweep_upper=(std::min)(*retained,uint64_t(result.{limit}));\n'
        assert newer in text
        text = text.replace(newer, previous)
    assert text == old[name], 'original policy/limits/loop/guards unchanged;only publish to actual owners'
    for name in ['src/World/Persistence/ColumnMetadataIoQueueBound.h', 'src/World/Streaming/ColumnCoarseProducerBound.h']:
        assert current[name] == old[name]
    header = ROOT / 'src/World/Persistence/ColumnMetadataProducerBound.h'
    text = header.read_text(encoding='utf-8-sig')
    for token in ['covered!=15', '!coarse.ColumnsUpper()', '!queue.Known()', '!deferred.ColumnsUpper()', '!markers.MarkerEntriesUpper()', 'context(deferred)', 'context(markers.context)', 'same(m.clock,g.clock)', 'm.input_revision!=g.input_revision', 'm.frame!=g.frame', 'glm::ivec2(m.ground.x,m.ground.z)!=g.column', 'const ColumnMetadataIoQueueBound indexed{queue,coarse.terrain.handoff.io,true}', 'n>=UINT64_MAX-sum', '*marker>=UINT64_MAX-*metadata']:
        assert token in text, token
    for token in ['std::vector', 'std::string', 'std::shared_ptr', 'lanes[', 'counts[', 'declarations[']:
        assert token not in text
    raw = read(base / 'union.json')
    assert raw['status'] == 'PASS_K03_METADATA6_MARKER4_CURRENT_OWNER_PHASE_UNION'
    cases = {c['id']: c['detail'] for c in raw['cases'] if c['passed']}
    assert set(cases) == {'U01', 'U02', 'U03', 'U04', 'U05', 'U06'}
    sums = [cases['U01']] + [row['bound'] for row in cases['U02']['owners']] + [cases['U04']['actual_cached_post']]
    for row in sums:
        assert len(row['parts_read_save_veto_deferred_fifo_visible']) == 6
        assert sum(row['parts_read_save_veto_deferred_fifo_visible']) == row['metadata_upper'] < 2**64 - 1
        assert row['marker_entries_upper'] == 4 * row['marker_columns_upper'] < 2**64 - 1
        assert row['bookkeeping_upper'] == row['metadata_upper'] + row['marker_columns_upper'] < 2**64 - 1
    assert len(sums) == 6 and cases['U01']['metadata_upper'] == 648
    second = cases['U02']
    assert second['actual_metadata_guard_mask'] == 63 and second['actual_marker_mask'] == 15
    assert second['queries'] == 8 and second['query_allocations'] == 0 and second['strong_credit_owners_preserved']
    assert cases['U03']['packet_rejections'] == 12 and cases['U03']['missing_ingress_unknown'] and cases['U03']['foreign_clock_world_service_and_call_context_rejected'] and cases['U03']['sum_product_overflow_rejected']
    phase = cases['U04']
    assert not phase['zero_published'] and not phase['partial_published'] and phase['cached_revisions_advanced'] and phase['future_input_after_tightening']
    assert phase['actual_cached_post']['parts_read_save_veto_deferred_fifo_visible'][3] <= phase['actual_deferred_policy_limit'] < 80
    assert phase['actual_cached_post']['marker_columns_upper'] <= phase['actual_marker_policy_limit'] < 80
    assert phase['throw_allocations'] > 0 and phase['throw_retained_per_store'] == 80
    assert all(cases['U05'].values())
    layout = cases['U06']
    assert layout['persistence_bytes'] == 1136 and layout['retirement_result_bytes'] == 144 and layout['new_owned_fields'] == layout['new_heap_owners'] == 0
    assert layout['same_io_snapshot_reused_once'] and layout['actual_frame_stale_rejected']
    routes = execution['unit_routes']
    assert routes == ['union', 'marker', 'deferred', 'join', 'queue', 'metadata', 'retention', 'five', 'indexed', 'relight', 'io', 'read', 'save']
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
    for path in [contract_path, header, ROOT / 'src/Test/ColumnMetadataUnionFixture.h', Path(__file__)] + [base / name for name in ['registration.json', 'execution.json', 'execute.py', 'unit-build.log', 'unit-build.outcome.json', 'release-provenance.json', 'tested-world_owned_storage_test.exe', 'tested-Cubatarium.exe']]:
        reference(path)
    result = dict(status='PASS_K03_6_METADATA6_MARKER4_CURRENT_OWNER_PHASE_UNION', source_sha256=snapshot['sha256'], layout=layout, actual_sums_checked=len(sums), phase=phase, refs=list(refs.values()), K03_cases_complete=6, K03_cases_total=8, K03_complete=False, M06_complete=False, full_S0_S6_complete=False)
    with (base / 'verification.json').open('x', encoding='utf-8') as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), actual_sums_checked=len(sums), source_bytes=layout['source_bytes'])))


if __name__ == '__main__':
    main()

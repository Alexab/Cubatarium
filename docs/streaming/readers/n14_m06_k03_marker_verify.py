"""K03.5 four marker kinds share a qualified prewrite column node."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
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
    contract_path = ROOT / 'docs/streaming/S4_02_M06_K03_MARKER_BOUND_CONTRACT_2026_12_12.json'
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
    primitive = ROOT / 'src/World/Persistence/ColumnCountAdmissionState.h'
    old_class = function(old['src/World/Persistence/DeferredColumnAdmissionSource.h'], 'class DeferredColumnAdmissionState')
    new_class = function(primitive.read_text(encoding='utf-8-sig'), 'class ColumnCountAdmissionState')
    assert old_class.replace('DeferredColumnAdmissionState', 'ColumnCountAdmissionState') == new_class
    name = 'src/World/Persistence/DeferredColumnAdmissionSource.h'
    text = old[name].replace('// Published only at real input admission,never reconstructed by a getter.\n' + old_class + ';', 'using DeferredColumnAdmissionState=ColumnCountAdmissionState;')
    text = text.replace('#pragma once\n', '#pragma once\n#include "World/Persistence/ColumnCountAdmissionState.h"\n')
    assert text == current[name], 'accepted deferred source and arithmetic unchanged'
    name = 'src/World/Persistence/TerrainRelightMarkers.h'
    text = current[name]
    additions = [
        '#include "World/Persistence/ColumnCountAdmissionState.h"\n',
        '  static constexpr size_t MarkerKindLimit() noexcept {return std::bitset<4>{}.size();}\n',
        '  std::optional<uint64_t> AdmittedColumnsUpper() const noexcept {return Admissions.ColumnsUpper();}\n',
        '  uint64_t AdmissionRevision() const noexcept {return Admissions.GetRevision();}\n',
        '    Admissions.Erased(Entries.empty());\n',
        '    Admissions.Cleared();\n',
        '    Admissions.BeforeInput(Entries.size(),Entries.find(key)==Entries.end()?1:0);\n',
        '  ColumnCountAdmissionState Admissions;\n',
    ]
    assert text.count('    Admissions.Erased(Entries.empty());\n') == 2
    for chunk in additions:
        assert chunk in text
        text = text.replace(chunk, '')
    assert text == old[name], 'all original bands,bit layout,node shell,admission,retirement unchanged'
    assert current[name].index('Admissions.BeforeInput(') < current[name].index('Entries.try_emplace(')
    assert current[name].count('Entries.try_emplace(') == 1
    name = 'src/World/Persistence/WorldPersistence.cpp'
    text = current[name]
    getter = function(text, 'MarkerColumnAdmissionSource UWorldPersistence::ReadMarkerColumnAdmissionSource(')
    validator = function(text, 'bool UWorldPersistence::IsMarkerColumnAdmissionSourceCurrent(')
    for body in [getter, validator]:
        text = text.replace(body + '\n\n', '')
    assert text == old[name], 'no changed persistence producer/transfer/consumer'
    assert 'RelightMarkers.AdmissionRevision()' in getter and 'RelightMarkers.AdmittedColumnsUpper().value_or(UINT64_MAX)' in getter and 'RelightMarkers.MarkerKindLimit()' in getter
    assert '.size()' not in getter and 'History' not in getter and 'source.MarkerEntriesUpper()' in validator
    name = 'src/World/Persistence/WorldPersistence.h'
    text = current[name]
    for chunk in ['#include "World/Persistence/MarkerColumnAdmissionSource.h"\n', '  MarkerColumnAdmissionSource ReadMarkerColumnAdmissionSource(const UWorld &world) const noexcept;\n', '  bool IsMarkerColumnAdmissionSourceCurrent(const UWorld &world,const MarkerColumnAdmissionSource &source) const noexcept;\n']:
        text = text.replace(chunk, '')
    assert text == old[name]
    name = 'src/World/Streaming/WorldStreaming.cpp'
    text = current[name].replace('  result.marker_prewrite_upper=persistence.ReadMarkerColumnAdmissionSource(world).ColumnsUpper();\n', '')
    post = function(text, '  if(limit_history&&visit_budget&&result.related_limit!=unlimited&&')
    text = text.replace(post + '\n\n', '')
    assert text == old[name], 'old actual policy,threshold,loop,guards and outcomes unchanged'
    assert 'marker_columns<=result.related_limit' in post and '(std::min)(*retained,uint64_t(result.related_limit))' in post
    name = 'src/World/Streaming/WorldStreaming.h'
    text = current[name]
    for line in ['    std::optional<uint64_t> marker_prewrite_upper;\n', '    std::optional<uint64_t> marker_post_sweep_upper;\n', '    bool marker_history_completed{false};\n']:
        text = text.replace(line, '')
    assert text == old[name], 'stack result fields only'
    deferred_path = 'src/Test/DeferredColumnAdmissionFixture.h'
    accepted = subprocess.check_output(['git', 'show', contract['head'] + ':' + deferred_path], cwd=ROOT, text=True, encoding='utf-8')
    now = (ROOT / deferred_path).read_text(encoding='utf-8-sig')
    def without_pricing(value):
        return '\n'.join(line for line in value.splitlines() if not line.strip().startswith(('Require(sizeof(UWorldPersistence)', 'pass("D01"')))
    assert without_pricing(now) == without_pricing(accepted), 'only affected deferred fixed layout pricing changes'
    header = ROOT / 'src/World/Persistence/MarkerColumnAdmissionSource.h'
    text = header.read_text(encoding='utf-8-sig')
    assert 'marker_kinds==4' in text and '*columns>(UINT64_MAX-1)/4' in text and 'return *columns*4;' in text
    raw = read(base / 'marker.json')
    assert raw['status'] == 'PASS_K03_FOUR_KIND_MARKER_PREWRITE_AND_POST_SWEEP_ONLY'
    cases = {c['id']: c['detail'] for c in raw['cases'] if c['passed']}
    assert set(cases) == {'M01', 'M02', 'M03', 'M04', 'M05'}
    second = cases['M02']
    assert second['refused_allocations'] == 8 and second['refused_preallocation_queries'] >= 64 and second['successful_preallocation_queries'] >= 8
    assert second['merges'] == 16 and second['shared_column_upper'] == 1 and second['four_kind_entry_upper'] == 4 and second['retained_band'] == [-90, -30]
    third = cases['M03']
    assert third['actual_marker_mask'] == 15 and third['actual_protecting_owner_bits'] == 48 and third['actual_shared_map_columns'] == 96
    assert third['primitive_four_bits_one_node'] and third['individual_last_bit_retirement']
    assert third['marker_sentinel_bytes'] == third['marker_node_bytes'] == 96
    fourth = cases['M04']
    assert not fourth['zero_completed'] and not fourth['partial_completed'] and fourth['partial_visited'] == 4
    assert fourth['bounded_completed'] and 0 <= fourth['bounded_post_upper'] <= fourth['bounded_policy_limit'] < 80
    assert fourth['throw_allocations'] > 0 and fourth['throw_retained_columns'] == 80 and fourth['actual_clear_restores_empty']
    fifth = cases['M05']
    assert fifth['queries'] == 8 and fifth['query_allocations'] == 0 and fifth['packet_rejections'] == 10 and fifth['actual_frame_foreign_expired_last_owner'] and fifth['restored_positive']
    layout = cases['M01']
    assert layout['marker_owner_before'] == 96 and layout['marker_owner_after'] == 112 and layout['persistence_before'] == 1120 and layout['persistence_after'] == 1136
    assert layout['state_bytes'] == layout['new_persistent_bytes'] == 16 and layout['new_heap_owners'] == layout['new_record_fields'] == 0
    registration = ROOT / 'build/desktop-msvc/s4-blockmerge-source/n14-m06-k03-marker-registration-r1'
    assert read(registration / 'layout.outcome.json')['exit_code'] == 0
    assert re.search(r'class cutum::UTerrainRelightMarkers\s+size\(96\)', (registration / 'layout.stdout').read_text(encoding='utf-8-sig'))
    assert 'sizeof(cutum::UWorldPersistence)==1120' in (registration / 'layout.cpp').read_text()
    for name in ['layout.cpp', 'layout_probe.py', 'layout.stdout', 'layout.stderr', 'layout.outcome.json']:
        reference(registration / name)
    routes = execution['unit_routes']
    assert routes == ['marker', 'deferred', 'join', 'queue', 'metadata', 'retention', 'five', 'indexed', 'relight', 'io', 'read', 'save']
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
    for path in [contract_path, primitive, header, ROOT / deferred_path, ROOT / 'src/Test/MarkerColumnAdmissionFixture.h', Path(__file__)] + [base / name for name in ['registration.json', 'execution.json', 'execute.py', 'unit-build.log', 'unit-build.outcome.json', 'release-provenance.json', 'tested-world_owned_storage_test.exe', 'tested-Cubatarium.exe']]:
        reference(path)
    result = dict(status='PASS_K03_5_FOUR_MARKER_KINDS_SHARED_COLUMN_ADMISSION', source_sha256=snapshot['sha256'], layout=layout, node_pricing=third, phase=fourth, refs=list(refs.values()), K03_cases_complete=5, K03_cases_total=8, K03_complete=False, M06_complete=False, full_S0_S6_complete=False)
    with (base / 'verification.json').open('x', encoding='utf-8') as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), new_persistent_bytes=layout['new_persistent_bytes'], source_bytes=layout['source_bytes'])))


if __name__ == '__main__':
    main()

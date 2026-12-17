"""K03.4 real prewrite input and explicit conditional post-sweep proof."""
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
        value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        refs[str(path)] = value
        return value

    snapshot = source_snapshot(ROOT)
    assert read(base / 'registration.json')['source'] == snapshot
    execution = read(base / 'execution.json')
    assert execution['source_frozen'] and execution['source_sha256'] == snapshot['sha256']
    contract_path = ROOT / 'docs/streaming/S4_02_M06_K03_DEFERRED_BOUND_CONTRACT_2026_12_12.json'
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
    getter = function(text, 'DeferredColumnAdmissionSource UWorldPersistence::ReadDeferredColumnAdmissionSource(')
    validator = function(text, 'bool UWorldPersistence::IsDeferredColumnAdmissionSourceCurrent(')
    for body in [getter, validator]:
        text = text.replace(body + '\n\n', '')
    for line in ['  DeferredColumnAdmissions.BeforeInput(DeferredFarRelightColumns.size(),1);\n', '  DeferredColumnAdmissions.Erased(DeferredFarRelightColumns.empty());\n', '  DeferredColumnAdmissions.Cleared();\n']:
        assert text.count(line) == 1
        text = text.replace(line, '')
    assert text == old[name], 'all existing admission,transfer,band,age,erase and clear behavior unchanged'
    assert 'DeferredFarRelightColumns' not in getter and 'History' not in getter and '.size()' not in getter
    assert 'DeferredColumnAdmissions.ColumnsUpper()' in getter and 'source.Same(ReadDeferredColumnAdmissionSource(world))' in validator
    admission = function(current[name], 'void UWorldPersistence::DeferFarRelightColumn(')
    assert admission.index('DeferredColumnAdmissions.BeforeInput(') < admission.index('DeferredFarRelightColumns.try_emplace(')
    assert current[name].count('DeferredFarRelightColumns.try_emplace(') == 1
    name = 'src/World/Persistence/WorldPersistence.h'
    text = current[name]
    for line in ['#include "World/Persistence/DeferredColumnAdmissionSource.h"\n', '  DeferredColumnAdmissionSource ReadDeferredColumnAdmissionSource(const UWorld &world) const noexcept;\n', '  bool IsDeferredColumnAdmissionSourceCurrent(const UWorld &world,const DeferredColumnAdmissionSource &source) const noexcept;\n', '  DeferredColumnAdmissionState DeferredColumnAdmissions;\n']:
        assert line in text
        text = text.replace(line, '')
    assert text == old[name], 'one priced16-byte persistent certificate only'
    name = 'src/World/Streaming/WorldStreaming.cpp'
    text = current[name]
    before = '  result.deferred_prewrite_upper=persistence.ReadDeferredColumnAdmissionSource(world).ColumnsUpper();\n'
    assert text.count(before) == 1
    text = text.replace(before, '')
    post = function(text, '  if(limit_history&&visit_budget&&result.deferred_limit!=unlimited&&deferred_count()<=result.deferred_limit)')
    comment = '  // The actual policy threshold was fixed before this phase. A zero-budget,\n  // unbounded-history or throwing pass supplies no completed history proof.\n'
    assert comment in text
    text = text.replace(comment + post + '\n', '')
    assert text == old[name], 'old policy threshold,loop,budgets,guards and retirement must remain exact'
    assert '(std::min)(*retained,uint64_t(result.deferred_limit))' in post
    assert 'ReadDeferredColumnAdmissionSource(world).ColumnsUpper()' in post
    name = 'src/World/Streaming/WorldStreaming.h'
    text = current[name]
    for line in ['    std::optional<uint64_t> deferred_prewrite_upper;\n', '    std::optional<uint64_t> deferred_post_sweep_upper;\n', '    bool deferred_history_completed{false};\n']:
        text = text.replace(line, '')
    assert text == old[name], 'no new streaming owner fields'
    header = ROOT / 'src/World/Persistence/DeferredColumnAdmissionSource.h'
    text = header.read_text(encoding='utf-8-sig')
    for token in ['predecessor>Upper', 'admitted>=UINT64_MAX-predecessor', 'Upper=predecessor+admitted', 'if(Revision!=UINT64_MAX)++Revision', 'Revision!=UINT64_MAX&&Upper!=UINT64_MAX']:
        assert token in text
    for token in ['std::vector', 'std::string', 'std::shared_ptr', 'Upper+=', '++Upper']:
        assert token not in text
    raw = read(base / 'deferred.json')
    assert raw['status'] == 'PASS_K03_DEFERRED_PREWRITE_AND_CONDITIONAL_POST_SWEEP_ONLY'
    cases = {c['id']: c['detail'] for c in raw['cases'] if c['passed']}
    assert set(cases) == {'D01', 'D02', 'D03', 'D04'}
    second = cases['D02']
    assert second['refused_allocations'] == 8 and second['refused_preallocation_queries'] >= 64 and second['successful_preallocation_queries'] >= 8
    assert second['repeated_merges'] == 16 and second['merge_upper'] == 2 and second['retained_columns'] == 1 and second['retained_band'] == [-90, -30]
    third = cases['D03']
    assert third['queries'] == 8 and third['query_allocations'] == 0 and third['packet_rejections'] == 8
    assert third['actual_erase_frame_foreign_expired'] and third['checked_overflow_unknown_and_clear']
    fourth = cases['D04']
    assert not fourth['zero_completed'] and not fourth['partial_completed'] and fourth['partial_visited'] == 4
    assert fourth['bounded_completed'] and 0 <= fourth['bounded_post_upper'] <= fourth['bounded_policy_limit'] < 80
    assert fourth['throw_allocations'] > 0 and fourth['throw_retained_columns'] == 80 and fourth['actual_clear_restores_empty']
    layout = cases['D01']
    assert layout['persistence_before'] == 1104 and layout['persistence_after'] == 1120 and layout['new_persistent_bytes'] == layout['state_bytes'] == 16
    assert layout['new_heap_owners'] == layout['new_record_fields'] == 0
    registration = Path(contract['preimages'][0]['path']).parents[4]
    # Locate the immutable pre-change compiler layout alongside preimages.
    registration = ROOT / 'build/desktop-msvc/s4-blockmerge-source/n14-m06-k03-deferred-registration-r1'
    baseline = (registration / 'layout.stdout').read_text(encoding='utf-8-sig')
    assert re.search(r'class cutum::UWorldPersistence\s+size\(1104\)', baseline)
    assert read(registration / 'layout.outcome.json')['exit_code'] == 0
    for name in ['layout.cpp', 'layout_probe.py', 'layout.stdout', 'layout.stderr', 'layout.outcome.json']:
        reference(registration / name)
    routes = execution['unit_routes']
    assert routes == ['deferred', 'join', 'queue', 'metadata', 'retention', 'five', 'indexed', 'relight', 'io', 'read', 'save']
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
    for path in [contract_path, header, ROOT / 'src/Test/DeferredColumnAdmissionFixture.h', Path(__file__)] + [base / name for name in ['registration.json', 'execution.json', 'execute.py', 'unit-build.log', 'unit-build.outcome.json', 'release-provenance.json', 'tested-world_owned_storage_test.exe', 'tested-Cubatarium.exe']]:
        reference(path)
    result = dict(status='PASS_K03_4_DEFERRED_PREWRITE_AND_CONDITIONAL_POST_SWEEP', source_sha256=snapshot['sha256'], layout=layout, phase=fourth, refs=list(refs.values()), K03_cases_complete=4, K03_cases_total=8, K03_complete=False, M06_complete=False, full_S0_S6_complete=False, scope='Actual cached predecessor+admitted source and conditional actual history phase only;policy threshold unchanged. Global N and full metadata/marker union remain open.')
    with (base / 'verification.json').open('x', encoding='utf-8') as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), new_persistent_bytes=layout['new_persistent_bytes'], source_bytes=layout['source_bytes'])))


if __name__ == '__main__':
    main()

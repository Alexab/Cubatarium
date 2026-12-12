"""Verify the five real coarse producer sources; does not close parent cards."""
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
from engine_build_provenance import source_snapshot, validate_record


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def function(text, signature):
    start = text.index(signature)
    opening = text.index('{', start)
    depth, end = 1, opening + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def main():
    base = Path(sys.argv[1]).resolve()
    refs = []

    def reference(path):
        data = path.read_bytes()
        refs.append(dict(path=str(path.resolve()), bytes=len(data), sha256=hashlib.sha256(data).hexdigest()))

    snapshot = source_snapshot(ROOT)
    assert read(base / 'registration.json')['source'] == snapshot
    execution = read(base / 'execution.json')
    assert execution['source_frozen'] and execution['source_sha256'] == snapshot['sha256']
    contract_path = ROOT / 'docs/streaming/S4_02_M06_K02_CREATOR_C08_FIVE_SOURCE_JOIN_CONTRACT_2026_12_12.json'
    contract = read(contract_path)
    old, current = {}, {}
    for entry in contract['preimages']:
        path = Path(entry['path'])
        data = path.read_bytes()
        assert len(data) == entry['bytes'] and hashlib.sha256(data).hexdigest() == entry['sha256']
        name = path.as_posix().split('/preimages/', 1)[1]
        old[name] = path.read_text(encoding='utf-8-sig')
        current[name] = (ROOT / name).read_text(encoding='utf-8-sig')
        reference(path)
        reference(ROOT / name)
    name = 'src/World/Streaming/WorldStreaming.cpp'
    getter = function(current[name], 'ColumnCoarseProducerBound UWorldStreaming::ReadColumnCoarseProducerBound(')
    validator = function(current[name], 'bool UWorldStreaming::IsColumnCoarseProducerBoundCurrent(')
    text = current[name]
    for body in [getter, validator]:
        text = text.replace(body + '\n\n', '')
    assert text == old[name], 'existing producer/guard/retirement behavior must remain exact'
    name = 'src/World/Streaming/WorldStreaming.h'
    text = current[name]
    for line in text.splitlines(keepends=True):
        if any(token in line for token in ['#include "World/Streaming/ColumnCoarseProducerBound.h"', 'ReadColumnCoarseProducerBound(', 'IsColumnCoarseProducerBoundCurrent(', 'friend struct CooperativeTerrainInputSourceProbe;']):
            text = text.replace(line, '')
    assert text == old[name], 'no new owned fields'
    for name in ['src/World/Streaming/ColumnRetentionOwnerSource.h', 'src/World/Streaming/ColumnRelightProducerSource.h', 'src/World/Streaming/TerrainAdmittedUnionSource.h']:
        assert current[name] == old[name]
    for token in ['ReadColumnRetentionOwnerSource(world,column,focus,radius)', 'ReadTerrainAdmittedUnionSource(world)', 'ReadColumnRelightProducerSource(world)', 'IsColumnCoarseProducerBoundCurrent(world,column,focus,radius,out)']:
        assert token in getter
    for token in ['s.ColumnsUpper()', 'IsColumnRetentionOwnerSourceCurrent(world,column,focus,radius,s.guard)', 'IsTerrainAdmittedUnionSourceCurrent(world,s.terrain)', 'IsColumnRelightProducerSourceCurrent(world,s.relight)']:
        assert token in validator
    header = ROOT / 'src/World/Streaming/ColumnCoarseProducerBound.h'
    text = header.read_text(encoding='utf-8-sig')
    for token in ['guard.world!=h.world', 'guard.streaming!=h.streaming', 'guard.manager!=h.manager', 'guard.persistence!=h.persistence', 'same(guard.clock,h.clock)', 'guard.frame!=h.frame', 'guard.streaming_revision!=h.streaming_revision', 'guard.input_revision!=terrain.retained.creation.input_revision', 'same(relight.clock,guard.clock)', 'relight.input_revision!=guard.input_revision', 'h.generation.PendingColumnsUpper()', 'h.io.CoarseGuardColumnsUpper()', 'n>=UINT64_MAX-sum']:
        assert token in text, token
    for token in ['std::vector', 'std::string', 'std::shared_ptr', 'GetResidentTerrainColumnCount']:
        assert token not in text
    report = read(base / 'five.json')
    assert report['status'] == 'PASS_SAME_CONTEXT_FIVE_SOURCE_COARSE_BOUND_T07'
    cases = {c['id']: c['detail'] for c in report['cases'] if c['passed']}
    assert set(cases) == {'F01', 'F02', 'F03', 'F04', 'F05', 'F06'}
    sums = [cases['F01']] + [r['bound'] for r in cases['F02']['guards']]
    for item in sums:
        assert len(item['parts_I_T_G_R_IO']) == 5
        assert sum(item['parts_I_T_G_R_IO']) == item['upper'] < 2**64 - 1
    assert len(sums) == 6 and cases['F01']['parts_I_T_G_R_IO'][2] == 2048 and cases['F01']['parts_I_T_G_R_IO'][4] == 544
    assert cases['F02']['actual_guard_mask'] == 31 and cases['F02']['real_retirement_count'] == 0
    assert cases['F03']['queries'] == 8 and cases['F03']['query_allocations'] == 0 and cases['F03']['owners_and_data_preserved']
    assert all(cases['F04'].values()) and cases['F05']['packet_rejections'] == 12
    assert all(cases['F05'][key] for key in ['mixed_sources_rejected', 'foreign_context_rejected', 'overflow_rejected'])
    layout = cases['F06']
    assert layout['actual_frame_cancel_ack'] and layout['actual_expired_manager']
    assert layout['new_owned_fields'] == layout['new_heap_owners'] == 0
    assert layout['base_layout']['world_bytes'] == 19752 and layout['base_layout']['manager_bytes'] == 1064 and layout['base_layout']['record_payload_bytes'] == 240
    routes = execution['unit_routes']
    assert len(routes) == 24 and len(set(routes)) == 24
    for name in routes:
        assert read(base / (name + '.json'))['status'].startswith('PASS')
        reference(base / (name + '.json'))
    for name in routes + ['desktop']:
        assert read(base / (name + '.outcome.json'))['exit_code'] == 0
        for suffix in ['.outcome.json', '.stdout', '.stderr']:
            reference(base / (name + suffix))
    assert read(base / 'unit-build.outcome.json')['exit_code'] == 0
    validate_record(read(base / 'release-provenance.json'), snapshot, base / 'tested-Cubatarium.exe')
    assert hashlib.sha256((base / 'tested-world_owned_storage_test.exe').read_bytes()).hexdigest() == execution['unit_exe_sha256']
    for path in [contract_path, header, ROOT / 'src/Test/ColumnFiveSourceJoinFixture.h', Path(__file__)] + [base / name for name in ['registration.json', 'execution.json', 'execute.py', 'unit-build.log', 'unit-build.outcome.json', 'release-provenance.json', 'tested-world_owned_storage_test.exe', 'tested-Cubatarium.exe']]:
        reference(path)
    result = dict(status='PASS_SAME_CONTEXT_FIVE_SOURCE_COARSE_BOUND_T07', source_sha256=snapshot['sha256'], refs=refs, actual_sums_checked=len(sums), layout=layout, T07_complete=True, C08_complete=False, K02_complete=False, full_S0_S6_complete=False)
    with (base / 'verification.json').open('x', encoding='utf-8') as output:
        json.dump(result, output, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), actual_sums_checked=len(sums))))


if __name__ == '__main__':
    main()

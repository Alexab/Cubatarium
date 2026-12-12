"""C06/J02 synchronous generator scope and exact retained-sample recovery."""
import copy
import hashlib
import json
import sys
from pathlib import Path

R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
from n14_m06_k02_creator_c06_recovery_verify import checks as recovery_checks
BASE = R / 'build/desktop-msvc/s4-blockmerge-source'
O = BASE / 'n14-m06-k02-creator-c06-j02-baseline-r1'
B = BASE / 'n14-m06-k02-creator-c06-j02-fixed-r1'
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

def cases(raw):
    assert raw['status'] == 'PASS_COOPERATIVE_DIRECT_CREATOR_CONTEXT_ONLY'
    assert [r['id'] for r in raw['cases']] == ['D01', 'D02', 'D03', 'D03_incomplete', 'D04', 'D05', 'D06', 'D07']
    assert all(r['passed'] for r in raw['cases'])
    c = {r['id']: r['detail'] for r in raw['cases']}
    assert c['D01']['actual_refusal'] and c['D01']['current_sample_preserved']
    assert c['D01']['sample_index_after'] == c['D01']['completed_samples'] == c['D01']['resident_columns'] == 0
    assert c['D01']['same_sample_retry'] and c['D01']['scope_retired']
    for key in ['D02', 'D03', 'D03_incomplete']:
        value = c[key]; known = key != 'D03_incomplete'
        assert value['expected_known'] == known and value['actual_cell'] == 9
        assert value['preallocation_witnesses'] == 1 and value['ordinary_query_allocations'] == 0
        assert value['passive_queries'] == (8 if known else 0)
    assert [r['kind'] for r in c['D04']] == [0, 1, 2, 3]
    assert all(r['unsupported_before_creation'] and r['actual_data_retained'] for r in c['D04'])
    assert all(c['D05'].values()) and all(c['D06'].values())
    assert c['D07']['scope_value_bytes'] == 24
    for key, value in dict(state_bytes=40, source_bytes=72, manager_bytes=1056, world_bytes=19744, record_payload_bytes=240).items():
        assert c['D07']['base'][key] == value

def source_checks(code):
    start = code.index('bool UWorldCooperativeSession::AdvanceGeneration(')
    end = code.index('void UWorldCooperativeSession::PublishDirectWriteSource', start)
    part = code[start:end]
    assert 'Gen.GenColumnQueue[Gen.GenColumnIndex];' in part
    assert 'input.initialized&&input.active&&input.InputColumnsUpper()' in part
    assert 'IsTerrainInputSourceCurrent(world,input)' in part
    assert 'IsTerrainDirectSourceCurrent(world,direct)' in part
    assert 'direct.last_producer==reinterpret_cast<uintptr_t>(world.WorldGen.get())' in part
    assert 'known?TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported' in part
    assert part.index('world.WorldGen->GenerateColumn(entry.X, entry.Z);') < part.index('++Gen.GenColumnIndex;') < part.index('++Gen.GenDoneColumns;')

def main():
    assert not (B / 'verification.json').exists()
    source = source_snapshot(R); assert read(B / 'registration.json')['source'] == source
    before = read(O / 'registration.json')['source']
    delta = sorted(k for k in set(source['files']) | set(before['files']) if source['files'].get(k) != before['files'].get(k))
    assert delta == sorted(['src/World/Core/WorldCooperativeOps.cpp', 'src/Test/CooperativeTerrainDirectSourceFixture.h',
                            'src/Test/TerrainCreatorCooperativeDirectFixture.h', 'src/Test/WorldOwnedStorageTest.cpp']), delta
    for directory in [O, B]:
        summary = read(directory / 'summary.json'); exact(summary['executable']); exact(summary['registration'])
        out = read(directory / 'build/outcome.json'); assert out['exit_code'] == 0 and not out['timeout']
        exact(out['stdout']); exact(out['stderr'])
        for row in summary['rows']:
            exact(row['raw']); exact(row['outcome'])
            out = read(Path(row['outcome']['path'])); assert out['exit_code'] == 0 and not out['timeout']
            exact(out['stdout']); exact(out['stderr'])
    old = read(O / 'baseline/raw.json')
    assert old['status'] == 'OBSERVED_DIRECT_CURRENT_SAMPLE_SKIPPED' and old['actual_refusal']
    assert old['sample_index_after'] == 1 and old['completed_samples'] == old['resident_columns'] == 0
    raw = read(B / 'direct/raw.json'); cases(raw)
    recovery_checks(read(B / 'recovery/raw.json'), True)
    for label in ['original-direct', 'original-input']:
        value = read(B / label / 'raw.json'); assert value['status'].startswith('PASS')
        assert all(value['cases'].values()) and value['source_query_count'] == 8 and value['source_query_requests'] == 0
        assert value['factory_bytes'] == value['factory_model']
    file = 'src/World/Core/WorldCooperativeOps.cpp'; code = (R / file).read_text(); source_checks(code)
    ref(R / file); ref(O / 'preimages' / file)
    a = code.index('    const GenColumnEntry &entry = Gen.GenColumnQueue[Gen.GenColumnIndex];')
    b = code.index('    ++Gen.GenDoneColumns;', a)
    restored = code[:a] + '    const GenColumnEntry &entry = Gen.GenColumnQueue[Gen.GenColumnIndex++];\n    world.WorldGen->GenerateColumn(entry.X, entry.Z);\n' + code[b:]
    assert restored == (O / 'preimages' / file).read_text()
    for name in ['canonical-summary.json']:
        for value in read(B / name).values():
            exact(value)
    validate_record(read(B / 'release-provenance.json'), source, R / 'bin/Cubatarium.exe')
    assert ref(B / 'tested-Cubatarium.exe')['sha256'] == ref(R / 'bin/Cubatarium.exe')['sha256']
    contract = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_J02_DIRECT_CONTRACT_2026_12_12.json'); exact(contract['preimage'])
    addendum = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C06_J02_CURSOR_ADDENDUM_2026_12_12.json'); exact(addendum['baseline'])
    mutations = 0
    for needle in ['input.initialized&&input.active&&input.InputColumnsUpper()', 'IsTerrainInputSourceCurrent(world,input)',
                   'IsTerrainDirectSourceCurrent(world,direct)', 'direct.last_producer==reinterpret_cast<uintptr_t>(world.WorldGen.get())',
                   'known?TerrainCreationProducerKind::Cooperative:TerrainCreationProducerKind::Unsupported']:
        try:
            source_checks(code.replace(needle, 'true', 1))
        except AssertionError:
            mutations += 1
        else:
            raise AssertionError(('reader accepted missing source condition', needle))
    for index in range(len(raw['cases'])):
        changed = copy.deepcopy(raw); changed['cases'][index]['passed'] = False
        try:
            cases(changed)
        except AssertionError:
            mutations += 1
        else:
            raise AssertionError(('reader accepted failed case', index))
    layout = next(r['detail'] for r in raw['cases'] if r['id'] == 'D07')
    ref(R / 'src/Test/TerrainCreatorCooperativeDirectFixture.h'); ref(__file__)
    result = dict(status='PASS_C06_J02_ACTUAL_DIRECT_CREATOR_CONTEXT_ONLY', source_sha256=source['sha256'],
                  references=list(refs.values()), baseline=old, actual_cases=raw['cases'], measured_layout=layout,
                  borrowed_value_extents_bytes=sum(layout[k] for k in ['input_source_bytes', 'direct_source_bytes', 'scope_value_bytes']),
                  original_production_body_restored_exactly=True, reader_mutations_rejected=mutations,
                  new_fixed_fields=0, new_queues=0, new_quotas=0, compiler_stack_frame_or_peak_claimed=False,
                  C06_cases_complete=2, C06_cases_total=8, C06_complete=False,
                  context_phases_complete=5, context_phases_total=8,
                  K02_complete=False, M06_complete=False, full_S0_S6_complete=False)
    (B / 'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(result['status'], 'references', len(refs), 'reader controls', mutations)

if __name__ == '__main__':
    main()

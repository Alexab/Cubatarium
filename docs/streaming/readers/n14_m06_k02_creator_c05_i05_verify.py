"""Join I05 controls to unchanged production and accepted I03/I04 evidence."""
import copy
import hashlib
import json
import sys
from pathlib import Path

R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot, validate_record

B = R / 'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c05-i05-r1'
P = B.parent / 'n14-m06-k02-creator-c05-i04-r3'
refs = {}

def ref(path):
    path = Path(path)
    data = path.read_bytes()
    value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    refs[str(path)] = value
    return value

def read(path):
    ref(path)
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))

def exact(value):
    assert ref(value['path']) == value, value['path']

def controls(raw):
    assert raw['status'] == 'PASS_C05_I05_REMAINING_IO_CONTROLS_ONLY'
    assert [c['id'] for c in raw['cases']] == ['R04', 'R05', 'R06', 'R07', 'R08']
    for row in raw['cases']:
        assert row['passed'] is True
        for key, value in row['detail'].items():
            if key == 'actual_deliveries':
                assert type(value) is int and value == 2
            elif key == 'cold_creations':
                assert type(value) is int and value == 0
            else:
                assert value is True, (row['id'], key)

def main():
    assert not (B / 'verification.json').exists()
    source = source_snapshot(R)
    assert read(B / 'registration.json')['source'] == source
    prior = read(P / 'registration.json')['source']
    delta = sorted(k for k in set(source['files']) | set(prior['files'])
                   if source['files'].get(k) != prior['files'].get(k))
    assert delta == sorted(['src/Test/MemberCallbackStorageFixture.h',
                            'src/Test/TerrainIoInstallSourceFixture.h',
                            'src/Test/WorldOwnedStorageTest.cpp',
                            'src/Test/TerrainCreatorIoControlFixture.h']), delta
    contract = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C05_I05_CONTROL_CONTRACT_2026_12_12.json')
    for row in contract['reuse']:
        exact(row['receipt'])
        if 'additional_receipt' in row:
            exact(row['additional_receipt'])
    old = read(P / 'async/raw.json')
    assert old['status'].startswith('PASS') and all(c['passed'] for c in old['cases'])
    cases = {c['id']: c['detail'] for c in old['cases']}
    assert [c['kind'] for c in cases['A06']] == [0, 1, 2, 3]
    assert all(c['original_work_preserved'] for c in cases['A06'])
    assert all(c['actual_data_retained'] and c['context_rejected'] for c in cases['A04'])
    assert all(cases['A05'].values())
    sync = read(B.parent / 'n14-m06-k02-creator-c05-i03-r1/sync/raw.json')
    assert sync['status'].startswith('PASS') and all(c['passed'] for c in sync['cases'])
    assert {'S06', 'S07'} <= {c['id'] for c in sync['cases']}
    for label in ['build', 'controls', 'canonical-build']:
        outcome = read(B / label / 'outcome.json')
        assert outcome['exit_code'] == 0 and not outcome['timeout']
        exact(outcome['stdout']); exact(outcome['stderr'])
    for name in ['summary.json', 'canonical-summary.json']:
        value = read(B / name)
        for item in value.values():
            if isinstance(item, dict) and {'path', 'bytes', 'sha256'} <= item.keys():
                exact(item)
    raw = read(B / 'controls/raw.json')
    controls(raw)
    mutations = 0
    for index, row in enumerate(raw['cases']):
        for key, value in row['detail'].items():
            changed = copy.deepcopy(raw)
            changed['cases'][index]['detail'][key] = not value if type(value) is bool else value + 1
            try:
                controls(changed)
            except AssertionError:
                mutations += 1
            else:
                raise AssertionError(('reader accepted changed control', row['id'], key))
    validate_record(read(B / 'release-provenance.json'), source, R / 'bin/Cubatarium.exe')
    assert ref(B / 'tested-Cubatarium.exe')['sha256'] == ref(R / 'bin/Cubatarium.exe')['sha256']
    ref(B / 'tested-world_owned_storage_test.exe')
    ref(R / 'src/Test/TerrainCreatorIoControlFixture.h')
    ref(__file__)
    result = dict(status='PASS_C05_I05_DELIVERY_AND_OMISSION_CONTROLS_ONLY',
                  source_sha256=source['sha256'], references=list(refs.values()),
                  compile_input_delta=delta, production_compile_inputs_unchanged=True,
                  reused_cases=contract['reuse'], actual_cases=raw['cases'],
                  reader_mutations_rejected=mutations, C05_cases_complete=5,
                  C05_cases_total=8, C05_complete=False, K02_complete=False,
                  M06_complete=False, full_S0_S6_complete=False)
    (B / 'verification.json').write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8')
    print(result['status'], 'references', len(refs), 'reader controls', mutations)

if __name__ == '__main__':
    main()

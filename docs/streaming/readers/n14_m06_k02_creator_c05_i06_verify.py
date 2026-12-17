"""Finite I06 lifecycle reconciliation against exact accepted Release evidence."""
import copy
import hashlib
import json
import subprocess
import sys
from pathlib import Path

R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
P = R / 'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c05-i04-r3'
I = P.parent / 'n14-m06-k02-creator-c05-i05-r1'
B = P.parent / 'n14-m06-k02-creator-c05-i06-reconcile-r1'
refs = {}

def ref(path):
    path = Path(path); data = path.read_bytes()
    value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    refs[str(path)] = value
    return value

def read(path):
    ref(path)
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))

def exact(value):
    assert ref(value['path']) == value, value['path']

def gates(io, post, join):
    assert io['status'] == 'PASS_SCOPED_N11_II_I06_INSTALL_OWNERSHIP'
    assert [r['format'] for r in io['formats']] == ['binary', 'json']
    for row in io['formats']:
        assert row['partial']['plans'] == 1 and row['partial']['physical_reads'] == 3
        assert row['partial']['resident_air'] == 1
        assert row['cancelled']['plans'] == 0 and row['cancelled']['resident_columns'] == 0
        assert row['cancelled']['physical_reads'] == 3 and row['last_alias']['physical_reads'] == 1
        assert row['last_release']['physical_reads'] == 0
        assert row['full']['resident_geometry'] == 1 and row['full']['resident_air'] == 3
        assert row['full']['plans'] == row['full']['physical_reads'] == 0
    assert [r['mode'] for r in io['overlap_modes']] == [0, 1, 2, 3]
    for row in io['overlap_modes']:
        assert row['partial_save_refused'] and row['after_cancel']['resident_columns'] == 1
    assert io['overlap_modes'][1]['after_cancel']['resident_geometry'] == 1
    assert io['overlap_modes'][3]['after_cancel']['resident_geometry'] == 1
    assert [r['recovered'] for r in io['retry_modes']] == [False, True]
    for row in io['retry_modes']:
        assert row['transferred']['resident_air'] == 3 and row['transferred']['plans'] == 1
        assert row['after']['physical_reads'] == row['after']['plans'] == 0
        assert row['after']['resident_columns'] == int(row['recovered'])
    assert io['frame_guards'] == dict(formats=2, legacy_versions_and_json=4,
                                    mutated_foreign_unknown_and_token_controls=True,
                                    coordinate_overflow_rejected=True)
    assert io['actual_indexed_absence'] and io['world_retirement_and_last_physical_owner']
    assert io['folder_switch']['new_complete_with_old_alias']['physical_reads'] == 1
    assert io['folder_switch']['last_release']['physical_reads'] == 0
    assert post['status'] == 'PASS_IO_POSTINSTALL_RETRY_EDIT_CONSERVATION_ONLY'
    assert [r['family'] for r in post['cases']] == [0, 1, 2]
    for row in post['cases']:
        assert all(row[k] for k in ['actual_postinstall_refusal', 'newer_edit_preserved',
                                    'original_credit_retired', 'same_result_retained'])
        assert row['decoded_authority'] == (row['family'] != 2)
        assert row['pending_completion'] == (row['family'] == 2)
        assert row['physical_after_retry'] == int(row['family'] == 2)
    assert join['status'] == 'PASS_SCOPED_N11_III_DEFAULT_OWNER_IO_JOIN'
    assert join['actual_cancel_ack_retirement_and_ram'] and join['exact_current_default_io_producers']
    assert join['source_query_count'] == 8 and join['source_query_requests'] == 0
    assert join['strong_owner_counts_unchanged']
    assert join['after_actual_consumers']['physical_reads'] == 0
    assert join['after_actual_consumers']['resident_geometry'] == 1

def main():
    B.mkdir(exist_ok=False)
    source = source_snapshot(R)
    prior = read(P / 'registration.json')['source']
    current_registration = read(I / 'registration.json')
    assert source == current_registration['source']
    for name in set(prior['files']) | set(source['files']):
        if not name.startswith('src/Test/'):
            assert prior['files'].get(name) == source['files'].get(name), name
    fixture = 'src/Test/TerrainIoInstallSourceFixture.h'
    old_fixture = subprocess.check_output(['git', 'show', 'cd26c6d482785fdd1d394f535ed459d00543c90e:'+fixture]).decode().replace('\r\n', '\n')
    actual = (R / fixture).read_text()
    declaration = '  static nlohmann::json RunCreatorIoControls(const std::filesystem::path &report);\n'
    assert actual.count(declaration) == 1 and actual.replace(declaration, '') == old_fixture
    ref(R / fixture)
    contract = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C05_I06_RECONCILIATION_CONTRACT_2026_12_12.json')
    for row in contract['cases']:
        exact(row['raw'])
    summary = read(P / 'summary.json'); exact(summary['executable'])
    for row in summary['rows']:
        if row['id'] in ['original-io', 'original-join', 'postinstall']:
            exact(row['raw']); exact(row['outcome'])
            out = read(row['outcome']['path'])
            assert out['exit_code'] == 0 and not out['timeout']
            exact(out['stdout']); exact(out['stderr'])
    validate_record(read(P / 'release-provenance.json'), prior, P / 'tested-Cubatarium.exe')
    validate_record(read(I / 'release-provenance.json'), source, R / 'bin/Cubatarium.exe')
    io = read(P / 'original-io/raw.json'); post = read(P / 'postinstall/raw.json'); join = read(P / 'original-join/raw.json')
    gates(io, post, join)
    mutations = 0
    for section, field, replacement in [(0, 'actual_indexed_absence', False),
                                         (0, 'world_retirement_and_last_physical_owner', False),
                                         (0, 'frame_guards', {}),
                                         (1, 'cases', []),
                                         (2, 'source_query_requests', 1),
                                         (2, 'actual_cancel_ack_retirement_and_ram', False)]:
        changed = copy.deepcopy([io, post, join]); changed[section][field] = replacement
        try:
            gates(*changed)
        except AssertionError:
            mutations += 1
        else:
            raise AssertionError(('reader accepted mutation', section, field))
    ref(__file__)
    registration = dict(source=source, contract=ref(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C05_I06_RECONCILIATION_CONTRACT_2026_12_12.json'),
                        head=subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip())
    (B / 'registration.json').write_text(json.dumps(registration, indent=2)+'\n')
    ref(B / 'registration.json')
    result = dict(status='PASS_C05_I06_LIFECYCLE_EDIT_RECONCILIATION_ONLY', source_sha256=source['sha256'],
                  references=list(refs.values()), cases=contract['cases'], reader_mutations_rejected=mutations,
                  production_compile_inputs_unchanged=True, original_fixture_semantics_unchanged=True,
                  C05_cases_complete=6, C05_cases_total=8, C05_complete=False,
                  K02_complete=False, M06_complete=False, full_S0_S6_complete=False)
    (B / 'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(result['status'], 'references', len(refs), 'reader controls', mutations)

if __name__ == '__main__':
    main()

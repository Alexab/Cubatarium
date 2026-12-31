"""Offline current-native B05 proof join; never launches the game or builds."""
import copy
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
from engine_coordinator_probe import evaluate_pipeline_report, evaluate_coverage_report
from engine_smoke_run import world_fingerprint

BASE = ROOT / 'build/desktop-msvc/s4-blockmerge-source/b05-current-native15-r2'
MANDATORY = ('runtime', 'startup', 'observation', 'build_provenance',
             'normal_shutdown', 'generation_shutdown', 'column_record_writers')
WORLD = '122b3d40771a0042dfb84ac038a699f483acf79b5daed9456bcbe82b63d2570e'
CONFIG = 'b6cfe0701bcf00c2433cc0aaad85951fbe588abd24949fe59761d0369962fd93'


def read(path):
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))


def ref(path):
    p = Path(path)
    data = p.read_bytes()
    return dict(path=str(p), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())


def check_ref(value):
    assert ref(value['path']) == value, value['path']


def assess(row, record):
    n = int(row['case'].split('O')[-1])
    assert row['profile'] == ('full' if n == 37 else 'flat')
    assert row['status'] == 'PASS_SCOPED_CURRENT_NATIVE_CASE' and not row['errors']
    for key in ('process', 'restoration'):
        check_ref(row[key])
    artifacts = row['artifacts']
    for artifact in artifacts:
        check_ref(artifact)
    smoke, report, route = [read(a['path']) for a in artifacts]
    components = smoke['components']
    assert all(components[k]['status'] == 'PASS' for k in MANDATORY)
    assert not any(v.get('status') == 'FAIL' for v in components.values())
    assert components['runtime']['exit_code'] == 0
    assert {k: components[k] for k in MANDATORY} == row['mandatory_components']
    assert smoke['status'] == row['wrapper_overall_status'] == 'UNTESTED'
    assert components['build_provenance']['record_sha256'] == ref(BASE / 'release-provenance.json')['sha256']
    assert route['source_world_sha256'] == WORLD
    assert route['exe_sha256'] == record['exe_sha256']
    evaluator = evaluate_pipeline_report if n < 39 else evaluate_coverage_report
    evaluated = evaluator(report, row['case'], row['profile'])
    assert evaluated['status'] == 'PASS' and evaluated == row['evaluator']
    outcome = read(row['process']['path'])
    assert not outcome['timeout'] and outcome['seconds'] <= 360
    assert outcome['exit_code'] == 2  # Scoped startup run preserves whole-smoke UNTESTED.
    command = outcome['command']
    assert command[command.index('--column-record-writer-case') + 1] == row['case']
    assert ('--force-cpu-backends' in command) == (n != 37)
    for name in ('stdout', 'stderr'):
        check_ref(outcome[name])
    restored = read(row['restoration']['path'])
    assert restored['status'] == 'PASS' and restored['source_world_sha256'] == WORLD
    assert restored['config']['sha256'] == CONFIG
    return n


def main():
    summary = read(BASE / 'summary.json')
    assert summary['status'] == 'PASS_CURRENT_NATIVE15_SELECTED_CASES_ONLY'
    for key in ('executable', 'provenance'):
        check_ref(summary[key])
    record = read(summary['provenance']['path'])
    validate_record(record, source_snapshot(ROOT), summary['executable']['path'])
    validate_record(record, source_snapshot(ROOT), ROOT / 'bin/Cubatarium.exe')
    cases = [assess(row, record) for row in summary['rows']]
    assert cases == list(range(37, 52))
    assert ref(ROOT / 'bin/config.json')['sha256'] == CONFIG
    assert world_fingerprint(ROOT / 'bin/worlds/EngineSmoke_N12Qualification_20261204_r1') == WORLD
    assert not (ROOT / 'bin/.engine-smoke.lock').exists()
    negatives = []
    for key, value in [('profile', 'flat'), ('case', 'coordinator-O38'),
                       ('errors', ['unexpected']), ('status', 'INCOMPLETE')]:
        row = copy.deepcopy(summary['rows'][0])
        row[key] = value
        try:
            assess(row, record)
        except (AssertionError, KeyError, ValueError):
            negatives.append(dict(field=key, rejected=True))
        else:
            raise AssertionError('reader accepted ' + key)
    output = dict(status='PASS_CURRENT_NATIVE15_OFFLINE_JOIN', cases=cases,
                  summary=ref(BASE / 'summary.json'), reader=ref(__file__),
                  negative_controls=negatives, config_restored=True,
                  source_world_restored=True, build_inputs_unchanged=True,
                  whole_smoke_status='UNTESTED', B05_complete=False,
                  C08_complete=False, full_S0_S6_complete=False)
    (BASE / 'independent-verification.json').write_text(
        json.dumps(output, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(output, indent=2))


if __name__ == '__main__':
    main()

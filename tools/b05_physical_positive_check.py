"""Compare current20 physical positives with frozen original817 membership; no cutoff acceptance."""
import argparse
import os
import pathlib
import shutil
import subprocess
import time
from b05_callback_matrix_check import read, write, reference


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', type=pathlib.Path, required=True)
    args = parser.parse_args()
    root = pathlib.Path.cwd()
    docs = root / 'docs/streaming'
    membership_path = docs / 'S4_02_A05_N14_M04_II_B05_PHYSICAL817_REFUSALS_2026_12_11.json'
    membership = read(membership_path)
    prior = root / 'build/desktop-msvc/s4-blockmerge-source/b05-c06-e01-control-r2'
    source_head = read(prior / 'summary.json')['source_head']
    binary = root / 'build/desktop-msvc/Release/world_owned_storage_test.exe'
    assert reference(binary)['sha256'] == reference(prior / 'restored-world-owned-storage.exe')['sha256']
    assert not subprocess.check_output(['git', 'diff', source_head, '--', 'src', 'CMakeLists.txt', 'cmake', 'vcpkg.json'], text=True).strip()
    assert not subprocess.check_output(['git', 'status', '--porcelain'], text=True).strip()
    head = subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip()
    destination = args.run.resolve()
    destination.mkdir(parents=True, exist_ok=False)
    shutil.copy2(binary, destination / 'tested-world-owned-storage.exe')
    rows = []
    for case in membership['cases']:
        index = case['index']
        option = '--column-coordinator-' + ('physical-writer' if index < 36 else 'pipeline-writer' if index < 38 else 'coverage-writer')
        directory = destination / case['id']
        directory.mkdir()
        raw = directory / 'raw.json'
        command = [str(binary), option, str(index), '-1', str(raw)]
        env = os.environ.copy()
        env['CUBATARIUM_FORCE_CPU'] = '1' if index in [6, 8, 37] or index >= 38 else '0'
        started = time.monotonic()
        with (directory / 'stdout.log').open('wb') as stdout, (directory / 'stderr.log').open('wb') as stderr:
            child = subprocess.Popen(command, env=env, stdout=stdout, stderr=stderr)
            killed = False
            try:
                code = child.wait(timeout=120)
            except subprocess.TimeoutExpired:
                child.kill()
                code = child.wait()
                killed = True
        outcome = dict(command=command, pid=child.pid, exit_code=code, timeout=killed,
                       seconds=time.monotonic() - started, force_cpu=env['CUBATARIUM_FORCE_CPU'],
                       stdout=reference(directory / 'stdout.log'), stderr=reference(directory / 'stderr.log'))
        write(directory / 'outcome.json', outcome)
        value = read(raw) if raw.exists() else {}
        passed = code == 0 and not killed and value.get('status', '').startswith('PASS') and 'exception' not in value
        identical = value.get('request_sizes') == case['request_sizes']
        rows.append(dict(id=case['id'], index=index, original_positive_pass=passed,
                         original_request_array_identical=identical, request_sizes=value.get('request_sizes'),
                         original_request_sizes=case['request_sizes'], exception=value.get('exception'),
                         consumer=value.get('consumer'), raw=reference(raw) if raw.exists() else None,
                         outcome=reference(directory / 'outcome.json')))
        print(case['id'] + ' positive=' + str(passed) + ' original_array=' + str(identical), flush=True)
    frozen = (head == subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip() and
              not subprocess.check_output(['git', 'status', '--porcelain'], text=True).strip() and
              reference(binary)['sha256'] == reference(destination / 'tested-world-owned-storage.exe')['sha256'])
    passed = frozen and len(rows) == 20 and all(x['original_positive_pass'] and x['original_request_array_identical'] for x in rows)
    write(destination / 'summary.json', dict(status='PASS_CURRENT_PHYSICAL20_POSITIVES_ORIGINAL_ARRAYS' if passed else 'FAIL_POSITIVE_OR_ARRAY_JOIN_OPEN',
          source_head=source_head, invocation_head=head, frozen=frozen, rows=rows,
          membership=reference(membership_path), executable=reference(destination / 'tested-world-owned-storage.exe'),
          original817_requalified=False, B05_complete=False, C08_complete=False))
    return 0 if passed else 2


if __name__ == '__main__':
    raise SystemExit(main())

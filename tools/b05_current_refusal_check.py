"""Finite original817 current Release refusal qualification. No native/C08 inference."""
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
    assert sum(len(c['cutoffs']) for c in membership['cases']) == 817
    positive = read(root / 'build/desktop-msvc/s4-blockmerge-source/b05-current-physical20-positive-r1/summary.json')
    assert positive['status'] == 'PASS_CURRENT_PHYSICAL20_POSITIVES_ORIGINAL_ARRAYS' and positive['frozen']
    binary = root / 'build/desktop-msvc/Release/world_owned_storage_test.exe'
    assert reference(binary)['sha256'] == positive['executable']['sha256']
    assert not subprocess.check_output(['git', 'diff', positive['source_head'], '--', 'src', 'CMakeLists.txt', 'cmake', 'vcpkg.json'], text=True).strip()
    assert not subprocess.check_output(['git', 'status', '--porcelain'], text=True).strip()
    head = subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip()
    destination = args.run.resolve()
    destination.mkdir(parents=True, exist_ok=False)
    shutil.copy2(binary, destination / 'tested-world-owned-storage.exe')
    rows = []
    started_batch = time.monotonic()
    stop = False
    for case in membership['cases']:
        index = case['index']
        option = '--column-coordinator-' + ('physical-writer' if index < 36 else 'pipeline-writer' if index < 38 else 'coverage-writer')
        for prefix in case['cutoffs']:
            if time.monotonic() - started_batch > 1800:
                stop = True
                break
            directory = destination / case['id'] / str(prefix)
            directory.mkdir(parents=True)
            raw = directory / 'raw.json'
            command = [str(binary), option, str(index), str(prefix), str(raw)]
            env = os.environ.copy()
            env['CUBATARIUM_FORCE_CPU'] = '1' if index in [6, 8, 37] or index >= 38 else '0'
            started = time.monotonic()
            with (directory / 'stdout.log').open('wb') as stdout, (directory / 'stderr.log').open('wb') as stderr:
                child = subprocess.Popen(command, env=env, stdout=stdout, stderr=stderr)
                killed = False
                try:
                    code = child.wait(timeout=min(120, max(1, 1800 - (time.monotonic() - started_batch))))
                except subprocess.TimeoutExpired:
                    child.kill()
                    code = child.wait()
                    killed = True
            outcome = dict(command=command, pid=child.pid, exit_code=code, timeout=killed,
                           seconds=time.monotonic() - started, force_cpu=env['CUBATARIUM_FORCE_CPU'],
                           stdout=reference(directory / 'stdout.log'), stderr=reference(directory / 'stderr.log'))
            write(directory / 'outcome.json', outcome)
            value = read(raw) if raw.exists() else {}
            actual_sizes = value.get('request_sizes', [])
            exact = actual_sizes[:prefix+1] == case['request_sizes'][:prefix+1]
            gates = dict(process=code == 0 and not killed, fixture=value.get('status', '').startswith('PASS'),
                         no_exception='exception' not in value, original_prefix=exact,
                         actual_refusal=value.get('ordinary_refusals', 0) > 0,
                         consumer=value.get('consumer', {}).get('complete') is True)
            rows.append(dict(id=case['id'], prefix=prefix, pass_scoped=all(gates.values()), gates=gates,
                             exception=value.get('exception'), raw=reference(raw) if raw.exists() else None,
                             outcome=reference(directory / 'outcome.json')))
            if len(rows) % 50 == 0 or not rows[-1]['pass_scoped']:
                print('Measured ' + str(len(rows)) + '/817; PASS=' + str(sum(x['pass_scoped'] for x in rows)), flush=True)
                write(destination / 'checkpoint.json', dict(measured=len(rows), passed=sum(x['pass_scoped'] for x in rows), last=rows[-1]))
            if not rows[-1]['pass_scoped']:
                # Localize an unexpected dependency before spending the rest
                # of the fixed matrix. Preserve original remaining membership.
                stop = True
                break
        if stop:
            break
        print(case['id'] + ' original positions complete', flush=True)
    frozen = (head == subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip() and
              not subprocess.check_output(['git', 'status', '--porcelain'], text=True).strip() and
              reference(binary)['sha256'] == reference(destination / 'tested-world-owned-storage.exe')['sha256'])
    passed = frozen and len(rows) == 817 and all(row['pass_scoped'] for row in rows)
    write(destination / 'summary.json', dict(status='PASS_CURRENT_ORIGINAL817_REFUSAL_RECOVERY_ONLY' if passed else 'INCOMPLETE_OR_FAIL_CURRENT817',
          source_head=positive['source_head'], invocation_head=head, frozen=frozen, rows=rows,
          completed=len(rows), passed=sum(x['pass_scoped'] for x in rows), original_total=817,
          seconds=time.monotonic()-started_batch, membership=reference(membership_path),
          executable=reference(destination / 'tested-world-owned-storage.exe'), B05_complete=False, C08_complete=False))
    return 0 if passed else 2


if __name__ == '__main__':
    raise SystemExit(main())

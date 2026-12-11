"""Finite original817 current Release refusal qualification. No native/C08 inference."""
import argparse
import os
import pathlib
import shutil
import subprocess
import time
from b05_callback_matrix_check import read, write, reference


def consumer_complete(index, value):
    if index in [49, 50]:
        before, after = value.get('before', {}), value.get('after', {})
        recovery = value.get('vertical_recovery', {})
        initial, owner = recovery.get('before_owner', {}), recovery.get('after_owner', {})
        face = value.get('face_toward_publisher', -1)
        return (0 <= face < 6 and recovery.get('complete') is True and
                recovery.get('source_before_node') is True and recovery.get('accepted_data_after_maintenance') is True and
                0 < recovery.get('rounds', 0) <= 32 and after.get('target_frames') == before.get('target_frames') and
                before.get('target_peer_mask', 0) & (1 << face) != 0 and after.get('target_peer_mask', 63) & (1 << face) == 0 and
                after.get('target_current') is True and after.get('publisher_current') is True and
                after.get('target_wait') == 0 and after.get('target_publication', 0) > before.get('target_publication', 0) and
                owner.get('incarnation') == initial.get('incarnation') and owner.get('world_epoch') == initial.get('world_epoch') and
                value.get('accepted_before_retry') is True and value.get('hot_birth_preserved') is True and
                value.get('physical_seconds', 11) <= 10)
    if index not in [47, 48]:
        return value.get('consumer', {}).get('complete') is True
    before, first, after = (value.get(name, {}) for name in ['before', 'first', 'after'])
    second, data = value.get('second_after_owner', {}), value.get('data_after', {})
    expected_frames = before.get('target_frames', 0) + 1 if index == 47 else max(
        before.get('target_frames', 0), first.get('target_frames', 0)) + 1
    return (all(after.get(k) is True for k in ['accepted_record_preserved', 'publisher_current',
                                             'publisher_drawable', 'target_current', 'target_coalesced']) and
            after.get('publisher_publication', 0) > before.get('publisher_publication', 0) and
            after.get('target_publication', 0) > before.get('target_publication', 0) and
            after.get('target_frames') == expected_frames and
            second.get('current') is True and second.get('publication', 0) > 1 and
            second.get('vertex_count', 0) > 0 and data.get('target_voxel') == data.get('corner_voxel') == 8 and
            all(data.get(k) is True for k in ['corner_record_same', 'corner_voxels_ready', 'corner_current', 'corner_inputs_current']) and
            value.get('recovery_source_before_node') is True and value.get('operation_steps', 0) & 18 == 18 and
            value.get('frame_between') is (index == 48) and 0 < value.get('recovery_rounds', 0) <= 32 and
            value.get('physical_seconds', 11) <= 10)


def assess(case, prefix, value, code, killed):
    return dict(process=code == 0 and not killed, fixture=value.get('status', '').startswith('PASS'),
                identity=value.get('selected_case') == case['index'] and value.get('selected_prefix') == prefix,
                no_exception='exception' not in value,
                original_prefix=value.get('request_sizes', [])[:prefix+1] == case['request_sizes'][:prefix+1],
                actual_refusal=value.get('ordinary_refusals', 0) > 0,
                consumer=consumer_complete(case['index'], value))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', type=pathlib.Path, required=True)
    parser.add_argument('--resume', type=pathlib.Path)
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
    reused = set()
    if args.resume:
        old = read(args.resume / 'summary.json')
        assert old['frozen'] and old['executable']['sha256'] == reference(binary)['sha256']
        cases = {c['id']: c for c in membership['cases']}
        for row in old['rows']:
            key = row['id'], row['prefix']
            assert key not in reused and row['prefix'] in cases[row['id']]['cutoffs']
            assert reference(pathlib.Path(row['raw']['path'])) == row['raw']
            assert reference(pathlib.Path(row['outcome']['path'])) == row['outcome']
            value, outcome = read(pathlib.Path(row['raw']['path'])), read(pathlib.Path(row['outcome']['path']))
            gates = assess(cases[row['id']], row['prefix'], value, outcome['exit_code'], outcome['timeout'])
            assert all(gates.values()), key
            rows.append(dict(row, pass_scoped=True, gates=gates, reassessed_without_rerun=True))
            reused.add(key)
        print('Reassessed immutable prior positions: ' + str(len(reused)), flush=True)
    started_batch = time.monotonic()
    stop = False
    for case in membership['cases']:
        index = case['index']
        option = '--column-coordinator-' + ('physical-writer' if index < 36 else 'pipeline-writer' if index < 38 else 'coverage-writer')
        for prefix in case['cutoffs']:
            if (case['id'], prefix) in reused:
                continue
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
            gates = assess(case, prefix, value, code, killed)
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
          prior_measurements_reused=len(reused), new_process_checks=len(rows)-len(reused),
          seconds=time.monotonic()-started_batch, membership=reference(membership_path),
          executable=reference(destination / 'tested-world-owned-storage.exe'), B05_complete=False, C08_complete=False))
    return 0 if passed else 2


if __name__ == '__main__':
    raise SystemExit(main())

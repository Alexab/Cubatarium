"""Run the finite current callback31 group using a provenance-verified Release binary."""
import argparse
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import time


def reference(path):
    value = path.read_bytes()
    return dict(path=str(path.resolve()), sha256=hashlib.sha256(value).hexdigest(), bytes=len(value))


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', type=pathlib.Path, required=True)
    args = parser.parse_args()
    root = pathlib.Path.cwd()
    contract_path = root / 'docs/streaming/S4_02_B05_C08_CALLBACK31_CONTRACT_2026_12_11.json'
    contract = read(contract_path)
    prior = root / 'build/desktop-msvc/s4-blockmerge-source/b05-c06-e01-control-r2'
    summary = read(prior / 'summary.json')
    assert summary['status'].startswith('PASS_') and read(prior / 'source-restoration.json')['byte_exact']
    assert read(prior / 'restoration-build/outcome.json')['exit_code'] == 0
    assert not subprocess.check_output(['git', 'diff', summary['source_head'], '--', 'src',
                                       'CMakeLists.txt', 'cmake', 'vcpkg.json'], text=True).strip()
    assert not subprocess.check_output(['git', 'status', '--porcelain'], text=True).strip()
    head = subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip()
    binary = root / 'build/desktop-msvc/Release/world_owned_storage_test.exe'
    assert reference(binary)['sha256'] == reference(prior / 'restored-world-owned-storage.exe')['sha256']
    destination = args.run.resolve()
    destination.mkdir(parents=True, exist_ok=False)
    shutil.copy2(binary, destination / 'tested-world-owned-storage.exe')
    rows = []
    seen = set()
    for group in contract['groups']:
        for case in group['indices']:
            assert case not in seen
            seen.add(case)
            directory = destination / str(case)
            directory.mkdir()
            raw = directory / 'raw.json'
            command = [str(binary), group['option'], str(case), '-1', str(raw)]
            env = os.environ.copy()
            env['CUBATARIUM_FORCE_CPU'] = '1' if case == 1 else '0'
            started = time.monotonic()
            with (directory / 'stdout.log').open('wb') as stdout, (directory / 'stderr.log').open('wb') as stderr:
                child = subprocess.Popen(command, env=env, stdout=stdout, stderr=stderr)
                killed = False
                try:
                    code = child.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    child.kill()
                    code = child.wait()
                    killed = True
            outcome = dict(command=command, pid=child.pid, exit_code=code, timeout=killed,
                           seconds=time.monotonic() - started, force_cpu=env['CUBATARIUM_FORCE_CPU'],
                           stdout=reference(directory / 'stdout.log'), stderr=reference(directory / 'stderr.log'))
            write(directory / 'outcome.json', outcome)
            value = read(raw) if raw.exists() else {}
            publication = value.get('publication_after', {})
            target = publication.get('target_demand', {})
            gates = dict(process=code == 0 and not killed, original=value.get('passed') is True,
                         data=value.get('data_preserved') is True, no_exception='exception' not in value,
                         gl=value.get('actual_gl', {}).get('major', 0) >= 3 and value.get('actual_gl', {}).get('query_error') == 0,
                         current=publication.get('current_publication') is True,
                         drawable=publication.get('drawable') is True, inputs=publication.get('current_inputs') is True,
                         face_debt=target.get('face_mask') == 0,
                         coverage=target.get('published_coverage', 0) >= target.get('desired_coverage', 0))
            if case == 1:
                gates.update(flat=value.get('profile') == 'flat', physical_binding_disabled=publication.get('binding_installed') is False)
            else:
                gates.update(settled=publication.get('settled') is True, binding=publication.get('live_binding') is True)
            if case in [0, 1, 3, 4]:
                gates.update(terrain=value.get('continuation_prerequisites', {}).get('terrain_complete') is True,
                             held_retired=target.get('delivery_owners', {}).get('held') is False)
            if case in [10, 11]:
                gates['peer_edits'] = value.get('peer_edits_preserved') is True
            if case in [12, 20, 28]:
                consumer = value.get('consumer', {})
                gates['zero_noncreating'] = consumer.get('record_present') is False and consumer.get('demand_present') is False and consumer.get('queue') == 0
            row = dict(index=case, operation=f'O{case+1:02}', pass_scoped=all(gates.values()), gates=gates,
                       raw=reference(raw) if raw.exists() else None, outcome=reference(directory / 'outcome.json'))
            rows.append(row)
            print(row['operation'] + ' ' + str(row['pass_scoped']), flush=True)
    assert seen == {0, 1, 3, 4, *range(9, 36)}
    frozen = (head == subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip() and
              not subprocess.check_output(['git', 'status', '--porcelain'], text=True).strip() and
              reference(binary)['sha256'] == reference(destination / 'tested-world-owned-storage.exe')['sha256'])
    passed = frozen and all(row['pass_scoped'] for row in rows)
    write(destination / 'summary.json', dict(status='PASS_CURRENT_CALLBACK31_ONLY' if passed else 'FAIL_CALLBACK_AGGREGATE_OPEN',
          source_head=summary['source_head'], invocation_head=head, frozen=frozen, rows=rows,
          contract=reference(contract_path), executable=reference(destination / 'tested-world-owned-storage.exe'),
          B05_complete=False, C08_complete=False))
    return 0 if passed else 2


if __name__ == '__main__':
    raise SystemExit(main())
